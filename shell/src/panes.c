// Pane handles: see panes.h.
#include "anim.h"
#include "panes.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "canvas.h"
#include "controls.h"
#include "text.h"
#include "palette.h"

#define palette (pal.ansi)    // the chosen palette (palette.h)
#define LILAC PAL_ACCENT            // the accent (ANSI magenta), as the frame's border
#define EDGE PAL_MUTED              // ANSI bright black
#define PILL_BG (pal.surface)       // a step above the background, as a frame's title
#define PILL_HOVER (pal.surface_2)
#define FADE_MS 120

enum { NONE, SIDE, STACK };         // the pill's buttons: split side by side, one above the other
enum { CTL_NONE, CTL_FLOAT, CTL_SPACE, CTL_MAX, CTL_CLOSE };   // the controls, left to right
// without floating panes (meson -Dfloating=false) the pill starts at "space"
#define CTL_FIRST (CARBONIAN_FLOATING ? CTL_FLOAT : CTL_SPACE)
#define CTL_COUNT (CTL_CLOSE - CTL_FIRST + 1)
#define DRIFT 5
#define FRAMES 8                    // floating panes framed at most
#define SHADOW 16                   // how far the shadow reaches, px
#define GLOW 6                      // how far the border's colour spills out, px
#define BAR 4                       // the bar on the left, px
#define TINT 160                    // how far in the wash of colour reaches, px
#define LABEL_PAD 5                 // the title's tag: room on either side of the text, px
#define BG_ACTIVE PAL_BG            // tmux.conf: window-active-style (black: palette 0)...
#define BG_IDLE (pal.idle_bg)       // ...and window-style, the panes that step back

struct frame_slot { struct canvas *c; char key[160]; };                     // the controls float down this far as they fade in

struct pane_handles {
	struct dock *dock;
	bool (*covered)(void *data, const char *pane);
	void *data;
	struct wlr_scene_tree *tree;
	struct wl_event_source *timer;

	// the pill: inside the pane the pointer is near, at the middle of the edge it is near; along
	// a top or bottom edge it lies flat, along a side it stands
	struct canvas *pills[2];            // flat, standing
	struct canvas *pill;                // the one in use
	bool vert;                          // standing
	int pill_h, pill_w;                 // its thickness and length, for this cell height
	int pill_hover;                     // the button drawn lit
	char pane[16];                      // the pane it splits ("": none)
	int pill_x, pill_y;
	int button;                         // the button under the pointer
	float opacity, from, to;            // fading from `from` to `to`
	long fade_start;
	bool pressed;                       // a press went to the pill: so does its release

	// the controls: over the top-right corner of the pane the pointer is in, as a window's
	struct canvas *ctl;
	int ctl_w, ctl_x, ctl_y;
	char ctl_pane[16];
	int ctl_button;                     // the control under the pointer
	int ctl_drawn;                      // what the drawing shows: hover, zoomed, floating, last
	bool ctl_zoomed, ctl_floating, ctl_last;   // the pane's state (last: the session's only pane)
	bool ctl_away;                      // in a space of its own: the arrow points back home
	float ctl_opacity, ctl_from, ctl_to;
	long ctl_start;

	// the border: lit while the pointer is on it or drags it
	struct canvas *line;
	char border;                        // 'v' (a column: panes left and right), 'h', or 0
	bool dragging;
	int drag_at;                        // the row (of a 'v' border) or column the drag began on
	// the drag is ours (not tmux's): the pane before the border takes the pointer's size, and
	// near a pleasant proportion of the two panes' span (1/2, 1/3, 2/3, 1/4, 3/4) it sticks there
	char drag_pane[16];                 // the pane left of (or above) the border
	int drag_from, drag_span;           // its first cell; the two panes and the border, cells
	int drag_size;                      // the size last asked of tmux
	int drag_want;                      // the size the pointer asks for now
	bool resize_waiting;                // a resize asked, tmux has not answered yet
	const char *drag_snap;              // the proportion it sits on, or NULL
	struct canvas *snap_tag;            // that proportion, shown by the pointer

	// the floating panes' frames
	struct wlr_scene_tree *frames;
	struct frame_slot frame[FRAMES];
	struct text_font *label_font;       // the floating panes' titles, small
	int label_px;
	// a floating pane being dragged: tmux redraws it as the pointer goes, and a frame that follows
	// a question later trails behind it; the frames step aside until the drag ends, then fade in
	bool frames_off;
	bool fresh;                         // tmux just answered: the layout is the current one
	float fo, fo_from, fo_to;
	long fo_start;

	// a press on the terminal while a pane floats: tmux may be moving it with the pointer, and
	// says nothing until the drag ends, so the frames ask where it is as the pointer moves
	bool held;
	long asked_at;

	bool debug;                         // /tmp/carbonian-debug-handles: what the pointer finds, logged
	char seen[96];

	bool on;
	double x, y;
	int gx, gy;
};

static long now_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static bool no_input(struct wlr_scene_buffer *buffer, double *sx, double *sy) {
	return false;   // drawn over the terminal, but the pointer is the terminal's (or ours, by hand)
}

// ---- drawing ----

static void fill(pixman_image_t *img, uint32_t rgb, int x, int y, int w, int h) {
	if (w <= 0 || h <= 0) return;
	pixman_color_t c = {
		.red = ((rgb >> 16) & 0xff) * 257, .green = ((rgb >> 8) & 0xff) * 257,
		.blue = (rgb & 0xff) * 257, .alpha = 0xffff,
	};
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, img, &c, 1, &(pixman_rectangle16_t){x, y, w, h});
}

static void capsule_t(pixman_image_t *img, bool vert, uint32_t rgb, int x, int y, int w, int h) {
	controls_capsule(img, vert, rgb, x, y, w, h);
}

static void draw_pill(struct pane_handles *h) {
	pixman_image_t *img = h->pill->image;
	int H = h->pill_h, B = h->pill_w / 2;
	bool v = h->vert;
	canvas_clear(h->pill);
	capsule_t(img, v, EDGE, 0, 0, h->pill_w, H);
	capsule_t(img, v, PILL_BG, 1, 1, h->pill_w - 2, H - 2);
	if (h->pill_hover != NONE) {
		int x = h->pill_hover == SIDE ? 3 : B + 1;
		capsule_t(img, v, PILL_HOVER, x, 3, B - 4, H - 6);
	}
	if (v) fill(img, EDGE, 4, B, H - 8, 1);
	else fill(img, EDGE, B, 4, 1, H - 8);
	// the icons, upright either way: a pane, cut in two the way the button splits it
	int s = (H - 8) & ~1, t = H >= 24 ? 2 : 1;
	for (int k = SIDE; k <= STACK; k++) {
		uint32_t col = h->pill_hover == k ? LILAC : palette[7];
		int a = (k == SIDE ? 0 : B) + (B - s) / 2, c = (H - s) / 2;
		int x = v ? c : a, y = v ? a : c;
		fill(img, col, x, y, s, t);
		fill(img, col, x, y + s - t, s, t);
		fill(img, col, x, y, t, s);
		fill(img, col, x + s - t, y, t, s);
		if (k == SIDE) fill(img, col, x + (s - t) / 2, y, t, s);
		else fill(img, col, x, y + (s - t) / 2, s, t);
	}
	canvas_commit(h->pill);
}

// the controls: the same pill a guest window's frame shows (controls.h)
static void draw_ctl(struct pane_handles *h) {
	struct controls c = {
		.n = 4, .kind = {CONTROL_FLOAT, CONTROL_SPACE, CONTROL_MAX, CONTROL_CLOSE},
		.hover = h->ctl_button == CTL_NONE ? -1 : h->ctl_button - CTL_FIRST, .floating = h->ctl_floating, .away = h->ctl_away,
		.zoomed = h->ctl_zoomed, .close_off = h->ctl_last,
	};
	if (!CARBONIAN_FLOATING) {   // the same, without the float button
		c.n = 3;
		c.kind[0] = CONTROL_SPACE; c.kind[1] = CONTROL_MAX; c.kind[2] = CONTROL_CLOSE;
	}
	canvas_clear(h->ctl);
	controls_draw(h->ctl->image, h->pill_h, &c);
	canvas_commit(h->ctl);
}

static void place_line(struct pane_handles *h, int x, int y, int w, int ht) {
	if (h->line == NULL || h->line->width != w || h->line->height != ht) {
		if (h->line) canvas_destroy(h->line);
		h->line = canvas_create(h->tree, w, ht);
		h->line->node->point_accepts_input = no_input;
		fill(h->line->image, LILAC, 0, 0, w, ht);
		canvas_commit(h->line);
	}
	canvas_set_position(h->line, x, y);
	wlr_scene_node_set_enabled(&h->line->node->node, true);
}

// the proportion the drag sits on, in a small tag by the pointer; NULL hides it
static void snap_tag(struct pane_handles *h, const char *name, double x, double y) {
	if (name != NULL && h->label_font == NULL) {
		h->label_font = text_font_create("JetBrains Mono", 13);
		h->label_px = 13;
	}
	if (name == NULL || h->label_font == NULL) {
		if (h->snap_tag) wlr_scene_node_set_enabled(&h->snap_tag->node->node, false);
		return;
	}
	int cw = text_font_cell_width(h->label_font), ch = text_font_cell_height(h->label_font);
	int w = (int)strlen(name) * cw + 12, ht = ch + 6;
	if (h->snap_tag == NULL || h->snap_tag->width != w || h->snap_tag->height != ht) {
		if (h->snap_tag) canvas_destroy(h->snap_tag);
		h->snap_tag = canvas_create(h->tree, w, ht);
		h->snap_tag->node->point_accepts_input = no_input;
	}
	canvas_clear(h->snap_tag);
	controls_capsule(h->snap_tag->image, false, LILAC, 0, 0, w, ht);
	struct text_grid *g = text_grid_create((int)strlen(name), 1);
	text_grid_style(g, 0, TEXT_DEFAULT, true);
	text_grid_move(g, 0, 0);
	text_grid_puts(g, name);
	text_render(g, h->label_font, palette, h->snap_tag->image, 6, 3, 0, 0, 0, (int)strlen(name) - 1, 1);
	text_grid_destroy(g);
	canvas_commit(h->snap_tag);
	canvas_set_position(h->snap_tag, (int)x + 14, (int)y + 14);
	wlr_scene_node_set_enabled(&h->snap_tag->node->node, true);
}

static void hide_line(struct pane_handles *h) {
	if (h->line) wlr_scene_node_set_enabled(&h->line->node->node, false);
}

// ---- a floating pane's frame ----

// The frame, around the border line tmux draws (its centre: 0..w, 0..h in the frame's own
// coordinates, SHADOW in from the canvas's edges): outside it a shadow, falling a little low,
// and the border's colour spilling out; on its left a bar; inside, from the bar, a faint wash
// of the colour (the active pane only); the bottom-right corner cut at an angle, where the pane
// underneath shows (`under`: its background); the title on the top line, small and uppercase,
// on a tag of its own. The pane's own cells stay the terminal's.
struct frame_look {
	uint32_t rgb;           // the border's colour
	float glow, tint;       // how much it spills out, and washes in
	uint32_t under;         // the background of what is under the cut corner
	int cut;                // the cut, px along each side
	const char *title;
	uint8_t title_fg;       // palette index
	int title_room;         // px the tag may take
};

static void draw_frame(struct pane_handles *h, struct canvas *c, int w, int ht, const struct frame_look *k) {
	float r = ((k->rgb >> 16) & 0xff) / 255.0f, g = ((k->rgb >> 8) & 0xff) / 255.0f, b = (k->rgb & 0xff) / 255.0f;
	float ur = ((k->under >> 16) & 0xff) / 255.0f, ug = ((k->under >> 8) & 0xff) / 255.0f, ub = (k->under & 0xff) / 255.0f;
	for (int y = 0; y < c->height; y++) {
		for (int x = 0; x < c->width; x++) {
			int rx = x - SHADOW, ry = y - SHADOW;
			float a = 0, pr = 0, pg = 0, pb = 0;           // premultiplied
			bool outside = rx < 0 || rx > w || ry < 0 || ry > ht;
			if (outside) {
				float dx = rx < 0 ? -rx : rx > w ? rx - w : 0;
				float dy = ry < 0 ? -ry : ry > ht ? ry - ht : 0;
				int sy = ry - 4;
				float ds_y = sy < 0 ? -sy : sy > ht ? sy - ht : 0;
				float d = sqrtf(dx * dx + dy * dy), ds = sqrtf(dx * dx + ds_y * ds_y);
				float sa = ds < SHADOW ? 0.42f * (1 - ds / SHADOW) * (1 - ds / SHADOW) : 0;
				float ga = d < GLOW ? k->glow * (1 - d / GLOW) * (1 - d / GLOW) : 0;
				a = ga + sa * (1 - ga);
				pr = ga * r;
				pg = ga * g;
				pb = ga * b;
			} else if (k->tint > 0 && rx >= BAR && ry > 0 && ry < ht && rx < TINT) {
				float ta = k->tint * (1 - (float)(rx - BAR) / (TINT - BAR));
				ta *= ta / k->tint;                         // eased: most of it near the bar
				a = ta;
				pr = ta * r;
				pg = ta * g;
				pb = ta * b;
			}
			// the cut corner: beyond the diagonal, what is underneath (the shadow over it)
			int beyond = (rx - w) + (ry - ht) + k->cut;     // > 0: past the diagonal
			if (k->cut > 0 && beyond > 0 && rx >= w - k->cut && ry >= ht - k->cut && rx <= w + 3 && ry <= ht + 3) {   // tmux's line may sit a px or two off the centre
				float keep = 1 - a;
				pr = pr + ur * keep;
				pg = pg + ug * keep;
				pb = pb + ub * keep;
				a = 1;
			}
			if (k->cut > 0 && rx >= w - k->cut && rx <= w && ry >= ht - k->cut && ry <= ht &&
					(beyond == 0 || beyond == 1)) {          // the diagonal, in the border's colour
				pr = r;
				pg = g;
				pb = b;
				a = 1;
			}
			if (rx >= -BAR / 2 && rx < BAR - BAR / 2 && ry >= 0 && ry <= ht) {
				pr = r;                                     // the bar
				pg = g;
				pb = b;
				a = 1;
			}
			c->data[y * (c->stride / 4) + x] = (uint32_t)(a * 255 + 0.5f) << 24 |
				(uint32_t)(pr * 255 + 0.5f) << 16 | (uint32_t)(pg * 255 + 0.5f) << 8 | (uint32_t)(pb * 255 + 0.5f);
		}
	}

	// the title: on the top line, after the bar, on a tag that hides the line under it
	if (k->title[0] && h->label_font != NULL) {
		char up[64];
		int chars = 0;
		int lcw = text_font_cell_width(h->label_font), lch = text_font_cell_height(h->label_font);
		int fit = (k->title_room - 2 * LABEL_PAD) / lcw;
		size_t i = 0, o = 0;
		for (; k->title[i] && o < sizeof up - 4 && chars < fit; chars++) {
			unsigned char ch = (unsigned char)k->title[i];
			size_t len = ch < 0x80 ? 1 : ch < 0xe0 ? 2 : ch < 0xf0 ? 3 : 4;
			if (len == 1 && ch >= 'a' && ch <= 'z') ch -= 'a' - 'A';
			up[o++] = (char)ch;
			for (size_t j = 1; j < len && k->title[i + j]; j++) up[o++] = k->title[i + j];
			i += len;
		}
		up[o] = 0;
		if (chars > 0) {
			int tw = chars * lcw + 2 * LABEL_PAD, th = lch + 2;
			int tx = SHADOW + BAR + 6, ty = SHADOW - th / 2;
			pixman_color_t bg = {
				.red = ((PILL_BG >> 16) & 0xff) * 257, .green = ((PILL_BG >> 8) & 0xff) * 257,
				.blue = (PILL_BG & 0xff) * 257, .alpha = 0xffff,
			};
			pixman_image_fill_rectangles(PIXMAN_OP_SRC, c->image, &bg, 1, &(pixman_rectangle16_t){tx, ty, tw, th});
			struct text_grid *grid = text_grid_create(chars, 1);
			text_grid_style(grid, k->title_fg, TEXT_DEFAULT, true);
			text_grid_move(grid, 0, 0);
			text_grid_puts(grid, up);
			text_render(grid, h->label_font, palette, c->image, tx + LABEL_PAD, ty + 1, 0, 0, 0, chars - 1, 1);
			text_grid_destroy(grid);
		}
	}
	canvas_commit(c);
}

static void frames_opacity(struct pane_handles *h) {
	for (int i = 0; i < FRAMES; i++) {
		if (h->frame[i].c) canvas_set_opacity(h->frame[i].c, h->fo);
	}
}

static void frames_fade_to(struct pane_handles *h, float to) {
	if (h->fo_to == to) return;
	h->fo_from = h->fo;
	h->fo_to = to;
	h->fo_start = now_ms();
	wl_event_source_timer_update(h->timer, 1);
}

void pane_handles_frames(struct pane_handles *h, bool show, int gx, int gy, struct wlr_scene_node *term) {
	const struct dock_state *st = dock_get(h->dock);
	int n = 0;
	bool fresh = h->fresh;
	h->fresh = false;
	if (h->frames_off && !h->held && fresh) {   // the drag is over: back where tmux left the pane
		h->frames_off = false;
		h->fo = 0;
		frames_opacity(h);
		frames_fade_to(h, 1);
	}
	if (term != NULL) wlr_scene_node_place_above(&h->frames->node, term);
	if (show && st->valid && st->cell_w > 0 && st->cell_h > 0) {
		int cw = st->cell_w, ch = st->cell_h;
		for (int i = 0; i < st->npanes && n < FRAMES; i++) {
			const struct dock_pane *p = &st->panes[i];
			if (!p->window_active || !p->floating || p->zoomed) continue;
			int x0 = gx + (p->left - 1) * cw + cw / 2, y0 = gy + (p->top - 1) * ch + ch / 2;
			int x1 = gx + (p->left + p->width) * cw + cw / 2, y1 = gy + (p->top + p->height) * ch + ch / 2;
			int w = x1 - x0, ht = y1 - y0;
			// what is under the cut corner: the tiled pane there, active or not
			bool under_active = false;
			for (int j = 0; j < st->npanes; j++) {
				const struct dock_pane *q = &st->panes[j];
				int cx = p->left + p->width, cy = p->top + p->height;
				if (q->window_active && !q->floating && cx >= q->left && cx < q->left + q->width &&
						cy >= q->top && cy < q->top + q->height) under_active = q->active;
			}
			char key[160];
			snprintf(key, sizeof key, "%d %d %d %d %d %d %s", x0, y0, w, ht, p->active, under_active, p->title);
			struct frame_slot *f = &h->frame[n++];
			if (h->held && f->c != NULL && strcmp(key, f->key) != 0) h->frames_off = true;   // moving
			if (h->frames_off) continue;
			if (f->c == NULL || strcmp(key, f->key) != 0) {
				int cwid = w + 2 * SHADOW, chei = ht + 2 * SHADOW;
				if (f->c == NULL || f->c->width != cwid || f->c->height != chei) {
					if (f->c) canvas_destroy(f->c);
					f->c = canvas_create(h->frames, cwid, chei);
					f->c->node->point_accepts_input = no_input;
					canvas_set_opacity(f->c, h->fo);
				}
				// the colours of tmux's border: the active pane's lilac, the others' grey
				int px = ch * 3 / 5 < 10 ? 10 : ch * 3 / 5;
				if (h->label_font == NULL || h->label_px != px) {
					if (h->label_font) text_font_destroy(h->label_font);
					h->label_font = text_font_create("JetBrains Mono", px);
					h->label_px = px;
				}
				struct frame_look look = {
					.rgb = p->active ? LILAC : EDGE, .glow = p->active ? 0.38f : 0.22f,
					.tint = p->active ? 0.05f : 0, .under = under_active ? BG_ACTIVE : BG_IDLE,
					.cut = cw, .title = p->title, .title_fg = p->active ? 5 : 8,
					.title_room = w - BAR - 6 - h->ctl_w - 3 * cw,
				};
				draw_frame(h, f->c, w, ht, &look);
				snprintf(f->key, sizeof f->key, "%s", key);
			}
			canvas_set_position(f->c, x0 - SHADOW, y0 - SHADOW);
			wlr_scene_node_set_enabled(&f->c->node->node, true);
		}
	}
	for (int i = h->frames_off ? 0 : n; i < FRAMES; i++) {
		if (h->frame[i].c) wlr_scene_node_set_enabled(&h->frame[i].c->node->node, false);
	}
}

// ---- the pill fades in and out ----

static void fade_to(struct pane_handles *h, float to) {
	if (h->to == to) return;
	h->from = h->opacity;
	h->to = to;
	h->fade_start = now_ms();
	wl_event_source_timer_update(h->timer, 1);
}

static void ctl_fade_to(struct pane_handles *h, float to) {
	if (h->ctl_to == to) return;
	h->ctl_from = h->ctl_opacity;
	h->ctl_to = to;
	h->ctl_start = now_ms();
	wl_event_source_timer_update(h->timer, 1);
}

// the controls: as visible as they are far in, floating down the last few pixels into place
static void ctl_show(struct pane_handles *h) {
	if (h->ctl == NULL) return;
	float o = h->ctl_opacity, e = o * (2 - o);   // ease out
	canvas_set_opacity(h->ctl, o);
	canvas_set_position(h->ctl, h->ctl_x, h->ctl_y - (int)lroundf((1 - e) * DRIFT));
	wlr_scene_node_set_enabled(&h->ctl->node->node, o > 0);
}

static int fade_tick(void *data) {
	struct pane_handles *h = data;
	long now = now_ms();
	float t = anim_t(now - h->fade_start, FADE_MS);
	if (t > 1) t = 1;
	h->opacity = h->from + (h->to - h->from) * t;
	if (h->pill) {
		canvas_set_opacity(h->pill, h->opacity);
		wlr_scene_node_set_enabled(&h->pill->node->node, h->opacity > 0);
	}
	float u = anim_t(now - h->ctl_start, FADE_MS);
	if (u > 1) u = 1;
	h->ctl_opacity = h->ctl_from + (h->ctl_to - h->ctl_from) * u;
	ctl_show(h);
	float v = anim_t(now - h->fo_start, FADE_MS);
	if (v > 1) v = 1;
	h->fo = h->fo_from + (h->fo_to - h->fo_from) * v;
	frames_opacity(h);
	if (t < 1 || u < 1 || v < 1) wl_event_source_timer_update(h->timer, 16);
	return 0;
}

// ---- where things are ----

// the panes on screen: the active window's tiled ones (a zoomed window shows one)
static bool visible(const struct dock_pane *p) {
	return p->window_active && !p->floating && (!p->zoomed || p->active);
}

static bool in_pane(const struct dock_state *st, int cx, int cy) {
	for (int i = 0; i < st->npanes; i++) {
		const struct dock_pane *p = &st->panes[i];
		if (visible(p) && cx >= p->left && cx < p->left + p->width && cy >= p->top && cy < p->top + p->height)
			return true;
	}
	return false;
}

// a border cell: in no pane, between two (left and right: 'v'; above and below: 'h')
static char border_at(const struct dock_state *st, int cx, int cy) {
	if (cx < 0 || cy < 0 || cx >= st->cols || cy >= st->win_rows || in_pane(st, cx, cy)) return 0;
	if (in_pane(st, cx - 1, cy) && in_pane(st, cx + 1, cy)) return 'v';
	if (in_pane(st, cx, cy - 1) && in_pane(st, cx, cy + 1)) return 'h';
	return 0;
}

// light the border through cell (cx, cy): its whole run between the two panes
// light tmux's border through cell (cx, cy), its whole run; at: the column (row) to light it
// at instead, as long as it runs (a drag: where the pointer wants it), or -1
static void light_border(struct pane_handles *h, const struct dock_state *st, char kind, int cx, int cy, int at) {
	int cw = st->cell_w, ch = st->cell_h, a = kind == 'v' ? cy : cx, b = a;
	if (kind == 'v') {
		while (border_at(st, cx, a - 1) == 'v') a--;
		while (border_at(st, cx, b + 1) == 'v') b++;
		place_line(h, h->gx + (at >= 0 ? at : cx) * cw + cw / 2 - 1, h->gy + a * ch, 2, (b - a + 1) * ch);
	} else {
		while (border_at(st, a - 1, cy) == 'h') a--;
		while (border_at(st, b + 1, cy) == 'h') b++;
		place_line(h, h->gx + a * cw, h->gy + (at >= 0 ? at : cy) * ch + ch / 2 - 1, (b - a + 1) * cw, 2);
	}
}

// the pane and the edge the pointer is nearest the middle of (within reach), and where the pill
// goes: inside the pane, against that edge, so it is clear which pane it splits
static const struct dock_pane *pill_pane(struct pane_handles *h, const struct dock_state *st, bool *vert) {
	int cw = st->cell_w, ch = st->cell_h, L = h->pill_w, H = h->pill_h;
	const struct dock_pane *best = NULL;
	double best_d = 0;
	for (int i = 0; i < st->npanes; i++) {
		const struct dock_pane *p = &st->panes[i];
		if (!visible(p) || h->covered(h->data, p->id)) continue;
		int px = h->gx + p->left * cw, py = h->gy + p->top * ch, pw = p->width * cw, ph = p->height * ch;
		for (int e = 0; e < 4; e++) {             // top, bottom, left, right
			bool v = e >= 2;
			if ((v ? ph : pw) < L + 2 * (v ? ch : cw) || (v ? pw : ph) < 2 * H) continue;   // no room
			int x, y, w = v ? H : L, ht = v ? L : H;
			if (!v) {
				x = px + (pw - L) / 2;
				y = e == 0 ? py + 2 : py + ph - H - 2;
			} else {
				y = py + (ph - L) / 2;
				x = e == 2 ? px + 2 : px + pw - H - 2;
			}
			// reach: a few cells along the edge, about a cell across it (out over the border too)
			int rx = v ? cw + cw / 2 : 4 * cw, ry = v ? 3 * ch : ch;
			if (h->x < x - rx || h->x >= x + w + rx || h->y < y - ry || h->y >= y + ht + ry) continue;
			double dx = h->x - (x + w / 2.0), dy = h->y - (y + ht / 2.0), d = dx * dx + dy * dy;
			if (best == NULL || d < best_d) {
				best = p;
				best_d = d;
				*vert = v;
				h->pill_x = x;
				h->pill_y = y;
			}
		}
	}
	return best;
}

// the pane the pointer is in (a floating one over the tiled ones), when it is near enough its
// top-right corner for the controls, and where they go
static const struct dock_pane *ctl_pane(struct pane_handles *h, const struct dock_state *st) {
	int cw = st->cell_w, ch = st->cell_h;
	const struct dock_pane *best = NULL;
	for (int i = 0; i < st->npanes; i++) {
		const struct dock_pane *p = &st->panes[i];
		if (!p->window_active || (p->zoomed && !p->active) || h->covered(h->data, p->id)) continue;
		int px = h->gx + p->left * cw, py = h->gy + p->top * ch, pw = p->width * cw, ph = p->height * ch;
		if (h->x < px || h->x >= px + pw || h->y < py - ch || h->y >= py + ph) continue;
		if (best == NULL || (p->floating && (!best->floating || p->z > best->z))) best = p;
	}
	if (best == NULL) return NULL;
	int px = h->gx + best->left * cw, py = h->gy + best->top * ch, pw = best->width * cw;
	if (pw < h->ctl_w + 2 * cw) return NULL;
	h->ctl_x = px + pw - h->ctl_w - 4;
	// a floating pane: on its border, where a window's buttons are (its title is on the left);
	// a tiled one: just inside its top edge
	h->ctl_y = best->floating && best->top > 0 ? py - ch + (ch - h->pill_h) / 2 : py + 2;
	if (h->x < h->ctl_x - 6 * cw || h->y >= h->ctl_y + h->pill_h + 2 * ch) return NULL;
	return best;
}

// ask tmux for the size the pointer wants; the next waits for its answer (pane_handles_new_layout)
static void drag_resize(struct pane_handles *h) {
	char size[16];
	snprintf(size, sizeof size, "%d", h->drag_want);
	dock_command(h->dock, "resize-pane", "-t", h->drag_pane, h->border == 'v' ? "-x" : "-y", size, NULL);
	dock_refresh(h->dock);
	h->drag_size = h->drag_want;
	h->resize_waiting = true;
}

const char *pane_handles_motion(struct pane_handles *h, bool on, double x, double y, int gx, int gy) {
	const struct dock_state *st = dock_get(h->dock);
	h->on = on;
	if (h->held) {
		long now = now_ms();
		if (now - h->asked_at >= 30) {          // about one question per frame at most
			h->asked_at = now;
			dock_refresh(h->dock);
		}
	}
	h->x = x;
	h->y = y;
	h->gx = gx;
	h->gy = gy;
	if (!on || !st->valid || st->cell_w <= 0 || st->cell_h <= 0) {
		h->button = NONE;
		h->ctl_button = CTL_NONE;
		fade_to(h, 0);
		ctl_fade_to(h, 0);
		if (h->dragging) return h->border == 'h' ? "row-resize" : "col-resize";
		h->border = 0;
		hide_line(h);
		return NULL;
	}
	int cw = st->cell_w, ch = st->cell_h;
	int H = ch < 16 ? 16 : ch > 28 ? 28 : ch;
	if (h->pill == NULL || h->pill_h != H) {
		h->pill_h = H;
		h->pill_w = 2 * (H + H / 2) + 2;
		for (int v = 0; v < 2; v++) {
			if (h->pills[v]) canvas_destroy(h->pills[v]);
			h->pills[v] = canvas_create(h->tree, v ? H : h->pill_w, v ? h->pill_w : H);
			h->pills[v]->node->point_accepts_input = no_input;
			wlr_scene_node_set_enabled(&h->pills[v]->node->node, false);
		}
		h->pill = h->pills[h->vert];
		h->pill_hover = -1;
		if (h->ctl) canvas_destroy(h->ctl);
		h->ctl_w = controls_width(H, CTL_COUNT);
		h->ctl = canvas_create(h->tree, h->ctl_w, H);
		h->ctl->node->point_accepts_input = no_input;
		h->ctl_drawn = -1;
		ctl_show(h);
	}
	int cx = (int)floor((x - gx) / cw), cy = (int)floor((y - gy) / ch);

	// a drag in progress: the pane before the border takes the pointer's size, sticking near the
	// proportions; tmux moves the border, and the light follows it there
	if (h->dragging && h->drag_pane[0]) {
		int want = (h->border == 'v' ? cx : cy) - h->drag_from;
		int usable = h->drag_span - 1;    // the two panes, without the border between them
		static const struct { float f; const char *name; } snaps[] = {
			{1 / 2.0f, "1/2"}, {1 / 3.0f, "1/3"}, {2 / 3.0f, "2/3"}, {1 / 4.0f, "1/4"}, {3 / 4.0f, "3/4"},
		};
		h->drag_snap = NULL;
		int reach = usable / 40 > 1 ? usable / 40 : 1;   // about 2.5% of the span, a cell at least
		for (size_t i = 0; i < sizeof snaps / sizeof snaps[0]; i++) {
			int at = (int)lroundf(snaps[i].f * usable);
			if (abs(want - at) <= reach) {
				want = at;
				h->drag_snap = snaps[i].name;
				break;
			}
		}
		if (want < 2) want = 2;
		if (want > usable - 2) want = usable - 2;
		h->drag_want = want;
		if (want != h->drag_size && !h->resize_waiting) drag_resize(h);
		snap_tag(h, h->drag_snap, x, y);
	}
	if (h->dragging) {
		// the border as tmux has it now (the pointer may be cells ahead of it), lit where the
		// pointer wants it
		const struct dock_pane *dp = h->drag_pane[0] ? dock_pane_by_id(h->dock, h->drag_pane) : NULL;
		if (dp != NULL) {
			int bx = h->border == 'v' ? dp->left + dp->width : h->drag_at;
			int by = h->border == 'v' ? h->drag_at : dp->top + dp->height;
			if (border_at(st, bx, by) == h->border) {
				light_border(h, st, h->border, bx, by, h->drag_from + h->drag_want);
				goto lit;
			}
		}
		for (int d = 0; d <= 3; d++) {
			for (int s = -1; s <= 1; s += 2) {
				int bx = h->border == 'v' ? cx + s * d : h->drag_at;
				int by = h->border == 'v' ? h->drag_at : cy + s * d;
				if (border_at(st, bx, by) == h->border) {
					light_border(h, st, h->border, bx, by, -1);
					goto lit;
				}
			}
		}
	lit:
		return h->border == 'h' ? "row-resize" : "col-resize";
	}

	// the controls first: near a pane's top-right corner they are what shows (not while a floating
	// pane is dragged: they would trail it)
	const struct dock_pane *c = h->frames_off ? NULL : ctl_pane(h, st);
	if (h->debug) {
		char now[96];
		snprintf(now, sizeof now, "%s %d,%d %d", c ? c->id : "-", cx, cy, st->npanes);
		if (strcmp(now, h->seen) != 0) {
			snprintf(h->seen, sizeof h->seen, "%s", now);
			fprintf(stderr, "handles: at %.0f,%.0f cell %d,%d grid %d,%d: controls %s", x, y, cx, cy, gx, gy,
				c ? c->id : "none");
			for (int i = 0; i < st->npanes; i++) {
				const struct dock_pane *q = &st->panes[i];
				fprintf(stderr, " | %s%s%s %d,%d %dx%d z%d", q->id, q->window_active ? "" : "(hidden)",
					q->floating ? "(float)" : "", q->left, q->top, q->width, q->height, q->z);
			}
			fprintf(stderr, "\n");
		}
	}
	if (c != NULL) {
		snprintf(h->ctl_pane, sizeof h->ctl_pane, "%s", c->id);
		h->ctl_zoomed = c->zoomed;
		h->ctl_floating = c->floating;
		h->ctl_last = st->npanes <= 1;
		h->ctl_away = c->home[0] != 0;
		h->ctl_button = CTL_NONE;
		int k = controls_at(h->pill_h, CTL_COUNT, x - h->ctl_x, y - h->ctl_y);   // -1: none
		h->ctl_button = k < 0 ? CTL_NONE : CTL_FIRST + k;
		int drawn = h->ctl_button | h->ctl_zoomed << 4 | h->ctl_floating << 5 | h->ctl_last << 6 | h->ctl_away << 7;
		if (drawn != h->ctl_drawn) {
			h->ctl_drawn = drawn;
			draw_ctl(h);
		}
		ctl_show(h);
		ctl_fade_to(h, 1);
		h->button = NONE;
		fade_to(h, 0);
		h->border = 0;
		hide_line(h);
		return h->ctl_button != CTL_NONE && !(h->ctl_button == CTL_CLOSE && h->ctl_last) ? "pointer" : NULL;
	}
	h->ctl_button = CTL_NONE;
	ctl_fade_to(h, 0);

	bool vert = false;
	const struct dock_pane *p = pill_pane(h, st, &vert);
	if (p != NULL) {
		snprintf(h->pane, sizeof h->pane, "%s", p->id);
		if (vert != h->vert) {                   // the other pill takes over, as visible as this was
			wlr_scene_node_set_enabled(&h->pill->node->node, false);
			h->vert = vert;
			h->pill = h->pills[vert];
			h->pill_hover = -1;
			canvas_set_opacity(h->pill, h->opacity);
			wlr_scene_node_set_enabled(&h->pill->node->node, h->opacity > 0);
		}
		canvas_set_position(h->pill, h->pill_x, h->pill_y);
		h->button = NONE;
		double along = vert ? y - h->pill_y : x - h->pill_x, across = vert ? x - h->pill_x : y - h->pill_y;
		if (along >= 0 && along < h->pill_w && across >= 0 && across < h->pill_h)
			h->button = along < h->pill_w / 2 ? SIDE : STACK;
		if (h->button != h->pill_hover) {
			h->pill_hover = h->button;
			draw_pill(h);
		}
		fade_to(h, 1);
		// within the pill's reach but on a border: that is still the border's
		h->border = h->button == NONE ? border_at(st, cx, cy) : 0;
		if (h->border) {
			light_border(h, st, h->border, cx, cy, -1);
			h->drag_at = h->border == 'v' ? cy : cx;
			return h->border == 'v' ? "col-resize" : "row-resize";
		}
		hide_line(h);
		return h->button != NONE ? "pointer" : NULL;
	}
	h->button = NONE;
	fade_to(h, 0);

	h->border = border_at(st, cx, cy);
	if (h->border) {
		light_border(h, st, h->border, cx, cy, -1);
		h->drag_at = h->border == 'v' ? cy : cx;
		return h->border == 'v' ? "col-resize" : "row-resize";
	}
	hide_line(h);
	return NULL;
}

bool pane_handles_press(struct pane_handles *h) {
	if (h->ctl_button != CTL_NONE && h->ctl_pane[0] && h->ctl_to > 0) {
		if (h->ctl_button == CTL_FLOAT) {
			dock_float_pane(h->dock, h->ctl_pane);
		} else if (h->ctl_button == CTL_SPACE) {
			dock_space_pane(h->dock, h->ctl_pane, false);
		} else if (h->ctl_button == CTL_MAX) {
			dock_command(h->dock, "resize-pane", "-Z", "-t", h->ctl_pane, NULL);
		} else if (!h->ctl_last) {     // closing the session's only pane would end the session
			dock_command(h->dock, "kill-pane", "-t", h->ctl_pane, NULL);
		}
		dock_refresh(h->dock);
		h->pressed = true;
		return true;
	}
	if (h->button != NONE && h->pane[0] && h->to > 0) {
		// the new pane starts where the split one is (its shell's directory)
		dock_command(h->dock, "split-window", h->button == SIDE ? "-h" : "-v", "-t", h->pane,
			"-c", "'#{pane_current_path}'", NULL);
		dock_refresh(h->dock);
		h->pressed = true;
		h->button = NONE;
		fade_to(h, 0);
		return true;
	}
	if (h->border) {
		h->dragging = true;
		// the panes on either side of the border, where the pointer took it
		const struct dock_state *bs = dock_get(h->dock);
		int cw = bs->cell_w, ch = bs->cell_h;
		if (cw > 0 && ch > 0) {
			int cx = (int)floor((h->x - h->gx) / cw), cy = (int)floor((h->y - h->gy) / ch);
			const struct dock_pane *a = NULL, *b = NULL;
			for (int i = 0; i < bs->npanes; i++) {
				const struct dock_pane *p = &bs->panes[i];
				if (!visible(p)) continue;
				bool across = h->border == 'v' ? (cy >= p->top && cy < p->top + p->height)
					: (cx >= p->left && cx < p->left + p->width);
				if (!across) continue;
				if (h->border == 'v' && p->left + p->width == cx) a = p;
				if (h->border == 'v' && p->left == cx + 1) b = p;
				if (h->border == 'h' && p->top + p->height == cy) a = p;
				if (h->border == 'h' && p->top == cy + 1) b = p;
			}
			if (a != NULL && b != NULL) {
				snprintf(h->drag_pane, sizeof h->drag_pane, "%s", a->id);
				h->drag_from = h->border == 'v' ? a->left : a->top;
				h->drag_span = h->border == 'v' ? b->left + b->width - a->left : b->top + b->height - a->top;
				h->drag_size = h->drag_want = h->border == 'v' ? a->width : a->height;
				h->resize_waiting = false;
				h->pressed = true;   // the press and its release are ours, not tmux's
				fade_to(h, 0);       // the pills step aside while the border moves
				ctl_fade_to(h, 0);
				return true;
			}
		}
	}
	const struct dock_state *st = dock_get(h->dock);
	for (int i = 0; h->on && i < st->npanes; i++) {
		if (st->panes[i].window_active && st->panes[i].floating) h->held = true;
	}
	return false;
}

void pane_handles_new_layout(struct pane_handles *h) {
	h->fresh = true;
	if (h->resize_waiting) {   // tmux has the last size: the pointer's latest, if it moved on
		h->resize_waiting = false;
		if (h->dragging && h->drag_pane[0] && h->drag_want != h->drag_size) drag_resize(h);
	}
}

bool pane_handles_release(struct pane_handles *h) {
	if (h->held) {
		h->held = false;
		dock_refresh(h->dock);              // where the drag left it
	}
	bool ours = h->pressed;
	h->pressed = false;
	if (h->dragging && h->drag_pane[0] && h->drag_want != h->drag_size) drag_resize(h);   // where it was let go
	h->resize_waiting = false;
	if (h->dragging) {
		h->dragging = false;
		h->border = 0;
		h->drag_pane[0] = 0;
		hide_line(h);
		snap_tag(h, NULL, 0, 0);
	}
	return ours;
}

struct pane_handles *pane_handles_create(struct wl_event_loop *loop, struct wlr_scene_tree *parent,
		struct wlr_scene_tree *space, struct dock *dock, bool (*covered)(void *data, const char *pane),
		void *data) {
	struct pane_handles *h = calloc(1, sizeof(*h));
	h->frames = wlr_scene_tree_create(space);
	h->fo = h->fo_to = 1;
	h->dock = dock;
	h->covered = covered;
	h->data = data;
	h->tree = wlr_scene_tree_create(parent);
	h->timer = wl_event_loop_add_timer(loop, fade_tick, h);
	h->debug = access("/tmp/carbonian-debug-handles", F_OK) == 0;
	return h;
}

void pane_handles_destroy(struct pane_handles *h) {
	if (h == NULL) return;
	wl_event_source_remove(h->timer);
	for (int v = 0; v < 2; v++) {
		if (h->pills[v]) canvas_destroy(h->pills[v]);
	}
	if (h->line) canvas_destroy(h->line);
	if (h->ctl) canvas_destroy(h->ctl);
	if (h->snap_tag) canvas_destroy(h->snap_tag);
	for (int i = 0; i < FRAMES; i++) {
		if (h->frame[i].c) canvas_destroy(h->frame[i].c);
	}
	wlr_scene_node_destroy(&h->frames->node);
	if (h->label_font) text_font_destroy(h->label_font);
	wlr_scene_node_destroy(&h->tree->node);
	free(h);
}

void pane_handles_repaint(struct pane_handles *h) {
	h->pill_hover = -1;
	h->ctl_drawn = -1;
	for (int i = 0; i < FRAMES; i++) h->frame[i].key[0] = 0;
	if (h->line) canvas_destroy(h->line);   // made again, in the new accent
	h->line = NULL;
	if (h->snap_tag) canvas_destroy(h->snap_tag);
	h->snap_tag = NULL;
	if (h->pill) draw_pill(h);
	if (h->ctl) draw_ctl(h);
}
