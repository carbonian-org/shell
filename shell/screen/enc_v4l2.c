// Copyright 2026, Carbonian
// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * The V4L2 backend (enc.h): H.264 from a stateful memory-to-memory encoder, the Raspberry Pi's VideoCore (bcm2835-codec, "bcm2835-codec-encode":
 * /dev/video11 on a Pi 2 and 3, in the rpi-6.x and rpi-7.x kernels). Found by what it is, not by its number: a /dev/video* that is
 * V4L2_CAP_VIDEO_M2M_MPLANE and lists H264 on its CAPTURE queue.
 *
 * No conversion on the ARM: the VideoCore takes the 4-byte pixels as they come (OUTPUT formats BGR4 = B,G,R,X and AB24 = R,G,B,A in memory, beside
 * the YUV ones) and converts on its side. What is left on the ARM is one copy of the frame into the encoder's buffer (rows to its stride).
 * Synchronous, as enc.h wants: one OUTPUT buffer queued, then its CAPTURE buffer waited for; the unit is copied out. No B-frames (the VideoCore has none), so
 * one frame in is one access unit out; the parameter sets come joined with the first frame and repeated before every key frame
 * (repeat_sequence_header), so an IDR asked for (FORCE_KEY_FRAME) carries SPS and PPS for a new viewer.
 * Profile main (every phone's hardware decoder takes it), level 4.2 (1080p60), a key frame every 2 s, variable bitrate up to the VideoCore's 25 Mb/s.
 */
#define _GNU_SOURCE   // O_CLOEXEC, struct timeval for videodev2.h under -std=c11
#include "enc.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <unistd.h>

#define N_OUT 2
#define N_CAP 4

struct v4l2_enc {
	int fd;
	uint32_t w, h, bpl;   // the frame's size, the OUTPUT buffer's bytes a row
	struct {
		void *p;
		size_t len;
		bool busy;   // queued, not given back yet
	} out[N_OUT], cap[N_CAP];
};

static int xioctl(int fd, unsigned long req, void *arg) {
	int r;
	do r = ioctl(fd, req, arg);
	while (r < 0 && errno == EINTR);
	return r;
}

static bool lists(int fd, enum v4l2_buf_type type, uint32_t fourcc) {
	for (uint32_t i = 0;; i++) {
		struct v4l2_fmtdesc f = {.index = i, .type = type};
		if (xioctl(fd, VIDIOC_ENUM_FMT, &f) < 0) return false;
		if (f.pixelformat == fourcc) return true;
	}
}

// the first H.264 memory-to-memory encoder, opened; -1 if none
static int find_encoder(char *name, size_t name_len) {
	DIR *dir = opendir("/dev");
	if (dir == NULL) return -1;
	int found = -1;
	char best[32] = "";
	struct dirent *de;
	while ((de = readdir(dir)) != NULL) {
		if (strncmp(de->d_name, "video", 5) != 0) continue;
		// the lowest number wins, so the choice does not depend on the directory's order
		if (best[0] && (strlen(de->d_name) > strlen(best) || (strlen(de->d_name) == strlen(best) && strcmp(de->d_name, best) > 0))) continue;
		char path[300];
		snprintf(path, sizeof path, "/dev/%s", de->d_name);
		int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) continue;
		struct v4l2_capability cap = {0};
		uint32_t caps = 0;
		if (xioctl(fd, VIDIOC_QUERYCAP, &cap) == 0) caps = (cap.capabilities & V4L2_CAP_DEVICE_CAPS) ? cap.device_caps : cap.capabilities;
		if ((caps & V4L2_CAP_VIDEO_M2M_MPLANE) && (caps & V4L2_CAP_STREAMING) && lists(fd, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, V4L2_PIX_FMT_H264)) {
			if (found >= 0) close(found);
			found = fd;
			snprintf(best, sizeof best, "%s", de->d_name);
			snprintf(name, name_len, "/dev/%s (%s)", de->d_name, (const char *)cap.card);
		} else {
			close(fd);
		}
	}
	closedir(dir);
	return found;
}

static void set_ctrl(int fd, uint32_t id, int32_t v) {
	struct v4l2_control c = {.id = id, .value = v};
	xioctl(fd, VIDIOC_S_CTRL, &c);   // a control the driver lacks: its default stays
}

static bool map_bufs(struct v4l2_enc *e, enum v4l2_buf_type type, unsigned n, bool queue) {
	struct v4l2_requestbuffers rb = {.count = n, .type = type, .memory = V4L2_MEMORY_MMAP};
	if (xioctl(e->fd, VIDIOC_REQBUFS, &rb) < 0 || rb.count < n) return false;
	for (unsigned i = 0; i < n; i++) {
		struct v4l2_plane pl = {0};
		struct v4l2_buffer b = {.index = i, .type = type, .memory = V4L2_MEMORY_MMAP, .length = 1, .m.planes = &pl};
		if (xioctl(e->fd, VIDIOC_QUERYBUF, &b) < 0) return false;
		void *p = mmap(NULL, pl.length, PROT_READ | PROT_WRITE, MAP_SHARED, e->fd, pl.m.mem_offset);
		if (p == MAP_FAILED) return false;
		if (type == V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE) e->out[i].p = p, e->out[i].len = pl.length;
		else e->cap[i].p = p, e->cap[i].len = pl.length;
		if (queue) {
			if (xioctl(e->fd, VIDIOC_QBUF, &b) < 0) return false;
			e->cap[i].busy = true;
		}
	}
	return true;
}

static void v4l2_destroy(struct enc *x) {
	struct v4l2_enc *e = (struct v4l2_enc *)x;
	if (e == NULL) return;
	if (e->fd >= 0) {
		int t = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
		xioctl(e->fd, VIDIOC_STREAMOFF, &t);
		t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
		xioctl(e->fd, VIDIOC_STREAMOFF, &t);
	}
	for (int i = 0; i < N_OUT; i++) if (e->out[i].p) munmap(e->out[i].p, e->out[i].len);
	for (int i = 0; i < N_CAP; i++) if (e->cap[i].p) munmap(e->cap[i].p, e->cap[i].len);
	if (e->fd >= 0) close(e->fd);
	free(e);
}

static struct enc *v4l2_create(uint32_t w, uint32_t h, uint32_t fps, uint32_t bitrate, bool bgra, char *why, size_t why_len) {
#define FAIL(...) do { if (why && why_len) snprintf(why, why_len, __VA_ARGS__); v4l2_destroy((struct enc *)e); return NULL; } while (0)
	struct v4l2_enc *e = calloc(1, sizeof *e);
	if (e == NULL) return NULL;
	char name[96] = "";
	e->fd = find_encoder(name, sizeof name);
	if (e->fd < 0) FAIL("no V4L2 memory-to-memory H.264 encoder (/dev/video*)");
	uint32_t in = bgra ? V4L2_PIX_FMT_BGR32 : V4L2_PIX_FMT_RGBA32;
	if (!lists(e->fd, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, in)) FAIL("%s does not take %s pixels", name, bgra ? "BGRX" : "RGBA");

	struct v4l2_format f = {.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE};
	f.fmt.pix_mp.width = w;
	f.fmt.pix_mp.height = h;
	f.fmt.pix_mp.pixelformat = in;
	f.fmt.pix_mp.field = V4L2_FIELD_NONE;
	f.fmt.pix_mp.num_planes = 1;
	if (xioctl(e->fd, VIDIOC_S_FMT, &f) < 0) FAIL("%s: the raw format %ux%u: %s", name, w, h, strerror(errno));
	if (f.fmt.pix_mp.width < w || f.fmt.pix_mp.height < h) FAIL("%s: takes %ux%u at most, not %ux%u", name, f.fmt.pix_mp.width, f.fmt.pix_mp.height, w, h);
	e->w = w, e->h = h, e->bpl = f.fmt.pix_mp.plane_fmt[0].bytesperline;

	memset(&f, 0, sizeof f);
	f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	f.fmt.pix_mp.width = w;
	f.fmt.pix_mp.height = h;
	f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_H264;
	f.fmt.pix_mp.field = V4L2_FIELD_NONE;
	f.fmt.pix_mp.num_planes = 1;
	f.fmt.pix_mp.plane_fmt[0].sizeimage = 1u << 20;   // a unit: a key frame at 25 Mb/s and 1080p fits
	if (xioctl(e->fd, VIDIOC_S_FMT, &f) < 0) FAIL("%s: H.264 out: %s", name, strerror(errno));

	struct v4l2_streamparm sp = {.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE};
	sp.parm.output.timeperframe.numerator = 1;
	sp.parm.output.timeperframe.denominator = fps ? fps : 30;
	xioctl(e->fd, VIDIOC_S_PARM, &sp);   // the rate control's frame rate

	if (bitrate > 25000000) bitrate = 25000000;
	set_ctrl(e->fd, V4L2_CID_MPEG_VIDEO_BITRATE_MODE, V4L2_MPEG_VIDEO_BITRATE_MODE_VBR);
	set_ctrl(e->fd, V4L2_CID_MPEG_VIDEO_BITRATE, (int32_t)bitrate);
	set_ctrl(e->fd, V4L2_CID_MPEG_VIDEO_H264_PROFILE, V4L2_MPEG_VIDEO_H264_PROFILE_MAIN);
	set_ctrl(e->fd, V4L2_CID_MPEG_VIDEO_H264_LEVEL, V4L2_MPEG_VIDEO_H264_LEVEL_4_2);
	set_ctrl(e->fd, V4L2_CID_MPEG_VIDEO_H264_I_PERIOD, (int32_t)(2 * (fps ? fps : 30)));
	set_ctrl(e->fd, V4L2_CID_MPEG_VIDEO_GOP_SIZE, (int32_t)(2 * (fps ? fps : 30)));
	set_ctrl(e->fd, V4L2_CID_MPEG_VIDEO_HEADER_MODE, V4L2_MPEG_VIDEO_HEADER_MODE_JOINED_WITH_1ST_FRAME);
	set_ctrl(e->fd, V4L2_CID_MPEG_VIDEO_REPEAT_SEQ_HEADER, 1);

	if (!map_bufs(e, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, N_OUT, false)) FAIL("%s: the raw buffers: %s", name, strerror(errno));
	if (!map_bufs(e, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, N_CAP, true)) FAIL("%s: the H.264 buffers: %s", name, strerror(errno));
	int t = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
	if (xioctl(e->fd, VIDIOC_STREAMON, &t) < 0) FAIL("%s: start: %s", name, strerror(errno));
	t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	if (xioctl(e->fd, VIDIOC_STREAMON, &t) < 0) FAIL("%s: start: %s", name, strerror(errno));
	if (why && why_len) snprintf(why, why_len, "%s", name);
	return (struct enc *)e;
#undef FAIL
}

// a picture in these bytes: a coded slice NAL (type 1 or 5); bcm2835-codec marks no buffer KEYFRAME or PFRAME, so a header alone is told by its content
static bool has_slice(const uint8_t *p, size_t n) {
	for (size_t i = 0; i + 3 < n; i++)
		if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1) {
			uint8_t t = p[i + 3] & 0x1f;
			if (t == 1 || t == 5) return true;
			i += 2;
		}
	return false;
}

// the raw buffers the encoder is done with become free again
static void reclaim(struct v4l2_enc *e) {
	for (;;) {
		struct v4l2_plane pl = {0};
		struct v4l2_buffer b = {.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, .memory = V4L2_MEMORY_MMAP, .length = 1, .m.planes = &pl};
		if (xioctl(e->fd, VIDIOC_DQBUF, &b) < 0) return;
		if (b.index < N_OUT) e->out[b.index].busy = false;
	}
}

static size_t v4l2_encode(struct enc *x, const uint8_t *px, size_t stride, bool idr, uint32_t id, uint8_t *out, size_t cap) {
	struct v4l2_enc *e = (struct v4l2_enc *)x;
	reclaim(e);
	int slot = -1;
	for (int tries = 0; slot < 0 && tries < 100; tries++) {
		for (int i = 0; i < N_OUT && slot < 0; i++) if (!e->out[i].busy) slot = i;
		if (slot < 0) {
			struct pollfd p = {.fd = e->fd, .events = POLLOUT};
			poll(&p, 1, 10);
			reclaim(e);
		}
	}
	if (slot < 0) return 0;

	// the one copy on the ARM: the frame's rows into the encoder's buffer, at its stride
	uint8_t *dst = e->out[slot].p;
	size_t row = (size_t)e->w * 4;
	if (stride == e->bpl && row == stride) memcpy(dst, px, row * e->h);
	else for (uint32_t y = 0; y < e->h; y++) memcpy(dst + (size_t)y * e->bpl, px + (size_t)y * stride, row);

	if (idr) set_ctrl(e->fd, V4L2_CID_MPEG_VIDEO_FORCE_KEY_FRAME, 1);
	struct v4l2_plane pl = {.bytesused = (uint32_t)e->out[slot].len};
	struct v4l2_buffer b = {.index = (uint32_t)slot, .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, .memory = V4L2_MEMORY_MMAP, .length = 1, .m.planes = &pl};
	b.timestamp.tv_sec = id / 1000000u;
	b.timestamp.tv_usec = id % 1000000u;
	if (xioctl(e->fd, VIDIOC_QBUF, &b) < 0) return 0;
	e->out[slot].busy = true;

	// its unit: a buffer with a picture in it (a header alone, if the encoder gives one apart, is kept and joined to it)
	size_t n = 0;
	for (int waited = 0; waited < 1000;) {
		struct v4l2_plane cp = {0};
		struct v4l2_buffer c = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, .memory = V4L2_MEMORY_MMAP, .length = 1, .m.planes = &cp};
		if (xioctl(e->fd, VIDIOC_DQBUF, &c) < 0) {
			if (errno != EAGAIN) return 0;
			struct pollfd p = {.fd = e->fd, .events = POLLIN};
			poll(&p, 1, 20);
			waited += 20;
			continue;
		}
		size_t len = cp.bytesused > cp.data_offset ? cp.bytesused - cp.data_offset : 0;
		bool frame = c.flags & (V4L2_BUF_FLAG_KEYFRAME | V4L2_BUF_FLAG_PFRAME | V4L2_BUF_FLAG_BFRAME);
		if (c.index < N_CAP && n + len <= cap) {
			const uint8_t *u = (const uint8_t *)e->cap[c.index].p + cp.data_offset;
			frame = frame || has_slice(u, len);
			memcpy(out + n, u, len);
			n += len;
		}
		xioctl(e->fd, VIDIOC_QBUF, &c);   // back to the encoder
		if (frame || (c.flags & V4L2_BUF_FLAG_ERROR)) break;
	}
	reclaim(e);
	return n;
}

// The driver's own limit (it clamps a format it cannot take) and a pixel budget: the Pi 2's VideoCore with gpu_mem=32 will not start streaming at 1080p
// (bcm2835_codec_start_streaming: Failed enabling i/p port) and keeps 30 frames/s only up to about 720p (docs/screen.md, "On a Pi").
#define V4L2_MAX_PIXELS (1280u * 720u)
static bool v4l2_fits(uint32_t w, uint32_t h) {
	if ((uint64_t)w * h > V4L2_MAX_PIXELS) return false;
	char name[96];
	int fd = find_encoder(name, sizeof name);
	if (fd < 0) return true;   // no encoder: create says so, with the reason
	struct v4l2_format f = {.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE};
	f.fmt.pix_mp.width = w;
	f.fmt.pix_mp.height = h;
	f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_RGBA32;
	f.fmt.pix_mp.field = V4L2_FIELD_NONE;
	f.fmt.pix_mp.num_planes = 1;
	bool ok = xioctl(fd, VIDIOC_TRY_FMT, &f) == 0 && f.fmt.pix_mp.width >= w && f.fmt.pix_mp.height >= h;
	close(fd);
	return ok;
}

const struct enc_ops enc_v4l2 = {.name = "v4l2", .codec = "h264", .create = v4l2_create, .encode = v4l2_encode, .destroy = v4l2_destroy, .fits = v4l2_fits};
