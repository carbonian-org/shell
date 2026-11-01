// The overview: see overview.h.
//
// What it is made of, so that nothing big is drawn on the CPU or sent to the GPU again while it
// is open (a full-screen canvas was 8 MB to upload at each hover and each key typed: tens of ms
// on a Pi 2): the shade is a rectangle of the scene; each tile has a small canvas for its frame
// and its name, drawn again only when it is chosen or let go; the pictures are buffers the scene
// scales; the search has a canvas of its own, drawn again when what it shows changes.
#include "anim.h"
#include "overview.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "canvas.h"
#include "palette.h"
#include "wallpaper.h"

#define palette (pal.ansi)    // the chosen palette (palette.h)
#define LILAC PAL_ACCENT
#define LILAC_HI PAL_HIGHLIGHT
#define EDGE PAL_MUTED
#define TILE_BG PAL_BG
#define SHADE (pal.idle_bg)
#define FADE_MS 160
#define MAX_SPACES 16
#define PANEL_TILES 3               // the widgets, the hot spot, the monitor: tiles after the spaces
#define MAX_ITEMS 64
#define MAX_SHOWN 8                 // results listed at once
#define GLOW 8                      // room around a tile for its frame and its glow, px

struct tile {
	int index;                          // the space (window index), or OVERVIEW_WIDGETS
	int x, y, w, h;                     // on the screen (from its corner)
	struct canvas *frame;               // its frame, glow and name, around and under it
	int drawn;                          // how the frame was drawn (chosen, active), -1: not yet
	struct wlr_scene_tree *tree;        // over the shade, fading with it:
	struct wlr_scene_rect *bg;          //   a plain tile while there is no picture
	struct wlr_scene_buffer *pic;       //   the picture, scaled to the tile by the GPU
	struct wlr_scene_rect *dim;         //   searching: the spaces where nothing matches step back
};

struct overview {
	struct wlr_scene_tree *parent;
	struct text_font *font;
	struct wlr_scene_rect *shade;       // over the whole screen; solid once faded in
	struct wlr_scene_buffer *wall;      // the wallpaper, on the shade
	struct canvas *search;              // what is typed, and what it finds
	char search_drawn[160];             // what the search canvas shows now
	int search_x, search_y;
	struct { int index; struct wlr_buffer *pic; } kept[MAX_SPACES];
	int nkept;
	struct tile tiles[MAX_SPACES + PANEL_TILES];
	int ntiles;
	int active, choice;
	struct wlr_buffer *widgets;         // shown now (locked until hidden)
	struct wlr_buffer *hotspot, *monitor;   // the hot spot's and the monitor's, beside the widgets
	bool no_widgets;                    // widgets.conf "enabled no": their tile is left out
	struct wlr_box screen;
	bool open;
	struct wl_event_source *timer;
	long start;
	float o, from, to;
	void (*hidden)(void *data);         // told when faded out
	void *hidden_data;

	struct overview_item items[MAX_ITEMS];
	int nitems;
	char query[64];
	int found[MAX_ITEMS], nfound, pick;
};

static long now_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static void fill(pixman_image_t *img, uint32_t rgb, float a, int x, int y, int w, int h) {
	if (w <= 0 || h <= 0) return;
	pixman_color_t c = {
		.red = (uint16_t)(((rgb >> 16) & 0xff) * 257 * a), .green = (uint16_t)(((rgb >> 8) & 0xff) * 257 * a),
		.blue = (uint16_t)((rgb & 0xff) * 257 * a), .alpha = (uint16_t)(0xffff * a),
	};
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, img, &c, 1, &(pixman_rectangle16_t){x, y, w, h});
}

static void frame_box(pixman_image_t *img, uint32_t rgb, int x, int y, int w, int h, int t) {
	fill(img, rgb, 1, x - t, y - t, w + 2 * t, t);
	fill(img, rgb, 1, x - t, y + h, w + 2 * t, t);
	fill(img, rgb, 1, x - t, y, t, h);
	fill(img, rgb, 1, x + w, y, t, h);
}

static void rgba(uint32_t rgb, float a, float out[4]) {   // premultiplied
	out[0] = ((rgb >> 16) & 0xff) / 255.0f * a;
	out[1] = ((rgb >> 8) & 0xff) / 255.0f * a;
	out[2] = (rgb & 0xff) / 255.0f * a;
	out[3] = a;
}

static struct wlr_buffer *kept_of(struct overview *o, int index) {
	for (int i = 0; i < o->nkept; i++) {
		if (o->kept[i].index == index) return o->kept[i].pic;
	}
	return NULL;
}

struct wlr_buffer *overview_picture(const struct overview *o, int index) {
	for (int i = 0; i < o->nkept; i++) {
		if (o->kept[i].index == index) return o->kept[i].pic;
	}
	return NULL;
}

void overview_keep(struct overview *o, int index, struct wlr_buffer *picture) {
	if (picture == NULL) return;
	for (int i = 0; i < o->nkept; i++) {
		if (o->kept[i].index == index) {
			wlr_buffer_unlock(o->kept[i].pic);
			o->kept[i].pic = picture;
			return;
		}
	}
	if (o->nkept == MAX_SPACES) {   // full: the oldest goes
		wlr_buffer_unlock(o->kept[0].pic);
		memmove(&o->kept[0], &o->kept[1], sizeof o->kept[0] * (MAX_SPACES - 1));
		o->nkept--;
	}
	o->kept[o->nkept].index = index;
	o->kept[o->nkept].pic = picture;
	o->nkept++;
}

static void draw(struct overview *o);
static void draw_tile(struct overview *o, const struct tile *t);

// new pictures (every second while open): the tiles show them
void overview_refresh(struct overview *o) {
	if (!o->open) return;
	for (int i = 0; i < o->ntiles; i++) draw_tile(o, &o->tiles[i]);
}

// text from (x, y) of an image, left aligned
static void text_at(struct overview *o, pixman_image_t *img, const char *text, uint8_t fg, bool bold, int x, int y) {
	if (o->font == NULL || text[0] == 0) return;
	int n = 0;
	for (const char *c = text; *c; c++) n += ((unsigned char)*c & 0xc0) != 0x80;
	struct text_grid *g = text_grid_create(n, 1);
	text_grid_style(g, fg, TEXT_DEFAULT, bold);
	text_grid_move(g, 0, 0);
	text_grid_puts(g, text);
	text_render(g, o->font, palette, img, x, y, 0, 0, 0, n - 1, 1);
	text_grid_destroy(g);
}

static bool contains(const char *hay, const char *needle) {   // ASCII case folded
	if (needle[0] == 0) return true;
	for (; *hay; hay++) {
		const char *h = hay, *n = needle;
		while (*h && *n && ((*h | 0x20) == (*n | 0x20) || *h == *n)) {
			h++;
			n++;
		}
		if (*n == 0) return true;
	}
	return false;
}

static void search(struct overview *o) {
	o->nfound = 0;
	if (o->query[0] == 0) return;
	for (int i = 0; i < o->nitems; i++) {
		const struct overview_item *it = &o->items[i];
		if (contains(it->command, o->query) || contains(it->title, o->query) || contains(it->window_name, o->query))
			o->found[o->nfound++] = i;
	}
	if (o->pick >= o->nfound) o->pick = o->nfound > 0 ? o->nfound - 1 : 0;
	if (o->nfound > 0) o->choice = o->items[o->found[o->pick]].space;
}

static bool space_found(const struct overview *o, int space) {
	for (int i = 0; i < o->nfound; i++) {
		if (o->items[o->found[i]].space == space) return true;
	}
	return false;
}

// below the spaces: what is typed, and the programs it finds (its own canvas, drawn again only
// when what it shows changes)
static void draw_search(struct overview *o) {
	if (o->search == NULL || o->font == NULL) return;
	char now[sizeof o->search_drawn];
	snprintf(now, sizeof now, "%d %d %d %s", o->nitems, o->nfound, o->pick, o->query);
	if (strcmp(now, o->search_drawn) == 0) return;
	snprintf(o->search_drawn, sizeof o->search_drawn, "%s", now);
	struct canvas *c = o->search;
	pixman_image_t *img = c->image;
	canvas_clear(c);
	if (o->nitems > 0) {
		int cw = text_font_cell_width(o->font), lh = text_font_cell_height(o->font), w = c->width;
		int x = 1, y = 1;   // the box inside its 1 px frame
		fill(img, TILE_BG, 1, x, y, w - 2, lh + 14);
		frame_box(img, o->query[0] ? LILAC : EDGE, x, y, w - 2, lh + 14, 1);
		if (o->query[0]) {
			text_at(o, img, "find", 13, true, x + cw, y + 7);
			text_at(o, img, o->query, 15, false, x + 6 * cw, y + 7);
			int n = 0;
			for (const char *ch = o->query; *ch; ch++) n += ((unsigned char)*ch & 0xc0) != 0x80;
			fill(img, LILAC, 1, x + (6 + n) * cw, y + 5, 2, lh + 4);   // the caret
		} else {
			text_at(o, img, "type to find a program", 8, false, x + cw, y + 7);
		}
		if (o->query[0]) {
			int ry = y + lh + 24;
			if (o->nfound == 0) {
				text_at(o, img, "nothing runs by that name", 8, false, x + cw, ry);
			} else {
				int first = o->pick >= MAX_SHOWN ? o->pick - MAX_SHOWN + 1 : 0;
				for (int k = first; k < o->nfound && k < first + MAX_SHOWN; k++) {
					const struct overview_item *it = &o->items[o->found[k]];
					bool picked = k == o->pick;
					if (picked) fill(img, LILAC, 0.22f, x, ry - 3, w - 2, lh + 6);
					char space[16];
					snprintf(space, sizeof space, "%d", it->space);
					text_at(o, img, space, picked ? 13 : 8, true, x + cw, ry);
					text_at(o, img, it->command, picked ? 15 : 7, true, x + 5 * cw, ry);
					text_at(o, img, it->title, 8, false, x + 22 * cw, ry);
					ry += lh + 6;
				}
			}
		}
	}
	canvas_commit(c);
}

// a tile's frame and name, drawn again only when it is chosen or let go
static void draw_frame(struct overview *o, struct tile *t) {
	bool chosen = t->index == o->choice, active = t->index == o->active;
	int state = chosen | active << 1;
	if (t->frame == NULL || t->drawn == state) return;
	t->drawn = state;
	struct canvas *c = t->frame;
	pixman_image_t *img = c->image;
	canvas_clear(c);
	int x = GLOW, y = GLOW;
	if (chosen) {   // the choice glows: the lilac spilling out a few px
		for (int k = 6; k >= 3; k--) frame_box(img, LILAC, x, y, t->w, t->h, k);
		fill(img, SHADE, 0.94f, x - 2, y - 2, t->w + 4, t->h + 4);
		frame_box(img, LILAC_HI, x, y, t->w, t->h, 2);
	} else {
		frame_box(img, active ? LILAC : EDGE, x, y, t->w, t->h, active ? 2 : 1);
	}
	if (o->font != NULL) {
		char name[32];
		if (t->index == OVERVIEW_WIDGETS) snprintf(name, sizeof name, "widgets");
		else if (t->index == OVERVIEW_HOTSPOT) snprintf(name, sizeof name, "hot spot");
		else if (t->index == OVERVIEW_MONITOR) snprintf(name, sizeof name, "monitor");
		else snprintf(name, sizeof name, "%d", t->index);
		int n = (int)strlen(name), cw = text_font_cell_width(o->font);
		text_at(o, img, name, chosen || active ? 13 : 8, true, x + t->w / 2 - n * cw / 2, y + t->h + 10);
	}
	canvas_commit(c);
}

// a tile's picture, or the plain tile; its colours at the overview's opacity (premultiplied)
static void draw_tile(struct overview *o, const struct tile *t) {
	if (t->tree == NULL) return;
	struct wlr_buffer *pic = t->index == OVERVIEW_WIDGETS ? o->widgets : t->index == OVERVIEW_HOTSPOT ? o->hotspot :
		t->index == OVERVIEW_MONITOR ? o->monitor : kept_of(o, t->index);
	wlr_scene_buffer_set_buffer(t->pic, pic);
	if (pic != NULL) wlr_scene_buffer_set_dest_size(t->pic, t->w, t->h);
	wlr_scene_buffer_set_opacity(t->pic, o->o);
	wlr_scene_node_set_enabled(&t->pic->node, pic != NULL);
	float c[4];
	rgba(TILE_BG, o->o, c);
	wlr_scene_rect_set_color(t->bg, c);
	wlr_scene_node_set_enabled(&t->bg->node, pic == NULL);
	rgba(SHADE, 0.7f * o->o, c);
	wlr_scene_rect_set_color(t->dim, c);
	wlr_scene_node_set_enabled(&t->dim->node,
		o->query[0] && t->index >= 0 && !space_found(o, t->index));
}

static void tiles_destroy(struct overview *o) {
	for (int i = 0; i < o->ntiles; i++) {
		if (o->tiles[i].tree) wlr_scene_node_destroy(&o->tiles[i].tree->node);
		if (o->tiles[i].frame) canvas_destroy(o->tiles[i].frame);
		o->tiles[i].tree = NULL;
		o->tiles[i].frame = NULL;
	}
}

static void draw(struct overview *o) {
	for (int i = 0; i < o->ntiles; i++) {
		draw_frame(o, &o->tiles[i]);
		draw_tile(o, &o->tiles[i]);
	}
	draw_search(o);
}

// everything at the overview's opacity; once faded in, the shade is solid and hides the screen
// (the scene stops drawing what is under it)
static void set_opacity(struct overview *o) {
	bool on = o->o > 0;
	if (o->shade) {
		float c[4];
		rgba(SHADE, o->o, c);
		wlr_scene_rect_set_color(o->shade, c);
		wlr_scene_node_set_enabled(&o->shade->node, on);
	}
	if (o->wall) {
		wlr_scene_buffer_set_opacity(o->wall, o->o);
		wlr_scene_node_set_enabled(&o->wall->node, on);
	}
	if (o->search) {
		canvas_set_opacity(o->search, o->o);
		wlr_scene_node_set_enabled(&o->search->node->node, on);
	}
	for (int i = 0; i < o->ntiles; i++) {
		struct tile *t = &o->tiles[i];
		if (t->frame) {
			canvas_set_opacity(t->frame, o->o);
			wlr_scene_node_set_enabled(&t->frame->node->node, on);
		}
		if (t->tree) {
			draw_tile(o, t);
			wlr_scene_node_set_enabled(&t->tree->node, on);
		}
	}
}

static int tick(void *data) {
	struct overview *o = data;
	float t = anim_t(now_ms() - o->start, FADE_MS);
	if (t > 1) t = 1;
	o->o = o->from + (o->to - o->from) * t;
	set_opacity(o);
	if (t < 1) wl_event_source_timer_update(o->timer, 16);
	else if (o->o <= 0) {
		// faded out: a small machine lets the wallpaper go (the buffer and its texture); show sets it again
		if (wallpaper_release() && o->wall) wlr_scene_buffer_set_buffer(o->wall, NULL);
		if (o->hidden != NULL) o->hidden(o->hidden_data);
	}
	return 0;
}

void overview_on_hidden(struct overview *o, void (*hidden)(void *data), void *data) {
	o->hidden = hidden;
	o->hidden_data = data;
}

static void fade_to(struct overview *o, float to) {
	o->from = o->o;
	o->to = to;
	o->start = now_ms();
	wl_event_source_timer_update(o->timer, 1);
}

void overview_show(struct overview *o, struct wlr_box screen, const int *spaces, int n, int active,
		struct wlr_buffer *widgets, struct wlr_buffer *hotspot, struct wlr_buffer *monitor) {
	if (n > MAX_SPACES) n = MAX_SPACES;
	o->screen = screen;
	if (o->widgets) wlr_buffer_unlock(o->widgets);
	if (o->hotspot) wlr_buffer_unlock(o->hotspot);
	if (o->monitor) wlr_buffer_unlock(o->monitor);
	o->widgets = widgets ? wlr_buffer_lock(widgets) : NULL;
	o->hotspot = hotspot ? wlr_buffer_lock(hotspot) : NULL;
	o->monitor = monitor ? wlr_buffer_lock(monitor) : NULL;
	static const float none[4] = {0, 0, 0, 0};
	if (o->shade == NULL) o->shade = wlr_scene_rect_create(o->parent, screen.width, screen.height, none);
	wlr_scene_rect_set_size(o->shade, screen.width, screen.height);
	wlr_scene_node_set_position(&o->shade->node, screen.x, screen.y);
	wlr_scene_node_raise_to_top(&o->shade->node);
	struct wlr_buffer *wp = wallpaper_get(screen.width, screen.height);
	if (wp != NULL) {
		if (o->wall == NULL) o->wall = wlr_scene_buffer_create(o->parent, NULL);
		wlr_scene_buffer_set_buffer(o->wall, wp);
		wlr_scene_buffer_set_dest_size(o->wall, screen.width, screen.height);
		wlr_scene_node_set_position(&o->wall->node, screen.x, screen.y);
		wlr_scene_node_place_above(&o->wall->node, &o->shade->node);
	} else if (o->wall != NULL) {
		wlr_scene_buffer_set_buffer(o->wall, NULL);
	}
	// the spaces in a row across the middle, the widgets above them
	int W = screen.width, H = screen.height, gap = W / 60, margin = W / 16;
	int tw = (W - 2 * margin - (n - 1) * gap) / (n > 0 ? n : 1);
	if (tw > W * 24 / 100) tw = W * 24 / 100;
	int th = tw * H / W, rowy = H * 56 / 100 - th / 2;
	int total = n * tw + (n - 1) * gap, x0 = (W - total) / 2;
	tiles_destroy(o);
	o->ntiles = 0;
	for (int i = 0; i < n; i++) {
		o->tiles[o->ntiles++] = (struct tile){.index = spaces[i], .x = x0 + i * (tw + gap), .y = rowy, .w = tw, .h = th};
	}
	// the panels do not shrink with the number of spaces: as big as the room above the row of spaces gives
	// (a margin of H/24 at the top), up to 30% of the screen's width
	int ww = W * 30 / 100;
	int room = rowy - gap * 3 - H / 24;
	if (room > 0 && ww * H / W > room) ww = room * W / H;
	int wh = ww * H / W;
	// the panels in a row above the spaces: the hot spot, the widgets, the monitor
	int pw = ww * 68 / 100, ph = pw * H / W, row_w = 2 * pw + ww + 2 * gap, py = rowy - gap * 3 - wh;
	if (o->no_widgets) {   // the hot spot and the monitor, side by side in the middle
		row_w = 2 * pw + gap;
		o->tiles[o->ntiles++] = (struct tile){.index = OVERVIEW_HOTSPOT, .x = (W - row_w) / 2, .y = py + (wh - ph) / 2, .w = pw, .h = ph};
		o->tiles[o->ntiles++] = (struct tile){.index = OVERVIEW_MONITOR, .x = (W - row_w) / 2 + pw + gap, .y = py + (wh - ph) / 2, .w = pw, .h = ph};
	} else {
		o->tiles[o->ntiles++] = (struct tile){.index = OVERVIEW_WIDGETS, .x = (W - row_w) / 2 + pw + gap, .y = py, .w = ww, .h = wh};
		o->tiles[o->ntiles++] = (struct tile){.index = OVERVIEW_HOTSPOT, .x = (W - row_w) / 2, .y = py + (wh - ph) / 2, .w = pw, .h = ph};
		o->tiles[o->ntiles++] = (struct tile){.index = OVERVIEW_MONITOR, .x = (W - row_w) / 2 + pw + gap + ww + gap, .y = py + (wh - ph) / 2, .w = pw, .h = ph};
	}
	int lh = o->font ? text_font_cell_height(o->font) : 16;
	for (int i = 0; i < o->ntiles; i++) {   // over the shade, fading with it
		struct tile *t = &o->tiles[i];
		t->frame = canvas_create(o->parent, t->w + 2 * GLOW, t->h + 2 * GLOW + 10 + lh);
		canvas_set_position(t->frame, screen.x + t->x - GLOW, screen.y + t->y - GLOW);
		wlr_scene_node_raise_to_top(&t->frame->node->node);
		t->drawn = -1;
		t->tree = wlr_scene_tree_create(o->parent);
		wlr_scene_node_set_position(&t->tree->node, screen.x + t->x, screen.y + t->y);
		t->bg = wlr_scene_rect_create(t->tree, t->w, t->h, none);
		t->pic = wlr_scene_buffer_create(t->tree, NULL);
		t->dim = wlr_scene_rect_create(t->tree, t->w, t->h, none);
		wlr_scene_node_raise_to_top(&t->tree->node);
	}
	// the search: under the row, as wide as 64 cells, room for its results
	int below = 0;
	for (int i = 0; i < o->ntiles; i++) {
		if (o->tiles[i].y + o->tiles[i].h > below) below = o->tiles[i].y + o->tiles[i].h;
	}
	int cw = o->font ? text_font_cell_width(o->font) : 8;
	int sw = 64 * cw + 2, sh = lh + 24 + MAX_SHOWN * (lh + 6) + 8;
	if (o->search == NULL || o->search->width != sw || o->search->height != sh) {
		if (o->search) canvas_destroy(o->search);
		o->search = canvas_create(o->parent, sw, sh);
	}
	o->search_x = (W - sw) / 2;
	o->search_y = below + lh * 3 - 1;
	canvas_set_position(o->search, screen.x + o->search_x, screen.y + o->search_y);
	wlr_scene_node_raise_to_top(&o->search->node->node);
	o->search_drawn[0] = 0;
	o->active = active;
	o->choice = active;
	o->open = true;
	o->query[0] = 0;
	o->nfound = o->pick = 0;
	draw(o);
	set_opacity(o);
	fade_to(o, 1);
}

void overview_hide(struct overview *o) {
	if (!o->open) return;
	o->open = false;
	fade_to(o, 0);
}

bool overview_is_open(const struct overview *o) {
	return o->open;
}

int overview_at(const struct overview *o, double x, double y) {
	x -= o->screen.x;
	y -= o->screen.y;
	for (int i = 0; i < o->ntiles; i++) {
		const struct tile *t = &o->tiles[i];
		if (x >= t->x && x < t->x + t->w && y >= t->y && y < t->y + t->h) return t->index;
	}
	return -1;
}

void overview_hover(struct overview *o, double x, double y) {
	int at = overview_at(o, x, y);
	if (!o->open || at == -1 || at == o->choice) return;
	o->choice = at;
	draw(o);
}

void overview_set_widgets(struct overview *o, bool on) {
	o->no_widgets = !on;
}

void overview_move(struct overview *o, int dx, int dy) {
	if (!o->open) return;
	bool on_panel = o->choice <= OVERVIEW_WIDGETS;
	if (dy < 0) {
		if (!on_panel) o->choice = o->no_widgets ? OVERVIEW_HOTSPOT : OVERVIEW_WIDGETS;
	} else if (dy > 0 && on_panel) {
		o->choice = o->active;
	} else if (dx != 0 && on_panel) {   // along the panels: the hot spot, the widgets, the monitor
		static const int order[3] = {OVERVIEW_HOTSPOT, OVERVIEW_WIDGETS, OVERVIEW_MONITOR};
		static const int order_nw[2] = {OVERVIEW_HOTSPOT, OVERVIEW_MONITOR};
		const int *ord = o->no_widgets ? order_nw : order;
		int n = o->no_widgets ? 2 : 3, at = o->no_widgets ? 0 : 1;
		for (int i = 0; i < n; i++) if (ord[i] == o->choice) at = i;
		at += dx;
		if (at >= 0 && at < n) o->choice = ord[at];
	} else if (dx != 0) {
		int at = 0;
		for (int i = 0; i < o->ntiles; i++) {
			if (o->tiles[i].index == o->choice) at = i;
		}
		at += dx;
		if (at >= 0 && at < o->ntiles && o->tiles[at].index >= 0) o->choice = o->tiles[at].index;
	}
	draw(o);
}

// the chosen space trades places with its neighbour (dx): the pictures and the names go with them
int overview_swap(struct overview *o, int dx) {
	if (!o->open || o->choice == OVERVIEW_WIDGETS || o->choice < 0) return -1;
	int at = -1;
	for (int i = 0; i < o->ntiles; i++) {
		if (o->tiles[i].index == o->choice) at = i;
	}
	int to = at + dx;
	if (at < 0 || to < 0 || to >= o->ntiles || o->tiles[to].index < 0) return -1;
	int a = o->choice, b = o->tiles[to].index;
	for (int i = 0; i < o->nkept; i++) {
		if (o->kept[i].index == a) o->kept[i].index = b;
		else if (o->kept[i].index == b) o->kept[i].index = a;
	}
	for (int i = 0; i < o->nitems; i++) {
		if (o->items[i].space == a) o->items[i].space = b;
		else if (o->items[i].space == b) o->items[i].space = a;
	}
	if (o->active == a) o->active = b;
	else if (o->active == b) o->active = a;
	o->choice = b;
	o->nfound = 0;
	for (int i = 0; i < o->ntiles; i++) o->tiles[i].drawn = -1;
	draw(o);
	overview_refresh(o);
	return a * 1000 + b;   // for the caller: tmux swaps these two windows
}

int overview_choice(const struct overview *o) {
	return o->choice;
}

struct overview *overview_create(struct wl_event_loop *loop, struct wlr_scene_tree *parent, struct text_font *font) {
	struct overview *o = calloc(1, sizeof(*o));
	o->parent = parent;
	o->font = font;
	o->active = o->choice = -1;
	o->timer = wl_event_loop_add_timer(loop, tick, o);
	return o;
}

void overview_destroy(struct overview *o) {
	if (o == NULL) return;
	for (int i = 0; i < o->nkept; i++) wlr_buffer_unlock(o->kept[i].pic);
	if (o->widgets) wlr_buffer_unlock(o->widgets);
	if (o->hotspot) wlr_buffer_unlock(o->hotspot);
	if (o->monitor) wlr_buffer_unlock(o->monitor);
	tiles_destroy(o);
	if (o->search) canvas_destroy(o->search);
	if (o->wall) wlr_scene_node_destroy(&o->wall->node);
	if (o->shade) wlr_scene_node_destroy(&o->shade->node);
	wl_event_source_remove(o->timer);
	free(o);
}

void overview_items(struct overview *o, const struct overview_item *items, int n) {
	if (n > MAX_ITEMS) n = MAX_ITEMS;
	memcpy(o->items, items, sizeof *items * n);
	o->nitems = n;
	search(o);
	if (o->open) draw(o);
}

void overview_type(struct overview *o, const char *utf8) {
	if (!o->open || strlen(o->query) + strlen(utf8) >= sizeof o->query) return;
	strcat(o->query, utf8);
	o->pick = 0;
	search(o);
	draw(o);
}

bool overview_erase(struct overview *o) {
	size_t n = strlen(o->query);
	if (!o->open || n == 0) return false;
	do n--; while (n > 0 && ((unsigned char)o->query[n] & 0xc0) == 0x80);   // a whole character
	o->query[n] = 0;
	o->pick = 0;
	search(o);
	if (o->query[0] == 0) o->choice = o->active;
	draw(o);
	return true;
}

bool overview_searching(const struct overview *o) {
	return o->open && o->query[0] != 0;
}

void overview_clear(struct overview *o) {
	o->query[0] = 0;
	o->nfound = o->pick = 0;
	o->choice = o->active;
	if (o->open) draw(o);
}

void overview_pick(struct overview *o, int dy) {
	if (o->nfound == 0) return;
	o->pick += dy;
	if (o->pick < 0) o->pick = 0;
	if (o->pick >= o->nfound) o->pick = o->nfound - 1;
	o->choice = o->items[o->found[o->pick]].space;
	draw(o);
}

const struct overview_item *overview_found(const struct overview *o) {
	return o->nfound > 0 ? &o->items[o->found[o->pick]] : NULL;
}
