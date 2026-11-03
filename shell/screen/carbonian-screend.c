// Copyright 2026, Carbonian
// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * carbonian-screend: phones and tablets on a USB cable as more screens (docs/screen.md).
 *
 *   carbonian-screend [--fps 60] [--bitrate 25M] [--host ADDR] [--usb on|off] [--tether] [--cursor on|off] [--debug]
 *   carbonian-screend --list
 *
 * Two ways to a device. The USB accessory (Android Open Accessory; no adb, no tethering, no network): an Android phone or tablet on the cable is switched
 * into accessory mode, the app on it opens the accessory, and one stream of frames (1 byte of channel, 4 of length, the payload: channel 0 the control lines
 * both ways, channel 1 the picture) goes over its two bulk endpoints. Or the network, for development: the USB tethering interfaces (rndis_host, cdc_ncm,
 * cdc_ether), the device being the neighbour of its interface, with the app listening on 7711 (control and touch) and 7710 (picture). For each one, a worker:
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
#include "enc.h"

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
#ifdef HAVE_LIBUSB
#include <libusb-1.0/libusb.h>
#endif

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
static bool g_cursor = true;   // the pointer is drawn into the picture (without it the mouse vanishes on the extra screen); cursor off in screen.conf, or --cursor off
static bool g_tether;          // the network way (USB tethering): for development, off unless `tether on` / --tether
static const char *g_encoder = "auto";   // screen.conf `encoder auto|nvenc|v4l2`
static bool g_usb = true;      // --usb off / usb off in screen.conf: the accessory is not looked for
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

static int usb_scan(char keys[][48], int max);

static int find_devices(char ips[][48], int max) {
	if (g_fixed_host != NULL) {
		snprintf(ips[0], 48, "%s", g_fixed_host);
		return 1;
	}
	static const char *sh =
	    "for d in /sys/class/net/*; do case $(basename -- \"$(readlink $d/device/driver 2>/dev/null || echo none)\") in "
	    "rndis_host|cdc_ncm|cdc_ether) ip -4 neigh show dev $(basename $d) 2>/dev/null | "
	    "awk '$NF!=\"FAILED\" && $NF!=\"INCOMPLETE\" {print $1; exit}';; esac; done";
	int n = 0;
	FILE *f = g_tether ? popen(sh, "r") : NULL;
	if (f == NULL) {
		if (g_usb) n += usb_scan(ips + n, max - n);
		return n;
	}
	char line[80];
	while (n < max && fgets(line, sizeof line, f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (line[0]) snprintf(ips[n++], 48, "%s", line);
	}
	pclose(f);
	if (g_usb) n += usb_scan(ips + n, max - n);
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
	char usb_key[48];               // non-empty: the device is on the USB accessory (its bus and port path)
	char id[64], model[64], name[48];
	int w, h;                       // the device's window
	int ctl;                        // where control lines are read from: the socket, or the pipe the accessory's reader feeds
#ifdef HAVE_LIBUSB
	libusb_device_handle *uh;
	int ep_in, ep_out, iface;
	int pipe_w;
	pthread_t rx_th;
	bool rx_started;
	atomic_bool rx_stop, usb_gone;
	pthread_mutex_t usb_lock;
#endif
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
	struct enc *enc;
	const struct enc_ops *ops;      // the backend that opened it (enc.h)
	char app_codecs[64];            // what the app decodes, from its hello ("h264" when it says nothing)
	uint32_t id_n;
	uint8_t *au;
	size_t au_cap;
	uint64_t n_in, n_out, bytes, n_touch;
	double enc_ms;
	int64_t t_stat;
};


// ---- the USB accessory ----
#ifdef HAVE_LIBUSB
static libusb_context *g_usbctx;

// Android makers' vendor ids: a phone in "charging only" shows no adb or MTP interface, and is still a candidate
static const uint16_t android_vendors[] = {0x04e8, 0x18d1, 0x22b8, 0x2717, 0x12d1, 0x0bb4, 0x1004, 0x0fce, 0x2a70, 0x22d9, 0x2d95, 0x05c6, 0x0e8d, 0x19d2, 0x0489, 0x1949};

static bool is_accessory_id(const struct libusb_device_descriptor *d) { return d->idVendor == 0x18d1 && (d->idProduct & 0xfff0) == 0x2d00; }

static bool phone_like(libusb_device *dev, const struct libusb_device_descriptor *d) {
	if (is_accessory_id(d)) return true;
	if (d->bDeviceClass == LIBUSB_CLASS_HUB) return false;
	for (size_t i = 0; i < sizeof android_vendors / sizeof *android_vendors; i++) if (d->idVendor == android_vendors[i]) return true;
	struct libusb_config_descriptor *cfg;
	bool phone = false;
	if (libusb_get_active_config_descriptor(dev, &cfg) == 0) {
		for (int i = 0; i < cfg->bNumInterfaces && !phone; i++) {
			const struct libusb_interface_descriptor *id = &cfg->interface[i].altsetting[0];
			phone = (id->bInterfaceClass == 0xff && id->bInterfaceSubClass == 0x42) || id->bInterfaceClass == LIBUSB_CLASS_IMAGE;   // adb, MTP/PTP
		}
		libusb_free_config_descriptor(cfg);
	}
	return phone;
}

// "usb:BUS-PORT.PORT": where the device is plugged in; it stays the same when the device comes back as an accessory
static void usb_key_of(libusb_device *dev, char *out, size_t n) {
	uint8_t ports[8];
	int np = libusb_get_port_numbers(dev, ports, sizeof ports);
	int k = snprintf(out, n, "usb:%d-", libusb_get_bus_number(dev));
	for (int i = 0; i < np && k < (int)n - 4; i++) k += snprintf(out + k, n - (size_t)k, i ? ".%d" : "%d", ports[i]);
}

static int usb_scan(char keys[][48], int max) {
	if (g_usbctx == NULL) {
		if (libusb_init(&g_usbctx) != 0) { g_usbctx = NULL; return 0; }
	}
	libusb_device **list;
	ssize_t n = libusb_get_device_list(g_usbctx, &list);
	int out = 0;
	for (ssize_t i = 0; i < n && out < max; i++) {
		struct libusb_device_descriptor d;
		if (libusb_get_device_descriptor(list[i], &d) != 0 || !phone_like(list[i], &d)) continue;
		usb_key_of(list[i], keys[out++], 48);
	}
	libusb_free_device_list(list, 1);
	return out;
}

static libusb_device_handle *usb_open_key(const char *key, bool accessory) {
	libusb_device **list;
	ssize_t n = libusb_get_device_list(g_usbctx, &list);
	libusb_device_handle *h = NULL;
	for (ssize_t i = 0; i < n && h == NULL; i++) {
		struct libusb_device_descriptor d;
		char k[48];
		if (libusb_get_device_descriptor(list[i], &d) != 0 || is_accessory_id(&d) != accessory) continue;
		usb_key_of(list[i], k, sizeof k);
		if (strcmp(k, key) != 0) continue;
		if (libusb_open(list[i], &h) != 0) h = NULL;
	}
	libusb_free_device_list(list, 1);
	return h;
}

static bool usb_switch(libusb_device_handle *h) {
	uint8_t v[2] = {0};
	if (libusb_control_transfer(h, 0xC0, 51, 0, 0, v, 2, 1000) != 2 || (v[0] | (v[1] << 8)) < 1) return false;
	const char *s[] = {"Carbonian", "Screen", "Carbonian Screen", "1", "https://carbonian.org", "0001"};
	for (int i = 0; i < 6; i++) {
		if (libusb_control_transfer(h, 0x40, 52, 0, (uint16_t)i, (unsigned char *)s[i], (uint16_t)(strlen(s[i]) + 1), 1000) < 0) return false;
	}
	return libusb_control_transfer(h, 0x40, 53, 0, 0, NULL, 0, 1000) >= 0;
}

// One frame, in one piece: [channel][length u32 BE][payload]
static bool usb_frame(struct dev *d, uint8_t ch, const uint8_t *p, size_t n) {
	uint8_t *m = malloc(5 + n);
	if (m == NULL) return false;
	m[0] = ch;
	uint32_t be = __builtin_bswap32((uint32_t)n);
	memcpy(m + 1, &be, 4);
	memcpy(m + 5, p, n);
	pthread_mutex_lock(&d->usb_lock);
	size_t off = 0;
	bool ok = !atomic_load(&d->usb_gone);
	while (ok && off < 5 + n) {
		int sent = 0;
		int r = libusb_bulk_transfer(d->uh, (unsigned char)d->ep_out, m + off, (int)(5 + n - off), &sent, 3000);
		off += (size_t)sent;
		if (r != 0 && r != LIBUSB_ERROR_TIMEOUT) ok = false;
		if (r == LIBUSB_ERROR_TIMEOUT && sent == 0) ok = false;   // a phone that takes nothing for 3 s is gone
	}
	if (!ok) atomic_store(&d->usb_gone, true);
	pthread_mutex_unlock(&d->usb_lock);
	free(m);
	return ok;
}

// The reader: frames from the phone; channel 0 (the control lines and the touches) goes into a pipe the worker polls like a socket
static void *usb_rx(void *arg) {
	struct dev *d = arg;
	size_t cap = 1 << 20, have = 0;
	uint8_t *acc = malloc(cap), *rb = malloc(65536);
	while (acc && rb && !atomic_load(&d->rx_stop)) {
		int got = 0;
		int r = libusb_bulk_transfer(d->uh, (unsigned char)d->ep_in, rb, 65536, &got, 1000);
		if (r != 0 && r != LIBUSB_ERROR_TIMEOUT) break;
		if (got > 0) {
			if (have + (size_t)got > cap) have = 0;   // a frame the phone never completes: start over
			memcpy(acc + have, rb, (size_t)got);
			have += (size_t)got;
			size_t pos = 0;
			while (have - pos >= 5) {
				uint32_t be;
				memcpy(&be, acc + pos + 1, 4);
				size_t len = __builtin_bswap32(be);
				if (len > cap) { have = pos = 0; break; }
				if (have - pos < 5 + len) break;
				if (acc[pos] == 0 && len > 0) {
					ssize_t w = write(d->pipe_w, acc + pos + 5, len);
					(void)w;
				}
				pos += 5 + len;
			}
			if (pos > 0) {
				memmove(acc, acc + pos, have - pos);
				have -= pos;
			}
		}
	}
	atomic_store(&d->usb_gone, true);
	close(d->pipe_w);   // the worker sees the pipe end: the device left
	d->pipe_w = -1;
	free(acc);
	free(rb);
	return NULL;
}

// Switch into accessory mode if it is not yet, find the bulk endpoints, start the reader. d->ctl becomes the pipe the control lines come from.
static bool usb_start(struct dev *d) {
	if (g_usbctx == NULL && libusb_init(&g_usbctx) != 0) return false;
	libusb_device_handle *h = usb_open_key(d->usb_key, true);
	if (h == NULL) {
		h = usb_open_key(d->usb_key, false);
		if (h == NULL) { LOG("%s: cannot open the device (a udev rule: 70-carbonian-screen.rules)", d->usb_key); return false; }
		bool ok = usb_switch(h);
		libusb_close(h);
		h = NULL;
		if (!ok) { DBG("%s: no Android Open Accessory here", d->usb_key); return false; }
		for (int i = 0; i < 60 && h == NULL; i++) {
			sleep_ms(200);
			h = usb_open_key(d->usb_key, true);
		}
		if (h == NULL) { LOG("%s: the device did not come back as an accessory", d->usb_key); return false; }
	}
	libusb_device *dev = libusb_get_device(h);
	struct libusb_config_descriptor *cfg;
	if (libusb_get_active_config_descriptor(dev, &cfg) != 0) { libusb_close(h); return false; }
	d->iface = -1;
	for (int i = 0; i < cfg->bNumInterfaces && d->iface < 0; i++) {
		const struct libusb_interface_descriptor *id = &cfg->interface[i].altsetting[0];
		int in = 0, out = 0;
		for (int e = 0; e < id->bNumEndpoints; e++) {
			const struct libusb_endpoint_descriptor *ed = &id->endpoint[e];
			if ((ed->bmAttributes & 3) != LIBUSB_TRANSFER_TYPE_BULK) continue;
			if (ed->bEndpointAddress & 0x80) in = ed->bEndpointAddress; else out = ed->bEndpointAddress;
		}
		if (in && out && id->bInterfaceSubClass != 0x42) { d->iface = i; d->ep_in = in; d->ep_out = out; }   // not adb's bulk pair
	}
	libusb_free_config_descriptor(cfg);
	libusb_set_auto_detach_kernel_driver(h, 1);
	if (d->iface < 0 || libusb_claim_interface(h, d->iface) != 0) { LOG("%s: no bulk interface to claim", d->usb_key); libusb_close(h); return false; }
	int p[2];
	if (pipe2(p, O_CLOEXEC) != 0) { libusb_close(h); return false; }
	d->uh = h;
	d->ctl = p[0];
	d->pipe_w = p[1];
	pthread_mutex_init(&d->usb_lock, NULL);
	atomic_store(&d->usb_gone, false);
	atomic_store(&d->rx_stop, false);
	pthread_create(&d->rx_th, NULL, usb_rx, d);
	d->rx_started = true;
	DBG("%s: accessory open (in 0x%02x, out 0x%02x)", d->usb_key, d->ep_in, d->ep_out);
	return true;
}

static void usb_stop(struct dev *d) {
	atomic_store(&d->rx_stop, true);
	if (d->rx_started) pthread_join(d->rx_th, NULL);
	if (d->uh) {
		libusb_release_interface(d->uh, d->iface);
		libusb_close(d->uh);
	}
}
#else
static int usb_scan(char keys[][48], int max) { (void)keys; (void)max; return 0; }
#endif

static bool link_ctl_send(struct dev *d, const char *s) {
	size_t n = strlen(s);
#ifdef HAVE_LIBUSB
	if (d->usb_key[0]) return usb_frame(d, 0, (const uint8_t *)s, n);
#endif
	return send(d->ctl, s, n, MSG_NOSIGNAL) == (ssize_t)n;
}

static void *sender(void *arg) {
	struct dev *d = arg;
	uint8_t *buf = NULL;
	size_t cap = 0;
	bool usb = d->usb_key[0] != 0;
	if (usb) {   // the accessory is the connection: the first picture is a key frame
		atomic_store(&d->need_idr, true);
		atomic_store(&d->connected, true);
	}
	while (!atomic_load(&d->stop)) {
		int fd = atomic_load(&d->vfd);
		if (fd < 0 && !usb) {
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
		until.tv_sec += usb ? 3600 : 1;   // a picture or a stop wakes it; the network way looks again for its connection every second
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
#ifdef HAVE_LIBUSB
		if (usb) {   // the message, its own length first, as one frame of channel 1
			if (usb_frame(d, 1, buf, n)) off = n;
		} else
#endif
		while (off < n) {
			ssize_t w = send(fd, buf + off, n - off, MSG_NOSIGNAL);
			if (w <= 0) break;
			off += (size_t)w;
		}
		if (off < n && usb) {
			DBG("%s: the accessory left", d->name);
			atomic_store(&d->connected, false);
			break;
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
	// (in turn they were the sum, capture + encode: 15 frames/s at 1280x720 on a Pi 2, where each is about 25 ms)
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

// ---- the control connection ----

static bool ctl_send(struct dev *d, const char *s) { return link_ctl_send(d, s); }

// one line from the control socket (with the timeout set on it)
static bool ctl_line(struct dev *d, char *line, size_t n) {
	size_t got = 0;
	while (got + 1 < n) {
		char c;
		struct pollfd pf = {d->ctl, POLLIN, 0};
		if (poll(&pf, 1, 3000) <= 0) return false;
		ssize_t r = read(d->ctl, &c, 1);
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
	snprintf(d->app_codecs, sizeof d->app_codecs, "h264");   // an app that does not say decodes H.264
	for (int i = 6; i < n; i++) if (strncmp(tok[i], "codecs=", 7) == 0) snprintf(d->app_codecs, sizeof d->app_codecs, "%s", tok[i] + 7);
	return sscanf(tok[3], "%dx%d", &d->w, &d->h) == 2 && d->w >= 64 && d->h >= 64 && word_ok(d->id);
}

// ---- one worker per device ----

static pthread_mutex_t g_wake_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_wake = PTHREAD_COND_INITIALIZER;
static bool g_wake_flag;

static void wake_main(void) {
	pthread_mutex_lock(&g_wake_lock);
	g_wake_flag = true;
	pthread_cond_signal(&g_wake);
	pthread_mutex_unlock(&g_wake_lock);
}

static atomic_int g_workers;
// a device the daemon has taken up: while its worker runs, and after it a wait that grows with every failure (a phone that does not run the app
// must not be asked every few seconds)
struct slot {
	char key[48];
	bool running;
	int fails;
	int64_t not_before;
};
static struct slot g_slots[MAX_DEV];
static pthread_mutex_t g_busy_lock = PTHREAD_MUTEX_INITIALIZER;

static void teardown(struct dev *d, bool added) {
#ifdef HAVE_LIBUSB
	if (d->usb_key[0] && d->uh && !atomic_load(&d->usb_gone)) {   // the app stops sending touches and waits for the next time
		usb_frame(d, 0, (const uint8_t *)"touch off\nquit\n", 15);
	}
#endif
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
	if (d->enc) d->ops->destroy(d->enc);
#ifdef HAVE_LIBUSB
	if (d->usb_key[0]) usb_stop(d);
#endif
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

static bool run_device(struct dev *d) {
	bool added = false, served = false;
	char line[256];
	d->ctl = -1;
	d->last = -1;
	atomic_init(&d->vfd, -1);
	pthread_mutex_init(&d->lock, NULL);
	pthread_cond_init(&d->cond, NULL);
#ifdef HAVE_LIBUSB
	if (d->usb_key[0]) {
		if (!usb_start(d)) goto out;
	} else
#endif
	d->ctl = tcp_connect(d->ip, PORT_CTL, 2);
	if (d->ctl < 0) goto out;
	bool hello = ctl_send(d, "hello\n");
	for (int tries = 0; hello && tries < 40; tries++) {   // lines of a former session may still be in the stream: the answer starts with "hello "
		hello = ctl_line(d, line, sizeof line);
		if (hello && strncmp(line, "hello ", 6) == 0) break;
		if (tries == 39) hello = false;
	}
	if (!hello || !parse_hello(d, line)) {
		DBG("%s: no hello (%s)", d->usb_key[0] ? d->usb_key : d->ip, line);
		goto out;
	}
	// the screen
	char size[32], reply[200];
	snprintf(size, sizeof size, "%dx%d", d->w, d->h);
	char *argv[] = {"carbonian-ctl", "screen", "add", d->id, size, "replace", NULL};
	if (!ctl_run(argv, reply, sizeof reply)) {
		LOG("%s: screen add refused: %s", d->id, reply);
		sleep_ms(3000);
		goto out;
	}
	added = true;
	if (sscanf(reply, "ok added %47s", d->name) != 1 || !word_ok(d->name)) snprintf(d->name, sizeof d->name, "%s", d->id);
	LOG("%s (%s): %s, screen %s %s", d->usb_key[0] ? d->usb_key : d->ip, d->model, d->id, d->name, size);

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
	static const struct enc_ops *const backends[] = {
#ifdef HAVE_NVENC
		&enc_nvenc,
#endif
		&enc_v4l2,
	};
	for (size_t b = 0; b < sizeof backends / sizeof *backends && d->enc == NULL; b++) {
		const struct enc_ops *o = backends[b];
		if (strcmp(g_encoder, "auto") != 0 && strcmp(g_encoder, o->name) != 0) continue;
		if (strstr(d->app_codecs, o->codec) == NULL) {   // a codec the app does not decode: not this one
			DBG("%s: %s makes %s, the app decodes %s", d->name, o->name, o->codec, d->app_codecs);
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
	snprintf(line, sizeof line, "codec %s\n", d->ops->codec);
	ctl_send(d, line);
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
	served = true;
	while (atomic_load(&g_run) && !d->stopped) {
		while (wl_display_prepare_read(d->dpy) != 0) wl_display_dispatch_pending(d->dpy);
		wl_display_flush(d->dpy);
		struct pollfd pf[2] = {{wl_display_get_fd(d->dpy), POLLIN, 0}, {d->ctl, POLLIN, 0}};
		int r = poll(pf, 2, d->usb_key[0] ? 1000 : 250);
		if (r > 0 && (pf[0].revents & POLLIN)) wl_display_read_events(d->dpy);
		else wl_display_cancel_read(d->dpy);
		if (wl_display_dispatch_pending(d->dpy) < 0) break;
		if (r > 0 && (pf[1].revents & (POLLIN | POLLHUP | POLLERR))) {
			ssize_t k = read(d->ctl, acc + acc_n, sizeof acc - 1 - acc_n);
			if (k == 0 || (k < 0 && errno != EAGAIN && errno != EINTR)) {   // the socket closed, or the accessory's reader is gone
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
			DBG("%s: %.0f frames/s captured, %.0f/s sent, %.1f Mbit/s, %.1f ms per frame to encode, %llu touch events so far, %s", d->name, (double)d->n_in / dt,
			    (double)d->n_out / dt, (double)d->bytes * 8 / dt / 1e6, d->n_out ? d->enc_ms / (double)d->n_out : 0.0, (unsigned long long)d->n_touch,
			    atomic_load(&d->connected) ? "device showing" : "waiting for the app's picture port");
			d->n_in = d->n_out = d->bytes = 0;
			d->enc_ms = 0;
			d->t_stat = now;
		}
	}
out:
	teardown(d, added);
	return served;
}

struct worker_arg { int slot; char ip[48]; };

static void *worker(void *p) {
	struct worker_arg *a = p;
	struct dev *d = calloc(1, sizeof *d);
	if (strncmp(a->ip, "usb:", 4) == 0) snprintf(d->usb_key, sizeof d->usb_key, "%s", a->ip);
	else snprintf(d->ip, sizeof d->ip, "%s", a->ip);
	d->ctl = -1;
	int64_t t0 = now_ns();
	bool served = run_device(d);
	free(d);
	pthread_mutex_lock(&g_busy_lock);
	struct slot *sl = &g_slots[a->slot];
	// a session that lasted is a success, whatever ended it; one that never began, or ended at once, makes the next try wait longer
	if (served && now_ns() - t0 > 10000000000LL) sl->fails = 0; else if (sl->fails < 6) sl->fails++;
	int64_t wait = (2000000000LL << sl->fails) < 120000000000LL ? (2000000000LL << sl->fails) : 120000000000LL;
	sl->not_before = now_ns() + wait;
	sl->running = false;
	pthread_mutex_unlock(&g_busy_lock);
	atomic_fetch_sub(&g_workers, 1);
	free(a);
	wake_main();
	return NULL;
}

#ifdef HAVE_LIBUSB
// the bus tells when a device comes or goes: nobody has to look
static int LIBUSB_CALL on_hotplug(libusb_context *ctx, libusb_device *dev, libusb_hotplug_event ev, void *user) {
	(void)ctx; (void)dev; (void)ev; (void)user;
	wake_main();
	return 0;
}

static void *usb_events(void *arg) {
	(void)arg;
	while (atomic_load(&g_run)) libusb_handle_events(g_usbctx);
	return NULL;
}
#endif

// SIGTERM and SIGINT are taken by a thread of their own (a handler may not signal a condition): it ends the loop and wakes the main one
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
		if (strcmp(k, "usb") == 0) g_usb = strcmp(v, "off") != 0;
		else if (strcmp(k, "encoder") == 0) g_encoder = strcmp(v, "nvenc") == 0 ? "nvenc" : strcmp(v, "v4l2") == 0 ? "v4l2" : "auto";
		else if (strcmp(k, "tether") == 0) g_tether = strcmp(v, "on") == 0;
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
		} else if (strcmp(argv[i], "--host") == 0 && i + 1 < argc) {
			g_fixed_host = argv[++i];
			g_usb = false;
			g_tether = true;
		} else if (strcmp(argv[i], "--usb") == 0 && i + 1 < argc) {
			g_usb = strcmp(argv[++i], "off") != 0;
		} else if (strcmp(argv[i], "--tether") == 0) {
			g_tether = true;
		} else if (strcmp(argv[i], "--cursor") == 0) {
			g_cursor = i + 1 >= argc || strcmp(argv[i + 1], "off") != 0;
			if (i + 1 < argc && (strcmp(argv[i + 1], "off") == 0 || strcmp(argv[i + 1], "on") == 0)) i++;
		} else if (strcmp(argv[i], "--debug") == 0) {
			g_debug = true;
		} else if (strcmp(argv[i], "--list") == 0) {
			char ips[MAX_DEV][48];
			int n = find_devices(ips, MAX_DEV);
			for (int k = 0; k < n; k++) puts(ips[k]);
			return n > 0 ? 0 : 1;
		} else {
			fprintf(stderr, "usage: carbonian-screend [--fps N] [--bitrate 25M] [--host ADDR] [--usb on|off] [--tether] [--cursor on|off] [--debug] | --list\n");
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
	pthread_t sigth;
	pthread_create(&sigth, NULL, signals, &sigs);
	pthread_detach(sigth);
	LOG("watching for devices%s", g_tether ? " (USB accessories and tethering)" : " (USB accessories)");
	pthread_t evth;
	bool have_events = false;
#ifdef HAVE_LIBUSB
	if (g_usb && libusb_init(&g_usbctx) == 0) {
		if (libusb_has_capability(LIBUSB_CAP_HAS_HOTPLUG)) {
			libusb_hotplug_register_callback(g_usbctx, LIBUSB_HOTPLUG_EVENT_DEVICE_ARRIVED | LIBUSB_HOTPLUG_EVENT_DEVICE_LEFT, LIBUSB_HOTPLUG_NO_FLAGS,
			                                 LIBUSB_HOTPLUG_MATCH_ANY, LIBUSB_HOTPLUG_MATCH_ANY, LIBUSB_HOTPLUG_MATCH_ANY, on_hotplug, NULL, NULL);
			have_events = pthread_create(&evth, NULL, usb_events, NULL) == 0;
		}
	}
#endif
	while (atomic_load(&g_run)) {
		char keys[MAX_DEV][48];
		int n = find_devices(keys, MAX_DEV);
		int64_t now = now_ns(), next = now + 60000000000LL;   // asleep for a minute at most, or until the bus or a worker speaks
		pthread_mutex_lock(&g_busy_lock);
		for (int s2 = 0; s2 < MAX_DEV; s2++) {   // a device that is gone is forgotten
			bool still = false;
			for (int k = 0; k < n; k++) if (strcmp(g_slots[s2].key, keys[k]) == 0) still = true;
			if (!g_slots[s2].running && g_slots[s2].key[0] && !still) memset(&g_slots[s2], 0, sizeof g_slots[s2]);
		}
		for (int k = 0; k < n; k++) {
			int slot = -1;
			for (int s2 = 0; s2 < MAX_DEV; s2++) {
				if (strcmp(g_slots[s2].key, keys[k]) == 0) { slot = s2; break; }
				if (slot < 0 && g_slots[s2].key[0] == 0) slot = s2;
			}
			if (slot < 0 || g_slots[slot].running) continue;
			if (g_slots[slot].key[0] && g_slots[slot].not_before > now) {
				if (g_slots[slot].not_before < next) next = g_slots[slot].not_before;
				continue;
			}
			snprintf(g_slots[slot].key, 48, "%s", keys[k]);
			g_slots[slot].running = true;
			struct worker_arg *a = calloc(1, sizeof *a);
			a->slot = slot;
			snprintf(a->ip, sizeof a->ip, "%s", keys[k]);
			atomic_fetch_add(&g_workers, 1);
			pthread_t th;
			pthread_create(&th, NULL, worker, a);
			pthread_detach(th);
		}
		pthread_mutex_unlock(&g_busy_lock);
		pthread_mutex_lock(&g_wake_lock);
		if (!g_wake_flag && atomic_load(&g_run)) {
			struct timespec until;
			clock_gettime(CLOCK_REALTIME, &until);
			int64_t ms = (next - now) / 1000000;
			if (g_tether) ms = ms < 1000 ? ms : 1000;   // the network way has no bus to tell: a look each second, for development only
			until.tv_sec += ms / 1000;
			until.tv_nsec += (ms % 1000) * 1000000L;
			if (until.tv_nsec >= 1000000000L) { until.tv_sec++; until.tv_nsec -= 1000000000L; }
			pthread_cond_timedwait(&g_wake, &g_wake_lock, &until);
		}
		g_wake_flag = false;
		pthread_mutex_unlock(&g_wake_lock);
	}
	for (int i = 0; i < 100 && atomic_load(&g_workers) > 0; i++) sleep_ms(100);
#ifdef HAVE_LIBUSB
	if (have_events) {
		libusb_interrupt_event_handler(g_usbctx);
		pthread_join(evth, NULL);
	}
#endif
	return 0;
}
