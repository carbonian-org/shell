// Copyright 2026, Carbonian
// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * The V4L2 backend (enc.h): H.264 from a stateful memory-to-memory encoder, the Raspberry Pi's VideoCore (bcm2835-codec: /dev/video11 on a Pi 2 and 3; the
 * kernel's rpi-7.x tree has it). NOT WRITTEN YET: the Pi session does it (docs/screen.md, "On a Pi"). What it has to do:
 *   - find the encoder: a /dev/video* whose capability is V4L2_CAP_VIDEO_M2M_MPLANE and whose CAPTURE format list has V4L2_PIX_FMT_H264;
 *   - OUTPUT queue (raw frames): the formats it takes (YUV420, NV12 or BGR24 on the Pi; convert from the 4-byte pixels of enc.h, with NEON if it pays),
 *     the size the screen has (rounded up to 16); CAPTURE queue: H264, a unit per buffer, V4L2_CID_MPEG_VIDEO_BITRATE, the profile baseline or main (the
 *     phone's hardware decoder takes both), V4L2_CID_MPEG_VIDEO_H264_I_PERIOD = 2 s, header mode "joined with the first frame" so each IDR carries SPS and PPS;
 *   - encode(): queue one OUTPUT buffer, wait for the CAPTURE buffer (poll), copy the unit out; a forced key frame with V4L2_CID_MPEG_VIDEO_FORCE_KEY_FRAME;
 *   - say why not (no device, no H.264 on it) in `why`: the daemon logs it and goes on to the next backend.
 * Cost to watch on a Cortex-A7: the capture (a copy out of the compositor), the conversion, the encode. Smaller screens (screens.conf, `size`) and 30 frames/s
 * are the way to keep it cheap: screen.conf `fps 30`.
 */
#include "enc.h"

#include <stdio.h>

static struct enc *v4l2_create(uint32_t w, uint32_t h, uint32_t fps, uint32_t bitrate, bool bgra, char *why, size_t why_len) {
	(void)w; (void)h; (void)fps; (void)bitrate; (void)bgra;
	if (why != NULL && why_len > 0) snprintf(why, why_len, "the V4L2 H.264 encoder is not written yet (screen/enc_v4l2.c)");
	return NULL;
}

static size_t v4l2_encode(struct enc *e, const uint8_t *px, size_t stride, bool idr, uint32_t id, uint8_t *out, size_t cap) {
	(void)e; (void)px; (void)stride; (void)idr; (void)id; (void)out; (void)cap;
	return 0;
}

static void v4l2_destroy(struct enc *e) { (void)e; }

const struct enc_ops enc_v4l2 = {.name = "v4l2", .codec = "h264", .create = v4l2_create, .encode = v4l2_encode, .destroy = v4l2_destroy};
