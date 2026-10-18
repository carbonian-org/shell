// Text for the compositor: see text.h.
#include "text.h"

#include <fcft/fcft.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- grid ----

struct text_grid *text_grid_create(int cols, int rows) {
	struct text_grid *g = calloc(1, sizeof(*g));
	g->cols = cols;
	g->rows = rows;
	g->cells = calloc((size_t)cols * rows, sizeof(*g->cells));
	text_grid_clear(g);
	return g;
}

void text_grid_destroy(struct text_grid *g) {
	if (g) {
		free(g->cells);
		free(g);
	}
}

void text_grid_clear(struct text_grid *g) {
	for (int i = 0; i < g->cols * g->rows; i++) {   // empty, and no background of its own
		g->cells[i] = (struct text_cell){.cp = 0, .fg = TEXT_DEFAULT, .bg = TEXT_DEFAULT};
	}
	g->row = g->col = 0;
	g->fg = g->bg = TEXT_DEFAULT;
	g->bold = false;
	g->min_row = g->min_col = 1 << 30;
	g->max_row = g->max_col = -1;
}

void text_grid_move(struct text_grid *g, int row, int col) {
	g->row = row;
	g->col = col;
}

void text_grid_style(struct text_grid *g, uint8_t fg, uint8_t bg, bool bold) {
	g->fg = fg;
	g->bg = bg;
	g->bold = bold;
}

static void put(struct text_grid *g, uint32_t cp) {
	if (g->row >= 0 && g->row < g->rows && g->col >= 0 && g->col < g->cols) {
		struct text_cell *c = &g->cells[g->row * g->cols + g->col];
		c->cp = cp;
		c->fg = g->fg;
		c->bg = g->bg;
		c->bold = g->bold;
		if (cp != ' ' || g->bg != TEXT_DEFAULT) {   // blank cells don't widen the box
			if (g->row < g->min_row) g->min_row = g->row;
			if (g->row > g->max_row) g->max_row = g->row;
			if (g->col < g->min_col) g->min_col = g->col;
			if (g->col > g->max_col) g->max_col = g->col;
		}
	}
	g->col++;
}

// SGR: 0 reset, 1 bold, 22 normal, 30-37/90-97 fg, 39 default fg, 40-47/100-107 bg, 49
static void sgr(struct text_grid *g, const int *p, int n) {
	if (n == 0) {
		g->fg = g->bg = TEXT_DEFAULT;
		g->bold = false;
		return;
	}
	for (int i = 0; i < n; i++) {
		int v = p[i];
		if (v == 0) { g->fg = g->bg = TEXT_DEFAULT; g->bold = false; }
		else if (v == 1) g->bold = true;
		else if (v == 22) g->bold = false;
		else if (v >= 30 && v <= 37) g->fg = v - 30;
		else if (v >= 90 && v <= 97) g->fg = v - 90 + 8;
		else if (v == 39) g->fg = TEXT_DEFAULT;
		else if (v >= 40 && v <= 47) g->bg = v - 40;
		else if (v >= 100 && v <= 107) g->bg = v - 100 + 8;
		else if (v == 49) g->bg = TEXT_DEFAULT;
		else if (v == 38 || v == 48) break;   // 256/true colour: not used by our screens
	}
}

void text_grid_feed(struct text_grid *g, const char *s, size_t len) {
	size_t i = 0;
	while (i < len) {
		unsigned char ch = (unsigned char)s[i];
		if (ch == 0x1b && i + 1 < len && s[i + 1] == '[') {   // CSI
			i += 2;
			bool private = i < len && s[i] == '?';
			if (private) i++;
			int p[16], n = 0, cur = -1;
			while (i < len && ((s[i] >= '0' && s[i] <= '9') || s[i] == ';')) {
				if (s[i] == ';') {
					if (n < 16) p[n++] = cur < 0 ? 0 : cur;
					cur = -1;
				} else {
					cur = (cur < 0 ? 0 : cur * 10) + (s[i] - '0');
				}
				i++;
			}
			if (cur >= 0 && n < 16) p[n++] = cur;
			if (i >= len) break;
			char final = s[i++];
			if (private) continue;   // e.g. ?25l (cursor visibility): nothing to draw
			int a = n > 0 && p[0] > 0 ? p[0] : 1;
			switch (final) {
			case 'm': sgr(g, p, n); break;
			case 'A': g->row -= a; break;
			case 'B': g->row += a; break;
			case 'C': g->col += a; break;
			case 'D': g->col -= a; if (g->col < 0) g->col = 0; break;
			case 'G': g->col = a - 1; break;
			case 'H': g->row = (n > 0 && p[0] > 0 ? p[0] : 1) - 1; g->col = (n > 1 && p[1] > 0 ? p[1] : 1) - 1; break;
			default: break;   // J, K and friends: the grid starts empty anyway
			}
			continue;
		}
		if (ch == 0x1b && i + 1 < len && s[i + 1] == ']') {   // OSC (e.g. hyperlinks): skip it whole
			i += 2;
			while (i < len && s[i] != '\a' && !(s[i] == 0x1b && i + 1 < len && s[i + 1] == '\\')) i++;
			i += i < len && s[i] == 0x1b ? 2 : 1;   // the terminator: BEL, or ESC and a backslash
			continue;
		}
		if (ch == 0x1b) { i++; continue; }   // other escapes: skip the ESC
		if (ch == '\n') { g->row++; g->col = 0; i++; continue; }
		if (ch == '\r') { g->col = 0; i++; continue; }
		if (ch < 0x20) { i++; continue; }
		// UTF-8
		uint32_t cp = ch;
		int extra = 0;
		if (ch >= 0xf0) { cp = ch & 0x07; extra = 3; }
		else if (ch >= 0xe0) { cp = ch & 0x0f; extra = 2; }
		else if (ch >= 0xc0) { cp = ch & 0x1f; extra = 1; }
		i++;
		while (extra-- > 0 && i < len) cp = (cp << 6) | ((unsigned char)s[i++] & 0x3f);
		put(g, cp);
	}
}

void text_grid_puts(struct text_grid *g, const char *utf8) {
	text_grid_feed(g, utf8, strlen(utf8));
}

// ---- font ----

struct text_font {
	struct fcft_font *regular, *bold;
	int cw, ch;
};

struct text_font *text_font_create(const char *name, int pixel_size) {
	static bool initialized;
	if (!initialized) {
		fcft_init(FCFT_LOG_COLORIZE_NEVER, false, FCFT_LOG_CLASS_ERROR);
		initialized = true;
	}
	char spec[128], spec_bold[160];
	snprintf(spec, sizeof spec, "%s:pixelsize=%d", name, pixel_size);
	snprintf(spec_bold, sizeof spec_bold, "%s:pixelsize=%d:weight=bold", name, pixel_size);
	const char *n1[] = {spec}, *n2[] = {spec_bold};
	struct text_font *f = calloc(1, sizeof(*f));
	f->regular = fcft_from_name(1, n1, NULL);
	f->bold = fcft_from_name(1, n2, NULL);
	if (f->regular == NULL) {
		free(f);
		return NULL;
	}
	if (f->bold == NULL) f->bold = fcft_clone(f->regular);
	// monospace cell: the advance of 'M' and the font's line height
	const struct fcft_glyph *m = fcft_rasterize_char_utf32(f->regular, 'M', FCFT_SUBPIXEL_NONE);
	f->cw = m ? m->advance.x : pixel_size / 2;
	f->ch = f->regular->height;
	return f;
}

void text_font_destroy(struct text_font *f) {
	if (f) {
		fcft_destroy(f->regular);
		fcft_destroy(f->bold);
		free(f);
	}
}

int text_font_cell_width(const struct text_font *f) { return f->cw; }
int text_font_cell_height(const struct text_font *f) { return f->ch; }

// ---- drawing ----

static pixman_color_t to_pixman(uint32_t rgb, float alpha) {
	uint16_t a = (uint16_t)(alpha * 0xffff);
	// premultiplied, as pixman expects
	return (pixman_color_t){
		.red = (uint16_t)(((rgb >> 16) & 0xff) * 257 * alpha),
		.green = (uint16_t)(((rgb >> 8) & 0xff) * 257 * alpha),
		.blue = (uint16_t)((rgb & 0xff) * 257 * alpha),
		.alpha = a,
	};
}

void text_render(const struct text_grid *g, struct text_font *font, const uint32_t palette[16],
		pixman_image_t *dst, int x, int y, int r0, int c0, int r1, int c1, float alpha) {
	if (alpha <= 0) return;
	if (r0 < 0) r0 = 0;
	if (c0 < 0) c0 = 0;
	if (r1 >= g->rows) r1 = g->rows - 1;
	if (c1 >= g->cols) c1 = g->cols - 1;
	for (int r = r0; r <= r1; r++) {
		for (int c = c0; c <= c1; c++) {
			const struct text_cell *cell = &g->cells[r * g->cols + c];
			int px = x + (c - c0) * font->cw, py = y + (r - r0) * font->ch;
			if (cell->bg != TEXT_DEFAULT) {
				pixman_color_t bg = to_pixman(palette[cell->bg & 15], alpha);
				pixman_image_fill_rectangles(PIXMAN_OP_OVER, dst, &bg, 1,
					&(pixman_rectangle16_t){px, py, font->cw, font->ch});
			}
			if (cell->cp == 0 || cell->cp == ' ') continue;
			struct fcft_font *ff = cell->bold ? font->bold : font->regular;
			const struct fcft_glyph *gl = fcft_rasterize_char_utf32(ff, cell->cp, FCFT_SUBPIXEL_NONE);
			if (gl == NULL) continue;
			int gx = px + gl->x, gy = py + ff->ascent - gl->y;
			if (gl->is_color_glyph) {
				pixman_image_composite32(PIXMAN_OP_OVER, gl->pix, NULL, dst, 0, 0, 0, 0,
					gx, gy, gl->width, gl->height);
			} else {
				uint8_t fgi = cell->fg == TEXT_DEFAULT ? 7 : cell->fg & 15;
				pixman_color_t fg = to_pixman(palette[fgi], alpha);
				pixman_image_t *solid = pixman_image_create_solid_fill(&fg);
				pixman_image_composite32(PIXMAN_OP_OVER, solid, gl->pix, dst, 0, 0, 0, 0,
					gx, gy, gl->width, gl->height);
				pixman_image_unref(solid);
			}
		}
	}
}
