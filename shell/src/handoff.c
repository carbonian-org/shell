// The boot handoff: see handoff.h.
#define _POSIX_C_SOURCE 200809L
#include "handoff.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "palette.h"

#define LOGO "/usr/share/carbonian/boot-logo.ppm"   // one shard, P3 (carbonian-splash's)
#define GAP 8

// The shard is drawn in Carbonian's lilac (hue 266, saturation 0.51); in another palette it takes
// the accent's hue, its saturation scaled by the accent's, its brightness kept: the same crystal,
// lit in the palette's colour.
static void hsv_of(float r, float g, float b, float *h, float *s, float *v) {
	float mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
	float d = mx - mn;
	*v = mx;
	*s = mx > 0 ? d / mx : 0;
	if (d <= 0) { *h = 0; return; }
	if (mx == r) *h = (g - b) / d / 6;
	else if (mx == g) *h = ((b - r) / d + 2) / 6;
	else *h = ((r - g) / d + 4) / 6;
	if (*h < 0) *h += 1;
}

static void rgb_of(float h, float s, float v, float *r, float *g, float *b) {
	float i = (float)(int)(h * 6), f = h * 6 - i, p = v * (1 - s), q = v * (1 - f * s), t = v * (1 - (1 - f) * s);
	switch ((int)i % 6) {
	case 0: *r = v; *g = t; *b = p; break;
	case 1: *r = q; *g = v; *b = p; break;
	case 2: *r = p; *g = v; *b = t; break;
	case 3: *r = p; *g = q; *b = v; break;
	case 4: *r = t; *g = p; *b = v; break;
	default: *r = v; *g = p; *b = q; break;
	}
}

static void recolor_shard(uint8_t *px, int n, unsigned accent) {
	float ah, as, av;
	hsv_of(((accent >> 16) & 0xff) / 255.0f, ((accent >> 8) & 0xff) / 255.0f, (accent & 0xff) / 255.0f, &ah, &as, &av);
	const float lilac_h = 266.0f / 360, lilac_s = 0.514f;
	if ((ah - lilac_h) * (ah - lilac_h) < 0.0001f && (as - lilac_s) * (as - lilac_s) < 0.0004f) return;   // Carbonian's own
	for (int i = 0; i < n; i++) {
		uint8_t *p = px + i * 3;
		float h, s, v, R, G, B;
		hsv_of(p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f, &h, &s, &v);
		if (v <= 0) continue;
		s = s * as / lilac_s;
		if (s > 1) s = 1;
		rgb_of(ah, s, v, &R, &G, &B);
		p[0] = (uint8_t)(R * 255 + 0.5f);
		p[1] = (uint8_t)(G * 255 + 0.5f);
		p[2] = (uint8_t)(B * 255 + 0.5f);
	}
}

bool handoff_pending(void) {
	return access(HANDOFF_MARK, F_OK) == 0 && access(HANDOFF_SEEN, F_OK) != 0;
}

void handoff_mark_seen(void) {
	int fd = open(HANDOFF_SEEN, O_CREAT | O_WRONLY | O_CLOEXEC, 0644);
	if (fd >= 0) close(fd);
}

bool handoff_load(struct handoff *h, int sw, int sh) {
	memset(h, 0, sizeof(*h));
	FILE *f = fopen(LOGO, "r");
	if (f == NULL) return false;
	char magic[3] = {0};
	int lw, lh, max;
	if (fscanf(f, "%2s %d %d %d", magic, &lw, &lh, &max) != 4 || strcmp(magic, "P3") || lw <= 0 || lh <= 0) {
		fclose(f);
		return false;
	}
	uint8_t *logo = malloc((size_t)lw * lh * 3);
	for (int i = 0; i < lw * lh * 3; i++) {
		int v;
		if (fscanf(f, "%d", &v) != 1) { fclose(f); free(logo); return false; }
		logo[i] = (uint8_t)v;
	}
	fclose(f);
	recolor_shard(logo, lw * lh, PAL_ACCENT);

	long n = sysconf(_SC_NPROCESSORS_CONF);
	if (n < 1) n = 1;
	if (n > 64) n = 64;
	h->w = (int)n * (lw + GAP) - GAP;
	h->h = lh;
	h->x = (sw - h->w) / 2;
	h->y = (sh - lh) / 2;
	if (h->x < 0 || h->y < 0) { free(logo); return false; }

	// the shard over the background, as carbonian-splash composes it: a per-channel max
	float bgf[4];
	palette_rgba(PAL_BG, bgf);
	uint8_t bg[3] = {(uint8_t)(bgf[0] * 255 + 0.5f), (uint8_t)(bgf[1] * 255 + 0.5f), (uint8_t)(bgf[2] * 255 + 0.5f)};
	uint32_t bgpx = 0xff000000u | (uint32_t)bg[0] << 16 | (uint32_t)bg[1] << 8 | bg[2];
	h->px = malloc((size_t)h->w * h->h * 4);
	for (int i = 0; i < h->w * h->h; i++) h->px[i] = bgpx;
	for (int s = 0; s < n; s++) {
		for (int y = 0; y < lh; y++) {
			uint32_t *row = h->px + (size_t)y * h->w + s * (lw + GAP);
			for (int x = 0; x < lw; x++) {
				const uint8_t *p = logo + (y * lw + x) * 3;
				uint8_t r = p[0] > bg[0] ? p[0] : bg[0], g = p[1] > bg[1] ? p[1] : bg[1], b = p[2] > bg[2] ? p[2] : bg[2];
				row[x] = 0xff000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | b;
			}
		}
	}
	free(logo);
	return true;
}

void handoff_free(struct handoff *h) {
	free(h->px);
	h->px = NULL;
}
