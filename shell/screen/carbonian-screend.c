// Copyright 2026, Carbonian
// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * carbonian-screend: phones and tablets on a USB cable as more screens (docs/screen.md).
 *
 *   carbonian-screend [--fps 60] [--bitrate 25M] [--host ADDR] [--debug]
 *   carbonian-screend --list
 *
 * Watches the USB tethering interfaces (rndis_host, cdc_ncm, cdc_ether). A device on a cable is the neighbour of its interface, and
 * runs the Carbonian Screen app, which listens on 7711 (control and touch) and 7710 (picture). For each one, a worker:
 *   1. asks `hello` (the device's id, model and window size), then makes a virtual screen of that size in the shell
 *      (`carbonian-ctl screen add ID WxH`: screens.conf gives the name, place and scale);
 *   2. captures that output with ext-image-copy-capture-v1 (shared memory), encodes every frame with NVENC called directly and sends
 *      it to 7710: a mailbox of one message, so a stalled device costs frames, never latency; a new viewer starts with an IDR;
 *   3. asks `touch on`, and the touches that come back (`t ACTION ID X Y`) move and click a virtual pointer tied to that output;
 *   4. when the cable goes, or the window changes shape, removes the screen again.
 * Each device has its own Wayland connection and thread, so several work at once. The messages are the headset's: 4 bytes big
 * endian of length, 40 bytes of header (frame id u32, the time in ns u64, 28 zero bytes), one H.264 access unit.
 */
#define _GNU_SOURCE
#include "nvenc.h"

#include "ext-image-capture-source-v1-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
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
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#define PORT_VIDEO 7710
#define PORT_CTL 7711
#define MAX_DEV 8
// DRM fourcc codes (a capture session names the formats other than ARGB8888 and XRGB8888 by them)
#define FMT_ABGR8888 0x34324241u
#define FMT_XBGR8888 0x34324258u
#define FMT_BGR888 0x34324742u

static atomic_bool g_run = true;
static bool g_debug;
static uint32_t g_fps = 60, g_bitrate = 25000000;
static const char *g_fixed_host;   // --host: one device at this address, no watching of the interfaces (tests)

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

// ---- the devices on cables: the neighbours of the tethering interfaces ----

static int find_devices(char ips[][48], int max) {
	if (g_fixed_host != NULL) {
		snprintf(ips[0], 48, "%s", g_fixed_host);
		return 1;
	}
	static const char *sh =
	    "for d in /sys/class/net/*; do case $(basename $(readlink $d/device/driver 2>/dev/null)) in "
	    "rndis_host|cdc_ncm|cdc_ether) ip -4 neigh show dev $(basename $d) 2>/dev/null | "
	    "awk '$NF!=\"FAILED\" && $NF!=\"INCOMPLETE\" {print $1; exit}';; esac; done";
	FILE *f = popen(sh, "r");
	if (f == NULL) return 0;
	int n = 0;
	char line[80];
	while (n < max && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (line[0]) snprintf(ips[n++], 48, "%s", line);
	}
	pclose(f);
	return n;
}

static int tcp_connect(const char *ip, int port, int timeout_s) {
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0) return -1;
	struct sockaddr_in sa = {.sin_family = AF_INET, .sin_port = htons(port)};
	struct timeval tv = {.tv_sec = timeout_s};
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	if (inet_pton(AF_INET, ip, &sa.sin_addr) != 1 || connect(fd, (struct sockaddr *)&sa, sizeof sa) != 0) {
		close(fd);
		return -1;
	}
	int one = 1;
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
	return fd;
}

// ---- carbonian-ctl: the shell's screens (no shell in between: fork and exec) ----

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
	char ip[48];
	char id[64], model[64], name[48];
	int w, h;                       // the device's window
	int ctl;
	// the picture's sender
	pthread_t sender_th;
	atomic_int vfd;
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
	uint8_t *conv;                  // BGR888 captures, widened to four bytes for NVENC
	bool have_fmt, session_done, stopped;
	struct buf { struct wl_buffer *b; uint8_t *data; size_t size; } buf[2];
	int next;                       // the buffer the next capture goes into
	int last;                       // the buffer holding the newest picture (-1: none)
	bool pending;
	struct zwlr_virtual_pointer_v1 *ptr;
	bool down;
	int finger;
	struct phone_nvenc *enc;
	uint32_t id_n;
	uint8_t *au;
	size_t au_cap;
	uint64_t n_in, n_out, bytes;
	double enc_ms;
	int64_t t_stat;
};

static void *sender(void *arg) {
	struct dev *d = arg;
	uint8_t *buf = NULL;
	size_t cap = 0;
	while (!atomic_load(&d->stop)) {
		int fd = atomic_load(&d->vfd);
		if (fd < 0) {
			fd = tcp_connect(d->ip, PORT_VIDEO, 1);
			if (fd < 0) {
				sleep_ms(500);
				continue;
			}
			atomic_store(&d->need_idr, true);
			atomic_store(&d->vfd, fd);
			atomic_store(&d->connected, true);
			DBG("%s: the picture connection is up", d->name);
		}
		pthread_mutex_lock(&d->lock);
		struct timespec until;
		clock_gettime(CLOCK_REALTIME, &until);
		until.tv_sec += 1;
		while (!atomic_load(&d->stop) && d->msg_len == 0) {
			if (pthread_cond_timedwait(&d->cond, &d->lock, &until) != 0) break;
		}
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
		while (off < n) {
			ssize_t w = send(fd, buf + off, n - off, MSG_NOSIGNAL);
			if (w <= 0) break;
			off += (size_t)w;
		}
		if (off < n) {
			DBG("%s: the picture connection left", d->name);
			atomic_store(&d->connected, false);
			atomic_store(&d->vfd, -1);
			close(fd);
		}
	}
	int fd = atomic_exchange(&d->vfd, -1);
	if (fd >= 0) close(fd);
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
			d->conv[px * 4] = src[px * 3];
			d->conv[px * 4 + 1] = src[px * 3 + 1];
			d->conv[px * 4 + 2] = src[px * 3 + 2];
			d->conv[px * 4 + 3] = 255;
		}
		src = d->conv;
	}
	size_t n = phone_nvenc_encode(d->enc, src, (size_t)d->cw * 4, idr, d->id_n, d->au, d->au_cap);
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
	if (atomic_load(&d->connected)) encode_buf(d, i, false);
	request_frame(d);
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

// ---- the control connection ----

static bool ctl_send(struct dev *d, const char *s) { return send(d->ctl, s, strlen(s), MSG_NOSIGNAL) == (ssize_t)strlen(s); }

// one line from the control socket (with the timeout set on it)
static bool ctl_line(struct dev *d, char *line, size_t n) {
	size_t got = 0;
	while (got + 1 < n) {
		char c;
		ssize_t r = recv(d->ctl, &c, 1, 0);
		if (r <= 0) return false;
		if (c == '\n') break;
		line[got++] = c;
	}
	line[got] = 0;
	return true;
}

static bool parse_hello(struct dev *d, const char *line) {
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
	if (n < 6 || strcmp(tok[0], "hello") != 0) return false;
	snprintf(d->id, sizeof d->id, "%s", tok[1]);
	snprintf(d->model, sizeof d->model, "%s", tok[2]);
	return sscanf(tok[n - 3], "%dx%d", &d->w, &d->h) == 2 && d->w >= 64 && d->h >= 64 && word_ok(d->id);
}

// ---- one worker per device ----

static atomic_int g_workers;
static char g_busy[MAX_DEV][48];
static pthread_mutex_t g_busy_lock = PTHREAD_MUTEX_INITIALIZER;

static void teardown(struct dev *d, bool added) {
	atomic_store(&d->stop, true);
	pthread_mutex_lock(&d->lock);
	pthread_cond_broadcast(&d->cond);
	pthread_mutex_unlock(&d->lock);
	if (d->sender_th) pthread_join(d->sender_th, NULL);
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
	if (d->enc) phone_nvenc_destroy(d->enc);
	if (added) {
		char out[200];
		char *argv[] = {"carbonian-ctl", "screen", "remove", d->name, NULL};
		ctl_run(argv, out, sizeof out);
		LOG("%s (%s): screen removed", d->name, d->model);
	}
	if (d->ctl >= 0) close(d->ctl);
	free(d->msg);
	free(d->au);
	free(d->conv);
}

static void run_device(struct dev *d) {
	bool added = false;
	char line[256];
	d->ctl = tcp_connect(d->ip, PORT_CTL, 2);
	d->last = -1;
	atomic_init(&d->vfd, -1);
	pthread_mutex_init(&d->lock, NULL);
	pthread_cond_init(&d->cond, NULL);
	if (d->ctl < 0) goto out;
	if (!ctl_send(d, "hello\n") || !ctl_line(d, line, sizeof line) || !parse_hello(d, line)) {
		DBG("%s: no hello (%s)", d->ip, line);
		goto out;
	}
	// the screen
	char size[32], reply[200];
	snprintf(size, sizeof size, "%dx%d", d->w, d->h);
	char *argv[] = {"carbonian-ctl", "screen", "add", d->id, size, NULL};
	if (!ctl_run(argv, reply, sizeof reply)) {
		LOG("%s: screen add refused: %s", d->id, reply);
		sleep_ms(3000);
		goto out;
	}
	added = true;
	if (sscanf(reply, "ok added %47s", d->name) != 1 || !word_ok(d->name)) snprintf(d->name, sizeof d->name, "%s", d->id);
	LOG("%s (%s): %s, screen %s %s", d->ip, d->model, d->id, d->name, size);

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
	d->session = ext_image_copy_capture_manager_v1_create_session(d->cap_mgr, src, 0);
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
	d->enc = phone_nvenc_create((uint32_t)ew, (uint32_t)eh, g_fps, g_bitrate, d->shm_fmt != FMT_ABGR8888 && d->shm_fmt != FMT_XBGR8888, why, sizeof why);
	if (d->enc == NULL) {
		LOG("%s: no NVENC: %s", d->name, why);
		goto out;
	}
	d->au_cap = 8u << 20;
	d->au = malloc(d->au_cap);
	snprintf(line, sizeof line, "size %dx%d\n", ew, eh);
	ctl_send(d, line);
	ctl_send(d, "touch on\n");
	atomic_store(&d->need_idr, true);
	pthread_create(&d->sender_th, NULL, sender, d);
	request_frame(d);
	wl_display_flush(d->dpy);

	// timeouts of the control socket become polling
	struct timeval tv0 = {0};
	setsockopt(d->ctl, SOL_SOCKET, SO_RCVTIMEO, &tv0, sizeof tv0);
	char acc[512];
	size_t acc_n = 0;
	int64_t last_hello = now_ns();
	d->t_stat = now_ns();
	while (atomic_load(&g_run) && !d->stopped) {
		while (wl_display_prepare_read(d->dpy) != 0) wl_display_dispatch_pending(d->dpy);
		wl_display_flush(d->dpy);
		struct pollfd pf[2] = {{wl_display_get_fd(d->dpy), POLLIN, 0}, {d->ctl, POLLIN, 0}};
		int r = poll(pf, 2, 100);
		if (r > 0 && (pf[0].revents & POLLIN)) wl_display_read_events(d->dpy);
		else wl_display_cancel_read(d->dpy);
		if (wl_display_dispatch_pending(d->dpy) < 0) break;
		if (r > 0 && (pf[1].revents & (POLLIN | POLLHUP | POLLERR))) {
			ssize_t k = recv(d->ctl, acc + acc_n, sizeof acc - 1 - acc_n, MSG_DONTWAIT);
			if (k == 0 || (k < 0 && errno != EAGAIN && errno != EINTR)) {
				LOG("%s: the device left", d->name);
				break;
			}
			if (k > 0) acc_n += (size_t)k;
			char *nl;
			acc[acc_n] = 0;
			while ((nl = memchr(acc, '\n', acc_n)) != NULL) {
				*nl = 0;
				if (acc[0] == 't' && acc[1] == ' ') touch_line(d, acc);
				else if (strncmp(acc, "hello ", 6) == 0) {
					struct dev probe = {0};
					if (parse_hello(&probe, acc) && (probe.w != d->w || probe.h != d->h)) {
						LOG("%s: the window is %dx%d now: the screen is made again", d->name, probe.w, probe.h);
						d->stopped = true;
					}
				}
				size_t used = (size_t)(nl - acc) + 1;
				memmove(acc, acc + used, acc_n - used);
				acc_n -= used;
			}
			if (acc_n >= sizeof acc - 1) acc_n = 0;
		}
		// a viewer that has just connected gets the newest picture again as a key frame
		if (atomic_load(&d->connected) && atomic_load(&d->need_idr) && d->last >= 0) encode_buf(d, d->last, true);
		int64_t now = now_ns();
		if (now - last_hello > 3000000000LL) {
			ctl_send(d, "hello\n");
			last_hello = now;
		}
		if (now - d->t_stat > 5000000000LL && g_debug) {
			double dt = (double)(now - d->t_stat) / 1e9;
			DBG("%s: %.0f frames/s captured, %.0f/s sent, %.1f Mbit/s, %.1f ms per frame to encode, %s", d->name, (double)d->n_in / dt,
			    (double)d->n_out / dt, (double)d->bytes * 8 / dt / 1e6, d->n_out ? d->enc_ms / (double)d->n_out : 0.0,
			    atomic_load(&d->connected) ? "device showing" : "waiting for the app's picture port");
			d->n_in = d->n_out = d->bytes = 0;
			d->enc_ms = 0;
			d->t_stat = now;
		}
	}
out:
	teardown(d, added);
}

struct worker_arg { int slot; char ip[48]; };

static void *worker(void *p) {
	struct worker_arg *a = p;
	struct dev *d = calloc(1, sizeof *d);
	snprintf(d->ip, sizeof d->ip, "%s", a->ip);
	d->ctl = -1;
	run_device(d);
	free(d);
	sleep_ms(2000);   // not at once: a device that refuses must not spin
	pthread_mutex_lock(&g_busy_lock);
	g_busy[a->slot][0] = 0;
	pthread_mutex_unlock(&g_busy_lock);
	atomic_fetch_sub(&g_workers, 1);
	free(a);
	return NULL;
}

static void on_term(int s) { (void)s; atomic_store(&g_run, false); }

int main(int argc, char **argv) {
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--fps") == 0 && i + 1 < argc) {
			g_fps = (uint32_t)atoi(argv[++i]);
		} else if (strcmp(argv[i], "--bitrate") == 0 && i + 1 < argc) {
			char *e;
			double v = strtod(argv[++i], &e);
			g_bitrate = (uint32_t)(v * (*e == 'M' || *e == 'm' ? 1e6 : *e == 'k' || *e == 'K' ? 1e3 : 1));
		} else if (strcmp(argv[i], "--host") == 0 && i + 1 < argc) {
			g_fixed_host = argv[++i];
		} else if (strcmp(argv[i], "--debug") == 0) {
			g_debug = true;
		} else if (strcmp(argv[i], "--list") == 0) {
			char ips[MAX_DEV][48];
			int n = find_devices(ips, MAX_DEV);
			for (int k = 0; k < n; k++) puts(ips[k]);
			return n > 0 ? 0 : 1;
		} else {
			fprintf(stderr, "usage: carbonian-screend [--fps N] [--bitrate 25M] [--host ADDR] [--debug] | --list\n");
			return 2;
		}
	}
	if (g_fps == 0) g_fps = 60;
	signal(SIGPIPE, SIG_IGN);
	struct sigaction sa = {.sa_handler = on_term};
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	LOG("watching the USB tethering interfaces");
	while (atomic_load(&g_run)) {
		char ips[MAX_DEV][48];
		int n = find_devices(ips, MAX_DEV);
		for (int k = 0; k < n; k++) {
			int slot = -1;
			bool known = false;
			pthread_mutex_lock(&g_busy_lock);
			for (int s = 0; s < MAX_DEV; s++) {
				if (strcmp(g_busy[s], ips[k]) == 0) known = true;
				else if (slot < 0 && g_busy[s][0] == 0) slot = s;
			}
			if (!known && slot >= 0) snprintf(g_busy[slot], 48, "%s", ips[k]);
			pthread_mutex_unlock(&g_busy_lock);
			if (known || slot < 0) continue;
			struct worker_arg *a = calloc(1, sizeof *a);
			a->slot = slot;
			snprintf(a->ip, sizeof a->ip, "%s", ips[k]);
			atomic_fetch_add(&g_workers, 1);
			pthread_t th;
			pthread_create(&th, NULL, worker, a);
			pthread_detach(th);
		}
		sleep_ms(1000);
	}
	for (int i = 0; i < 100 && atomic_load(&g_workers) > 0; i++) sleep_ms(100);
	return 0;
}
