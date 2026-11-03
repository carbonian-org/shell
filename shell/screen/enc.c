// Copyright 2026, Carbonian
// SPDX-License-Identifier: GPL-3.0-or-later
// The NVENC backend: nvenc.c behind the common interface (enc.h).
#ifdef HAVE_NVENC
#include "enc.h"
#include "nvenc.h"

static struct enc *nv_create(uint32_t w, uint32_t h, uint32_t fps, uint32_t bitrate, bool bgra, char *why, size_t why_len) {
	return (struct enc *)phone_nvenc_create(w, h, fps, bitrate, bgra, why, why_len);
}

static size_t nv_encode(struct enc *e, const uint8_t *px, size_t stride, bool idr, uint32_t id, uint8_t *out, size_t cap) {
	return phone_nvenc_encode((struct phone_nvenc *)e, px, stride, idr, id, out, cap);
}

static void nv_destroy(struct enc *e) { phone_nvenc_destroy((struct phone_nvenc *)e); }

const struct enc_ops enc_nvenc = {.name = "nvenc", .codec = "h264", .create = nv_create, .encode = nv_encode, .destroy = nv_destroy};
#endif
