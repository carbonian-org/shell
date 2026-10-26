// Continuity: the pointer crosses the edge of the screen and drives the machine beside this one, with its keyboard.
//
// PROOF OF CONCEPT (decided with the user, 26/10): the transport is a plain TCP stream with NO encryption and NO pairing. The
// only protection is that it is off until `carbonian-ctl continuity on`, that it listens only when continuity.conf says
// `listen`, and that a connection is accepted only from the address of the configured peer. Everything typed on the far
// side travels in the clear and anybody who can forge that address on the network can drive the machine: use it on a home
// network, for a test. The security layer (keys, a PIN, the user comparing a fingerprint) comes after the concept works.
//
// continuity.conf (/etc/carbonian/, then ~/.config/carbonian/, which wins), one line each:
//   listen PORT              accept the peer's connection on this TCP port
//   peer ADDRESS[:PORT] EDGE the other machine and the edge of this screen it sits beside (left right top bottom); with a
//                            PORT this machine connects to it (and retries), without one it only accepts it
// One line `peer`, both machines symmetric: A has `peer B:7777 left` and B has `listen 7777` and `peer A right`.
// The pointer leaves through that edge, the far machine shows it on the opposite edge at the same height, and it comes back
// when it pushes against that edge (or at once with Ctrl+Shift+Alt+Logo, the way out if the far machine stops answering).
//
// Owners (architecture.md S1 to S3): the module owns the listening socket, the connection and the three event sources and the
// timer for them (created by `continuity on`, destroyed by `off` and by continuity_finish, which main() calls before the
// teardown). It adds no wl_listener. The injection goes through the cursor's and the keyboard's own signals, so every rule of
// the input path (panels, hot zones, focus) applies to the far pointer as to a local one.
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/socket.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/util/log.h>
#include <xkbcommon/xkbcommon.h>
#include "continuity.h"
#include "shell.h"

enum edge { EDGE_NONE = -1, EDGE_LEFT, EDGE_RIGHT, EDGE_TOP, EDGE_BOTTOM };
static const char *const edge_names[] = { "left", "right", "top", "bottom" };

#define MAGIC "CTY2"   // v2: every message after the hello carries a sequence number (after its type byte)
#define MOTION_MS 5          // motion is batched for this long before it is sent
#define RETRY_MS 2000

static struct {
	bool on;
	int listen_port;                 // 0: none
	char peer_host[64];
	int peer_port;                   // 0: only accept
	enum edge edge;
	struct in_addr peer_addr;
	int lfd, fd;                     // the listening socket, the connection (-1)
	struct wl_event_source *lsrc, *src, *csrc, *timer, *flush;   // csrc: a connect in progress
	int cfd;                         // the socket being connected
	bool remote;                     // the pointer and keyboard are on the other machine (this one sends)
	bool rx;                         // the other machine's pointer is on this one (this one injects)
	bool injecting;
	unsigned sent_keys, got_keys, sent_moves, got_moves;   // for `status`
	unsigned local_moves, local_buttons;   // events of this machine's own mouse while the other machine's pointer is here
	struct wl_event_source *ping;    // while the pointer is away: a ping every second, the round trip in `status`
	double rtt_last, rtt_avg, rtt_max;
	int rtt_n;
	uint32_t tx_seq, rx_seq;         // next to send, next expected (they go on across reconnects of one run)
	unsigned gaps, dups;             // messages missing, messages seen twice
	uint32_t held[64];               // keys this machine injected as pressed and not yet released
	int nheld;
	bool flush_armed;                // a batch window is open (the first motion goes out at once, the rest waits for the window's end)
	double px, py;                   // motion waiting to be sent
	uint32_t pressed[64];            // keys sent as pressed (keycode), to release them when we come back
	int npressed;
	unsigned char buf[256];
	size_t have;
	struct wlr_pointer dummy;        // the device of injected pointer events (no libinput: not a touchpad)
	struct wlr_keyboard vkb;         // the keyboard of injected keys: its own key state, apart from the real keyboard's
	bool vkb_up;
} C = { .lfd = -1, .fd = -1, .cfd = -1, .edge = EDGE_NONE };

static struct shell *the_shell;

// /tmp/carbonian-debug-continuity present: every injected motion is logged with the cursor before and after
static bool debugging(void) { return access("/tmp/carbonian-debug-continuity", F_OK) == 0; }

// ---- configuration ----

static void conf_read(const char *path) {
	FILE *f = fopen(path, "r");
	if (f == NULL) return;
	char line[256], a[64], b[32];
	while (fgets(line, sizeof line, f)) {
		if (line[0] == '#') continue;
		if (sscanf(line, " listen %31s", b) == 1) C.listen_port = atoi(b);
		else if (sscanf(line, " peer %63s %31s", a, b) == 2) {
			char *colon = strchr(a, ':');
			C.peer_port = 0;
			if (colon) { *colon = 0; C.peer_port = atoi(colon + 1); }
			snprintf(C.peer_host, sizeof C.peer_host, "%s", a);
			C.edge = EDGE_NONE;
			for (int i = 0; i < 4; i++) if (strcmp(b, edge_names[i]) == 0) C.edge = i;
			inet_pton(AF_INET, a, &C.peer_addr);
		}
	}
	fclose(f);
}

static void conf_load(void) {
	C.listen_port = 0; C.peer_port = 0; C.edge = EDGE_NONE; C.peer_host[0] = 0;
	memset(&C.peer_addr, 0, sizeof C.peer_addr);
	conf_read("/etc/carbonian/continuity.conf");
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	char user[300] = "";
	if (xdg && xdg[0]) snprintf(user, sizeof user, "%s/carbonian/continuity.conf", xdg);
	else if (home) snprintf(user, sizeof user, "%s/.config/carbonian/continuity.conf", home);
	if (user[0]) conf_read(user);
}

// ---- the stream ----

static size_t msg_size(unsigned char t) {
	switch (t) {   // the body without the sequence (see seq_size)
	case 'H': return 9;
	case 'P': case 'Q': return 5;
	case 'X': return 130;
	case 'E': case 'L': return 3;
	case 'M': return 9;
	case 'B': case 'K': return 6;
	case 'A': return 16;
	}
	return 0;
}

static size_t frame_size(unsigned char t) {   // on the wire: the type, a 4-byte sequence, the rest
	size_t n = msg_size(t);
	return n == 0 || t == 'H' ? n : n + 4;
}

static void drop(void);

static bool send_all(const void *p, size_t n) {
	if (C.fd < 0) return false;
	ssize_t w = send(C.fd, p, n, MSG_NOSIGNAL | MSG_DONTWAIT);
	if (w == (ssize_t)n) return true;
	wlr_log(WLR_INFO, "continuity: send failed (%s): connection dropped", w < 0 ? strerror(errno) : "short write");
	drop();
	return false;
}

static bool send_msg(const unsigned char *m, size_t n) {   // m[0] the type, then the body; the sequence goes in after the type
	unsigned char f[300];
	if (n + 4 > sizeof f) return false;
	f[0] = m[0];
	uint32_t q = C.tx_seq++;
	memcpy(f + 1, &q, 4);
	memcpy(f + 5, m + 1, n - 1);
	return send_all(f, n + 4);
}

static void put_u16(unsigned char *p, uint16_t v) { memcpy(p, &v, 2); }
static void put_u32(unsigned char *p, uint32_t v) { memcpy(p, &v, 4); }

static void send_flush(void) {
	if (C.px == 0 && C.py == 0) return;
	unsigned char m[9] = { 'M' };
	float x = (float)C.px, y = (float)C.py;
	memcpy(m + 1, &x, 4); memcpy(m + 5, &y, 4);
	if (debugging()) fprintf(stderr, "continuity tx motion %+.2f %+.2f\n", C.px, C.py);
	C.px = C.py = 0;
	C.sent_moves++;
	send_msg(m, sizeof m);
}

static uint32_t usec_now(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000000u + ts.tv_nsec / 1000);
}

static int ping_tick(void *data) {
	if (!C.remote || C.fd < 0) return 0;
	unsigned char m[5] = { 'P' };
	put_u32(m + 1, usec_now());
	send_msg(m, sizeof m);
	wl_event_source_timer_update(C.ping, 1000);
	return 0;
}

static int flush_tick(void *data) {
	bool had = C.px != 0 || C.py != 0;
	send_flush();
	if (had) wl_event_source_timer_update(C.flush, MOTION_MS);   // sent something: the window stays open one more round
	else C.flush_armed = false;
	return 0;
}

// the first motion of a burst goes out at once; what comes within MOTION_MS is batched (at most 200 messages a second)
static void send_motion(double dx, double dy) {
	C.px += dx; C.py += dy;
	if (!C.flush_armed) {
		C.flush_armed = true;
		send_flush();
		wl_event_source_timer_update(C.flush, MOTION_MS);
	}
}

// ---- where the pointer is ----

static struct wlr_box layout_box(struct shell *shell) {
	struct wlr_box b;
	wlr_output_layout_get_box(shell->output_layout, NULL, &b);
	return b;
}

// the position along the edge, 0..65535
static uint16_t along(struct shell *shell, enum edge e) {
	struct wlr_box b = layout_box(shell);
	double f = (e == EDGE_LEFT || e == EDGE_RIGHT) ? (shell->cursor->y - b.y) / (double)b.height : (shell->cursor->x - b.x) / (double)b.width;
	return (uint16_t)(fmin(1, fmax(0, f)) * 65535);
}

static void place_at(struct shell *shell, enum edge e, uint16_t frac) {
	struct wlr_box b = layout_box(shell);
	double f = frac / 65535.0, x, y;
	switch (e) {
	case EDGE_LEFT: x = b.x + 1; y = b.y + f * (b.height - 1); break;
	case EDGE_RIGHT: x = b.x + b.width - 2; y = b.y + f * (b.height - 1); break;
	case EDGE_TOP: x = b.x + f * (b.width - 1); y = b.y + 1; break;
	default: x = b.x + f * (b.width - 1); y = b.y + b.height - 2; break;
	}
	wlr_cursor_warp(shell->cursor, NULL, x, y);
	shell->cursor_ours = false;   // the image is chosen again
	process_cursor_motion(shell, (uint32_t)now_ms());
}

// would moving by (dx, dy) go through the edge?
static bool crosses(struct shell *shell, enum edge e, double dx, double dy) {
	struct wlr_box b = layout_box(shell);
	double nx = shell->cursor->x + dx, ny = shell->cursor->y + dy;
	switch (e) {
	case EDGE_LEFT: return nx < b.x;
	case EDGE_RIGHT: return nx > b.x + b.width - 1;
	case EDGE_TOP: return ny < b.y;
	case EDGE_BOTTOM: return ny > b.y + b.height - 1;
	default: return false;
	}
}

// ---- going to the other machine and coming back ----

static void remote_begin(struct shell *shell, uint16_t frac) {
	C.remote = true;
	C.npressed = 0;
	C.rtt_n = 0; C.rtt_max = 0;
	wl_event_source_timer_update(C.ping, 1);
	wlr_seat_pointer_clear_focus(shell->seat);   // nothing here sees the pointer or the keys meanwhile
	wlr_seat_keyboard_clear_focus(shell->seat);
	wlr_cursor_unset_image(shell->cursor);
	unsigned char m[3] = { 'E' };
	put_u16(m + 1, frac);
	send_msg(m, sizeof m);
}

static void remote_end(struct shell *shell, bool tell, uint16_t frac) {
	if (!C.remote) return;
	send_flush();
	for (int i = 0; i < C.npressed && C.fd >= 0; i++) {   // what is held over there lets go
		unsigned char m[6] = { 'K' };
		put_u32(m + 1, C.pressed[i]);
		m[5] = WL_KEYBOARD_KEY_STATE_RELEASED;
		send_msg(m, sizeof m);
	}
	C.npressed = 0;
	C.remote = false;
	if (tell && C.fd >= 0) {
		unsigned char m[3] = { 'L' };
		put_u16(m + 1, 0);
		send_msg(m, sizeof m);
	}
	place_at(shell, C.edge, frac);
	if (!shell->locked && !wl_list_empty(&shell->toplevels)) {
		struct toplevel *top = wl_container_of(shell->toplevels.next, top, link);
		focus_toplevel(top);
	}
}

static struct keyboard *first_keyboard(struct shell *shell);

// what the other machine had pressed lets go here (the connection dropped or the pointer left): a stuck key is the bad failure
static void release_held(struct shell *shell) {
	if (C.vkb_up) {
		struct keyboard *kb = first_keyboard(shell);
		for (int i = 0; kb != NULL && i < C.nheld; i++) {
			struct wlr_keyboard_key_event ev = { .time_msec = (uint32_t)now_ms(), .keycode = C.held[i], .update_state = true, .state = WL_KEYBOARD_KEY_STATE_RELEASED };
			wlr_keyboard_notify_key(kb->wlr_keyboard, &ev);
		}
	}
	C.nheld = 0;
}

static void rx_end(struct shell *shell) {
	C.rx = false;
	release_held(shell);
}

static void drop(void) {
	if (C.src) { wl_event_source_remove(C.src); C.src = NULL; }
	if (C.fd >= 0) { close(C.fd); C.fd = -1; }
	C.have = 0;
	if (C.remote) remote_end(the_shell, false, 32768);
	if (C.rx || C.nheld > 0) rx_end(the_shell);
}

// ---- injecting what arrives ----

static void inject_pointer_frame(struct shell *shell) {
	wl_signal_emit_mutable(&shell->cursor->events.frame, shell->cursor);
}

static struct keyboard *first_keyboard(struct shell *shell) {
	struct keyboard *kb;
	wl_list_for_each(kb, &shell->keyboards, link) if (kb->wlr_keyboard == &C.vkb) return kb;
	return NULL;
}

static const struct wlr_keyboard_impl vkb_impl = { .name = "continuity-keyboard" };

static void vkb_keymap(const char *rules, const char *model, const char *layout, const char *variant, const char *options) {
	struct xkb_rule_names names = { rules, model, layout, variant, options };
	struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_keymap *map = xkb_keymap_new_from_names(ctx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);   // NULL fields: XKB_DEFAULT_*
	if (map != NULL) wlr_keyboard_set_keymap(&C.vkb, map);
	xkb_keymap_unref(map);
	xkb_context_unref(ctx);
}

static void vkb_make(struct shell *shell) {
	if (C.vkb_up) return;
	wlr_keyboard_init(&C.vkb, &vkb_impl, "continuity");
	vkb_keymap(NULL, NULL, NULL, NULL, NULL);   // until the other machine says which layout its keys are
	new_keyboard(shell, &C.vkb.base, true);
	C.vkb_up = true;
}

static void vkb_drop(void) {
	if (!C.vkb_up) return;
	wlr_keyboard_finish(&C.vkb);   // its destroy signal removes the shell's listeners and its entry
	C.vkb_up = false;
}

static void handle_message(struct shell *shell, const unsigned char *m) {
	C.injecting = true;
	switch (m[0]) {
	case 'P': {   // a ping: answered at once
		unsigned char r[5]; memcpy(r, m, 5); r[0] = 'Q';
		send_msg(r, sizeof r);
		break;
	}
	case 'Q': {
		uint32_t t; memcpy(&t, m + 1, 4);
		double ms = (uint32_t)(usec_now() - t) / 1000.0;
		C.rtt_last = ms; C.rtt_avg = C.rtt_n ? C.rtt_avg * 0.8 + ms * 0.2 : ms; if (ms > C.rtt_max) C.rtt_max = ms; C.rtt_n++;
		break;
	}
	case 'X': {   // the other machine's keyboard layout: its keys are read as it reads them (rules, model, layout, variant, options)
		char f[5][129] = {{0}};
		char tmp[129]; memcpy(tmp, m + 2, 128); tmp[128] = 0; tmp[m[1] < 128 ? m[1] : 128] = 0;
		char *t = tmp;   // empty fields count (rules and model are often empty)
		for (int k = 0; k < 5 && t != NULL; k++) {
			char *tab = strchr(t, '\t');
			if (tab) *tab = 0;
			snprintf(f[k], sizeof f[k], "%s", t);
			t = tab ? tab + 1 : NULL;
		}
		if (C.vkb_up) vkb_keymap(f[0][0] ? f[0] : NULL, f[1][0] ? f[1] : NULL, f[2][0] ? f[2] : NULL, f[3][0] ? f[3] : NULL, f[4][0] ? f[4] : NULL);
		if (debugging()) fprintf(stderr, "continuity: the other keyboard is %s%s%s\n", f[2], f[3][0] ? "/" : "", f[3]);
		break;
	}
	case 'E': {   // the pointer arrives from the other machine
		uint16_t f; memcpy(&f, m + 1, 2);
		C.rx = true;
		place_at(shell, C.edge, f);
		break;
	}
	case 'L': {   // from the machine our pointer went to: it comes back (here, at that height); from the one we were driving, it is gone
		uint16_t f; memcpy(&f, m + 1, 2);
		if (C.remote) remote_end(shell, false, f);
		else rx_end(shell);
		break;
	}
	case 'M': {
		if (!C.rx) break;
		float dx, dy; memcpy(&dx, m + 1, 4); memcpy(&dy, m + 5, 4);
		struct wlr_pointer_motion_event ev = { .pointer = &C.dummy, .time_msec = (uint32_t)now_ms(), .delta_x = dx, .delta_y = dy, .unaccel_dx = dx, .unaccel_dy = dy };
		C.got_moves++;
		double bx = shell->cursor->x, by = shell->cursor->y;
		wl_signal_emit_mutable(&shell->cursor->events.motion, &ev);
		if (debugging()) fprintf(stderr, "continuity rx motion %+.2f %+.2f: cursor %.1f,%.1f -> %.1f,%.1f (expected %.1f,%.1f)\n", dx, dy, bx, by, shell->cursor->x, shell->cursor->y, bx + dx, by + dy);
		inject_pointer_frame(shell);
		break;
	}
	case 'B': {
		if (!C.rx) break;
		struct wlr_pointer_button_event ev = { .pointer = &C.dummy, .time_msec = (uint32_t)now_ms(), .state = m[5] };
		memcpy(&ev.button, m + 1, 4);
		if (debugging()) fprintf(stderr, "continuity rx button %u %s at %.0f,%.0f\n", ev.button, ev.state ? "down" : "up", shell->cursor->x, shell->cursor->y);
		wl_signal_emit_mutable(&shell->cursor->events.button, &ev);
		inject_pointer_frame(shell);
		break;
	}
	case 'A': {
		if (!C.rx) break;
		struct wlr_pointer_axis_event ev = { .pointer = &C.dummy, .time_msec = (uint32_t)now_ms(), .orientation = m[1], .source = m[14], .relative_direction = m[15] };
		memcpy(&ev.delta, m + 2, 8); memcpy(&ev.delta_discrete, m + 10, 4);
		wl_signal_emit_mutable(&shell->cursor->events.axis, &ev);
		inject_pointer_frame(shell);
		break;
	}
	case 'K': {
		struct keyboard *kb = first_keyboard(shell);
		if (!C.rx || kb == NULL) break;
		struct wlr_keyboard_key_event ev = { .time_msec = (uint32_t)now_ms(), .update_state = true, .state = m[5] };
		memcpy(&ev.keycode, m + 1, 4);
		C.got_keys++;
		{
			uint32_t kc; memcpy(&kc, m + 1, 4);
			if (m[5] == WL_KEYBOARD_KEY_STATE_PRESSED) { if (C.nheld < 64) C.held[C.nheld++] = kc; }
			else for (int i = 0; i < C.nheld; i++) if (C.held[i] == kc) { C.held[i] = C.held[--C.nheld]; break; }
		}
		if (debugging()) fprintf(stderr, "continuity rx key %u %s\n", *(uint32_t *)(m + 1), m[5] ? "down" : "up");
		wlr_keyboard_notify_key(kb->wlr_keyboard, &ev);
		break;
	}
	}
	C.injecting = false;
}

static int conn_event(int fd, uint32_t mask, void *data) {
	struct shell *shell = the_shell;
	if (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR)) { drop(); return 0; }
	ssize_t r = recv(fd, C.buf + C.have, sizeof C.buf - C.have, MSG_DONTWAIT);
	if (r <= 0) {
		if (r < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
		wlr_log(WLR_INFO, "continuity: the other machine closed the connection");
		drop();
		return 0;
	}
	C.have += r;
	size_t at = 0;
	while (at < C.have) {
		size_t n = frame_size(C.buf[at]);
		if (n == 0) { wlr_log(WLR_ERROR, "continuity: garbage on the stream, dropped"); drop(); return 0; }
		if (C.have - at < n) break;
		if (C.buf[at] == 'H') {
			if (memcmp(C.buf + at + 1, MAGIC, 4) != 0) { wlr_log(WLR_ERROR, "continuity: not our protocol (version), dropped"); drop(); return 0; }
			memcpy(&C.rx_seq, C.buf + at + 5, 4);   // the sender says where it is: no gap counted for what came before
		} else {
			uint32_t q;
			memcpy(&q, C.buf + at + 1, 4);
			int32_t d = (int32_t)(q - C.rx_seq);
			if (d > 0) C.gaps += d;          // messages lost on the way
			else if (d < 0) C.dups++;        // one seen again
			if (d >= 0) C.rx_seq = q + 1;
			unsigned char body[300];
			body[0] = C.buf[at];
			memcpy(body + 1, C.buf + at + 5, n - 5);
			if (d >= 0) handle_message(shell, body);
		}
		if (C.fd < 0) return 0;
		at += n;
	}
	memmove(C.buf, C.buf + at, C.have - at);
	C.have -= at;
	return 0;
}

static void adopt(int fd) {
	if (C.fd >= 0) drop();
	int one = 1;
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
	C.fd = fd;
	C.src = wl_event_loop_add_fd(wl_display_get_event_loop(the_shell->display), fd, WL_EVENT_READABLE, conn_event, NULL);
	unsigned char h[9] = { 'H', 'C', 'T', 'Y', '2' };
	memcpy(h + 5, &C.tx_seq, 4);
	send_all(h, sizeof h);
	unsigned char x[130] = { 'X' };
	const char *e[5] = { getenv("XKB_DEFAULT_RULES"), getenv("XKB_DEFAULT_MODEL"), getenv("XKB_DEFAULT_LAYOUT"), getenv("XKB_DEFAULT_VARIANT"), getenv("XKB_DEFAULT_OPTIONS") };
	char lay[129];
	snprintf(lay, sizeof lay, "%s\t%s\t%s\t%s\t%s", e[0] ? e[0] : "", e[1] ? e[1] : "", e[2] ? e[2] : "", e[3] ? e[3] : "", e[4] ? e[4] : "");
	x[1] = (unsigned char)strlen(lay);
	memcpy(x + 2, lay, strlen(lay));
	send_msg(x, sizeof x);
	wlr_log(WLR_INFO, "continuity: connected to %s", C.peer_host);
}

static int accept_event(int fd, uint32_t mask, void *data) {
	struct sockaddr_in sa;
	socklen_t len = sizeof sa;
	int c = accept4(fd, (struct sockaddr *)&sa, &len, SOCK_NONBLOCK | SOCK_CLOEXEC);
	if (c < 0) return 0;
	if (sa.sin_addr.s_addr != C.peer_addr.s_addr) {   // only the configured peer
		wlr_log(WLR_INFO, "continuity: refused a connection from %s", inet_ntoa(sa.sin_addr));
		close(c);
		return 0;
	}
	adopt(c);
	return 0;
}

static void connect_stop(void) {
	if (C.csrc) { wl_event_source_remove(C.csrc); C.csrc = NULL; }
	if (C.cfd >= 0) { close(C.cfd); C.cfd = -1; }
}

static int connect_event(int fd, uint32_t mask, void *data) {
	int err = 0;
	socklen_t l = sizeof err;
	getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &l);
	wl_event_source_remove(C.csrc);
	C.csrc = NULL;
	C.cfd = -1;
	if (err != 0) { close(fd); return 0; }
	adopt(fd);
	return 0;
}

static int retry_tick(void *data) {
	if (!C.on) return 0;
	wl_event_source_timer_update(C.timer, RETRY_MS);
	if (C.fd >= 0 || C.csrc != NULL || C.peer_port == 0) return 0;
	int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0) return 0;
	struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons(C.peer_port), .sin_addr = C.peer_addr };
	int r = connect(fd, (struct sockaddr *)&sa, sizeof sa);
	if (r < 0 && errno != EINPROGRESS) { close(fd); return 0; }
	C.cfd = fd;
	C.csrc = wl_event_loop_add_fd(wl_display_get_event_loop(the_shell->display), fd, WL_EVENT_WRITABLE, connect_event, NULL);
	return 0;
}

static void stop(struct shell *shell) {
	C.on = false;
	if (C.timer) wl_event_source_timer_update(C.timer, 0);
	connect_stop();
	drop();
	if (C.lsrc) { wl_event_source_remove(C.lsrc); C.lsrc = NULL; }
	if (C.lfd >= 0) { close(C.lfd); C.lfd = -1; }
	vkb_drop();
}

static const char *start(struct shell *shell, char *out, size_t n) {
	conf_load();
	if (C.edge == EDGE_NONE || C.peer_addr.s_addr == 0) { snprintf(out, n, "error: continuity.conf needs a `peer ADDRESS[:PORT] left|right|top|bottom` line"); return out; }
	struct wl_event_loop *loop = wl_display_get_event_loop(shell->display);
	if (C.listen_port > 0) {
		C.lfd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
		int one = 1;
		setsockopt(C.lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
		struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons(C.listen_port), .sin_addr.s_addr = htonl(INADDR_ANY) };
		if (C.lfd < 0 || bind(C.lfd, (struct sockaddr *)&sa, sizeof sa) < 0 || listen(C.lfd, 1) < 0) {
			snprintf(out, n, "error: cannot listen on %d: %s", C.listen_port, strerror(errno));
			if (C.lfd >= 0) close(C.lfd);
			C.lfd = -1;
			return out;
		}
		C.lsrc = wl_event_loop_add_fd(loop, C.lfd, WL_EVENT_READABLE, accept_event, NULL);
	}
	if (C.timer == NULL) C.timer = wl_event_loop_add_timer(loop, retry_tick, NULL);
	if (C.flush == NULL) C.flush = wl_event_loop_add_timer(loop, flush_tick, NULL);
	if (C.ping == NULL) C.ping = wl_event_loop_add_timer(loop, ping_tick, NULL);
	vkb_make(shell);
	C.on = true;
	wl_event_source_timer_update(C.timer, 100);
	snprintf(out, n, "ok on (peer %s %s%s)", C.peer_host, edge_names[C.edge], C.listen_port > 0 ? ", listening" : "");
	return out;
}

const char *continuity_ctl(struct shell *shell, const char *arg, char *out, size_t n) {
	the_shell = shell;
	if (arg == NULL || strcmp(arg, "status") == 0) {
		snprintf(out, n, "ok %s%s%s%s (sent %u moves %u keys, got %u moves %u keys; cursor %.0f,%.0f; round trip %.1f ms, avg %.1f, max %.1f over %d; local mouse here: %u moves %u buttons; sequence: %u gaps %u dups; keys held here for the other: %d)", C.on ? "on" : "off", C.fd >= 0 ? ", connected" : C.on ? ", waiting" : "", C.remote ? ", pointer on the other machine" : "", C.rx ? ", the other machine's pointer is here" : "", C.sent_moves, C.sent_keys, C.got_moves, C.got_keys, shell->cursor->x, shell->cursor->y, C.rtt_last, C.rtt_avg, C.rtt_max, C.rtt_n, C.local_moves, C.local_buttons, C.gaps, C.dups, C.nheld);
		return out;
	}
	if (strcmp(arg, "off") == 0) { stop(shell); return "ok off"; }
	if (strcmp(arg, "on") == 0 || strcmp(arg, "reload") == 0) {
		if (C.on) stop(shell);
		return start(shell, out, n);
	}
	return "error: continuity [on|off|status|reload]";
}

void continuity_finish(struct shell *shell) {
	if (C.on || C.fd >= 0 || C.lfd >= 0) stop(shell);
	if (C.timer) { wl_event_source_remove(C.timer); C.timer = NULL; }
	if (C.flush) { wl_event_source_remove(C.flush); C.flush = NULL; }
	if (C.ping) { wl_event_source_remove(C.ping); C.ping = NULL; }
}

// ---- the hooks ----

bool continuity_motion(struct shell *shell, double dx, double dy) {
	if (!C.on || C.fd < 0) return false;
	if (C.remote) {
		send_motion(dx, dy);
		return true;
	}
	if (!C.injecting && C.rx) {   // this machine's own mouse moving while the other one drives: counted, logged
		C.local_moves++;
		if (debugging()) fprintf(stderr, "continuity LOCAL motion %+.2f %+.2f while the other pointer is here\n", dx, dy);
	}
	if (C.injecting) {   // the other machine's pointer here: pushing against the edge toward it sends it back
		if (C.rx && crosses(shell, C.edge, dx, dy)) {
			uint16_t f = along(shell, C.edge);
			rx_end(shell);
			unsigned char m[3] = { 'L' };
			put_u16(m + 1, f);
			send_msg(m, sizeof m);
			return true;
		}
		return false;
	}
	if (!C.rx && !shell->locked && shell->greeter == NULL && crosses(shell, C.edge, dx, dy)) {
		remote_begin(shell, along(shell, C.edge));
		return true;
	}
	return false;
}

bool continuity_button(struct shell *shell, const struct wlr_pointer_button_event *ev) {
	if (C.on && C.rx && !C.injecting) {
		C.local_buttons++;
		if (debugging()) fprintf(stderr, "continuity LOCAL button %u %s while the other pointer is here\n", ev->button, ev->state ? "down" : "up");
	}
	if (!C.on || C.fd < 0 || !C.remote || C.injecting) return false;
	send_flush();
	unsigned char m[6] = { 'B' };
	put_u32(m + 1, ev->button);
	m[5] = ev->state;
	send_msg(m, sizeof m);
	return true;
}

bool continuity_axis(struct shell *shell, const struct wlr_pointer_axis_event *ev) {
	if (!C.on || C.fd < 0 || !C.remote || C.injecting) return false;
	send_flush();
	unsigned char m[16] = { 'A' };
	m[1] = ev->orientation;
	memcpy(m + 2, &ev->delta, 8);
	memcpy(m + 10, &ev->delta_discrete, 4);
	m[14] = ev->source;
	m[15] = ev->relative_direction;
	send_msg(m, sizeof m);
	return true;
}

bool continuity_key(struct shell *shell, struct keyboard *kb, const struct wlr_keyboard_key_event *ev) {
	if (!C.on || C.fd < 0 || !C.remote || C.injecting) return false;
	uint32_t mods = wlr_keyboard_get_modifiers(kb->wlr_keyboard);
	const uint32_t all = WLR_MODIFIER_CTRL | WLR_MODIFIER_SHIFT | WLR_MODIFIER_ALT | WLR_MODIFIER_LOGO;
	if ((mods & all) == all && ev->state == WL_KEYBOARD_KEY_STATE_PRESSED) {   // the way out
		remote_end(shell, true, 32768);
		return true;
	}
	send_flush();
	unsigned char m[6] = { 'K' };
	put_u32(m + 1, ev->keycode);
	m[5] = ev->state;
	if (!send_msg(m, sizeof m)) return true;
	C.sent_keys++;
	if (ev->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
		if (C.npressed < 64) C.pressed[C.npressed++] = ev->keycode;
	} else {
		for (int i = 0; i < C.npressed; i++) if (C.pressed[i] == ev->keycode) { C.pressed[i] = C.pressed[--C.npressed]; break; }
	}
	return true;
}
