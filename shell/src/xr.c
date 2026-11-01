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
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/log.h>

#include "shell.h"

#define READ_HZ 30

enum { MSG_BUFFER = 1, MSG_FRAME = 2, MSG_RECENTER = 3, MSG_SCALE = 4, MSG_QUIT = 5 };

static struct {
	struct shell *shell;
	int fd;                            // our end of the socket, -1: the home is not running
	pid_t pid;
	struct wl_event_source *fd_source, *timer;
	int memfd;
	uint8_t *map;
	size_t map_len;
	int w, h, next_slot;
	struct wlr_surface *last_surface;
	uint32_t last_seq;
} home = {.fd = -1, .memfd = -1};

static bool send_msg(uint32_t kind, uint32_t a, uint32_t b, int fd) {
	uint32_t words[4] = {kind, a, b, 0};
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

static void unmap(void) {
	if (home.map) munmap(home.map, home.map_len);
	if (home.memfd >= 0) close(home.memfd);
	home.map = NULL;
	home.memfd = -1;
	home.w = home.h = 0;
}

static void stopped(void) {   // the home is gone (it ended, or we ended it): back to nothing
	if (home.fd_source) wl_event_source_remove(home.fd_source);
	home.fd_source = NULL;
	if (home.fd >= 0) close(home.fd);
	home.fd = -1;
	home.pid = 0;   // reaped by the compositor's SIGCHLD handler
	unmap();
}

static int home_fd_event(int fd, uint32_t mask, void *data) {
	(void)fd;
	(void)data;
	if (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR)) {
		wlr_log(WLR_INFO, "vr home: the home ended");
		stopped();
	}
	return 0;
}

// a memfd for two pictures of w x h, mapped, and sent to the home
static bool buffer_for(int w, int h) {
	if (home.map && home.w == w && home.h == h) return true;
	unmap();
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
	home.memfd = fd;
	home.map = p;
	home.map_len = len;
	home.w = w;
	home.h = h;
	home.next_slot = 0;
	return send_msg(MSG_BUFFER, (uint32_t)w, (uint32_t)h, fd);
}

static int read_terminal(void *data) {
	struct shell *shell = data;
	if (home.fd < 0) return 0;
	wl_event_source_timer_update(home.timer, 1000 / READ_HZ);
	struct toplevel *term = terminal_toplevel(shell);
	if (term == NULL || term->xdg_toplevel == NULL) return 0;
	struct wlr_surface *surface = term->xdg_toplevel->base->surface;
	if (surface == home.last_surface && surface->current.seq == home.last_seq) return 0;   // unchanged
	struct wlr_texture *tex = wlr_surface_get_texture(surface);
	if (tex == NULL || tex->width == 0 || tex->height == 0) return 0;
	int w = (int)tex->width, h = (int)tex->height;
	if (!buffer_for(w, h)) return 0;
	int slot = home.next_slot;
	uint8_t *dst = home.map + (size_t)slot * w * h * 4;
	if (!wlr_texture_read_pixels(tex, &(struct wlr_texture_read_pixels_options){
			.data = dst, .format = DRM_FORMAT_ARGB8888, .stride = (uint32_t)w * 4, .src_box = {0, 0, w, h}})) {
		return 0;
	}
	for (size_t i = 0; i < (size_t)w * h; i++) dst[i * 4 + 3] = 0xff;   // opaque
	if (send_msg(MSG_FRAME, (uint32_t)slot, 0, -1)) {
		home.next_slot = 1 - slot;
		home.last_surface = surface;
		home.last_seq = surface->current.seq;
	}
	return 0;
}

bool xr_home_active(void) {
	return home.fd >= 0;
}

bool xr_home_set(struct shell *shell, bool on) {
	if (on == (home.fd >= 0)) return true;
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
	home.last_surface = NULL;
	home.last_seq = 0;
	struct wl_event_loop *loop = wl_display_get_event_loop(shell->display);
	home.fd_source = wl_event_loop_add_fd(loop, home.fd, 0, home_fd_event, NULL);   // hangup and errors only
	if (home.timer == NULL) home.timer = wl_event_loop_add_timer(loop, read_terminal, shell);
	wl_event_source_timer_update(home.timer, 1);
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
	if (home.timer) wl_event_source_remove(home.timer);
	home.timer = NULL;
}
