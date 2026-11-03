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
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <wlr/render/dmabuf.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/render/allocator.h>
#include <wlr/render/pass.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/render/swapchain.h>
#include <wlr/types/wlr_output.h>
#include <linux/input-event-codes.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/log.h>

#include "canvas.h"
#include "ctl.h"
#include "palette.h"
#include "text.h"
#include "vkbd.h"
#include "shell.h"

// how often the panels are looked at: frame callbacks for the ones the screens do not show, the pictures copied
// for the ones whose buffers cannot be shared (the shared ones go at their commit)
#define READ_HZ 90

enum { MSG_BUFFER = 1, MSG_FRAME = 2, MSG_RECENTER = 3, MSG_SCALE = 4, MSG_QUIT = 5, MSG_CURSOR = 6 };
// the panels: 0 the main terminal, then the shell's areas, each its own picture (BUFFER/FRAME say which in c)
// (PANEL_FIRST_OWN on), the panels of their own: a VR terminal (the home asked for one where the user pointed) and each
// window started from it
// (up to PANEL_KEYBOARD), the keyboard last (vkbd.c)
enum { PANEL_TERMINAL, PANEL_WIDGETS, PANEL_MONITOR, PANEL_QUICK, PANEL_HOTSPOT, PANEL_FIRST_OWN, PANEL_KEYBOARD = 15, PANELS };
// a panel of its own showed (a: which, b: the VR terminal it came from, itself for the terminal) or went (a)
// MSG_MOUSE: the mouse moved (a, b: i32, 1/16 px); MSG_PLAY: a = the path's length, b = the mode, the path following
// in 16-byte records; MSG_VIEW: as MSG_PLAY, b = 1 at its real size; MSG_PIN: a = 1 pin, 0 unpin
enum { MSG_PANEL = 7, MSG_PANEL_GONE = 8, MSG_MOUSE = 9, MSG_MOUSE_BUTTON = 10, MSG_MOUSE_AXIS = 11, MSG_PLAY = 12,
	MSG_STOP = 13, MSG_VIEW = 14, MSG_PIN = 15, MSG_SHM_FRAME = 16, MSG_DMABUF_FRAME = 17, MSG_RELOAD = 18, MSG_FLOOR = 19, MSG_ANIMATE = 20 };   // MSG_ANIMATE: as MSG_PLAY, the text of an animation   // MSG_FLOOR: the floor where the lower controller is   // MSG_RELOAD: read vr-home.conf again
// the home to the shell: the controllers as a pointer on a panel (c: which); a VR terminal wanted (a: its panel)
// MSG_KEYBOARD: the keyboard shown (a = 1) or put away; MSG_VIDEO: a = 1 the mouse's buttons and wheel are the home's
// (a video, a figure, a model); MSG_KEY_FOCUS: a = the panel the home focused (the keyboard goes there)
enum { MSG_POINTER = 101, MSG_BUTTON = 102, MSG_SCROLL = 103, MSG_LEAVE = 104, MSG_NEW_TERMINAL = 105, MSG_HIDDEN = 106,
	MSG_KEYBOARD = 107, MSG_MOUSE_CAPTURE = 108, MSG_VIDEO = 109, MSG_KEY_FOCUS = 110,
	MSG_PRESENCE = 111, MSG_SHM_DONE = 112, MSG_DMABUF_OK = 113 };   // MSG_DMABUF_OK: the home imports dmabufs   // MSG_SHM_DONE: a = the panel, b = the frame's id: its buffer is free   // MSG_PRESENCE: a = 1 the headset is worn (its sensor), 0 not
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
	bool mouse;                        // the home has the focus (the mouse may be its pointer in the space)
	int mode;                          // vr.conf mode: 0 hybrid, 1 exclusive, 2 auto (exclusive while worn)
	bool present;                      // the headset worn (its sensor; true until it says otherwise)
	bool dmabuf_ok;                    // the home can import dmabufs (it says so: MSG_DMABUF_OK)
	bool super_drag;                   // a Super + left drag (a panel moved) under way: its release is the home's
	bool hybrid_now;                   // Super+Esc left exclusive: hybrid until the mode or the headset changes
	bool mouse_in;                     // hybrid: the mouse in VR (else the desktop's; Super+Esc); off when the Home opens
	bool exclusive;                    // what was last applied
	struct wlr_scene_tree *look;       // exclusive: "look in the headset" over every screen
	bool video;                        // the mouse's buttons and wheel are the home's (a video around, a figure pointed at)
	int pointer_panel;                 // the panel the headset's pointer is on
	bool inited;
	double cursor_x, cursor_y;         // the cursor last told to the home (layout coordinates)
	long vr_moved_ms;                  // when the headset's pointer last moved the cursor (not shown then)
	long claim_until;                  // carbonian-ctl vr home open: the next new window (until then) goes to VR
	int last_own;                      // the panel of its own the keyboard last went to (a new window beside it)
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

static struct zc {
	struct wlr_surface *surface;
	struct wl_listener client_commit, destroy;
	struct wlr_buffer *inflight, *latest;
	pixman_region32_t damage;          // what changed since the frame the home has, buffer pixels
	uint32_t id;
	bool shared;                       // the newest buffer is shared (shm or dmabuf): the readback leaves this panel alone
	bool dmabuf;                       // ... a dmabuf (a GPU buffer: the home imports it in Vulkan)
	bool listening;
} zc[PANELS];

static void areas_suspend(struct shell *shell);
static void look_show(struct shell *shell, bool on);
static void zc_detach(struct zc *z);
static void zc_done(int panel, uint32_t id);
static void status_file(void);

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

// a message with up to four descriptors (a dmabuf's planes)
static bool send_msg_fds(uint32_t kind, uint32_t a, uint32_t b, uint32_t c, const int *fds, int n) {
	uint32_t words[4] = {kind, a, b, c};
	struct iovec iov = {.iov_base = words, .iov_len = sizeof words};
	union { char buf[CMSG_SPACE(sizeof(int) * 4)]; struct cmsghdr align; } u;
	struct msghdr msg = {.msg_iov = &iov, .msg_iovlen = 1, .msg_control = u.buf,
		.msg_controllen = CMSG_SPACE(sizeof(int) * (size_t)n)};
	struct cmsghdr *cm = CMSG_FIRSTHDR(&msg);
	cm->cmsg_level = SOL_SOCKET;
	cm->cmsg_type = SCM_RIGHTS;
	cm->cmsg_len = CMSG_LEN(sizeof(int) * (size_t)n);
	memcpy(CMSG_DATA(cm), fds, sizeof(int) * (size_t)n);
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

static void cursor_sync(struct shell *shell);

static void stopped(void) {   // the home is gone (it ended, or we ended it): back to nothing
	if (home.fd_source) wl_event_source_remove(home.fd_source);
	home.fd_source = NULL;
	if (home.fd >= 0) close(home.fd);
	home.fd = -1;
	home.pid = 0;   // reaped by the compositor's SIGCHLD handler
	for (int i = 0; i < PANELS; i++) unmap(&home.pics[i]);
	for (int i = 0; i < PANELS; i++) zc_detach(&zc[i]);
	memset(home.hidden, 0, sizeof home.hidden);
	if (home.shell != NULL) {
		areas_suspend(home.shell);   // hidden on the desktop: they may stop drawing again
		ctl_notify(home.shell);
	}
	home.keyboard = false;
	home.mouse = false;
	home.dmabuf_ok = false;
	if (home.shell != NULL) {
		look_show(home.shell, false);
		home.shell->vr_exclusive = false;
		home.exclusive = false;
		vr_rate_changed(home.shell);
	}
	status_file();
	cursor_sync(home.shell);
	home.video = false;
	vkbd_reset();
	// the panels of their own close with the home (they have no place on the desktop)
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

static bool mouse_vr(void);

// a new window whose process is a VR terminal's, or one it started (carbonian-gears typed there): the terminal's
// own window is its panel; any other gets a panel of its own beside it. And, though its process is not theirs (an
// app already running takes the request, as VS Code and browsers do; a launcher's child left on its own), a window
// that comes while the user works in VR (exclusive, or the mouse in VR), or within carbonian-ctl vr home open's
// time, or a dialog of a window in VR: a panel of its own too. Not Carbonian's own windows (areas, sheets), nor a
// dialog of a window on the screens. `parent`: -1 none, 0 a window on the screens, else its VR panel.
int xr_claim(struct shell *shell, pid_t pid, const char *app_id, int parent) {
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
	if (parent == 0) return 0;
	bool asked = now_ms() < home.claim_until;
	bool ours = app_id != NULL && strncmp(app_id, "carbonian", 9) == 0;
	if (parent < 0 && (ours || !(asked || mouse_vr()))) return 0;
	for (int j = PANEL_FIRST_OWN; j < PANEL_KEYBOARD; j++) {
		if (home.own[j].used) continue;
		int from = parent > 0 ? parent : home.last_own > 0 && home.own[home.last_own].used ? home.last_own : j;
		home.own[j] = (struct own){.used = true, .from = from};
		if (asked) home.claim_until = 0;
		wlr_log(WLR_INFO, "vr home: %s (pid %d) to VR, panel %d", app_id ? app_id : "a window", (int)pid, j);
		return j;
	}
	return 0;
}

// carbonian-ctl vr home open CMD: started, and its window (the next one to come, within 20 s) shown in VR
bool xr_home_open(const char *cmd) {
	if (home.fd < 0) return false;
	home.claim_until = now_ms() + 20000;
	return spawn(cmd) > 0;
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
		// the surface under it: a subsurface (Firefox's page) or a popup (a menu) over the window
		struct wlr_xdg_surface *xs = wlr_xdg_surface_try_from_wlr_surface(surface);
		double ssx = sx, ssy = sy;
		struct wlr_surface *under = xs != NULL ? wlr_xdg_surface_surface_at(xs, sx, sy, &ssx, &ssy) : NULL;
		if (under == NULL) {
			under = surface;
			ssx = sx;
			ssy = sy;
		}
		if (shell->seat->pointer_state.focused_surface != under) wlr_seat_pointer_notify_enter(shell->seat, under, ssx, ssy);
		wlr_seat_pointer_notify_motion(shell->seat, now, ssx, ssy);
	}
	wlr_seat_pointer_notify_frame(shell->seat);
}

// the keyboard to a panel's window: the main terminal, an area's, one of its own
static void keyboard_to(struct shell *shell, int p) {
	struct toplevel *top = NULL;
	switch (p) {
	case PANEL_TERMINAL: top = terminal_toplevel(shell); break;
	case PANEL_WIDGETS: top = shell->widgets.top; break;
	case PANEL_MONITOR: top = shell->monitor.top; break;
	case PANEL_QUICK: top = shell->quick.top; break;
	case PANEL_HOTSPOT: top = shell->hotspot.top; break;
	default:
		if (p >= PANEL_FIRST_OWN && p < PANEL_KEYBOARD) top = home.own[p].top;
	}
	if (top != NULL && top->xdg_toplevel != NULL && top->xdg_toplevel->base->surface->mapped) focus_toplevel(top);
	if (p >= PANEL_FIRST_OWN && p < PANEL_KEYBOARD) home.last_own = p;
}

// a button on the panel pointed at (a controller's trigger, or the mouse's in the space): a press gives that panel the
// keyboard; on the keyboard, the left button types the key
static void button(struct shell *shell, uint32_t now, uint32_t code, bool pressed) {
	if (home.pointer_panel == PANEL_KEYBOARD) {
		if (pressed && code == BTN_LEFT) vkbd_press();
		return;
	}
	if (pressed) keyboard_to(shell, home.pointer_panel);
	wlr_seat_pointer_notify_button(shell->seat, now, code,
		pressed ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED);
}

// The mouse in the space (docs/vr.md): while the home has the focus, its motion turns a direction around the head
// (the home casts the ray and answers with POINTER), its buttons go to the panel pointed at; the desktop's cursor
// stays. True: taken.
// While another VR app has the focus (the runtime said "vr on", the home does not have it), the mouse is that app's
// gaze (vr.conf gaze mouse): its motion goes to Carbonian's Monado (drivers/carbonian_pointer, a datagram socket in
// the runtime directory: kind 1 motion or 2 recenter, dx, dy in 1/16 px) and its buttons go nowhere (the desktop
// is out of sight). No runtime listening: the mouse stays the desktop's.
static int gaze_fd = -1;

static bool gaze_send(int32_t kind, double dx, double dy) {
	const char *dir = getenv("XDG_RUNTIME_DIR");
	if (dir == NULL) return false;
	if (gaze_fd < 0) gaze_fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (gaze_fd < 0) return false;
	struct sockaddr_un addr = {.sun_family = AF_UNIX};
	snprintf(addr.sun_path, sizeof addr.sun_path, "%s/carbonian-gaze.sock", dir);
	int32_t w[3] = {kind, (int32_t)(dx * 16), (int32_t)(dy * 16)};
	ssize_t n = sendto(gaze_fd, w, sizeof w, MSG_NOSIGNAL, (struct sockaddr *)&addr, sizeof addr);
	return n == (ssize_t)sizeof w || (n < 0 && errno == EAGAIN);   // full: dropped, but the runtime is there
}

static bool exclusive_now(void) {
	return home.fd >= 0 && !home.hybrid_now && (home.mode == 1 || (home.mode == 2 && home.present));
}

// the mouse is the home's pointer: the home has the focus, and the mode gives it the mouse
static bool mouse_vr(void) {
	return home.fd >= 0 && home.mouse && (exclusive_now() || home.mouse_in);
}

bool xr_mouse_in_vr(void) {
	return mouse_vr();
}

// The desktop's pointer is hidden while the mouse is the home's (it would stand still on the screen where it was left, with no
// relation to what the mouse does in VR), and no client keeps the pointer focus (it could set an image of its own). Back on the screens the
// pointer is shown again, and the next motion sets what is under it.
static bool cursor_hidden;
static void cursor_sync(struct shell *shell) {
	if (shell == NULL) return;
	bool want = mouse_vr();
	if (want == cursor_hidden) return;
	cursor_hidden = want;
	if (want) {
		wlr_seat_pointer_clear_focus(shell->seat);
		wlr_cursor_unset_image(shell->cursor);
		shell->cursor_ours = true;
	} else {
		shell->cursor_ours = false;
		wlr_cursor_set_xcursor(shell->cursor, shell->cursor_mgr, "default");
		process_cursor_motion(shell, 0);
	}
}

static bool gaze_wanted(struct shell *shell) {
	return shell->vr_active && shell->vr_gaze_mouse && !mouse_vr() && (exclusive_now() || home.mouse_in);
}

bool xr_mouse_motion(struct shell *shell, double dx, double dy) {
	if (mouse_vr()) {
		send_msg(MSG_MOUSE, (uint32_t)(int32_t)(dx * 16), (uint32_t)(int32_t)(dy * 16), -1);
		return true;
	}
	return gaze_wanted(shell) && gaze_send(1, dx, dy);
}

// vr.conf's last value of KEY (the user's file wins), "" when it has none: read when the home starts
static void vr_conf(const char *want, char *out, size_t n) {
	out[0] = 0;
	char user[512] = "";
	const char *xdg = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
	if (xdg && xdg[0]) snprintf(user, sizeof user, "%s/carbonian/vr.conf", xdg);
	else if (h) snprintf(user, sizeof user, "%s/.config/carbonian/vr.conf", h);
	const char *files[] = {"/etc/carbonian/vr.conf", user};
	for (int i = 0; i < 2; i++) {
		FILE *f = files[i][0] ? fopen(files[i], "r") : NULL;
		if (f == NULL) continue;
		char line[256], key[32], val[32];
		while (fgets(line, sizeof line, f)) {
			if (sscanf(line, " %31s %31s", key, val) != 2 || key[0] == '#' || strcmp(key, want) != 0) continue;
			snprintf(out, n, "%s", val);
		}
		fclose(f);
	}
}

// vr.conf "mode hybrid|exclusive|auto"
static int mode_conf(void) {
	char val[32];
	vr_conf("mode", val, sizeof val);
	return strcmp(val, "exclusive") == 0 ? 1 : strcmp(val, "auto") == 0 ? 2 : 0;
}

// vr.conf "mouse_start desktop|vr": where the mouse is when the home opens in hybrid (default the desktop's)
static bool mouse_start_conf(void) {
	char val[32];
	vr_conf("mouse_start", val, sizeof val);
	return strcmp(val, "vr") == 0;
}

// $XDG_RUNTIME_DIR/carbonian-vr-mode for the status bar (carbonian-theme's tmux-status): "MODE MOUSE" while the home
// runs ("hybrid vr", "hybrid desktop", "exclusive vr"), gone when it does not
static void status_file(void) {
	const char *dir = getenv("XDG_RUNTIME_DIR");
	if (dir == NULL) return;
	char path[512];
	snprintf(path, sizeof path, "%s/carbonian-vr-mode", dir);
	if (home.fd < 0) {
		unlink(path);
		return;
	}
	FILE *f = fopen(path, "w");
	if (f == NULL) return;
	fprintf(f, "%s %s\n", exclusive_now() ? "exclusive" : "hybrid", exclusive_now() || home.mouse_in ? "vr" : "desktop");
	fclose(f);
}

// exclusive: every screen covered by "look in the headset" (the palette's background, the text in its colours)
static void look_show(struct shell *shell, bool on) {
	if (home.look != NULL) {
		wlr_scene_node_destroy(&home.look->node);
		home.look = NULL;
	}
	if (!on) return;
	home.look = wlr_scene_tree_create(&shell->scene->tree);
	const char *lang = getenv("LANG");
	bool pt = lang != NULL && strncmp(lang, "pt", 2) == 0;
	const char *line1 = pt ? "Olhe no headset" : "Look in the headset";
	const char *line2 = pt ? "Super+Esc: a tela de volta" : "Super+Esc: the screen back";
	struct output *o;
	wl_list_for_each(o, &shell->outputs, link) {
		if (!o->wlr_output->enabled) continue;
		struct wlr_box b = {0};
		wlr_output_layout_get_box(shell->output_layout, o->wlr_output, &b);
		if (wlr_box_empty(&b)) continue;
		float bg[4];
		palette_rgba(PAL_BG, bg);
		struct wlr_scene_rect *r = wlr_scene_rect_create(home.look, b.width, b.height, bg);
		wlr_scene_node_set_position(&r->node, b.x, b.y);
		int px = b.height / 14 > 24 ? b.height / 14 : 24;
		struct text_font *big = text_font_create("JetBrains Mono", px);
		struct text_font *small = text_font_create("JetBrains Mono", px / 3 > 14 ? px / 3 : 14);
		if (big == NULL || small == NULL) {
			if (big) text_font_destroy(big);
			if (small) text_font_destroy(small);
			continue;
		}
		int n1 = (int)strlen(line1), n2 = (int)strlen(line2);
		int w1 = n1 * text_font_cell_width(big), h1 = text_font_cell_height(big);
		int w2 = n2 * text_font_cell_width(small), h2 = text_font_cell_height(small);
		int w = w1 > w2 ? w1 : w2, h = h1 + h2 * 2;
		struct canvas *c = canvas_create(home.look, w, h);
		if (c != NULL) {
			canvas_clear(c);
			struct text_grid *g = text_grid_create(n1, 1);
			text_grid_style(g, 13, TEXT_DEFAULT, true);   // the accent's light form
			text_grid_puts(g, line1);
			text_render(g, big, pal.ansi, c->image, (w - w1) / 2, 0, 0, 0, 0, n1 - 1, 1);
			text_grid_destroy(g);
			g = text_grid_create(n2, 1);
			text_grid_style(g, 8, TEXT_DEFAULT, false);   // the muted lines
			text_grid_puts(g, line2);
			text_render(g, small, pal.ansi, c->image, (w - w2) / 2, h1 + h2, 0, 0, 0, n2 - 1, 1);
			text_grid_destroy(g);
			canvas_commit(c);
			canvas_set_position(c, b.x + (b.width - w) / 2, b.y + (b.height - h) / 2);
		}
		text_font_destroy(big);
		text_font_destroy(small);
	}
}

// the mode as it is now, applied: the screens' cover and rate, the status bar's file, the watchers
static void mode_apply(struct shell *shell) {
	bool ex = exclusive_now();
	if (ex != home.exclusive || (ex && home.look == NULL)) {
		home.exclusive = ex;
		look_show(shell, ex);
		shell->vr_exclusive = ex;
		vr_rate_changed(shell);
		wlr_log(WLR_INFO, "vr home: %s", ex ? "exclusive" : "hybrid");
	}
	status_file();
	cursor_sync(shell);
	ctl_notify(shell);
}

void xr_home_mode(struct shell *shell, int mode) {
	home.mode = mode;
	home.hybrid_now = false;
	mode_apply(shell);
}

void xr_home_mouse(struct shell *shell, int on) {
	home.mouse_in = on < 0 ? !home.mouse_in : on != 0;
	mode_apply(shell);
}

void xr_home_escape(struct shell *shell) {
	if (exclusive_now()) home.hybrid_now = true;   // the screen back, the mouse here
	if (!exclusive_now()) home.mouse_in = home.hybrid_now ? false : !home.mouse_in;
	mode_apply(shell);
}

const char *xr_home_mode_name(void) {
	static const char *names[] = {"hybrid", "exclusive", "auto"};
	return names[home.mode < 0 || home.mode > 2 ? 0 : home.mode];
}

// the keyboard's modifiers for the home (1 Super, 2 Shift, 4 Ctrl): with Super the mouse handles the panels
static uint32_t mods_now(struct shell *shell) {
	struct wlr_keyboard *kb = wlr_seat_get_keyboard(shell->seat);
	uint32_t m = kb != NULL ? wlr_keyboard_get_modifiers(kb) : 0;
	return ((m & WLR_MODIFIER_LOGO) ? 1u : 0) | ((m & WLR_MODIFIER_SHIFT) ? 2u : 0) | ((m & WLR_MODIFIER_CTRL) ? 4u : 0);
}

bool xr_mouse_axis(struct shell *shell, double delta) {
	uint32_t mods = mouse_vr() ? mods_now(shell) : 0;
	if (!mouse_vr() || (!home.video && !(mods & 1))) return false;   // a video's, or with Super the panels'
	send_msg4(MSG_MOUSE_AXIS, (uint32_t)(int32_t)(delta > 0 ? 1 : delta < 0 ? -1 : 0), 0, mods, -1);
	return true;
}

bool xr_mouse_button(struct shell *shell, uint32_t time_msec, uint32_t code, bool pressed) {
	// the home's: a video filling the headset, a figure under the pointer (home.video), or the middle button (the focus)
	uint32_t mods = mouse_vr() ? mods_now(shell) : 0;
	if (mouse_vr() && (home.video || code == BTN_MIDDLE || (mods & 1) || home.super_drag)) {
		if (code == BTN_LEFT) home.super_drag = pressed && (mods & 1);   // its release comes here too, Super let go or not
		send_msg4(MSG_MOUSE_BUTTON, code, pressed, mods, -1);
		return true;
	}
	if (mouse_vr()) {
		button(shell, time_msec, code, pressed);
		return true;
	}
	return gaze_wanted(shell) && gaze_send(0, 0, 0);   // a VR app has the gaze: the click is not the desktop's
}

static void home_message(struct shell *shell, const uint32_t w[4]) {
	uint32_t now = (uint32_t)now_ms();
	switch (w[0]) {
	case MSG_POINTER:
		pointer_at(shell, (int)w[3] < PANELS ? (int)w[3] : 0, w[1], w[2]);
		break;
	case MSG_BUTTON:
		button(shell, now, BTN_LEFT, w[2] != 0);
		wlr_seat_pointer_notify_frame(shell->seat);
		break;
	case MSG_MOUSE_CAPTURE:   // the home focused: the mouse is its pointer in the space; not: the desktop's again
		home.mouse = w[1] != 0;
		break;
	case MSG_VIDEO:
		home.video = w[1] != 0;
		break;
	case MSG_SHM_DONE:
		zc_done((int)w[1], w[2]);
		break;
	case MSG_DMABUF_OK:
		home.dmabuf_ok = true;
		break;
	case MSG_PRESENCE:   // the headset put on or taken off: auto follows it (and Super+Esc's hybrid ends)
		if (home.present != (w[1] != 0)) {
			home.present = w[1] != 0;
			home.hybrid_now = false;
			wlr_log(WLR_INFO, "vr home: the headset %s", home.present ? "on" : "off");
			mode_apply(shell);
		}
		break;
	case MSG_KEY_FOCUS:   // the home's focus on a panel: the keyboard goes there too
		if ((int)w[1] < PANEL_KEYBOARD) keyboard_to(shell, (int)w[1]);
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

// Zero copy (memory buffers): a panel whose client draws into shared memory (wl_shm: foot) is not read back from the
// GPU; the home gets the client's own pool (its fd), where the picture is in it and the box that changed
// (MSG_SHM_FRAME, three records: [16, panel, w, h] with the fd, [stride, offset, format, id], [x, y, w, h]), and
// copies just that box. wlroots gives a shm buffer back to its client as soon as it has its texture, so the buffer is
// held from the client's commit (client_commit, before wlroots applies it) until the home says it is done
// (MSG_SHM_DONE): at most the one the home has and the newest, the boxes between them joined.

static void zc_send(int panel) {
	struct zc *z = &zc[panel];
	if (home.fd < 0 || z->inflight != NULL || z->latest == NULL) return;
	struct wlr_dmabuf_attributes d;
	if (z->dmabuf && wlr_buffer_get_dmabuf(z->latest, &d) && d.n_planes >= 1 && d.n_planes <= 4) {
		// DMABUF_FRAME: [17, panel, w, h] with the planes' fds, [format, modifier low, high, id], a record a plane
		z->id++;
		if (!send_msg_fds(MSG_DMABUF_FRAME, (uint32_t)panel, (uint32_t)d.width, (uint32_t)d.height, d.fd, d.n_planes) ||
				!send_msg4(d.format, (uint32_t)(d.modifier & 0xffffffffu), (uint32_t)(d.modifier >> 32), z->id, -1)) {
			return;
		}
		for (int i = 0; i < d.n_planes; i++) send_msg4(d.offset[i], d.stride[i], (uint32_t)i, (uint32_t)d.n_planes, -1);
		if (panel >= PANEL_FIRST_OWN && z->id == 1)
			wlr_log(WLR_ERROR, "vr home: panel %d by dmabuf, %dx%d format %#x modifier %#llx", panel, d.width, d.height,
				d.format, (unsigned long long)d.modifier);
		z->inflight = z->latest;
		z->latest = NULL;
		pixman_region32_clear(&z->damage);
		return;
	}
	struct wlr_shm_attributes a;
	if (!wlr_buffer_get_shm(z->latest, &a)) return;
	pixman_box32_t *e = pixman_region32_extents(&z->damage);
	int x = e->x1 < 0 ? 0 : e->x1, y = e->y1 < 0 ? 0 : e->y1;
	int x2 = e->x2 > a.width ? a.width : e->x2, y2 = e->y2 > a.height ? a.height : e->y2;
	if (x2 <= x || y2 <= y) x = 0, y = 0, x2 = a.width, y2 = a.height;   // nothing said: all of it
	z->id++;
	if (!send_msg4(MSG_SHM_FRAME, (uint32_t)panel, (uint32_t)a.width, (uint32_t)a.height, a.fd) ||
			!send_msg4((uint32_t)a.stride, (uint32_t)a.offset, a.format, z->id, -1) ||
			!send_msg4((uint32_t)x, (uint32_t)y, (uint32_t)(x2 - x), (uint32_t)(y2 - y), -1)) {
		return;   // the home's socket full: tried again at the next commit or done
	}
	z->inflight = z->latest;
	z->latest = NULL;
	pixman_region32_clear(&z->damage);
}

static void zc_release(struct zc *z) {
	if (z->latest != NULL && z->latest != z->inflight) wlr_buffer_unlock(z->latest);
	if (z->inflight != NULL) wlr_buffer_unlock(z->inflight);
	z->latest = z->inflight = NULL;
	z->shared = false;
}

static void zc_client_commit(struct wl_listener *l, void *data) {
	struct zc *z = wl_container_of(l, z, client_commit);
	struct wlr_surface *s = z->surface;
	if (!(s->pending.committed & WLR_SURFACE_STATE_BUFFER)) return;
	struct wlr_buffer *b = s->pending.buffer;
	struct wlr_shm_attributes a;
	struct wlr_dmabuf_attributes d;
	bool rgb32 = false;
	if (b != NULL && wlr_buffer_get_dmabuf(b, &d)) {
		// a GPU buffer: imported by the home when it is a 32-bit RGB format it knows
		rgb32 = d.format == DRM_FORMAT_ARGB8888 || d.format == DRM_FORMAT_XRGB8888 || d.format == DRM_FORMAT_ABGR8888 ||
			d.format == DRM_FORMAT_XBGR8888;
		if (!rgb32 || !home.dmabuf_ok) {
			z->shared = false;   // the readback does this one
			return;
		}
		a.width = d.width;
		a.height = d.height;
		z->dmabuf = true;
	} else if (b == NULL || !wlr_buffer_get_shm(b, &a) ||
			(a.format != DRM_FORMAT_ARGB8888 && a.format != DRM_FORMAT_XRGB8888)) {
		z->shared = false;   // another layout: the readback does this one
		return;
	} else {
		z->dmabuf = false;
	}
	if (z->latest != NULL && z->latest != z->inflight) wlr_buffer_unlock(z->latest);
	z->latest = wlr_buffer_lock(b);
	// a new size, or the first frame: all of it
	if (!z->shared || s->current.buffer_width != a.width || s->current.buffer_height != a.height) {
		pixman_region32_union_rect(&z->damage, &z->damage, 0, 0, (unsigned)a.width, (unsigned)a.height);
	}
	pixman_region32_union(&z->damage, &z->damage, &s->pending.buffer_damage);
	z->shared = true;
	zc_send((int)(z - zc));
}

static void zc_detach(struct zc *z) {
	if (z->listening) {
		wl_list_remove(&z->client_commit.link);
		wl_list_remove(&z->destroy.link);
		z->listening = false;
	}
	zc_release(z);
	pixman_region32_clear(&z->damage);
	z->surface = NULL;
}

static void zc_surface_destroy(struct wl_listener *l, void *data) {
	struct zc *z = wl_container_of(l, z, destroy);
	zc_detach(z);
}

// the panel's surface watched (another surface: the old one let go)
static void zc_track(int panel, struct wlr_surface *surface) {
	struct zc *z = &zc[panel];
	if (z->surface == surface) return;
	zc_detach(z);
	if (surface == NULL) return;
	z->surface = surface;
	z->client_commit.notify = zc_client_commit;
	wl_signal_add(&surface->events.client_commit, &z->client_commit);
	z->destroy.notify = zc_surface_destroy;
	wl_signal_add(&surface->events.destroy, &z->destroy);
	z->listening = true;
}

// the home is done with a frame: its buffer back to the client, the newest (if any) sent
static void zc_done(int panel, uint32_t id) {
	if (panel < 0 || panel >= PANELS) return;
	struct zc *z = &zc[panel];
	if (z->inflight == NULL || id != z->id) return;
	if (z->inflight != z->latest) wlr_buffer_unlock(z->inflight);
	z->inflight = NULL;
	zc_send(panel);
}

// a window drawn in more than one surface: subsurfaces (Firefox's page is one) or popups (menus)
static bool layered(struct wlr_surface *surface) {
	struct wlr_xdg_surface *xs = wlr_xdg_surface_try_from_wlr_surface(surface);
	return !wl_list_empty(&surface->current.subsurfaces_above) || !wl_list_empty(&surface->current.subsurfaces_below) ||
		(xs != NULL && !wl_list_empty(&xs->popups));
}

static void frame_done_one(struct wlr_surface *s, int sx, int sy, void *data) {
	wlr_surface_send_frame_done(s, data);
}

struct layers { uint32_t seq; struct wlr_render_pass *pass; int w, h; };

static void seq_one(struct wlr_surface *s, int sx, int sy, void *data) {
	struct layers *l = data;
	l->seq = l->seq * 31u + s->current.seq + (uint32_t)sx * 7u + (uint32_t)sy * 13u;
}

static void draw_one(struct wlr_surface *s, int sx, int sy, void *data) {
	struct layers *l = data;
	struct wlr_texture *t = wlr_surface_get_texture(s);
	if (t == NULL || s->current.width <= 0 || s->current.height <= 0) return;
	struct wlr_box dst = {sx, sy, s->current.width, s->current.height};
	if (dst.x >= l->w || dst.y >= l->h || dst.x + dst.width <= 0 || dst.y + dst.height <= 0) return;
	wlr_render_pass_add_texture(l->pass, &(struct wlr_render_texture_options){
		.texture = t, .dst_box = dst, .filter_mode = WLR_SCALE_FILTER_BILINEAR,
		.blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED, .transform = s->current.transform,
	});
}

static struct wlr_buffer *layer_buf[PANELS];   // a panel's composed picture, on the GPU (kept while its size holds)
static bool layer_said[PANELS];                 // its trouble said in the log once

static bool compose_fail(int panel, const char *what) {
	if (!layer_said[panel]) wlr_log(WLR_ERROR, "vr home: panel %d not composed: %s", panel, what);
	layer_said[panel] = true;
	return false;
}

// a layered window's surfaces and popups composed on the GPU and read back into the free slot (its main surface's
// size); false: not done (nothing changed, or the renderer could not)
static bool compose_panel(struct shell *shell, int panel, struct wlr_surface *surface) {
	struct wlr_xdg_surface *xs = wlr_xdg_surface_try_from_wlr_surface(surface);
	int w = surface->current.width, h = surface->current.height;
	if (xs == NULL || w <= 0 || h <= 0) return compose_fail(panel, "no size");
	struct layers l = {.seq = 1, .w = w, .h = h};
	wlr_xdg_surface_for_each_surface(xs, seq_one, &l);
	struct pic *pc = &home.pics[panel];
	if (surface == pc->last_surface && l.seq == pc->last_seq) return false;   // unchanged
	struct wlr_buffer *buf = layer_buf[panel];
	if (buf != NULL && (buf->width != w || buf->height != h)) {
		wlr_buffer_unlock(buf);
		buf = layer_buf[panel] = NULL;
	}
	if (buf == NULL) {
		// a screen's own format first (what the renderer surely draws into: the overview's pictures do), else ours
		struct output *out = wl_list_empty(&shell->outputs) ? NULL : wl_container_of(shell->outputs.next, out, link);
		if (out != NULL && out->wlr_output->swapchain != NULL)
			buf = wlr_allocator_create_buffer(shell->allocator, w, h, &out->wlr_output->swapchain->format);
		if (buf == NULL) {
			uint64_t mods[] = {DRM_FORMAT_MOD_INVALID, DRM_FORMAT_MOD_LINEAR};
			struct wlr_drm_format fmt = {.format = DRM_FORMAT_ARGB8888, .len = 2, .capacity = 2, .modifiers = mods};
			buf = wlr_allocator_create_buffer(shell->allocator, w, h, &fmt);
		}
		if (buf == NULL) return compose_fail(panel, "no buffer");
		wlr_buffer_lock(buf);
		wlr_buffer_drop(buf);   // alive while locked
		layer_buf[panel] = buf;
	}
	l.pass = wlr_renderer_begin_buffer_pass(shell->renderer, buf, NULL);
	if (l.pass == NULL) return compose_fail(panel, "no render pass");
	wlr_render_pass_add_rect(l.pass, &(struct wlr_render_rect_options){
		.box = {0, 0, w, h}, .color = {0, 0, 0, 1}, .blend_mode = WLR_RENDER_BLEND_MODE_NONE});
	wlr_xdg_surface_for_each_surface(xs, draw_one, &l);
	if (!wlr_render_pass_submit(l.pass)) return compose_fail(panel, "the render pass failed");
	if (!buffer_for(panel, w, h)) return compose_fail(panel, "no memfd");
	struct wlr_texture *tex = wlr_texture_from_buffer(shell->renderer, buf);
	if (tex == NULL) return compose_fail(panel, "no texture of it");
	int slot = pc->next_slot;
	uint8_t *dst = pc->map + (size_t)slot * w * h * 4;
	bool ok = wlr_texture_read_pixels(tex, &(struct wlr_texture_read_pixels_options){
		.data = dst, .format = DRM_FORMAT_ARGB8888, .stride = (uint32_t)w * 4, .src_box = {0, 0, w, h}});
	wlr_texture_destroy(tex);
	if (!ok) return compose_fail(panel, "not read back");
	for (size_t i = 0; i < (size_t)w * h; i++) dst[i * 4 + 3] = 0xff;   // opaque
	if (send_msg4(MSG_FRAME, (uint32_t)slot, 0, (uint32_t)panel, -1)) {
		pc->next_slot = 1 - slot;
		pc->last_surface = surface;
		pc->last_seq = l.seq;
		if (!layer_said[panel]) wlr_log(WLR_ERROR, "vr home: panel %d composed, %dx%d", panel, w, h);
		layer_said[panel] = true;
	}
	return true;
}

// a panel's picture, when its surface changed, into the free slot
static void read_panel(struct shell *shell, int panel, const struct timespec *now) {
	struct wlr_surface *surface = panel_surface(shell, panel);
	if (surface == NULL) return;
	// an area hidden on the monitor gets no frame callbacks from the scene: the home asks it to keep drawing; so does
	// the main terminal while the screens are covered by "look in the headset" (exclusive); every surface of a
	// window of its own (its subsurfaces and popups too: Firefox's page waits for its own)
	struct wlr_xdg_surface *xs = wlr_xdg_surface_try_from_wlr_surface(surface);
	if (panel >= PANEL_FIRST_OWN && xs != NULL) wlr_xdg_surface_for_each_surface(xs, frame_done_one, (void *)now);
	else if (panel != PANEL_TERMINAL || home.exclusive) wlr_surface_send_frame_done(surface, now);
	if (panel >= PANEL_FIRST_OWN && layered(surface)) {
		zc_track(panel, NULL);   // no zero copy: its picture is several surfaces
		zc[panel].shared = false;
		compose_panel(shell, panel, surface);
		return;
	}
	if (layer_buf[panel] != NULL) {
		wlr_buffer_unlock(layer_buf[panel]);
		layer_buf[panel] = NULL;
	}
	zc_track(panel, surface);
	if (zc[panel].shared) return;   // its buffers go to the home as they come (zero copy)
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
		for (int i = 0; i < PANELS; i++) pixman_region32_init(&zc[i].damage);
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
	home.mode = mode_conf();
	home.present = true;
	home.hybrid_now = false;
	home.mouse_in = mouse_start_conf();   // by default the Home opens without the mouse (it is the desktop's: a headset may not be on): Super+Esc takes it; vr.conf mouse_start vr
	mode_apply(shell);
	wlr_log(WLR_INFO, "vr home: started (pid %d)", (int)pid);
	return true;
}

void xr_home_recenter(void) {
	gaze_send(2, 0, 0);   // the apps' gaze ahead of the head again
	if (home.fd >= 0) send_msg(MSG_RECENTER, 0, 0, -1);
}

// a path for the home after a PLAY or VIEW header: in 16-byte records
static bool send_path(uint32_t kind, const char *path, uint32_t value) {
	if (home.fd < 0) return false;
	size_t len = strlen(path);
	if (len == 0 || len > 4000) return false;
	if (!send_msg(kind, (uint32_t)len, value, -1)) return false;
	for (size_t at = 0; at < len; at += 16) {
		char rec[16] = {0};
		memcpy(rec, path + at, len - at < 16 ? len - at : 16);
		uint32_t w[4];
		memcpy(w, rec, 16);
		send_msg4(w[0], w[1], w[2], w[3], -1);
	}
	return true;
}

// A video for the home to play (it decodes and shows it itself: nothing of it reaches the desktop)
bool xr_home_play(const char *path, int mode) {
	return send_path(MSG_PLAY, path, (uint32_t)mode);
}

bool xr_home_animate(const char *words) {
	return send_path(MSG_ANIMATE, words, 0);
}

bool xr_home_view(const char *path, bool real) {
	return send_path(MSG_VIEW, path, real);
}

void xr_home_floor(void) {
	if (home.fd >= 0) send_msg(MSG_FLOOR, 0, 0, -1);
}

void xr_home_reload(void) {
	if (home.fd >= 0) send_msg(MSG_RELOAD, 0, 0, -1);
}

void xr_home_pin(bool on) {
	if (home.fd >= 0) send_msg(MSG_PIN, on, 0, -1);
}

void xr_home_stop(void) {
	if (home.fd >= 0) send_msg(MSG_STOP, 0, 0, -1);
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
