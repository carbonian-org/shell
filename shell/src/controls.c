// Window controls: see controls.h.
#include "controls.h"

#include <math.h>

#include "palette.h"

#define palette (pal.ansi)    // the chosen palette (palette.h)
#define LILAC PAL_ACCENT            // the accent (ANSI magenta)
#define EDGE PAL_MUTED              // ANSI bright black
#define PILL_BG (pal.surface)       // a step above the background, as a frame's title
#define PILL_HOVER (pal.surface_2)

static void fill(pixman_image_t *img, uint32_t rgb, int x, int y, int w, int h) {
	if (w <= 0 || h <= 0) return;
	pixman_color_t c = {
		.red = ((rgb >> 16) & 0xff) * 257, .green = ((rgb >> 8) & 0xff) * 257,
		.blue = (rgb & 0xff) * 257, .alpha = 0xffff,
	};
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, img, &c, 1, &(pixman_rectangle16_t){x, y, w, h});
}

static void outline(pixman_image_t *img, uint32_t rgb, int x, int y, int w, int h, int t) {
	fill(img, rgb, x, y, w, t);
	fill(img, rgb, x, y + h - t, w, t);
	fill(img, rgb, x, y, t, h);
	fill(img, rgb, x + w - t, y, t, h);
}

void controls_capsule(pixman_image_t *img, bool vert, uint32_t rgb, int x, int y, int w, int h) {
	double r = h / 2.0;
	for (int j = 0; j < h; j++) {
		double dy = fabs(j + 0.5 - r);
		int in = (int)lround(r - sqrt(r * r - dy * dy));
		if (vert) fill(img, rgb, y + j, x + in, 1, w - 2 * in);
		else fill(img, rgb, x + in, y + j, w - 2 * in, 1);
	}
}

void controls_console_glyph(pixman_image_t *img, uint32_t rgb, int x, int y, int s, int t, bool back) {
	if (back) {
		outline(img, rgb, x, y, s, s, t);
		fill(img, rgb, x, y, s, s / 4);
		return;
	}
	int a = s / 3;                                             // the chevron's half height
	for (int k = 0; k < a; k++) {
		fill(img, rgb, x + k, y + s / 6 + k, t, t);
		fill(img, rgb, x + k, y + s / 6 + 2 * a - k - 1, t, t);
	}
	fill(img, rgb, x + s / 2, y + s - t - s / 8, s / 2, t);   // the cursor
}

int controls_width(int h, int n) {
	return n * (h + 4) + 4;
}

int controls_at(int h, int n, double x, double y) {
	if (y < 0 || y >= h || x < 2 || x >= controls_width(h, n) - 2) return -1;
	int i = (int)(x - 2) / (h + 4);
	return i < n ? i : n - 1;
}

void controls_draw(pixman_image_t *img, int H, const struct controls *c) {
	int B = H + 4, W = controls_width(H, c->n);
	controls_capsule(img, false, EDGE, 0, 0, W, H);
	controls_capsule(img, false, PILL_BG, 1, 1, W - 2, H - 2);
	bool hover_off = c->hover >= 0 && c->kind[c->hover] == CONTROL_CLOSE && c->close_off;
	if (c->hover >= 0 && !hover_off) controls_capsule(img, false, PILL_HOVER, 3 + c->hover * B, 3, B - 2, H - 6);
	int s = (H - 8) & ~1, t = H >= 24 ? 2 : 1, y = (H - s) / 2;
	for (int i = 0; i < c->n; i++) {
		enum control k = c->kind[i];
		bool lit = c->hover == i;
		uint32_t col = lit ? (k == CONTROL_CLOSE ? palette[9] : LILAC) : palette[7];
		uint32_t under = lit ? PILL_HOVER : PILL_BG;
		int x = 2 + i * B + (B - s) / 2;
		switch (k) {
		case CONTROL_CONSOLE:          // the pane's console instead of the app
			controls_console_glyph(img, col, x, y, s, t, false);
			break;
		case CONTROL_FLOAT: {          // a window floating over another's corner; four tiles to tile
			int u = s / 2 - t / 2 + 1;
			if (c->floating) {
				for (int q = 0; q < 4; q++) outline(img, col, x + (q & 1 ? s - u : 0), y + (q & 2 ? s - u : 0), u, u, t);
			} else {
				int o = s / 2, v = s / 2 + t + 1;
				outline(img, col, x, y, s, s, t);
				fill(img, under, x + o, y + o, v, v);
				outline(img, col, x + o, y + o, v, v, t);
			}
			break;
		}
		case CONTROL_SPACE: {          // a space with an arrow: out to a space of its own, or back
			int sy = y + s / 8, sh = s - s / 4;
			outline(img, col, x, sy, s, sh, t);
			int mid = sy + sh / 2, a = sh / 4 + 1, x0 = x + s / 4, x1 = x + s - s / 4;
			fill(img, col, x0, mid - t / 2, x1 - x0, t);               // the shaft
			for (int j = 0; j < a; j++) {                              // the head
				int hx = c->away ? x0 + j : x1 - 1 - j;
				fill(img, col, hx, mid - (j + 1) + t / 2, 1, 2 * (j + 1) - (t % 2 ? 1 : 0));
			}
			break;
		}
		case CONTROL_MAX: {            // a square; two when maximized (click to restore)
			int o = c->zoomed ? s / 4 : 0, w = s - o;
			if (o) {
				fill(img, col, x + o, y, w, t);
				fill(img, col, x + s - t, y, t, w);
			}
			fill(img, under, x, y + o, w, w);
			outline(img, col, x, y + o, w, w, t);
			break;
		}
		case CONTROL_MIN: {            // a bar low in the cell: the window goes down out of the way
			fill(img, col, x + s / 8, y + s - s / 4 - t, s - s / 4, t + 1);
			break;
		}
		case CONTROL_CLOSE: {          // an x; dim where it does nothing
			if (c->close_off) col = EDGE;
			int m = s * 3 / 4, xx = x + (s - m) / 2, yy = y + (s - m) / 2;
			for (int j = 0; j < m; j++) {
				fill(img, col, xx + j, yy + j, t, t);
				fill(img, col, xx + m - 1 - j, yy + j, t, t);
			}
			break;
		}
		}
	}
}
