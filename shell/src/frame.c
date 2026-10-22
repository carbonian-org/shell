// A window frame drawn by the compositor: see frame.h.
#include "anim.h"
#include "frame.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <time.h>
#include <wayland-server-core.h>

#include "canvas.h"
#include "controls.h"
#include "palette.h"

#define palette (pal.ansi)    // the chosen palette (palette.h)
#define BORDER_FOCUSED PAL_ACCENT   // the accent (ANSI magenta)
#define BORDER_IDLE PAL_MUTED       // ANSI bright black
#define TITLE_BG (pal.surface)      // a step above the background
#define FG_FOCUSED 15
#define FG_IDLE 8
#define FADE_MS 120
#define HALO 16                     // how far the shadow reaches, px
#define GLOW 6                      // how far the border's colour spills out, px
#define UNDER PAL_BG                // what shows past the cut: the terminal's background (ANSI 0)
#define DRIFT 3                     // the controls float down this far as they fade in
#define TAG_FADE 96                 // the title's tag fades out to the right over this, px

struct frame {
	struct wlr_scene_tree *tree;
	struct text_font *font;
	struct wlr_scene_rect *border[4];   // top, bottom, left, right
	struct canvas *title;
	struct canvas *handle;              // the console is showing: back to the app
	struct canvas *corner;              // the bottom-right corner, cut at an angle
	struct canvas *halo;                // around it all: a shadow, the border's colour spilling out
	struct text_grid *grid;
	char text[256];
	bool focused, maximized;
	bool docked, floating;               // in a tmux pane; that pane floats
	bool in_space;                       // moved to a tmux window of its own
	bool minimal;                        // the client draws its own bar
	bool dialog;                         // a fixed size: no maximize
	bool console;                        // the pane's console shows instead of the app
	bool hidden;                         // full screen: no frame at all
	int width, height;                  // the content
	int title_h;                        // the strip now: none (0), or min_h when minimal
	int full_h, min_h;
	int laid_h;                         // the title height the layout was made for
	int bw, laid_bw;                    // the border's width now (0: a guest that fills the screen), and the layout's

	// the controls: the panes' pill (controls.h), floating in when the pointer nears the corner
	struct canvas *pill;
	int pill_h, pill_n, pill_x, pill_y;
	int hover;                          // the button under the pointer (an index), or -1
	int drawn;                          // what the pill shows now (hover and states), -1: redraw
	bool near;                          // the pointer is near enough
	float o, from, to;
	long start;
	struct wl_event_source *timer;

	// no title bar: the title floats in over the top-left corner when the pointer comes near,
	// on a tag that fades out to the right
	struct canvas *tag;
	int tag_w, tag_h;
	float to_o, to_from, to_to;
	long to_start;
};

static float *rgba(uint32_t rgb, float out[4]) {
	out[0] = ((rgb >> 16) & 0xff) / 255.0f;
	out[1] = ((rgb >> 8) & 0xff) / 255.0f;
	out[2] = (rgb & 0xff) / 255.0f;
	out[3] = 1;
	return out;
}

static pixman_color_t pix(uint32_t rgb) {
	return (pixman_color_t){
		.red = ((rgb >> 16) & 0xff) * 257, .green = ((rgb >> 8) & 0xff) * 257,
		.blue = (rgb & 0xff) * 257, .alpha = 0xffff,
	};
}

static void fill(pixman_image_t *img, uint32_t rgb, int x, int y, int w, int h) {
	pixman_color_t c = pix(rgb);
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, img, &c, 1, &(pixman_rectangle16_t){x, y, w, h});
}

static void outline(pixman_image_t *img, uint32_t rgb, int x, int y, int s, int t) {
	fill(img, rgb, x, y, s, t);
	fill(img, rgb, x, y + s - t, s, t);
	fill(img, rgb, x, y, t, s);
	fill(img, rgb, x + s - t, y, t, s);
}

int frame_title_height(const struct frame *f) { return f->title_h; }

// The controls, left to right, as on a tmux pane: for a docked guest its console, float (or
// tile), a space of its own (or back); then maximize (not for a dialog) and close.
static int controls_of(const struct frame *f, struct controls *c) {
	*c = (struct controls){.hover = f->hover, .floating = f->floating, .away = f->in_space,
		.zoomed = f->maximized};
	if (f->docked) {
		c->kind[c->n++] = CONTROL_CONSOLE;
		if (CARBONIAN_FLOATING) c->kind[c->n++] = CONTROL_FLOAT;
		c->kind[c->n++] = CONTROL_SPACE;
	}
	// the pill always has maximize and close, also when the app draws its own bar: the theme empties the
	// button layout of GTK and Chromium (carbonian-theme's gschema override), so the app often has neither
	if (!f->dialog) c->kind[c->n++] = CONTROL_MAX;
	c->kind[c->n++] = CONTROL_CLOSE;
	return c->n;
}

static long now_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static void pill_show(struct frame *f) {
	if (f->pill == NULL) return;
	float e = f->o * (2 - f->o);   // ease out
	canvas_set_opacity(f->pill, f->o);
	canvas_set_position(f->pill, f->pill_x, f->pill_y - (int)lroundf((1 - e) * DRIFT));
	wlr_scene_node_set_enabled(&f->pill->node->node, f->o > 0 && !f->console && !f->hidden);
}

static void tag_show(struct frame *f) {
	if (f->tag == NULL) return;
	float e = f->to_o * (2 - f->to_o);
	canvas_set_opacity(f->tag, f->to_o);
	canvas_set_position(f->tag, f->bw, f->bw - (int)lroundf((1 - e) * DRIFT));
	wlr_scene_node_set_enabled(&f->tag->node->node, f->to_o > 0 && !f->console && !f->hidden);
}

static int pill_tick(void *data) {
	struct frame *f = data;
	long now = now_ms();
	float t = anim_t(now - f->start, FADE_MS), u = anim_t(now - f->to_start, FADE_MS);
	if (t > 1) t = 1;
	if (u > 1) u = 1;
	f->o = f->from + (f->to - f->from) * t;
	f->to_o = f->to_from + (f->to_to - f->to_from) * u;
	pill_show(f);
	tag_show(f);
	if (t < 1 || u < 1) wl_event_source_timer_update(f->timer, 16);
	return 0;
}

static void tag_fade_to(struct frame *f, float to) {
	if (f->to_to == to) return;
	f->to_from = f->to_o;
	f->to_to = to;
	f->to_start = now_ms();
	if (f->timer) wl_event_source_timer_update(f->timer, 1);
	else {
		f->to_o = to;
		tag_show(f);
	}
}

// the title's tag: the bar's colour under the title, fading out to the right after it
static void draw_tag(struct frame *f) {
	if (f->minimal || f->width <= 0) {
		if (f->tag) canvas_destroy(f->tag);
		f->tag = NULL;
		return;
	}
	int cw = text_font_cell_width(f->font), ch = text_font_cell_height(f->font);
	int chars = 0;
	for (int i = 0; f->text[i]; i++) chars += ((unsigned char)f->text[i] & 0xc0) != 0x80;
	int room = (f->width * 2 / 3 - TAG_FADE) / cw - 2;    // at most two thirds of the window
	if (room < 4) room = 4;
	if (chars > room) chars = room;
	int w = (chars + 2) * cw + TAG_FADE, h = ch + 10;
	if (w > f->width) w = f->width;
	if (f->tag == NULL || f->tag->width != w || f->tag->height != h) {
		if (f->tag) canvas_destroy(f->tag);
		f->tag = canvas_create(f->tree, w, h);
		tag_show(f);
	}
	f->tag_w = w;
	f->tag_h = h;
	float r = ((TITLE_BG >> 16) & 0xff) / 255.0f, g = ((TITLE_BG >> 8) & 0xff) / 255.0f, b = (TITLE_BG & 0xff) / 255.0f;
	int solid = w - TAG_FADE;
	for (int x = 0; x < w; x++) {
		float a = 0.94f;
		if (x >= solid) {
			float k = 1 - (float)(x - solid) / TAG_FADE;
			a *= k * k;
		}
		uint32_t px = (uint32_t)(a * 255 + 0.5f) << 24 | (uint32_t)(a * r * 255 + 0.5f) << 16 |
			(uint32_t)(a * g * 255 + 0.5f) << 8 | (uint32_t)(a * b * 255 + 0.5f);
		for (int y = 0; y < h; y++) f->tag->data[y * (f->tag->stride / 4) + x] = px;
	}
	char cut[256];
	snprintf(cut, sizeof cut, "%s", f->text);
	int n = 0, keep = -1;
	for (int i = 0; cut[i]; i++) {
		if (((unsigned char)cut[i] & 0xc0) == 0x80) continue;
		if (n++ == room - 1) keep = i;
	}
	if (keep >= 0 && n > room) {
		cut[keep] = 0;
		strncat(cut, "…", sizeof cut - strlen(cut) - 1);
	}
	text_grid_clear(f->grid);
	text_grid_style(f->grid, f->focused ? FG_FOCUSED : FG_IDLE, TEXT_DEFAULT, false);
	text_grid_move(f->grid, 0, 0);
	text_grid_puts(f->grid, cut);
	text_render(f->grid, f->font, palette, f->tag->image, cw, (h - ch) / 2, 0, 0, 0, f->grid->cols - 1, 1);
	canvas_commit(f->tag);
}

static void pill_fade_to(struct frame *f, float to) {
	if (f->to == to) return;
	f->from = f->o;
	f->to = to;
	f->start = now_ms();
	if (f->timer) wl_event_source_timer_update(f->timer, 1);
	else {
		f->o = to;
		pill_show(f);
	}
}

static void draw_pill(struct frame *f) {
	struct controls c;
	controls_of(f, &c);
	int drawn = (f->hover + 1) | f->floating << 4 | f->in_space << 5 | f->maximized << 6 | c.n << 8;
	if (f->pill == NULL || drawn == f->drawn) return;
	f->drawn = drawn;
	canvas_clear(f->pill);
	controls_draw(f->pill->image, f->pill_h, &c);
	canvas_commit(f->pill);
}

// the pill's size and place: over the bar's right end, inside it
static void place_pill(struct frame *f) {
	struct controls c;
	int n = controls_of(f, &c);
	int H = f->title_h ? f->title_h - 2 : f->full_h - 8;
	if (H > 26) H = 26;
	if (H < 12) H = 12;
	if (n == 0 || f->width <= 0) {
		if (f->pill) wlr_scene_node_set_enabled(&f->pill->node->node, false);
		return;
	}
	if (f->pill == NULL || f->pill_h != H || f->pill_n != n) {
		if (f->pill) canvas_destroy(f->pill);
		f->pill = canvas_create(f->tree, controls_width(H, n), H);
		f->pill_h = H;
		f->pill_n = n;
		f->drawn = -1;
	}
	f->pill_x = f->bw + f->width - controls_width(H, n) - 4;
	f->pill_y = f->bw + (f->title_h ? (f->title_h - H) / 2 : 5);
	draw_pill(f);
	pill_show(f);
}

static void draw_title(struct frame *f) {
	draw_tag(f);
	if (f->title == NULL) return;
	pixman_image_t *img = f->title->image;
	int w = f->title->width, h = f->title->height, cw = text_font_cell_width(f->font);
	int ch = text_font_cell_height(f->font);
	uint8_t fg = f->focused ? FG_FOCUSED : FG_IDLE;
	fill(img, TITLE_BG, 0, 0, w, h);

	// the title (full frame only: with its own bar the app shows it)
	int room = f->minimal ? 0 : (w - 2 * cw) / cw;
	text_grid_clear(f->grid);
	text_grid_style(f->grid, fg, TEXT_DEFAULT, false);
	if (room > 0) {
		char cut[256];
		snprintf(cut, sizeof cut, "%s", f->text);
		int chars = 0, keep = 0;                // UTF-8 characters; where the cut falls
		for (int i = 0; cut[i]; i++) {
			if (((unsigned char)cut[i] & 0xc0) == 0x80) continue;
			if (++chars == room) keep = i;
		}
		if (chars > room) {                      // too long: cut, end with an ellipsis
			cut[keep] = 0;
			strncat(cut, "…", sizeof cut - strlen(cut) - 1);
		}
		text_grid_move(f->grid, 0, 0);
		text_grid_puts(f->grid, cut);
		text_render(f->grid, f->font, palette, img, cw, (h - ch) / 2, 0, 0, 0, f->grid->cols - 1, 1);
	}
	canvas_commit(f->title);
	draw_pill(f);
}

// the handle: one square over the pane's top-right corner, an app window to go back to
static void draw_handle(struct frame *f) {
	if (f->handle == NULL) return;
	pixman_image_t *img = f->handle->image;
	int h = f->handle->width, s = h * 2 / 5, t = h >= 28 ? 2 : 1;
	fill(img, TITLE_BG, 0, 0, h, h);
	outline(img, f->focused ? BORDER_FOCUSED : BORDER_IDLE, 0, 0, h, 1);
	controls_console_glyph(img, BORDER_FOCUSED, (h - s) / 2, (h - s) / 2, s, t, true);
	canvas_commit(f->handle);
}

// The bottom-right corner cut at an angle, as a floating pane's (docs/look.md): past the
// diagonal, the background the window sits on; the diagonal in the border's colour, about as
// thick as the border looks.
static void draw_corner(struct frame *f) {
	if (f->corner == NULL) return;
	int S = f->corner->width, cut = S - FRAME_BORDER, thick = FRAME_BORDER + 1;
	uint32_t edge = 0xff000000u | (f->focused ? BORDER_FOCUSED : BORDER_IDLE), under = 0xff000000u | UNDER;
	for (int y = 0; y < S; y++) {
		for (int x = 0; x < S; x++) {
			int d = x + y - (2 * S - 1 - cut);   // > 0: past the diagonal's outer side
			f->corner->data[y * (f->corner->stride / 4) + x] = d > 0 ? under : d > -thick ? edge : 0;
		}
	}
	canvas_commit(f->corner);
}

static void draw_halo(struct frame *f) {
	if (f->halo == NULL) return;
	uint32_t rgb = f->focused ? BORDER_FOCUSED : BORDER_IDLE;
	float glow = f->focused ? 0.38f : 0.22f;
	float r = ((rgb >> 16) & 0xff) / 255.0f, g = ((rgb >> 8) & 0xff) / 255.0f, b = (rgb & 0xff) / 255.0f;
	int w = f->halo->width - 2 * HALO, h = f->halo->height - 2 * HALO;   // the frame's box
	for (int y = 0; y < f->halo->height; y++) {
		for (int x = 0; x < f->halo->width; x++) {
			int rx = x - HALO, ry = y - HALO;
			uint32_t px = 0;
			if (rx < 0 || rx >= w || ry < 0 || ry >= h) {
				float dx = rx < 0 ? -rx : rx >= w ? rx - w + 1 : 0;
				float dy = ry < 0 ? -ry : ry >= h ? ry - h + 1 : 0;
				int sy = ry - 4;                                   // the shadow falls a little low
				float dsy = sy < 0 ? -sy : sy >= h ? sy - h + 1 : 0;
				float d = sqrtf(dx * dx + dy * dy), ds = sqrtf(dx * dx + dsy * dsy);
				float sa = ds < HALO ? 0.42f * (1 - ds / HALO) * (1 - ds / HALO) : 0;
				float ga = d < GLOW ? glow * (1 - d / GLOW) * (1 - d / GLOW) : 0;
				float a = ga + sa * (1 - ga);
				px = (uint32_t)(a * 255 + 0.5f) << 24 | (uint32_t)(ga * r * 255 + 0.5f) << 16 |
					(uint32_t)(ga * g * 255 + 0.5f) << 8 | (uint32_t)(ga * b * 255 + 0.5f);
			}
			f->halo->data[y * (f->halo->stride / 4) + x] = px;
		}
	}
	canvas_commit(f->halo);
}

static bool no_input(struct wlr_scene_buffer *buffer, double *sx, double *sy) {
	return false;   // the halo is only light: clicks go to what is under it
}

static void paint_border(struct frame *f) {
	float c[4];
	rgba(f->focused ? BORDER_FOCUSED : BORDER_IDLE, c);
	for (int i = 0; i < 4; i++) wlr_scene_rect_set_color(f->border[i], c);
	draw_corner(f);
	draw_halo(f);
}

// the full frame, or only the handle while the console shows
static void show_parts(struct frame *f) {
	bool frame = !f->console && !f->hidden;
	for (int i = 0; i < 4; i++) wlr_scene_node_set_enabled(&f->border[i]->node, frame && f->bw > 0);
	if (f->title) wlr_scene_node_set_enabled(&f->title->node->node, frame);
	pill_show(f);
	tag_show(f);
	if (f->console && f->handle == NULL && f->width > 0) {
		f->handle = canvas_create(f->tree, f->full_h, f->full_h);
		canvas_set_position(f->handle, f->bw + f->width - f->full_h, 0);
		draw_handle(f);
	}
	if (f->handle) wlr_scene_node_set_enabled(&f->handle->node->node, f->console && !f->hidden);
	if (f->corner) wlr_scene_node_set_enabled(&f->corner->node->node, frame && f->bw > 0);
	// a tiled pane's window sits among the others: no halo; a floating one has it
	if (f->halo) wlr_scene_node_set_enabled(&f->halo->node->node, frame && (!f->docked || f->floating));
}

struct frame *frame_create(struct wlr_scene_tree *tree, struct text_font *font, struct wl_event_loop *loop) {
	struct frame *f = calloc(1, sizeof(*f));
	f->hover = -1;
	f->drawn = -1;
	f->bw = f->laid_bw = FRAME_BORDER;
	if (loop) f->timer = wl_event_loop_add_timer(loop, pill_tick, f);
	f->tree = tree;
	f->font = font;
	f->full_h = text_font_cell_height(font) + 12;
	f->min_h = text_font_cell_height(font) + 2;
	f->title_h = 0;                     // no bar: the title floats in (see draw_tag)
	float c[4];
	rgba(BORDER_IDLE, c);
	for (int i = 0; i < 4; i++) f->border[i] = wlr_scene_rect_create(tree, 0, 0, c);
	f->grid = text_grid_create(256, 1);
	return f;
}

void frame_destroy(struct frame *f) {
	if (f == NULL) return;
	for (int i = 0; i < 4; i++) wlr_scene_node_destroy(&f->border[i]->node);
	if (f->title) canvas_destroy(f->title);
	if (f->handle) canvas_destroy(f->handle);
	if (f->corner) canvas_destroy(f->corner);
	if (f->halo) canvas_destroy(f->halo);
	if (f->pill) canvas_destroy(f->pill);
	if (f->tag) canvas_destroy(f->tag);
	if (f->timer) wl_event_source_remove(f->timer);
	text_grid_destroy(f->grid);
	free(f);
}

void frame_layout(struct frame *f, int width, int height) {
	if (width <= 0 || height <= 0 ||
			(width == f->width && height == f->height && f->title_h == f->laid_h && f->bw == f->laid_bw)) return;
	int B = f->bw, W = width + 2 * B, H = height + f->title_h + 2 * B;
	wlr_scene_rect_set_size(f->border[0], W, B);
	wlr_scene_node_set_position(&f->border[0]->node, 0, 0);
	wlr_scene_rect_set_size(f->border[1], W, B);
	wlr_scene_node_set_position(&f->border[1]->node, 0, H - B);
	wlr_scene_rect_set_size(f->border[2], B, H - 2 * B);
	wlr_scene_node_set_position(&f->border[2]->node, 0, B);
	wlr_scene_rect_set_size(f->border[3], B, H - 2 * B);
	wlr_scene_node_set_position(&f->border[3]->node, W - B, B);
	if (f->title_h == 0) {               // no strip (the title floats in)
		if (f->title) canvas_destroy(f->title);
		f->title = NULL;
	} else if (f->title == NULL || f->title->width != width || f->title->height != f->title_h) {
		if (f->title) canvas_destroy(f->title);
		f->title = canvas_create(f->tree, width, f->title_h);
		canvas_set_position(f->title, B, B);
	}
	if (f->handle) canvas_set_position(f->handle, B + width - f->full_h, 0);
	// the corner: a character's width along each side, over the window (so made after it)
	int S = text_font_cell_width(f->font) + B;
	if (f->corner) canvas_destroy(f->corner);
	f->corner = canvas_create(f->tree, S, S);
	canvas_set_position(f->corner, W - S, H - S);
	draw_corner(f);
	if (f->halo == NULL || f->halo->width != W + 2 * HALO || f->halo->height != H + 2 * HALO) {
		if (f->halo) canvas_destroy(f->halo);
		f->halo = canvas_create(f->tree, W + 2 * HALO, H + 2 * HALO);
		f->halo->node->point_accepts_input = no_input;
		wlr_scene_node_lower_to_bottom(&f->halo->node->node);   // under the window and its frame
		canvas_set_position(f->halo, -HALO, -HALO);
		draw_halo(f);
	}
	f->width = width;
	f->height = height;
	f->laid_h = f->title_h;
	f->laid_bw = f->bw;
	if (f->pill) canvas_destroy(f->pill);   // over the title, so made after it
	f->pill = NULL;
	if (f->tag) canvas_destroy(f->tag);
	f->tag = NULL;
	draw_title(f);
	place_pill(f);
	show_parts(f);
}

void frame_set_title(struct frame *f, const char *title) {
	snprintf(f->text, sizeof f->text, "%s", title ? title : "");
	draw_title(f);
}

void frame_set_focused(struct frame *f, bool focused) {
	if (f->focused == focused) return;
	f->focused = focused;
	paint_border(f);
	draw_title(f);
	draw_handle(f);
}

void frame_set_docked(struct frame *f, bool docked, bool floating) {
	if (f->docked == docked && f->floating == floating) return;
	f->docked = docked;
	f->floating = floating;
	place_pill(f);
	show_parts(f);
}

void frame_set_space(struct frame *f, bool in_space) {
	if (f->in_space == in_space) return;
	f->in_space = in_space;
	draw_pill(f);
}

void frame_set_maximized(struct frame *f, bool maximized) {
	if (f->maximized == maximized) return;
	f->maximized = maximized;
	draw_pill(f);
}

void frame_set_minimal(struct frame *f, bool minimal) {
	if (f->minimal == minimal) return;
	f->minimal = minimal;
	f->title_h = 0;   // the client's own bar is all there is: no strip over it (the pill floats in)
}

bool frame_minimal(const struct frame *f) { return f->minimal; }

int frame_border(const struct frame *f) { return f != NULL ? f->bw : 0; }

// a guest that fills the screen (alone in its space, or zoomed) needs no border around it
void frame_set_borderless(struct frame *f, bool borderless) {
	int bw = borderless ? 0 : FRAME_BORDER;
	if (f->bw == bw) return;
	f->bw = bw;   // frame_layout draws it again
	show_parts(f);
}

void frame_set_dialog(struct frame *f, bool dialog) {
	f->dialog = dialog;
	place_pill(f);
}

void frame_set_hidden(struct frame *f, bool hidden) {
	if (f->hidden == hidden) return;
	f->hidden = hidden;
	show_parts(f);
}

void frame_set_console(struct frame *f, bool console) {
	if (f->console == console) return;
	f->console = console;
	show_parts(f);
}

static enum frame_part part_of(enum control k) {
	switch (k) {
	case CONTROL_CONSOLE: return FRAME_CONSOLE;
	case CONTROL_FLOAT: return FRAME_FLOAT;
	case CONTROL_SPACE: return FRAME_SPACE;
	case CONTROL_MAX: return FRAME_MAXIMIZE;
	case CONTROL_CLOSE: return FRAME_CLOSE;
	}
	return FRAME_NONE;
}

enum frame_part frame_part_at(const struct frame *f, double x, double y) {
	int B = f->bw, h = f->title_h;
	if (f->console) {
		int hx = B + f->width - f->full_h;
		return x >= hx && x < hx + f->full_h && y >= 0 && y < f->full_h ? FRAME_CONSOLE : FRAME_NONE;
	}
	struct controls c;
	if (f->pill != NULL && f->to > 0 && controls_of(f, &c) > 0) {
		int i = controls_at(f->pill_h, c.n, x - f->pill_x, y - f->pill_y);
		if (i >= 0) return part_of(c.kind[i]);
	}
	if (f->tag != NULL && f->to_to > 0 && x >= B && x < B + f->tag_w && y >= B && y < B + f->tag_h)
		return FRAME_TITLE;
	if (y < B || y >= B + h || x < B || x >= B + f->width) return FRAME_NONE;
	return FRAME_TITLE;
}

bool frame_hover(struct frame *f, double x, double y) {
	struct controls c;
	int n = controls_of(f, &c);
	int W = f->width + 2 * f->bw;
	// near: along the top, from a little before the pill to the frame's right edge
	int top = f->bw + (f->title_h ? f->title_h : f->pill_h + 10) + 6;
	bool near = n > 0 && !f->console && y >= -4 && y < top && x >= f->pill_x - 60 && x < W + 4;
	// the title: along the top from the left edge, as far as its tag reaches
	bool near_tag = f->tag != NULL && !f->console && y >= -4 && y < f->bw + f->tag_h + 8 &&
		x >= -4 && x < f->tag_w;
	tag_fade_to(f, near_tag ? 1 : 0);
	int hover = near ? controls_at(f->pill_h, n, x - f->pill_x, y - f->pill_y) : -1;
	if (hover != f->hover) {
		f->hover = hover;
		draw_pill(f);
	}
	pill_fade_to(f, near ? 1 : 0);
	return hover >= 0;
}

void frame_repaint(struct frame *f) {
	paint_border(f);   // the border, the cut corner, the halo
	f->drawn = -1;
	draw_title(f);     // the title strip, the tag, the pill
	draw_handle(f);
}
