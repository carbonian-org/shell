// The wallpaper. The images are greyscale (P5 PGM, /usr/share/carbonian/wallpapers/NAME.pgm):
// they carry lightness only, and the palette gives them colour, through a ramp built from its own
// tones (idle background, surface, surface 2, line). A new palette is a new ramp over the
// same file. Nothing is drawn per frame: the coloured picture is one buffer the scene scales.
//
// wallpaper.conf (/etc/carbonian, then ~/.config/carbonian, which wins), "key value" per line:
//   image hexes      the pattern; "none" shows the plain background
#include "wallpaper.h"

#include <pixman.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "canvas.h"
#include "palette.h"

#define DIR "/usr/share/carbonian/wallpapers/"

static struct wlr_buffer *kept;     // holds one lock of its own
static uint32_t kept_sig;

// a machine under 3 GiB (a Pi 2) does not keep the picture while the overview is closed
static bool small_machine(void) {
	static int small = -1;
	if (small >= 0) return small;
	small = 0;
	FILE *f = fopen("/proc/meminfo", "r");
	if (f != NULL) {
		char line[128];
		long kb = 0;
		while (fgets(line, sizeof line, f)) {
			if (sscanf(line, "MemTotal: %ld kB", &kb) == 1) break;
		}
		fclose(f);
		small = kb > 0 && kb < 3L * 1024 * 1024;
	}
	return small;
}

static void read_name(char *name, size_t size) {
	snprintf(name, size, "hexes");
	char user[512] = "";
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && xdg[0]) snprintf(user, sizeof user, "%s/carbonian/wallpaper.conf", xdg);
	else if (home) snprintf(user, sizeof user, "%s/.config/carbonian/wallpaper.conf", home);
	const char *files[] = {"/etc/carbonian/wallpaper.conf", user};   // the user's last: it wins
	for (int i = 0; i < 2; i++) {
		FILE *f = files[i][0] ? fopen(files[i], "r") : NULL;
		if (f == NULL) continue;
		char line[256], key[64], val[96];
		while (fgets(line, sizeof line, f)) {
			if (line[0] == '#' || sscanf(line, "%63s %95s", key, val) != 2) continue;
			if (strcmp(key, "image") == 0) snprintf(name, size, "%s", val);
		}
		fclose(f);
	}
}

static uint32_t mix(uint32_t a, uint32_t b, int t, int of) {   // a to b, t of `of`
	uint32_t out = 0;
	for (int s = 16; s >= 0; s -= 8) {
		int x = (a >> s) & 0xff, y = (b >> s) & 0xff;
		out |= (uint32_t)(x + (y - x) * t / of) << s;
	}
	return out;
}

// 256 colours, 0xaarrggbb opaque: the idle background up to the line colour, and never the
// palette's bright ones, so a wallpaper stays a background
static void ramp(uint32_t out[256]) {
	static const int at[4] = {0, 90, 175, 255};
	uint32_t c[4] = {pal.idle_bg, pal.surface, pal.surface_2, pal.line};
	for (int i = 0; i < 256; i++) {
		int k = 0;
		while (k < 2 && i > at[k + 1]) k++;
		out[i] = 0xff000000u | mix(c[k], c[k + 1], i - at[k], at[k + 1] - at[k]);
	}
}

static uint32_t signature(const char *name) {
	uint32_t h = 2166136261u;
	for (const char *p = name; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
	const uint8_t *b = (const uint8_t *)&pal;
	for (size_t i = 0; i < sizeof pal; i++) h = (h ^ b[i]) * 16777619u;
	return h;
}

// P5 PGM, 8 bits: returns the pixels (w*h bytes) or NULL
static uint8_t *read_pgm(const char *path, int *w, int *h) {
	FILE *f = fopen(path, "rb");
	if (f == NULL) return NULL;
	int maxv = 0;
	char magic[3] = "";
	uint8_t *px = NULL;
	if (fscanf(f, "%2s %d %d %d", magic, w, h, &maxv) == 4 && strcmp(magic, "P5") == 0 && maxv == 255 &&
			*w > 0 && *h > 0 && *w <= 8192 && *h <= 8192 && fgetc(f) != EOF) {
		size_t n = (size_t)*w * *h;
		px = malloc(n);
		if (px && fread(px, 1, n, f) != n) {
			free(px);
			px = NULL;
		}
	}
	fclose(f);
	return px;
}

static void free_pixels(pixman_image_t *image, void *data) {
	(void)data;
	free(pixman_image_get_data(image));
}

// the grey picture shrunk to w*h (each pixel the mean of the source pixels it covers); src is freed
static uint8_t *shrink(uint8_t *src, int sw, int sh, int w, int h) {
	uint8_t *dst = malloc((size_t)w * h);
	if (dst == NULL) {
		free(src);
		return NULL;
	}
	for (int y = 0; y < h; y++) {
		int y0 = (int)((long)y * sh / h), y1 = (int)((long)(y + 1) * sh / h);
		for (int x = 0; x < w; x++) {
			int x0 = (int)((long)x * sw / w), x1 = (int)((long)(x + 1) * sw / w);
			unsigned sum = 0, n = 0;
			for (int yy = y0; yy < y1; yy++) {
				const uint8_t *row = src + (size_t)yy * sw;
				for (int xx = x0; xx < x1; xx++, n++) sum += row[xx];
			}
			dst[(size_t)y * w + x] = n ? (uint8_t)(sum / n) : 0;
		}
	}
	free(src);
	return dst;
}

// the grey picture at the screen's size, kept between openings (a quarter of the coloured one)
static uint8_t *grey;
static int grey_w, grey_h, grey_for_w, grey_for_h;   // its size, and the screen it was made for
static char grey_name[96];

static bool load_grey(const char *name, int max_w, int max_h) {
	char path[300];
	snprintf(path, sizeof path, DIR "%s.pgm", name);
	int w, h;
	uint8_t *px = read_pgm(path, &w, &h);
	if (px == NULL) return false;
	// never bigger than the screen: no memory spent on pixels nobody sees, and within the GPU's
	// largest texture (2048 on a Pi 2, whose screen is at most 1920x1200)
	if (max_w > 0 && max_h > 0 && (w > max_w || h > max_h)) {
		px = shrink(px, w, h, max_w, max_h);
		if (px == NULL) return false;
		w = max_w;
		h = max_h;
	}
	free(grey);
	grey = px;
	grey_w = w;
	grey_h = h;
	grey_for_w = max_w;
	grey_for_h = max_h;
	snprintf(grey_name, sizeof grey_name, "%s", name);
	return true;
}

bool wallpaper_release(void) {
	if (!small_machine()) return false;
	if (kept) wlr_buffer_unlock(kept);
	kept = NULL;
	return true;
}

struct wlr_buffer *wallpaper_get(int max_w, int max_h) {
	char name[96];
	read_name(name, sizeof name);
	if (strcmp(name, "none") == 0 || strchr(name, '/') != NULL) {
		if (kept) wlr_buffer_unlock(kept);
		kept = NULL;
		free(grey);
		grey = NULL;
		return NULL;
	}
	uint32_t sig = signature(name) ^ ((uint32_t)max_w * 2654435761u) ^ (uint32_t)max_h;
	if (kept && sig == kept_sig) return kept;
	if (grey == NULL || strcmp(grey_name, name) != 0 || grey_for_w != max_w || grey_for_h != max_h) {
		if (!load_grey(name, max_w, max_h)) return kept;   // keep the last picture, if any
	}
	int w = grey_w, h = grey_h;
	uint32_t table[256];
	ramp(table);
	uint32_t *px = malloc((size_t)w * h * 4);
	if (px == NULL) return kept;
	for (size_t i = 0; i < (size_t)w * h; i++) px[i] = table[grey[i]];
	pixman_image_t *img = pixman_image_create_bits(PIXMAN_a8r8g8b8, w, h, px, w * 4);
	struct wlr_buffer *buf = img ? image_buffer(img) : NULL;
	if (img) {
		// the buffer holds a reference to the image, and the image the pixels: free them with it
		pixman_image_set_destroy_function(img, free_pixels, NULL);
	}
	if (buf == NULL) {
		if (img) pixman_image_unref(img);
		else free(px);
		return kept;
	}
	pixman_image_unref(img);            // the buffer has its own reference
	if (kept) wlr_buffer_unlock(kept);
	kept = buf;
	kept_sig = sig;
	return kept;
}
