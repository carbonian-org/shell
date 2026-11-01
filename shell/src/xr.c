// The shell in VR (carbonian-ctl vr home on|off|recenter|scale WIDTH; docs/vr.md, "The shell moves into VR").
// The VR itself is carbonian-vr-home, a process of its own (Vulkan inside the compositor took the desktop's EGL
// down on NVIDIA; a failure there now ends the home, never the desktop). The shell starts it with one end of a
// socket pair as CARBONIAN_VR_FD and feeds it the main terminal's picture: a memfd with two slots (BGRA), the
// texture read back into the free slot when the terminal changed, at most READ_HZ a second, and a FRAME message
// naming it. Messages are four u32 (kind, a, b, c); the home's side is devtools/vr-home/src/link.rs in carbonian.
#define _GNU_SOURCE
#include "xr.h"

#include <drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <wlr/render/wlr_texture.h>
#include <linux/input-event-codes.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/log.h>

#include "ctl.h"
#include "vkbd.h"
#include "shell.h"

#define READ_HZ 30

enum { MSG_BUFFER = 1, MSG_FRAME = 2, MSG_RECENTER = 3, MSG_SCALE = 4, MSG_QUIT = 5, MSG_CURSOR = 6 };
// the panels: 0 the main terminal, then the shell's areas, each its own picture (BUFFER/FRAME say which in c)
// (PANEL_FIRST_OWN on), the panels of their own: a VR terminal (the home asked for one where the user pointed) and each
// window started from it
// (up to PANEL_KEYBOARD), the keyboard last (vkbd.c)
enum { PANEL_TERMINAL, PANEL_WIDGETS, PANEL_MONITOR, PANEL_QUICK, PANEL_HOTSPOT, PANEL_FIRST_OWN, PANEL_KEYBOARD = 15, PANELS };
// a panel of its own showed (a: which, b: the VR terminal it came from, itself for the terminal) or went (a)
enum { MSG_PANEL = 7, MSG_PANEL_GONE = 8 };
// the home to the shell: the controllers as a pointer on a panel (c: which); a VR terminal wanted (a: its panel)
enum { MSG_POINTER = 101, MSG_BUTTON = 102, MSG_SCROLL = 103, MSG_LEAVE = 104, MSG_NEW_TERMINAL = 105, MSG_HIDDEN = 106,
	MSG_KEYBOARD = 107 };   // the keyboard shown (a = 1) or put away
// the short banner (fastfetch with the small logo, as carbonian-fetch.sh shows under 80 columns; the login shell
// then shows none), the session's foot settings, the font at 300% (read at arm's length), a little more room than
// foot's default
#define VR_TERMINAL "CARBONIAN_NO_FETCH=1 exec foot -c /usr/share/carbonian/foot/foot.ini --app-id carbonian-vr-terminal " \
	"-o font='JetBrains Mono:size=36,Symbols Nerd Font Mono:size=36' --window-size-chars=90x30 " \
	"sh -c 'command -v fastfetch >/dev/null && fastfetch --logo-type file --logo /usr/share/carbonian/logo-small.txt; " \
	"exec \"${SHELL:-/bin/sh}\" -l'"

static struct {
	struct shell *shell;
	int fd;                            // our end of the socket, -1: the home is not running
	pid_t pid;
	struct wl_event_source *fd_source, *timer;
	struct pic {
		int memfd;
		uint8_t *map;
		size_t map_len;
		int w, h, next_slot;
		struct wlr_surface *last_surface;
		uint32_t last_seq;
	} pics[PANELS];
	struct own {                       // the panels of their own (PANEL_FIRST_OWN on)
		bool used;
		pid_t root;                    // a VR terminal's process (its windows and its children's are its panels)
		bool root_claimed;             // its own window came
		int from;                      // the VR terminal it came from
		struct toplevel *top;
	} own[PANELS];
	bool hidden[PANELS];               // put away in VR (the home's A on it; X brings them back)
	bool keyboard;                     // the keyboard shown in VR
	int pointer_panel;                 // the panel the headset's pointer is on
	bool inited;
	double cursor_x, cursor_y;         // the cursor last told to the home (layout coordinates)
	long vr_moved_ms;                  // when the headset's pointer last moved the cursor (not shown then)
} home = {.fd = -1, .cursor_x = -1, .cursor_y = -1};

// the surface a panel shows: the main terminal, or an area's terminal (started for the home if it was not)
static struct wlr_surface *panel_surface(struct shell *shell, int panel) {
	struct toplevel *top = NULL;
	switch (panel) {
	case PANEL_TERMINAL: top = terminal_toplevel(shell); break;
	case PANEL_WIDGETS: top = shell->widgets.top; break;
	case PANEL_MONITOR: top = shell->monitor.top; break;
	case PANEL_QUICK: top = shell->quick.top; break;
	case PANEL_HOTSPOT: top = shell->hotspot.top; break;
	default:
		if (panel >= PANEL_FIRST_OWN && panel < PANEL_KEYBOARD) top = home.own[panel].top;
	}
	return top != NULL && top->xdg_toplevel != NULL ? top->xdg_toplevel->base->surface : NULL;
}

static void areas_suspend(struct shell *shell);

static bool send_msg4(uint32_t kind, uint32_t a, uint32_t b, uint32_t c, int fd) {
	uint32_t words[4] = {kind, a, b, c};
	struct iovec iov = {.iov_base = words, .iov_len = sizeof words};
	union { char buf[CMSG_SPACE(sizeof(int))]; struct cmsghdr align; } u;
	struct msghdr msg = {.msg_iov = &iov, .msg_iovlen = 1};
	if (fd >= 0) {
		msg.msg_control = u.buf;
		msg.msg_controllen = sizeof u.buf;
		struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
		c->cmsg_level = SOL_SOCKET;
		c->cmsg_type = SCM_RIGHTS;
		c->cmsg_len = CMSG_LEN(sizeof(int));
		memcpy(CMSG_DATA(c), &fd, sizeof(int));
	}
	return sendmsg(home.fd, &msg, MSG_DONTWAIT | MSG_NOSIGNAL) == (ssize_t)sizeof words;
}

static bool send_msg(uint32_t kind, uint32_t a, uint32_t b, int fd) {
	return send_msg4(kind, a, b, 0, fd);
}

static void unmap(struct pic *pc) {
	if (pc->map) munmap(pc->map, pc->map_len);
	if (pc->memfd >= 0) close(pc->memfd);
	pc->map = NULL;
	pc->memfd = -1;
	pc->w = pc->h = 0;
	pc->last_surface = NULL;
	pc->last_seq = 0;
}

static void stopped(void) {   // the home is gone (it ended, or we ended it): back to nothing
	if (home.fd_source) wl_event_source_remove(home.fd_source);
	home.fd_source = NULL;
	if (home.fd >= 0) close(home.fd);
	home.fd = -1;
	home.pid = 0;   // reaped by the compositor's SIGCHLD handler
	for (int i = 0; i < PANELS; i++) unmap(&home.pics[i]);
	memset(home.hidden, 0, sizeof home.hidden);
	if (home.shell != NULL) {
		areas_suspend(home.shell);   // hidden on the desktop: they may stop drawing again
		ctl_notify(home.shell);
	}
	// the panels of their own close with the home (they have no place on the desktop)
	home.keyboard = false;
	vkbd_reset();
	for (int i = PANEL_FIRST_OWN; i < PANEL_KEYBOARD; i++) {
		if (home.own[i].top != NULL && home.own[i].top->xdg_toplevel->base->initialized)
			wlr_xdg_toplevel_send_close(home.own[i].top->xdg_toplevel);
	}
}

// which panel a window is, -1: none
static int panel_of(struct toplevel *t) {
	struct shell *shell = home.shell;
	if (shell == NULL || t == NULL) return -1;
	if (t == shell->widgets.top) return PANEL_WIDGETS;
	if (t == shell->monitor.top) return PANEL_MONITOR;
	if (t == shell->quick.top) return PANEL_QUICK;
	if (t == shell->hotspot.top) return PANEL_HOTSPOT;
	if (t->vr_panel >= PANEL_FIRST_OWN && t->vr_panel < PANEL_KEYBOARD) return t->vr_panel;
	return -1;
}

bool xr_shows(struct toplevel *toplevel) {
	int p = panel_of(toplevel);
	return home.fd >= 0 && p >= 0 && !home.hidden[p];
}

// the areas again as the desktop and the home want them (the home started, ended, hid or showed one)
static void areas_suspend(struct shell *shell) {
	struct toplevel *tops[] = {shell->widgets.top, shell->monitor.top, shell->quick.top, shell->hotspot.top};
	for (int i = 0; i < 4; i++) {
		if (tops[i] != NULL) toplevel_suspend(tops[i], tops[i]->suspend_wanted);
	}
}

static pid_t parent_pid(pid_t pid) {
	char path[64], buf[512];
	snprintf(path, sizeof path, "/proc/%d/stat", (int)pid);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;
	ssize_t n = read(fd, buf, sizeof buf - 1);
	close(fd);
	if (n <= 0) return 0;
	buf[n] = 0;
	char *paren = strrchr(buf, ')');
	int ppid = 0;
	if (paren == NULL || sscanf(paren + 1, " %*c %d", &ppid) != 1) return 0;
	return ppid;
}

// a new window whose process is a VR terminal's, or one it started (carbonian-gears typed there): the terminal's
// own window is its panel; any other gets a panel of its own beside it
int xr_claim(struct shell *shell, pid_t pid) {
	if (home.fd < 0 || pid <= 0) return 0;
	for (pid_t p = pid, depth = 0; p > 1 && depth < 64; p = parent_pid(p), depth++) {
		for (int i = PANEL_FIRST_OWN; i < PANEL_KEYBOARD; i++) {
			if (!home.own[i].used || home.own[i].root != p) continue;
			if (p == pid && !home.own[i].root_claimed) {
				home.own[i].root_claimed = true;
				return i;
			}
			for (int j = PANEL_FIRST_OWN; j < PANEL_KEYBOARD; j++) {
				if (home.own[j].used) continue;
				home.own[j] = (struct own){.used = true, .from = i};
				return j;
			}
			return 0;   // no room: an ordinary window
		}
	}
	return 0;
}

void xr_panel_mapped(struct toplevel *toplevel) {
	int i = toplevel->vr_panel;
	if (i < PANEL_FIRST_OWN || i >= PANEL_KEYBOARD) return;
	home.own[i].top = toplevel;
	if (home.fd >= 0) send_msg(MSG_PANEL, (uint32_t)i, (uint32_t)(home.own[i].root ? i : home.own[i].from), -1);
}

void xr_panel_gone(struct toplevel *toplevel) {
	int i = toplevel->vr_panel;
	toplevel->vr_panel = 0;
	if (i < PANEL_FIRST_OWN || i >= PANEL_KEYBOARD) return;
	if (home.own[i].root != 0 && home.own[i].top != toplevel && home.own[i].top != NULL) return;
	home.own[i] = (struct own){0};
	unmap(&home.pics[i]);
	if (home.pointer_panel == i) home.pointer_panel = 0;
	if (home.fd >= 0) send_msg(MSG_PANEL_GONE, (uint32_t)i, 0, -1);
}

// the pointer from the headset, where the ray meets a panel (u, v across and down): on the main terminal the
// cursor itself goes there; on an area (hidden on the monitor, perhaps) the pointer enters its surface directly
static void pointer_at(struct shell *shell, int panel, uint32_t u, uint32_t v) {
	if (panel == PANEL_KEYBOARD) {   // the keyboard is the shell's own picture: no surface gets the pointer
		home.pointer_panel = panel;
		vkbd_hover(u / 65535.0, v / 65535.0);
		return;
	}
	struct wlr_surface *surface = panel_surface(shell, panel);
	if (surface == NULL || !surface->mapped) return;
	home.pointer_panel = panel;
	double sx = (double)u / 65535.0 * surface->current.width, sy = (double)v / 65535.0 * surface->current.height;
	uint32_t now = (uint32_t)now_ms();
	if (panel == PANEL_TERMINAL) {
		struct toplevel *term = terminal_toplevel(shell);
		int lx, ly;
		if (!wlr_scene_node_coords(&term->scene_tree->node, &lx, &ly)) return;
		wlr_cursor_warp(shell->cursor, NULL, lx + sx, ly + sy);
		home.vr_moved_ms = now_ms();
		home.cursor_x = shell->cursor->x;   // not echoed back as the mouse
		home.cursor_y = shell->cursor->y;
		process_cursor_motion(shell, now);
	} else {
		if (shell->seat->pointer_state.focused_surface != surface) wlr_seat_pointer_notify_enter(shell->seat, surface, sx, sy);
		wlr_seat_pointer_notify_motion(shell->seat, now, sx, sy);
	}
	wlr_seat_pointer_notify_frame(shell->seat);
}

static void home_message(struct shell *shell, const uint32_t w[4]) {
	uint32_t now = (uint32_t)now_ms();
	switch (w[0]) {
	case MSG_POINTER:
		pointer_at(shell, (int)w[3] < PANELS ? (int)w[3] : 0, w[1], w[2]);
		break;
	case MSG_BUTTON:
		if (home.pointer_panel == PANEL_KEYBOARD) {   // a key typed, on the press
			if (w[2]) vkbd_press();
			break;
		}
		if (w[2]) {   // a click gives the keyboard to the main terminal or a panel of its own
			int p = home.pointer_panel;
			struct toplevel *top = p == PANEL_TERMINAL ? terminal_toplevel(shell) :
				p >= PANEL_FIRST_OWN && p < PANELS ? home.own[p].top : NULL;
			if (top != NULL) focus_toplevel(top);
		}
		wlr_seat_pointer_notify_button(shell->seat, now, BTN_LEFT,
			w[2] ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED);
		wlr_seat_pointer_notify_frame(shell->seat);
		break;
	case MSG_SCROLL: {
		int32_t steps = (int32_t)w[1];
		wlr_seat_pointer_notify_axis(shell->seat, now, WL_POINTER_AXIS_VERTICAL_SCROLL, steps * 15.0, steps * 120,
			WL_POINTER_AXIS_SOURCE_WHEEL, WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL);
		wlr_seat_pointer_notify_frame(shell->seat);
		break;
	}
	case MSG_LEAVE:
		if (home.pointer_panel == PANEL_KEYBOARD) {
			vkbd_hover(-1, -1);
			home.pointer_panel = 0;
		}
		break;   // the cursor stays where the ray left the panel
	case MSG_KEYBOARD:
		home.keyboard = w[1] != 0 && vkbd_start(shell);
		if (!home.keyboard) vkbd_reset();
		break;
	case MSG_HIDDEN:   // a: the panel, b: 1 put away in VR (it may stop drawing), 0 back
		if (w[1] < PANELS) {
			home.hidden[w[1]] = w[2] != 0;
			areas_suspend(shell);
			ctl_notify(shell);
			struct toplevel *own = w[1] >= PANEL_FIRST_OWN ? home.own[w[1]].top : NULL;
			if (own != NULL) toplevel_suspend(own, true);   // out of sight on the desktop always
		}
		break;
	case MSG_NEW_TERMINAL: {
		int i = (int)w[1];
		if (i < PANEL_FIRST_OWN || i >= PANEL_KEYBOARD || home.own[i].used) break;
		pid_t pid = spawn(VR_TERMINAL);
		if (pid > 0) home.own[i] = (struct own){.used = true, .root = pid, .from = i};
		wlr_log(WLR_INFO, "vr home: a terminal for panel %d (pid %d)", i, (int)pid);
		break;
	}
	}
}

static int home_fd_event(int fd, uint32_t mask, void *data) {
	struct shell *shell = data;
	if (mask & WL_EVENT_READABLE) {
		uint32_t w[4];
		ssize_t n;
		while ((n = recv(fd, w, sizeof w, MSG_DONTWAIT)) == (ssize_t)sizeof w) home_message(shell, w);
		if (n == 0) mask |= WL_EVENT_HANGUP;   // closed
	}
	if (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR)) {
		wlr_log(WLR_INFO, "vr home: the home ended");
		stopped();
	}
	return 0;
}

// a memfd for two pictures of w x h, mapped, and sent to the home for this panel
static bool buffer_for(int panel, int w, int h) {
	struct pic *pc = &home.pics[panel];
	if (pc->map && pc->w == w && pc->h == h) return true;
	unmap(pc);
	size_t len = (size_t)w * h * 4 * 2;
	int fd = memfd_create("carbonian-vr-home", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, (off_t)len) < 0) {
		if (fd >= 0) close(fd);
		return false;
	}
	void *p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (p == MAP_FAILED) {
		close(fd);
		return false;
	}
	pc->memfd = fd;
	pc->map = p;
	pc->map_len = len;
	pc->w = w;
	pc->h = h;
	pc->next_slot = 0;
	return send_msg4(MSG_BUFFER, (uint32_t)w, (uint32_t)h, (uint32_t)panel, fd);
}

// a panel's picture, when its surface changed, into the free slot
static void read_panel(struct shell *shell, int panel, const struct timespec *now) {
	struct wlr_surface *surface = panel_surface(shell, panel);
	if (surface == NULL) return;
	// an area hidden on the monitor gets no frame callbacks from the scene: the home asks it to keep drawing
	if (panel != PANEL_TERMINAL) wlr_surface_send_frame_done(surface, now);
	struct pic *pc = &home.pics[panel];
	if (surface == pc->last_surface && surface->current.seq == pc->last_seq) return;   // unchanged
	struct wlr_texture *tex = wlr_surface_get_texture(surface);
	if (tex == NULL || tex->width == 0 || tex->height == 0) return;
	int w = (int)tex->width, h = (int)tex->height;
	if (!buffer_for(panel, w, h)) return;
	int slot = pc->next_slot;
	uint8_t *dst = pc->map + (size_t)slot * w * h * 4;
	if (!wlr_texture_read_pixels(tex, &(struct wlr_texture_read_pixels_options){
			.data = dst, .format = DRM_FORMAT_ARGB8888, .stride = (uint32_t)w * 4, .src_box = {0, 0, w, h}})) {
		return;
	}
	for (size_t i = 0; i < (size_t)w * h; i++) dst[i * 4 + 3] = 0xff;   // opaque
	if (send_msg4(MSG_FRAME, (uint32_t)slot, 0, (uint32_t)panel, -1)) {
		pc->next_slot = 1 - slot;
		pc->last_surface = surface;
		pc->last_seq = surface->current.seq;
	}
}

// the mouse's cursor over the terminal, for the home to draw on the panel (only the mouse's: the headset's pointer
// has its own dot); c = 1 while it is over the terminal
static void cursor_update(struct shell *shell, struct toplevel *term) {
	double cx = shell->cursor->x, cy = shell->cursor->y;
	if (cx == home.cursor_x && cy == home.cursor_y) return;
	home.cursor_x = cx;
	home.cursor_y = cy;
	if (now_ms() - home.vr_moved_ms < 300) return;
	struct wlr_surface *surface = term->xdg_toplevel->base->surface;
	int lx, ly;
	if (!wlr_scene_node_coords(&term->scene_tree->node, &lx, &ly) || surface->current.width <= 0) return;
	double u = (cx - lx) / surface->current.width, v = (cy - ly) / surface->current.height;
	bool inside = u >= 0 && u <= 1 && v >= 0 && v <= 1;
	send_msg4(MSG_CURSOR, inside ? (uint32_t)(u * 65535) : 0, inside ? (uint32_t)(v * 65535) : 0, inside, -1);
}

static int read_panels(void *data) {
	struct shell *shell = data;
	if (home.fd < 0) return 0;
	wl_event_source_timer_update(home.timer, 1000 / READ_HZ);
	struct toplevel *term = terminal_toplevel(shell);
	if (term != NULL && term->xdg_toplevel != NULL) cursor_update(shell, term);
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	for (int i = 0; i < PANEL_KEYBOARD; i++) read_panel(shell, i, &now);
	if (home.keyboard && vkbd_dirty()) {   // the keyboard's picture, only when it changed
		int w, h;
		vkbd_size(&w, &h);
		struct pic *pc = &home.pics[PANEL_KEYBOARD];
		if (buffer_for(PANEL_KEYBOARD, w, h)) {
			int slot = pc->next_slot;
			vkbd_draw(pc->map + (size_t)slot * w * h * 4, w, h);
			if (send_msg4(MSG_FRAME, (uint32_t)slot, 0, PANEL_KEYBOARD, -1)) pc->next_slot = 1 - slot;
		}
	}
	return 0;
}

bool xr_home_active(void) {
	return home.fd >= 0;
}

bool xr_home_set(struct shell *shell, bool on) {
	if (on == (home.fd >= 0)) return true;
	if (!home.inited) {
		for (int i = 0; i < PANELS; i++) home.pics[i].memfd = -1;
		home.inited = true;
	}
	if (!on) {
		send_msg(MSG_QUIT, 0, 0, -1);
		stopped();   // the home sees the socket close too, and ends its session
		return true;
	}
	int sv[2];
	if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) < 0) return false;
	pid_t pid = fork();
	if (pid == 0) {
		sigset_t none;
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		signal(SIGPIPE, SIG_DFL);
		setsid();
		dup2(sv[1], 3);   // fd 3, without CLOEXEC
		setenv("CARBONIAN_VR_FD", "3", 1);
		const char *bin = getenv("CARBONIAN_VR_HOME");
		execlp(bin && bin[0] ? bin : "carbonian-vr-home", "carbonian-vr-home", (char *)NULL);
		_exit(127);
	}
	close(sv[1]);
	if (pid < 0) {
		close(sv[0]);
		return false;
	}
	home.shell = shell;
	home.fd = sv[0];
	home.pid = pid;
	// the areas' terminals, started now if they were not (the monitor is started on its first opening)
	struct sheet *areas[] = {&shell->widgets, &shell->monitor, &shell->quick, &shell->hotspot};
	for (int i = 0; i < 4; i++) {
		if (areas[i] == &shell->widgets && !widgets_enabled(false)) continue;
		if (areas[i]->top == NULL && areas[i]->pid == 0 && areas[i]->command != NULL) areas[i]->pid = spawn(areas[i]->command);
	}
	struct wl_event_loop *loop = wl_display_get_event_loop(shell->display);
	home.fd_source = wl_event_loop_add_fd(loop, home.fd, WL_EVENT_READABLE, home_fd_event, shell);
	if (home.timer == NULL) home.timer = wl_event_loop_add_timer(loop, read_panels, shell);
	wl_event_source_timer_update(home.timer, 1);
	areas_suspend(shell);   // shown in VR: drawing, also while hidden on the desktop
	ctl_notify(shell);
	wlr_log(WLR_INFO, "vr home: started (pid %d)", (int)pid);
	return true;
}

void xr_home_recenter(void) {
	if (home.fd >= 0) send_msg(MSG_RECENTER, 0, 0, -1);
}

void xr_home_scale(float width_m) {
	if (home.fd >= 0 && width_m >= 0.3f && width_m <= 8.0f) send_msg(MSG_SCALE, (uint32_t)(width_m * 1000), 0, -1);
}

void xr_palette_changed(void) {
	// the home reads the palette file itself
}

void xr_finish(void) {
	if (home.fd >= 0) xr_home_set(home.shell, false);
	vkbd_finish();
	if (home.timer) wl_event_source_remove(home.timer);
	home.timer = NULL;
}
