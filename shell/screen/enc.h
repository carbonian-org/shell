// Copyright 2026, Carbonian
// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * The encoders of carbonian-screend, one interface. A backend turns a frame of the screen into one access unit of its codec, synchronously, so a frame's
 * header and its unit belong together. The daemon tries the backends in its order (nvenc, v4l2: `encoder auto`) and keeps the first that opens; the codec
 * it makes must be one the device's app decodes (the app lists them in its hello: `codecs=h264,hevc`).
 *
 *   nvenc  NVIDIA's encoder, called directly (nvenc.c; amd64, where ffnvcodec's headers are).
 *   v4l2   a stateful V4L2 memory-to-memory H.264 encoder: the Raspberry Pi's VideoCore (/dev/video11, bcm2835-codec). enc_v4l2.c.
 *
 * A frame is `stride` bytes a row of 4-byte pixels: B, G, R, A in memory when `bgra`, else R, G, B, A (what a Wayland capture gives, or its channels swapped).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct enc;

struct enc_ops {
	const char *name;    // "nvenc", "v4l2"
	const char *codec;   // what it makes, as the devices name it: "h264"
	// NULL (and `why` says why, for the log) when this machine has no such encoder or it refuses
	struct enc *(*create)(uint32_t width, uint32_t height, uint32_t fps, uint32_t bitrate_bps, bool bgra, char *why, size_t why_len);
	// one unit into `out` (at most `cap` bytes), its length; 0 on failure. `idr`: a key frame, with the parameter sets (a new viewer needs one)
	size_t (*encode)(struct enc *e, const uint8_t *px, size_t stride, bool idr, uint32_t frame_id, uint8_t *out, size_t cap);
	void (*destroy)(struct enc *e);
	// whether a picture of this size can be encoded here (NULL: any). Asked before the screen is made, so a device bigger than the encoder gets a
	// smaller screen (its app scales the picture up to its window)
	bool (*fits)(uint32_t width, uint32_t height);
};

#ifdef HAVE_NVENC
extern const struct enc_ops enc_nvenc;
#endif
extern const struct enc_ops enc_v4l2;
