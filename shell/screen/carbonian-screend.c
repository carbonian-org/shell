// Copyright 2026, Carbonian
// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * carbonian-screend: phones and tablets as more screens (docs/screen.md), a client of carbonian-linkd (docs/link.md).
 *
 *   carbonian-screend [--fps 60] [--bitrate 25M] [--cursor on|off] [--encoder auto|nvenc|v4l2] [--debug]
 *
 * It does not touch the USB: carbonian-linkd owns the cable and keeps the registry of the devices whose app answers. This watches it (`watch` on
 * $XDG_RUNTIME_DIR/carbonian/link.sock, or $CARBONIAN_LINK_SOCK) and for each device that can be a screen (caps=screen) runs a worker:
 *   1. makes a virtual screen of the device's window size (`carbonian-ctl screen add ID WxH replace`: screens.conf gives the name, place and scale);
 *   2. captures that output with ext-image-copy-capture-v1 (shared memory), encodes every frame (enc.h: NVENC, or V4L2 on a Pi) in a codec the app decodes
 *      (`codec h264` is told to the app), and sends it through the daemon (`video ID`): a mailbox of one message, so a stalled device costs frames, never latency;
 *   3. asks `touch on`; the touches (`events ID t`) move and click a virtual pointer tied to that output;
 *   4. when the device leaves, or its window changes shape, removes the screen again.
 * Each device has its own Wayland connection and thread, so several work at once. A picture message is 4 bytes of length (big endian), 40 bytes of header (frame
 * id u32, the time in ns u64, 28 zero bytes), one access unit.
 */
#define _GNU_SOURCE
#include "enc.h"

#include "ext-image-capture-source-v1-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#define MAX_DEV 8
// DRM fourcc codes (a capture session names the formats other than ARGB8888 and XRGB8888 by them)
#define FMT_ABGR8888 0x34324241u
#define FMT_XBGR8888 0x34324258u
#define FMT_BGR888 0x34324742u

static atomic_bool g_run = true;
static bool g_debug;
static uint32_t g_fps = 60, g_bitrate = 25000000;
static bool g_cursor = true;   // the pointer is drawn into the picture (without it the mouse vanishes on the extra screen); cursor off in screen.conf, or --cursor off
static const char *g_encoder = "auto";   // screen.conf `encoder auto|nvenc|v4l2`
static int g_wake_w = -1;      // the write end of the pipe that wakes the main loop (a worker is done, a signal came)

static int64_t now_ns(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000000000LL + t.tv_nsec;
}

static void sleep_ms(long ms) {
	struct timespec ts = {.tv_sec = ms / 1000, .tv_nsec = (ms % 1000) * 1000000L};
	nanosleep(&ts, NULL);
}

#define LOG(...) do { fprintf(stderr, "carbonian-screend: " __VA_ARGS__); fputc('\n', stderr); } while (0)
#define DBG(...) do { if (g_debug) LOG(__VA_ARGS__); } while (0)

static void wake_main(void) {
	if (g_wake_w >= 0) {
		ssize_t w = write(g_wake_w, "x", 1);
		(void)w;
	}
}

static bool word_ok(const char *s) {
	if (!*s || strlen(s) > 31) return false;
	for (; *s; s++) if (!isalnum((unsigned char)*s) && *s != '-' && *s != '_') return false;
	return true;
}

static bool ctl_run(char *const argv[], char *out, size_t n) {
	int p[2];
	if (pipe(p) != 0) return false;
	pid_t pid = fork();
	if (pid < 0) return false;
	if (pid == 0) {
		dup2(p[1], 1);
		dup2(p[1], 2);
		close(p[0]);
		close(p[1]);
		execvp(argv[0], argv);
		_exit(127);
	}
	close(p[1]);
	size_t got = 0;
	ssize_t r;
	while (got + 1 < n && (r = read(p[0], out + got, n - 1 - got)) > 0) got += (size_t)r;
	out[got] = 0;
	close(p[0]);
	int st = 0;
	waitpid(pid, &st, 0);
	return WIFEXITED(st) && WEXITSTATUS(st) == 0 && strncmp(out, "ok", 2) == 0;
}

// ---- a device ----

struct out_info {
	struct wl_output *o;
	char name[48];
	struct dev *d;
};

struct dev {
	char id[64], model[64], name[48];
	int w, h;                       // the device's window
	int turned_w, turned_h;         // its new size, when it turned while served: the worker makes the screen again at that size
	int evfd;                       // the touches: `events ID t` on the daemon's socket
	atomic_int vfd;                 // the picture: `video ID` on it
	atomic_bool halt;               // the device left (the watcher says so) or the daemon stops
	char app_codecs[64];            // what the app decodes, from the registry ("h264" when it says nothing)
	// the picture's sender
	pthread_t sender_th;
	atomic_bool connected, need_idr, stop;
	pthread_mutex_t lock;
	pthread_cond_t cond;
	uint8_t *msg;
	size_t msg_len, msg_cap;
	// wayland
	struct wl_display *dpy;
	struct wl_registry *reg;
	struct wl_shm *shm;
	struct wl_seat *seat;
	struct ext_output_image_capture_source_manager_v1 *src_mgr;
	struct ext_image_copy_capture_manager_v1 *cap_mgr;
	struct zwlr_virtual_pointer_manager_v1 *vp_mgr;
	struct out_info outs[16];
	int n_outs;
	struct ext_image_copy_capture_session_v1 *session;
	struct ext_image_copy_capture_frame_v1 *frame;
	int cw, ch;                     // the capture's size
	uint32_t shm_fmt;
	int shm_rank;
	uint8_t *conv;                  // BGR888 captures, widened to four bytes for the encoder
	bool have_fmt, session_done, stopped;
	struct buf { struct wl_buffer *b; uint8_t *data; size_t size; } buf[2];
	int next;                       // the buffer the next capture goes into
	int last;                       // the buffer holding the newest picture (-1: none)
	bool pending;
	struct zwlr_virtual_pointer_v1 *ptr;
	bool down;
	int finger;
	struct enc *enc;
	const struct enc_ops *ops;      // the backend that opened it (enc.h)
	uint32_t id_n;
	uint8_t *au;
	size_t au_cap;
	uint64_t n_in, n_out, bytes, n_touch;
	double enc_ms;
	int64_t t_stat;
};

// ---- the daemon: one line protocol on a Unix socket (docs/link.md) ----

static void link_path(char *out, size_t n) {
	const char *e = getenv("CARBONIAN_LINK_SOCK"), *rt = getenv("XDG_RUNTIME_DIR");
	if (e && e[0]) snprintf(out, n, "%s", e);
	else snprintf(out, n, "%s/carbonian/link.sock", rt && rt[0] ? rt : "/tmp");
}

// a connection that has said its one line (watch, video ID, events ID ..., ctl ID ...); -1 if the daemon is not there
static int link_open(const char *line) {
	char path[200];
	link_path(path, sizeof path);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0) return -1;
	struct sockaddr_un sa = {.sun_family = AF_UNIX};
	snprintf(sa.sun_path, sizeof sa.sun_path, "%s", path);
	if (connect(fd, (struct sockaddr *)&sa, sizeof sa) != 0) {
		close(fd);
		return -1;
	}
	char l[300];
	int n = snprintf(l, sizeof l, "%s\n", line);
	if (write(fd, l, (size_t)n) != n) {
		close(fd);
		return -1;
	}
	return fd;
}

// one line from a socket, with a wait; false on end, error or silence
static bool read_line(int fd, char *line, size_t n, int timeout_ms) {
	size_t got = 0;
	while (got + 1 < n) {
		struct pollfd pf = {fd, POLLIN, 0};
		if (poll(&pf, 1, timeout_ms) <= 0) return false;
		char c;
		if (read(fd, &c, 1) != 1) return false;
		if (c == '\n') break;
		line[got++] = c;
	}
	line[got] = 0;
	return true;
}

// `ctl ID LINE`: the device's answer, its lines joined with newlines, without the closing `end`; false if the daemon or the device says an error
static bool link_ctl(const char *id, const char *line, char *reply, size_t n) {
	char req[300];
	snprintf(req, sizeof req, "ctl %s %s", id, line);
	int fd = link_open(req);
	if (fd < 0) {
		if (n) snprintf(reply, n, "carbonian-linkd is not running");
		return false;
	}
	size_t len = 0;
	bool ok = true;
	char l[512];
	while (read_line(fd, l, sizeof l, 4000)) {
		if (strcmp(l, "end") == 0) break;
		if (strncmp(l, "error", 5) == 0) ok = false;
		if (len + strlen(l) + 2 < n) len += (size_t)snprintf(reply + len, n - len, "%s\n", l);
	}
	close(fd);
	if (n && len == 0) reply[0] = 0;
	return ok;
}

static bool word_ok_id(const char *s) { return word_ok(s) || strlen(s) < 64; }

// `device ID MODEL WxH caps=a,b codecs=a,b key=usb:1-3` (the daemon's list and `up` lines) into the worker's idea of the device. False if it is no screen.
static bool parse_device(const char *line, struct dev *d, bool *screen) {
	char tok[8][96];
	int n = 0;
	const char *p = line;
	while (*p && n < 8) {
		while (*p == ' ') p++;
		int k = 0;
		while (*p && *p != ' ' && k < 95) tok[n][k++] = *p++;
		tok[n][k] = 0;
		if (k) n++;
	}
	if (n < 4 || strcmp(tok[0], "device") != 0) return false;
	snprintf(d->id, sizeof d->id, "%s", tok[1]);
	snprintf(d->model, sizeof d->model, "%s", tok[2]);
	snprintf(d->app_codecs, sizeof d->app_codecs, "h264");
	*screen = false;
	for (int i = 4; i < n; i++) {
		if (strncmp(tok[i], "codecs=", 7) == 0) snprintf(d->app_codecs, sizeof d->app_codecs, "%s", tok[i] + 7);
		else if (strncmp(tok[i], "caps=", 5) == 0) *screen = strstr(tok[i] + 5, "screen") != NULL;
	}
	return sscanf(tok[3], "%dx%d", &d->w, &d->h) == 2 && d->w >= 64 && d->h >= 64 && word_ok_id(d->id);
}

// ---- the picture's sender: the newest message only, to the daemon ----

static void *sender(void *arg) {
	struct dev *d = arg;
	uint8_t *buf = NULL;
	size_t cap = 0;
	while (!atomic_load(&d->stop)) {
		pthread_mutex_lock(&d->lock);
		while (!atomic_load(&d->stop) && d->msg_len == 0) pthread_cond_wait(&d->cond, &d->lock);   // a picture or a stop wakes it
		size_t n = d->msg_len;
		if (n > 0) {
			if (cap < n) {
				free(buf);
				buf = malloc(n);
				cap = buf ? n : 0;
			}
			if (buf) memcpy(buf, d->msg, n);
			d->msg_len = 0;
		}
		pthread_mutex_unlock(&d->lock);
		if (n == 0 || buf == NULL) continue;
		size_t off = 0;
		int fd = atomic_load(&d->vfd);
		while (fd >= 0 && off < n) {
			ssize_t w = send(fd, buf + off, n - off, MSG_NOSIGNAL);
			if (w <= 0) break;
			off += (size_t)w;
		}
		if (off < n) {
			DBG("%s: the daemon does not take the picture", d->name);
			atomic_store(&d->connected, false);
			atomic_store(&d->halt, true);
			break;
		}
	}
	free(buf);
	return NULL;
}

// ---- wayland ----

static void out_name(void *data, struct wl_output *o, const char *name) {
	struct out_info *oi = data;
	(void)o;
	snprintf(oi->name, sizeof oi->name, "%s", name);
}
static void out_nop() {}
static const struct wl_output_listener out_l = {
    .geometry = out_nop, .mode = out_nop, .done = out_nop, .scale = out_nop, .name = out_name, .description = out_nop};

static void reg_global(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	struct dev *d = data;
	if (strcmp(iface, "wl_output") == 0 && d->n_outs < 16) {
		struct out_info *oi = &d->outs[d->n_outs++];
		oi->d = d;
		oi->o = wl_registry_bind(r, name, &wl_output_interface, ver < 4 ? ver : 4);
		wl_output_add_listener(oi->o, &out_l, oi);
	} else if (strcmp(iface, "wl_shm") == 0) {
		d->shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	} else if (strcmp(iface, "wl_seat") == 0 && d->seat == NULL) {
		d->seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
	} else if (strcmp(iface, ext_output_image_capture_source_manager_v1_interface.name) == 0) {
		d->src_mgr = wl_registry_bind(r, name, &ext_output_image_capture_source_manager_v1_interface, 1);
	} else if (strcmp(iface, ext_image_copy_capture_manager_v1_interface.name) == 0) {
		d->cap_mgr = wl_registry_bind(r, name, &ext_image_copy_capture_manager_v1_interface, 1);
	} else if (strcmp(iface, zwlr_virtual_pointer_manager_v1_interface.name) == 0) {
		d->vp_mgr = wl_registry_bind(r, name, &zwlr_virtual_pointer_manager_v1_interface, ver < 2 ? ver : 2);
	}
}
static void reg_remove(void *data, struct wl_registry *r, uint32_t name) { (void)data; (void)r; (void)name; }
static const struct wl_registry_listener reg_l = {.global = reg_global, .global_remove = reg_remove};

static void sess_size(void *data, struct ext_image_copy_capture_session_v1 *s, uint32_t w, uint32_t h) {
	struct dev *d = data;
	(void)s;
	d->cw = (int)w;
	d->ch = (int)h;
}
static void sess_shm(void *data, struct ext_image_copy_capture_session_v1 *s, uint32_t fmt) {
	struct dev *d = data;
	(void)s;
	DBG("%s: shm format %#x", d->name, fmt);
	int rank = fmt == WL_SHM_FORMAT_XRGB8888 || fmt == WL_SHM_FORMAT_ARGB8888 ? 3
	         : fmt == FMT_XBGR8888 || fmt == FMT_ABGR8888 ? 2 : fmt == FMT_BGR888 ? 1 : 0;
	if (rank > d->shm_rank) {   // the best the renderer reads: what NVENC takes as it is, then what it takes with the channels swapped, then 3 bytes
		d->shm_fmt = fmt;
		d->shm_rank = rank;
		d->have_fmt = true;
	}
}
static void sess_dmabuf_device(void *data, struct ext_image_copy_capture_session_v1 *s, struct wl_array *a) { (void)data; (void)s; (void)a; }
static void sess_dmabuf_format(void *data, struct ext_image_copy_capture_session_v1 *s, uint32_t f, struct wl_array *m) { (void)data; (void)s; (void)f; (void)m; }
static void sess_done(void *data, struct ext_image_copy_capture_session_v1 *s) {
	struct dev *d = data;
	(void)s;
	d->session_done = true;
}
static void sess_stopped(void *data, struct ext_image_copy_capture_session_v1 *s) {
	struct dev *d = data;
	(void)s;
	d->stopped = true;
}
static const struct ext_image_copy_capture_session_v1_listener sess_l = {
    .buffer_size = sess_size, .shm_format = sess_shm, .dmabuf_device = sess_dmabuf_device, .dmabuf_format = sess_dmabuf_format,
    .done = sess_done, .stopped = sess_stopped};

static bool make_buffers(struct dev *d) {
	for (int i = 0; i < 2; i++) {
		size_t bpp = d->shm_fmt == FMT_BGR888 ? 3 : 4, size = (size_t)d->cw * d->ch * bpp;
		int fd = memfd_create("carbonian-screend", MFD_CLOEXEC);
		if (fd < 0 || ftruncate(fd, (off_t)size) != 0) return false;
		void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		if (p == MAP_FAILED) {
			close(fd);
			return false;
		}
		struct wl_shm_pool *pool = wl_shm_create_pool(d->shm, fd, (int32_t)size);
		d->buf[i].b = wl_shm_pool_create_buffer(pool, 0, d->cw, d->ch, d->cw * (int)bpp, d->shm_fmt);
		wl_shm_pool_destroy(pool);
		close(fd);
		d->buf[i].data = p;
		d->buf[i].size = size;
	}
	return true;
}

static void encode_buf(struct dev *d, int i, bool force_idr) {
	bool idr = atomic_exchange(&d->need_idr, false) || force_idr;
	int64_t a = now_ns();
	const uint8_t *src = d->buf[i].data;
	if (d->shm_fmt == FMT_BGR888) {
		if (d->conv == NULL) d->conv = malloc((size_t)d->cw * d->ch * 4);
		if (d->conv == NULL) return;
		for (size_t px = 0, np = (size_t)d->cw * d->ch; px < np; px++) {
			d->conv[px * 4] = src[px * 3 + 2];   // DRM's BGR888 is a little-endian word B:G:R: R, G, B in memory
			d->conv[px * 4 + 1] = src[px * 3 + 1];
			d->conv[px * 4 + 2] = src[px * 3];
			d->conv[px * 4 + 3] = 255;
		}
		src = d->conv;
	}
	size_t n = d->ops->encode(d->enc, src, (size_t)d->cw * 4, idr, d->id_n, d->au, d->au_cap);
	d->enc_ms += (double)(now_ns() - a) / 1e6;
	if (n > 0) {
		pthread_mutex_lock(&d->lock);
		if (d->msg_cap < n + 64) {
			free(d->msg);
			d->msg_cap = n + 64;
			d->msg = malloc(d->msg_cap);
		}
		if (d->msg) {
			uint32_t len_be = __builtin_bswap32((uint32_t)(40 + n));
			uint64_t t = (uint64_t)now_ns();
			memcpy(d->msg, &len_be, 4);
			memcpy(d->msg + 4, &d->id_n, 4);
			memcpy(d->msg + 8, &t, 8);
			memset(d->msg + 16, 0, 28);
			memcpy(d->msg + 44, d->au, n);
			d->msg_len = 44 + n;
			pthread_cond_signal(&d->cond);
		}
		pthread_mutex_unlock(&d->lock);
		d->n_out++;
		d->bytes += n;
	}
	d->id_n++;
}

static void request_frame(struct dev *d);

static void frame_ready(void *data, struct ext_image_copy_capture_frame_v1 *f) {
	struct dev *d = data;
	ext_image_copy_capture_frame_v1_destroy(f);
	d->frame = NULL;
	d->pending = false;
	int i = d->next;
	d->last = i;
	d->next = 1 - i;
	d->n_in++;
	// the next capture first, into the other buffer, and on its way to the compositor: it renders while this one is encoded
	// (in turn they were the sum, capture + encode: 15 frames/s at 1280x720 on a Pi 2, where each is about 25 ms) [the Pi session]
	request_frame(d);
	wl_display_flush(d->dpy);
	if (atomic_load(&d->connected)) encode_buf(d, i, false);
}
static void frame_failed(void *data, struct ext_image_copy_capture_frame_v1 *f, uint32_t reason) {
	struct dev *d = data;
	ext_image_copy_capture_frame_v1_destroy(f);
	d->frame = NULL;
	d->pending = false;
	DBG("%s: a capture failed (%u)", d->name, reason);
	if (reason == EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_STOPPED) d->stopped = true;
	// the buffer no longer fits (the output changed size): the worker starts over; any other failure, ask again
	if (reason == EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS) d->stopped = true;
	else request_frame(d);
}
static void frame_nop() {}
static const struct ext_image_copy_capture_frame_v1_listener frame_l = {
    .transform = frame_nop, .damage = frame_nop, .presentation_time = frame_nop, .ready = frame_ready, .failed = frame_failed};

static void request_frame(struct dev *d) {
	if (d->pending || d->stopped) return;
	d->frame = ext_image_copy_capture_session_v1_create_frame(d->session);
	ext_image_copy_capture_frame_v1_add_listener(d->frame, &frame_l, d);
	ext_image_copy_capture_frame_v1_attach_buffer(d->frame, d->buf[d->next].b);
	ext_image_copy_capture_frame_v1_damage_buffer(d->frame, 0, 0, d->cw, d->ch);
	ext_image_copy_capture_frame_v1_capture(d->frame);
	d->pending = true;
}

// ---- touch: the first finger is the pointer ----

static void touch_line(struct dev *d, char *line) {
	char act[16];
	int id;
	float x, y;
	if (sscanf(line, "t %15s %d %f %f", act, &id, &x, &y) != 4 || d->ptr == NULL) return;
	d->n_touch++;
	if (g_debug && (strcmp(act, "move") != 0 || d->n_touch % 30 == 0)) DBG("%s: touch %s id %d at %.3f, %.3f", d->name, act, id, x, y);
	if (x < 0) x = 0;
	if (y < 0) y = 0;
	if (x > 1) x = 1;
	if (y > 1) y = 1;
	uint32_t t = (uint32_t)(now_ns() / 1000000);
	bool is_down = strcmp(act, "down") == 0;
	if (is_down && !d->down) {
		d->down = true;
		d->finger = id;
	} else if (!d->down || id != d->finger) {
		return;   // a second finger: not a pointer (gestures are for later)
	}
	zwlr_virtual_pointer_v1_motion_absolute(d->ptr, t, (uint32_t)(x * 10000), (uint32_t)(y * 10000), 10000, 10000);
	if (is_down) zwlr_virtual_pointer_v1_button(d->ptr, t, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED);
	if (strcmp(act, "up") == 0 || strcmp(act, "cancel") == 0) {
		zwlr_virtual_pointer_v1_button(d->ptr, t, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED);
		d->down = false;
	}
	zwlr_virtual_pointer_v1_frame(d->ptr);
	wl_display_flush(d->dpy);
}


// ---- one device ----

static void teardown(struct dev *d, bool added) {
	char reply[100];
	if (d->evfd >= 0 && !atomic_load(&d->halt)) link_ctl(d->id, "touch off", reply, sizeof reply);   // the app stops sending touches
	atomic_store(&d->stop, true);
	pthread_mutex_lock(&d->lock);
	pthread_cond_broadcast(&d->cond);
	pthread_mutex_unlock(&d->lock);
	int vfd = atomic_exchange(&d->vfd, -1);
	if (vfd >= 0) shutdown(vfd, SHUT_RDWR);   // a sender in a write is let go
	if (d->sender_th) pthread_join(d->sender_th, NULL);
	if (vfd >= 0) close(vfd);
	if (d->evfd >= 0) close(d->evfd);
	if (d->ptr) zwlr_virtual_pointer_v1_destroy(d->ptr);
	if (d->frame) ext_image_copy_capture_frame_v1_destroy(d->frame);
	if (d->session) ext_image_copy_capture_session_v1_destroy(d->session);
	for (int i = 0; i < 2; i++) {
		if (d->buf[i].b) wl_buffer_destroy(d->buf[i].b);
		if (d->buf[i].data) munmap(d->buf[i].data, d->buf[i].size);
	}
	if (d->dpy) {
		wl_display_flush(d->dpy);
		wl_display_disconnect(d->dpy);
	}
	if (d->enc) d->ops->destroy(d->enc);
	if (added) {
		char out[200];
		char *argv[] = {"carbonian-ctl", "screen", "remove", d->name, NULL};
		ctl_run(argv, out, sizeof out);
		LOG("%s (%s): screen removed", d->name, d->model);
	}
	free(d->msg);
	free(d->au);
	free(d->conv);
}

static const struct enc_ops *const backends[] = {
#ifdef HAVE_NVENC
	&enc_nvenc,
#endif
	&enc_v4l2,
};

// the encoder may be tried for this device: the one screen.conf asks for (or any), making a codec the app decodes
static bool backend_wanted(const struct dev *d, const struct enc_ops *o) {
	return (strcmp(g_encoder, "auto") == 0 || strcmp(g_encoder, o->name) == 0) && strstr(d->app_codecs, o->codec) != NULL;
}

// some encoder that may be tried takes a picture this big (or none may be tried: the encoder step says why)
static bool size_fits(const struct dev *d, int w, int h) {
	bool any = false;
	for (size_t b = 0; b < sizeof backends / sizeof *backends; b++) {
		if (!backend_wanted(d, backends[b])) continue;
		any = true;
		if (backends[b]->fits == NULL || backends[b]->fits((uint32_t)w, (uint32_t)h)) return true;
	}
	return !any;
}

// true once the screen was up (a session that lasted or not tells the retry how long to wait)
static bool run_device(struct dev *d) {
	bool added = false, served = false;
	char line[256], reply[600];
	d->evfd = -1;
	d->last = -1;
	atomic_init(&d->vfd, -1);
	pthread_mutex_init(&d->lock, NULL);
	pthread_cond_init(&d->cond, NULL);
	// the screen
	// the device's window, or a half, a third, a quarter of it when the encoder here takes no picture that big (a phone's 1080x2400 on a Pi)
	int sw = d->w & ~1, sh = d->h & ~1;
	for (int div = 2; div <= 4 && !size_fits(d, sw, sh); div++) sw = (d->w / div) & ~1, sh = (d->h / div) & ~1;
	if (sw != (d->w & ~1)) LOG("%s (%s): the window is %dx%d, too big for the encoder here: the screen is %dx%d, the app scales it up", d->id, d->model, d->w, d->h, sw, sh);
	char size[32];
	snprintf(size, sizeof size, "%dx%d", sw, sh);
	char *argv[] = {"carbonian-ctl", "screen", "add", d->id, size, "replace", NULL};
	if (!ctl_run(argv, reply, sizeof reply)) {
		LOG("%s: screen add refused: %s", d->id, reply);
		goto out;
	}
	added = true;
	if (sscanf(reply, "ok added %47s", d->name) != 1 || !word_ok(d->name)) snprintf(d->name, sizeof d->name, "%s", d->id);
	LOG("%s (%s): screen %s %s", d->id, d->model, d->name, size);

	d->dpy = wl_display_connect(NULL);
	if (d->dpy == NULL) {
		LOG("no Wayland display");
		goto out;
	}
	d->reg = wl_display_get_registry(d->dpy);
	wl_registry_add_listener(d->reg, &reg_l, d);
	wl_display_roundtrip(d->dpy);
	struct out_info *oi = NULL;
	for (int tries = 0; tries < 30 && oi == NULL; tries++) {
		wl_display_roundtrip(d->dpy);
		wl_display_roundtrip(d->dpy);
		for (int i = 0; i < d->n_outs; i++) if (strcmp(d->outs[i].name, d->name) == 0) oi = &d->outs[i];
		if (oi == NULL) sleep_ms(100);
	}
	if (oi == NULL || d->src_mgr == NULL || d->cap_mgr == NULL || d->shm == NULL) {
		LOG("%s: the shell does not show the output or lacks image capture", d->name);
		goto out;
	}
	struct ext_image_capture_source_v1 *src = ext_output_image_capture_source_manager_v1_create_source(d->src_mgr, oi->o);
	d->session = ext_image_copy_capture_manager_v1_create_session(d->cap_mgr, src, g_cursor ? EXT_IMAGE_COPY_CAPTURE_MANAGER_V1_OPTIONS_PAINT_CURSORS : 0);
	ext_image_capture_source_v1_destroy(src);
	ext_image_copy_capture_session_v1_add_listener(d->session, &sess_l, d);
	for (int i = 0; i < 20 && !d->session_done && !d->stopped; i++) wl_display_roundtrip(d->dpy);
	if (!d->session_done || !d->have_fmt || d->cw < 16 || d->ch < 16) {
		LOG("%s: the capture session gave no shared-memory format (done %d, format %d, size %dx%d, stopped %d)", d->name, d->session_done,
		    d->have_fmt, d->cw, d->ch, d->stopped);
		goto out;
	}
	if (d->vp_mgr != NULL && d->seat != NULL)
		d->ptr = zwlr_virtual_pointer_manager_v1_create_virtual_pointer_with_output(d->vp_mgr, d->seat, oi->o);
	if (!make_buffers(d)) goto out;
	int ew = d->cw & ~1, eh = d->ch & ~1;
	char why[160] = "";
	for (size_t b = 0; b < sizeof backends / sizeof *backends && d->enc == NULL; b++) {
		const struct enc_ops *o = backends[b];
		if (!backend_wanted(d, o)) {
			DBG("%s: %s not tried (encoder %s, makes %s, the app decodes %s)", d->name, o->name, g_encoder, o->codec, d->app_codecs);
			continue;
		}
		why[0] = 0;
		d->enc = o->create((uint32_t)ew, (uint32_t)eh, g_fps, g_bitrate, d->shm_fmt != FMT_ABGR8888 && d->shm_fmt != FMT_XBGR8888, why, sizeof why);
		if (d->enc != NULL) { d->ops = o; LOG("%s: encoding %s with %s", d->name, o->codec, o->name); }
		else DBG("%s: %s: %s", d->name, o->name, why);
	}
	if (d->enc == NULL) {
		LOG("%s: no encoder (%s, the app decodes %s): %s", d->name, g_encoder, d->app_codecs, why[0] ? why : "none of them opened");
		goto out;
	}
	d->au_cap = 8u << 20;
	d->au = malloc(d->au_cap);
	// the picture and the touches go through the daemon
	snprintf(line, sizeof line, "video %s", d->id);
	int vfd = link_open(line);
	if (vfd < 0 || !read_line(vfd, reply, sizeof reply, 3000) || strcmp(reply, "ok") != 0) {
		LOG("%s: the daemon would not take the picture (%s)", d->name, vfd < 0 ? "not running" : reply);
		if (vfd >= 0) close(vfd);
		goto out;
	}
	atomic_store(&d->vfd, vfd);
	snprintf(line, sizeof line, "events %s t", d->id);
	d->evfd = link_open(line);
	if (d->evfd < 0 || !read_line(d->evfd, reply, sizeof reply, 3000) || strcmp(reply, "ok") != 0) {
		LOG("%s: the daemon would not give the touches (%s)", d->name, d->evfd < 0 ? "not running" : reply);
		goto out;
	}
	snprintf(line, sizeof line, "codec %s", d->ops->codec);
	link_ctl(d->id, line, reply, sizeof reply);
	snprintf(line, sizeof line, "size %dx%d", ew, eh);
	link_ctl(d->id, line, reply, sizeof reply);
	link_ctl(d->id, "touch on", reply, sizeof reply);
	atomic_store(&d->need_idr, true);
	atomic_store(&d->connected, true);
	pthread_create(&d->sender_th, NULL, sender, d);
	request_frame(d);
	wl_display_flush(d->dpy);

	char acc[512];
	size_t acc_n = 0;
	int64_t last_hello = now_ns();
	d->t_stat = now_ns();
	served = true;
	while (atomic_load(&g_run) && !atomic_load(&d->halt) && !d->stopped) {
		while (wl_display_prepare_read(d->dpy) != 0) wl_display_dispatch_pending(d->dpy);
		wl_display_flush(d->dpy);
		struct pollfd pf[2] = {{wl_display_get_fd(d->dpy), POLLIN, 0}, {d->evfd, POLLIN, 0}};
		int64_t until_hello = 3000000000LL - (now_ns() - last_hello);
		int r = poll(pf, 2, until_hello > 0 ? (int)(until_hello / 1000000) + 1 : 0);   // woken by the compositor, the touches, or the time to look at the window's size
		if (r > 0 && (pf[0].revents & POLLIN)) wl_display_read_events(d->dpy);
		else wl_display_cancel_read(d->dpy);
		if (wl_display_dispatch_pending(d->dpy) < 0) break;
		if (r > 0 && (pf[1].revents & (POLLIN | POLLHUP | POLLERR))) {
			ssize_t k = read(d->evfd, acc + acc_n, sizeof acc - 1 - acc_n);
			if (k == 0 || (k < 0 && errno != EAGAIN && errno != EINTR)) {   // the daemon closed it: the device left
				LOG("%s: the device left", d->name);
				break;
			}
			if (k > 0) acc_n += (size_t)k;
			char *nl;
			acc[acc_n] = 0;
			while ((nl = memchr(acc, '\n', acc_n)) != NULL) {
				*nl = 0;
				if (acc[0] == 't' && acc[1] == ' ') touch_line(d, acc);
				size_t used = (size_t)(nl - acc) + 1;
				memmove(acc, acc + used, acc_n - used);
				acc_n -= used;
			}
			if (acc_n >= sizeof acc - 1) acc_n = 0;
		}
		int64_t now = now_ns();
		if (now - last_hello >= 3000000000LL) {   // did the window change shape (a turned tablet)? then the screen is made again
			last_hello = now;
			if (link_ctl(d->id, "hello", reply, sizeof reply)) {
				int hw = 0, hh = 0;
				char tk[8][96];
				if (sscanf(reply, "hello %95s %95s %95s", tk[0], tk[1], tk[2]) == 3 && sscanf(tk[2], "%dx%d", &hw, &hh) == 2 && hw > 0 && (hw != d->w || hh != d->h)) {
					LOG("%s: the window is %dx%d now: the screen is made again", d->name, hw, hh);
					d->turned_w = hw, d->turned_h = hh;
					d->stopped = true;
				}
			}
		}
		if (now - d->t_stat > 5000000000LL && g_debug) {
			double dt = (double)(now - d->t_stat) / 1e9;
			DBG("%s: %.0f frames/s captured, %.0f/s sent, %.1f Mbit/s, %.1f ms per frame to encode, %llu touch events so far", d->name, (double)d->n_in / dt,
			    (double)d->n_out / dt, (double)d->bytes * 8 / dt / 1e6, d->n_out ? d->enc_ms / (double)d->n_out : 0.0, (unsigned long long)d->n_touch);
			d->n_in = d->n_out = d->bytes = 0;
			d->enc_ms = 0;
			d->t_stat = now;
		}
	}
out:
	teardown(d, added);
	return served;
}

// ---- the devices the daemon says are up, and a worker for each that can be a screen ----

struct slot {
	char line[400];       // its `device ...` line, as the daemon gave it
	char id[64];
	bool present;         // the daemon still lists it
	bool running;
	struct dev *d;        // while its worker runs
	int fails;
	int64_t not_before;   // a failed one waits, longer each time
};
static struct slot g_slots[MAX_DEV];
static pthread_mutex_t g_slots_lock = PTHREAD_MUTEX_INITIALIZER;
static atomic_int g_workers;

static void *worker(void *p) {
	int i = (int)(intptr_t)p;
	struct dev *d = calloc(1, sizeof *d);
	bool screen;
	pthread_mutex_lock(&g_slots_lock);
	bool ok = parse_device(g_slots[i].line, d, &screen);
	g_slots[i].d = d;
	pthread_mutex_unlock(&g_slots_lock);
	int64_t t0 = now_ns();
	bool served = ok && run_device(d);
	// a turned device: again at once at its new size (the daemon's `device` line still has the size it came up with)
	while (served && d->turned_w > 0) {
		int w = d->turned_w, h = d->turned_h;
		pthread_mutex_lock(&g_slots_lock);   // the main thread reaches d through the slot (to stop it)
		memset(d, 0, sizeof *d);
		ok = g_slots[i].present && parse_device(g_slots[i].line, d, &screen);
		pthread_mutex_unlock(&g_slots_lock);
		if (!ok) break;
		d->w = w, d->h = h;
		served = run_device(d);
	}
	pthread_mutex_lock(&g_slots_lock);
	g_slots[i].d = NULL;
	// a session that lasted is a success, whatever ended it; one that never began, or ended at once, makes the next try wait longer
	if (served && now_ns() - t0 > 10000000000LL) g_slots[i].fails = 0; else if (g_slots[i].fails < 6) g_slots[i].fails++;
	int64_t wait = (2000000000LL << g_slots[i].fails) < 120000000000LL ? (2000000000LL << g_slots[i].fails) : 120000000000LL;
	g_slots[i].not_before = now_ns() + wait;
	g_slots[i].running = false;
	pthread_mutex_unlock(&g_slots_lock);
	free(d);
	atomic_fetch_sub(&g_workers, 1);
	wake_main();
	return NULL;
}

// the daemon's line `up device ...` or `down ID`
static void on_watch_line(const char *line) {
	if (strncmp(line, "up device ", 10) == 0) {
		struct dev probe = {0};
		bool screen;
		if (!parse_device(line + 3, &probe, &screen) || !screen) return;
		pthread_mutex_lock(&g_slots_lock);
		int slot = -1;
		for (int i = 0; i < MAX_DEV; i++) {
			if (strcmp(g_slots[i].id, probe.id) == 0) { slot = i; break; }
			if (slot < 0 && !g_slots[i].present && !g_slots[i].running) slot = i;
		}
		if (slot >= 0) {
			if (strcmp(g_slots[slot].id, probe.id) != 0) memset(&g_slots[slot], 0, sizeof g_slots[slot]);
			snprintf(g_slots[slot].id, sizeof g_slots[slot].id, "%s", probe.id);
			snprintf(g_slots[slot].line, sizeof g_slots[slot].line, "%s", line + 3);
			g_slots[slot].present = true;
			g_slots[slot].not_before = 0;   // a device that comes up is tried at once
		}
		pthread_mutex_unlock(&g_slots_lock);
	} else if (strncmp(line, "down ", 5) == 0) {
		pthread_mutex_lock(&g_slots_lock);
		for (int i = 0; i < MAX_DEV; i++) {
			if (strcmp(g_slots[i].id, line + 5) != 0) continue;
			g_slots[i].present = false;
			if (g_slots[i].running && g_slots[i].d) atomic_store(&g_slots[i].d->halt, true);
			if (!g_slots[i].running) memset(&g_slots[i], 0, sizeof g_slots[i]);
		}
		pthread_mutex_unlock(&g_slots_lock);
	}
}

// start a worker for each present device that is not served and whose wait is over; the time of the next one that waits
static int64_t start_workers(void) {
	int64_t now = now_ns(), next = now + 3600000000000LL;
	pthread_mutex_lock(&g_slots_lock);
	for (int i = 0; i < MAX_DEV; i++) {
		if (!g_slots[i].present || g_slots[i].running) continue;
		if (g_slots[i].not_before > now) {
			if (g_slots[i].not_before < next) next = g_slots[i].not_before;
			continue;
		}
		g_slots[i].running = true;
		atomic_fetch_add(&g_workers, 1);
		pthread_t th;
		pthread_create(&th, NULL, worker, (void *)(intptr_t)i);
		pthread_detach(th);
	}
	pthread_mutex_unlock(&g_slots_lock);
	return next;
}

static void halt_all(void) {
	pthread_mutex_lock(&g_slots_lock);
	for (int i = 0; i < MAX_DEV; i++) {
		if (g_slots[i].running && g_slots[i].d) atomic_store(&g_slots[i].d->halt, true);
		g_slots[i].present = false;
	}
	pthread_mutex_unlock(&g_slots_lock);
}

// SIGTERM and SIGINT are taken by a thread of their own: it ends the loop and wakes the main one
static void *signals(void *arg) {
	sigset_t *set = arg;
	int sig;
	if (sigwait(set, &sig) == 0) atomic_store(&g_run, false);
	wake_main();
	return NULL;
}

static void read_conf(const char *path) {
	FILE *f = fopen(path, "r");
	if (f == NULL) return;
	char line[200];
	while (fgets(line, sizeof line, f)) {
		char k[40] = "", v[100] = "";
		if (line[0] == '#' || sscanf(line, "%39s %99s", k, v) != 2) continue;
		if (strcmp(k, "encoder") == 0) g_encoder = strcmp(v, "nvenc") == 0 ? "nvenc" : strcmp(v, "v4l2") == 0 ? "v4l2" : "auto";
		else if (strcmp(k, "cursor") == 0) g_cursor = strcmp(v, "on") == 0;
		else if (strcmp(k, "fps") == 0 && atoi(v) > 0) g_fps = (uint32_t)atoi(v);
		else if (strcmp(k, "bitrate") == 0) {
			char *e;
			double x = strtod(v, &e);
			g_bitrate = (uint32_t)(x * (*e == 'M' || *e == 'm' ? 1e6 : *e == 'k' || *e == 'K' ? 1e3 : 1));
		}
	}
	fclose(f);
}

int main(int argc, char **argv) {
	read_conf("/etc/carbonian/screen.conf");
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	char user[400] = "";
	if (xdg && xdg[0]) snprintf(user, sizeof user, "%s/carbonian/screen.conf", xdg);
	else if (home) snprintf(user, sizeof user, "%s/.config/carbonian/screen.conf", home);
	if (user[0]) read_conf(user);
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--fps") == 0 && i + 1 < argc) {
			g_fps = (uint32_t)atoi(argv[++i]);
		} else if (strcmp(argv[i], "--bitrate") == 0 && i + 1 < argc) {
			char *e;
			double v = strtod(argv[++i], &e);
			g_bitrate = (uint32_t)(v * (*e == 'M' || *e == 'm' ? 1e6 : *e == 'k' || *e == 'K' ? 1e3 : 1));
		} else if (strcmp(argv[i], "--cursor") == 0 && i + 1 < argc) {
			g_cursor = strcmp(argv[++i], "off") != 0;
		} else if (strcmp(argv[i], "--encoder") == 0 && i + 1 < argc) {
			g_encoder = strcmp(argv[i + 1], "nvenc") == 0 ? "nvenc" : strcmp(argv[i + 1], "v4l2") == 0 ? "v4l2" : "auto";
			i++;
		} else if (strcmp(argv[i], "--debug") == 0) {
			g_debug = true;
		} else {
			fprintf(stderr, "usage: carbonian-screend [--fps N] [--bitrate 25M] [--cursor on|off] [--encoder auto|nvenc|v4l2] [--debug]\n");
			return 2;
		}
	}
	if (g_fps == 0) g_fps = 60;
	signal(SIGPIPE, SIG_IGN);
	static sigset_t sigs;
	sigemptyset(&sigs);
	sigaddset(&sigs, SIGTERM);
	sigaddset(&sigs, SIGINT);
	pthread_sigmask(SIG_BLOCK, &sigs, NULL);
	int wp[2];
	if (pipe2(wp, O_CLOEXEC | O_NONBLOCK) != 0) return 1;
	g_wake_w = wp[1];
	pthread_t sigth;
	pthread_create(&sigth, NULL, signals, &sigs);
	pthread_detach(sigth);
	LOG("watching carbonian-linkd for devices that can be screens");
	char buf[1024];
	size_t blen = 0;
	int fd = -1;
	while (atomic_load(&g_run)) {
		if (fd < 0) {   // the daemon: asked again every few seconds while it is not there (the unit starts after it)
			fd = link_open("watch");
			blen = 0;
			if (fd < 0) {
				struct pollfd pw = {wp[0], POLLIN, 0};
				poll(&pw, 1, 3000);
				char d[64];
				while (read(wp[0], d, sizeof d) > 0) {}
				continue;
			}
		}
		int64_t next = start_workers();
		int64_t wait_ms = (next - now_ns()) / 1000000;
		struct pollfd pf[2] = {{fd, POLLIN, 0}, {wp[0], POLLIN, 0}};
		int r = poll(pf, 2, wait_ms > 60000 ? -1 : wait_ms < 1 ? 1 : (int)wait_ms);   // the daemon says something, a worker ends, a failed device's wait is over: no other reason to wake
		if (r > 0 && (pf[1].revents & POLLIN)) {
			char d[64];
			while (read(wp[0], d, sizeof d) > 0) {}
		}
		if (r > 0 && (pf[0].revents & (POLLIN | POLLHUP | POLLERR))) {
			ssize_t k = read(fd, buf + blen, sizeof buf - 1 - blen);
			if (k <= 0) {   // the daemon went away: its devices went with it
				LOG("carbonian-linkd closed the connection");
				close(fd);
				fd = -1;
				halt_all();
				continue;
			}
			blen += (size_t)k;
			char *nl;
			buf[blen] = 0;
			while ((nl = memchr(buf, '\n', blen)) != NULL) {
				*nl = 0;
				on_watch_line(buf);
				size_t used = (size_t)(nl - buf) + 1;
				memmove(buf, buf + used, blen - used);
				blen -= used;
			}
			if (blen >= sizeof buf - 1) blen = 0;
		}
	}
	if (fd >= 0) close(fd);
	halt_all();
	for (int i = 0; i < 100 && atomic_load(&g_workers) > 0; i++) sleep_ms(100);
	return 0;
}
