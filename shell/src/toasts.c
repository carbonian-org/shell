// Toasts: a notification for a moment, drawn by the shell in a corner of the screen in use, and the
// do-not-disturb switch that quiets them. Moved verbatim out of carbonian-shell.c.
//
// Owners (architecture.md S1 to S3):
//  - each `struct toast` and its canvas (a scene node under shell->above, a pixman image, a
//    buffer): created by toast_draw/toast_add, freed by toast_free, only from toast_tick (a card
//    that finished leaving). Nothing else frees or locks them.
//  - shell->toast_timer: created by toast_add, fired by toast_tick, which re-arms it. It lives as
//    long as the shell does; toasts_fini removes it at teardown (and frees the cards). The module
//    adds no wl_listener, so wlroots has nothing to assert.
//  - ~/.config/carbonian/toasts and ~/.config/carbonian/dnd: read by toasts_load/dnd_load at
//    start, written by toasts_save/dnd_save when the control socket changes them.
// The `toast`, `dnd` and `toasts` verbs of the control socket live in carbonian-shell.c; they call
// toast_add, toasts_dnd_set and toasts_style and no longer touch the fields of the module.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "anim.h"
#include "canvas.h"
#include "palette.h"
#include "shell.h"
#include "text.h"
#include "toasts.h"

// ---- toasts: a notification for a moment, in a corner of the screen in use ----
//
// carbonian-notify sends each new notification ("toast\tid\turgency\tapp\tsummary\tbody" on the
// control socket). It comes in from the right edge, at the top or the bottom right corner, and
// goes after 5 s (a critical one: 12 s); a click opens the drawer, a click on its × only puts the card away. Two styles
// (~/.config/carbonian/toasts, carbonian-ctl toasts, the quick settings): pile, several on screen at
// once, the newest by the edge pushing the others along; queue, one at a time, the next when it
// goes. Not while the drawer is open (it shows them all) nor on the login screen.
#define TOAST_MS 5000
#define TOAST_CRITICAL_MS (24L * 3600 * 1000)   // critical: until clicked (the spec: no expiry)
#define TOAST_MOVE_MS 260
#define TOAST_PILE 5          // a deck of at most this many cards (a sixth sends the oldest away)
#define TOAST_COLS 44

static void toasts_path(char *path, size_t n) {
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && xdg[0]) snprintf(path, n, "%s/carbonian/toasts", xdg);
	else if (home) snprintf(path, n, "%s/.config/carbonian/toasts", home);
	else path[0] = 0;
}

void toasts_load(struct shell *shell) {
	char path[512], a[16] = "", b[16] = "";
	toasts_path(path, sizeof path);
	shell->toast_bottom = shell->toast_queue = false;
	FILE *f = path[0] ? fopen(path, "r") : NULL;
	if (f == NULL) return;
	int k = fscanf(f, "%15s %15s", a, b);
	fclose(f);
	for (int i = 0; i < k; i++) {
		const char *w = i == 0 ? a : b;
		if (strcmp(w, "bottom") == 0) shell->toast_bottom = true;
		if (strcmp(w, "queue") == 0) shell->toast_queue = true;
	}
}

// Do not disturb (~/.config/carbonian/dnd, carbonian-ctl dnd, the quick settings): no toasts but
// critical ones; the notifications still go to the drawer, and the bell by the date shows it
// crossed (tmux's @carbonian-dnd)
static void dnd_path(char *path, size_t n) {
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && xdg[0]) snprintf(path, n, "%s/carbonian/dnd", xdg);
	else if (home) snprintf(path, n, "%s/.config/carbonian/dnd", home);
	else path[0] = 0;
}

void dnd_tell(struct shell *shell) {
	char cmd[128];
	snprintf(cmd, sizeof cmd, "tmux set-option -g @carbonian-dnd %d 2>/dev/null; tmux refresh-client -S 2>/dev/null", shell->dnd ? 1 : 0);
	spawn(cmd);
}

void dnd_load(struct shell *shell) {
	char path[512], word[8] = "";
	dnd_path(path, sizeof path);
	FILE *f = path[0] ? fopen(path, "r") : NULL;
	shell->dnd = false;
	if (f != NULL) {
		if (fscanf(f, "%7s", word) == 1) shell->dnd = strcmp(word, "on") == 0;
		fclose(f);
	}
}

void dnd_save(struct shell *shell) {
	char path[512];
	dnd_path(path, sizeof path);
	if (!path[0]) return;
	char dir[512];
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) { *slash = 0; mkdir(dir, 0755); }
	FILE *f = fopen(path, "w");
	if (f == NULL) return;
	fprintf(f, "%s\n", shell->dnd ? "on" : "off");
	fclose(f);
}

void toasts_save(struct shell *shell) {
	char path[512];
	toasts_path(path, sizeof path);
	if (!path[0]) return;
	char dir[512];
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) { *slash = 0; mkdir(dir, 0755); }
	FILE *f = fopen(path, "w");
	if (f == NULL) return;
	fprintf(f, "%s %s\n", shell->toast_bottom ? "bottom" : "top", shell->toast_queue ? "queue" : "pile");
	fclose(f);
}

static void toast_free(struct toast *t) {
	if (t->c) canvas_destroy(t->c);
	free(t);
}

// the card: the app (the accent), the summary (bold), the body (up to two lines, muted)
static void toast_draw(struct shell *shell, struct toast *t) {
	if (shell->frame_font == NULL) return;
	const int cols = TOAST_COLS, pad = 2;
	struct text_grid *g = text_grid_create(cols, 5);
	if (g == NULL) return;
	if (t->c != NULL) {   // drawn again (a count): a new card in its place
		canvas_destroy(t->c);
		t->c = NULL;
	}
	char line[TOAST_COLS * 4 + 1], times[16] = "";
	if (t->count > 1) snprintf(times, sizeof times, "  ×%d", t->count);
	text_grid_move(g, 0, pad);
	text_grid_style(g, t->urgency == 2 ? 1 : 5, 0, true);   // red when critical, else the palette's accent (not green)
	snprintf(line, sizeof line, "%s%.*s%s", t->urgency == 2 ? "! " : "", cols - 2 * pad - 2 - (int)strlen(times),
		t->app[0] ? t->app : "notification", times);
	text_grid_puts(g, line);
	text_grid_move(g, 0, cols - pad - 1);   // the close mark: a click on it puts this card away (toast_click)
	text_grid_style(g, 7, 0, true);
	text_grid_puts(g, "×");
	text_grid_move(g, 1, pad);
	text_grid_style(g, 15, 0, true);
	snprintf(line, sizeof line, "%.*s", cols - 2 * pad, t->summary);
	text_grid_puts(g, line);
	// the body: words to two lines of the card's width (widths in characters, not bytes)
	int row = 2, col = 0, width = cols - 2 * pad, last = 1;
	text_grid_style(g, 7, 0, false);
	const char *w = t->body;
	while (*w && row < 4) {
		while (*w == ' ') w++;
		int bytes = 0, chars = 0;
		while (w[bytes] && w[bytes] != ' ') {
			if (((unsigned char)w[bytes] & 0xc0) != 0x80) chars++;
			bytes++;
		}
		if (bytes == 0) break;
		if (col > 0 && col + 1 + chars > width) { row++; col = 0; if (row >= 4) break; }
		if (chars > width) { chars = width; bytes = 0; for (int c = 0; w[bytes] && c <= width; bytes++) if (((unsigned char)w[bytes] & 0xc0) != 0x80 && ++c > width) break; }
		text_grid_move(g, row, pad + col + (col > 0));
		snprintf(line, sizeof line, "%.*s", bytes, w);
		text_grid_puts(g, line);
		col += chars + (col > 0);
		last = row;
		w += bytes;
		while (*w && *w != ' ') w++;   // a word cut to the width: the rest of it is skipped
	}
	int rows = last + 1;
	int cw = text_font_cell_width(shell->frame_font), ch = text_font_cell_height(shell->frame_font);
	t->w = cols * cw;
	t->h = rows * ch + ch;   // half a line above and below
	t->c = canvas_create(shell->above, t->w, t->h);
	if (t->c == NULL) {
		text_grid_destroy(g);
		return;
	}
	const uint32_t *palette = pal.ansi;
	float a = 1.0f;   // opaque: in the deck, the text of the cards underneath must not show through
	pixman_color_t bg = {
		.red = (uint16_t)(((palette[0] >> 16) & 0xff) * 257 * a), .green = (uint16_t)(((palette[0] >> 8) & 0xff) * 257 * a),
		.blue = (uint16_t)((palette[0] & 0xff) * 257 * a), .alpha = (uint16_t)(0xffff * a),
	};
	uint32_t ec = palette[t->urgency == 2 ? 1 : 5];   // the edge: red when critical, else the accent
	pixman_color_t edge = {
		.red = ((ec >> 16) & 0xff) * 257, .green = ((ec >> 8) & 0xff) * 257, .blue = (ec & 0xff) * 257, .alpha = 0xffff,
	};
	int W = t->w, H = t->h;
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, t->c->image, &bg, 1, &(pixman_rectangle16_t){0, 0, (uint16_t)W, (uint16_t)H});
	pixman_rectangle16_t edges[4] = {{0, 0, (uint16_t)W, 2}, {0, (int16_t)(H - 2), (uint16_t)W, 2},
		{0, 0, 2, (uint16_t)H}, {(int16_t)(W - 2), 0, 2, (uint16_t)H}};
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, t->c->image, &edge, 4, edges);
	text_render(g, shell->frame_font, palette, t->c->image, 0, ch / 2, 0, 0, rows - 1, cols - 1, 1);
	text_grid_destroy(g);
	canvas_commit(t->c);
}

// where each one is now; true while something moves (the timer runs at the frame rate).
// A deck of cards: the oldest at the corner and on top, each newer one a row lower (towards the middle
// of the screen) and tucked underneath, only the black end of it peeking out (no text, so reading the
// top one is not disturbed); when the top one goes, the next moves up. A card leaving keeps its place and slides away.
static bool toasts_layout(struct shell *shell, long now) {
	struct wlr_box b = output_box(shell, focus_screen(shell));
	int margin = shell->frame_font ? text_font_cell_height(shell->frame_font) : 16;
	int step = margin / 2 + 2;   // half a row and the edge: only the black end of the card underneath shows, no text
	int bar = margin * 2;   // the status line and a gap, at the bottom
	bool moving = false;
	int active = 0;
	for (struct toast *t = shell->toasts; t; t = t->next) {
		if (t->c != NULL && t->shown != 0 && !t->leaving) active++;
	}
	struct toast *order[32];   // newest first, for the stacking at the end
	int n_order = 0;
	int rank = active;   // the newest takes the last place
	for (struct toast *t = shell->toasts; t; t = t->next) {
		if (t->c == NULL || t->shown == 0) continue;
		float want;
		if (t->leaving) {
			want = t->y;   // it keeps its place while it goes
		} else {
			rank--;
			want = shell->toast_bottom ? b.y + b.height - bar - t->h - rank * step : b.y + margin + rank * step;
		}
		// a move starts when the place it should be at changes (compared with where the last move was
		// going, not with where the card is now: it would start again at every frame and never get there)
		if (t->moved == 0) {
			t->y = t->y_from = t->y_to = want;
			t->moved = now;
		} else if (fabsf(want - t->y_to) > 0.5f) {
			t->y_from = t->y;
			t->y_to = want;
			t->moved = now;
		}
		float k = ease_out(anim_t(now - t->moved, TOAST_MOVE_MS));
		float y = t->y_from + (t->y_to - t->y_from) * k;
		t->y = y;
		if (k < 1) moving = true;
		// in from the right edge; out to it, fading
		float in = ease_out(anim_t(now - t->shown, TOAST_MOVE_MS));
		float out = t->leaving ? ease_out(anim_t(now - t->leaving, TOAST_MOVE_MS)) : 0;
		if (in < 1 || (t->leaving && out < 1)) moving = true;
		int x_rest = b.x + b.width - t->w - margin, x_off = b.x + b.width;
		int x = (int)lroundf(x_off + (x_rest - x_off) * in + (x_off - x_rest) * out);
		canvas_set_position(t->c, x, (int)lroundf(y));
		canvas_set_opacity(t->c, 1 - out);
		if (n_order < 32) order[n_order++] = t;
	}
	// the stacking: the oldest on top, each newer one tucked underneath it (raised newest first)
	for (int i = 0; i < n_order; i++) wlr_scene_node_raise_to_top(&order[i]->c->node->node);
	return moving;
}

static void toast_probe(const char *what, const struct toast *t, int live);

static int toast_tick(void *data) {
	struct shell *shell = data;
	long now = now_ms();
	// those that are gone, gone; those whose time came, going
	for (struct toast **pp = &shell->toasts; *pp;) {
		struct toast *t = *pp;
		if (t->leaving && anim_t(now - t->leaving, TOAST_MOVE_MS) >= 1) {
			*pp = t->next;
			toast_free(t);
			continue;
		}
		if (t->shown && !t->leaving && now >= t->until) {
			toast_probe("expired", t, 0);
			t->leaving = now;
		}
		pp = &t->next;
	}
	// queue: the oldest waiting one comes on when nothing else shows; pile: the newest few
	int showing = 0;
	struct toast *oldest_waiting = NULL;
	for (struct toast *t = shell->toasts; t; t = t->next) {
		if (t->shown && !t->leaving) showing++;
		if (!t->shown) oldest_waiting = t;
	}
	int room = shell->toast_queue ? 1 : TOAST_PILE;
	if (oldest_waiting && showing < room) {
		struct toast *t = oldest_waiting;
		toast_draw(shell, t);
		t->shown = now;
		t->until = now + (t->urgency == 2 ? TOAST_CRITICAL_MS : TOAST_MS);
		toast_probe("on screen", t, showing);
	}
	bool moving = toasts_layout(shell, now);
	// the next moment anything changes
	long next = -1;
	if (moving) next = 16;
	for (struct toast *t = shell->toasts; t; t = t->next) {
		if (t->shown && !t->leaving) {
			long d = t->until - now;
			if (d < 1) d = 1;
			if (next < 0 || d < next) next = d;
		}
		if (!t->shown && (next < 0 || next > 50)) next = 50;
	}
	if (next > 0) wl_event_source_timer_update(shell->toast_timer, (int)next);
	return 0;
}

static void toast_text(char *out, size_t n, const char *in) {   // one line, no tabs
	size_t o = 0;
	for (; *in && o + 1 < n; in++) out[o++] = (*in == '\t' || *in == '\n' || *in == '\r') ? ' ' : *in;
	out[o] = 0;
}

static bool toasts_layout(struct shell *shell, long now);

static void toast_probe(const char *what, const struct toast *t, int live) {   // (debug: /tmp/carbonian-debug-toasts)
	if (access("/tmp/carbonian-debug-toasts", F_OK) != 0) return;
	fprintf(stderr, "toast %s id=%u urgency=%d shown=%d leaving=%d live=%d %.30s\n", what, t ? t->id : 0,
		t ? t->urgency : 0, t ? t->shown != 0 : 0, t ? t->leaving != 0 : 0, live, t ? t->summary : "");
}

void toast_add(struct shell *shell, uint32_t id, int urgency, const char *app, const char *summary, const char *body) {
	if (shell->greeter_mode || shell->greeter != NULL || shell->drawer.open) return;
	if (shell->locked) return;   // nothing shows over the lock (the drawer keeps them)
	if (shell->dnd && urgency != 2) return;   // do not disturb: only a critical one
	// a guest full screen on the screen in use (a film, a game, a talk shared): quiet the same way,
	// for as long as it is (the notifications still reach the drawer)
	struct toplevel *fs;
	wl_list_for_each(fs, &shell->toplevels, link) {
		if (fs->fullscreen && urgency != 2 && fs->xdg_toplevel->base->surface->mapped &&
				fs->frame_tree->node.enabled && (fs->out == NULL || fs->out == focus_screen(shell))) return;
	}
	// the same notification again (an update): the old card goes
	for (struct toast *t = shell->toasts; t; t = t->next) {
		if (id != 0 && t->id == id && !t->leaving) {
			toast_probe("replaced by the same id", t, 0);
			t->leaving = t->shown ? now_ms() : 1;
		}
	}
	// the very same text while its card is up (a chat's repeated message, a script in a loop):
	// one card that counts, and stays its time again
	char a[64], su[200], bo[400];
	toast_text(a, sizeof a, app);
	toast_text(su, sizeof su, summary);
	toast_text(bo, sizeof bo, body);
	for (struct toast *u = shell->toasts; u; u = u->next) {
		if (!u->shown || u->leaving || u->urgency != urgency || strcmp(u->app, a) || strcmp(u->summary, su) || strcmp(u->body, bo)) continue;
		u->count = u->count ? u->count + 1 : 2;
		u->until = now_ms() + (urgency == 2 ? TOAST_CRITICAL_MS : TOAST_MS);
		toast_draw(shell, u);
		toasts_layout(shell, now_ms());   // the new card where the old one was, before a frame shows it
		if (shell->toast_timer) wl_event_source_timer_update(shell->toast_timer, 1);
		return;
	}
	struct toast *t = calloc(1, sizeof *t);
	if (t == NULL) return;
	t->id = id;
	t->urgency = urgency;
	toast_text(t->app, sizeof t->app, app);
	toast_text(t->summary, sizeof t->summary, summary);
	toast_text(t->body, sizeof t->body, body);
	t->next = shell->toasts;
	shell->toasts = t;
	// pile: the deck holds TOAST_PILE cards; with it full (counting the new one), the oldest go now
	if (!shell->toast_queue) {
		for (;;) {
			int live = 0;
			struct toast *oldest = NULL;
			for (struct toast *u = shell->toasts; u; u = u->next) {
				if (u->shown && !u->leaving) { live++; oldest = u; }   // the list is newest first: the last is the oldest
			}
			if (live < TOAST_PILE || oldest == NULL) break;
			toast_probe("evicted: the deck is full", oldest, live);
			oldest->leaving = now_ms();
		}
	}
	if (shell->toast_timer == NULL) {
		shell->toast_timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), toast_tick, shell);
	}
	wl_event_source_timer_update(shell->toast_timer, 1);
}

// a click on a toast: on its × (the right end of its first line) that card goes and the drawer stays shut
// (the notification is still in the drawer); anywhere else the drawer opens, where the notification is, and the toasts go
bool toast_click(struct shell *shell, double x, double y) {
	for (struct toast *t = shell->toasts; t; t = t->next) {
		if (t->c == NULL || !t->shown || t->leaving) continue;
		int tx = t->c->node->node.x, ty = t->c->node->node.y;
		if (x >= tx && x < tx + t->w && y >= ty && y < ty + t->h) {
			int cw = text_font_cell_width(shell->frame_font), ch = text_font_cell_height(shell->frame_font);
			if (x >= tx + t->w - 4 * cw && y < ty + 2 * ch) {
				t->leaving = t->shown ? now_ms() : 1;
				wl_event_source_timer_update(shell->toast_timer, 1);
				return true;
			}
			for (struct toast *u = shell->toasts; u; u = u->next) if (!u->leaving) u->leaving = u->shown ? now_ms() : 1;
			sheet_set(&shell->drawer, true);
			wl_event_source_timer_update(shell->toast_timer, 1);
			return true;
		}
	}
	return false;
}

// Teardown (called by main() before the scene is destroyed): the timer comes off and every card
// is freed with its canvas. Added after the split; before it, nothing freed them at exit.
void toasts_fini(struct shell *shell) {
	if (shell->toast_timer) {
		wl_event_source_remove(shell->toast_timer);
		shell->toast_timer = NULL;
	}
	while (shell->toasts) {
		struct toast *t = shell->toasts;
		shell->toasts = t->next;
		toast_free(t);
	}
}

// do not disturb on or off (the "dnd" verb): saved, told to tmux, and when on the cards on screen
// go (a critical one stays)
void toasts_dnd_set(struct shell *shell, bool on) {
	shell->dnd = on;
	dnd_save(shell);
	dnd_tell(shell);
	if (shell->dnd) {   // the toasts on screen go too
		for (struct toast *t = shell->toasts; t; t = t->next) {
			if (!t->leaving && t->urgency != 2) t->leaving = t->shown ? now_ms() : 1;
		}
		if (shell->toast_timer) wl_event_source_timer_update(shell->toast_timer, 1);
	}
}

// the "toasts" verb: top, bottom, pile, queue, or next (the four in turn); saved. False for
// anything else (nothing changed)
bool toasts_style(struct shell *shell, const char *arg) {
	if (strcmp(arg, "top") == 0) shell->toast_bottom = false;
	else if (strcmp(arg, "bottom") == 0) shell->toast_bottom = true;
	else if (strcmp(arg, "pile") == 0) shell->toast_queue = false;
	else if (strcmp(arg, "queue") == 0) shell->toast_queue = true;
	else if (strcmp(arg, "next") == 0) {
		int k = (shell->toast_bottom ? 2 : 0) + (shell->toast_queue ? 1 : 0);
		k = (k + 1) % 4;
		shell->toast_bottom = k >= 2;
		shell->toast_queue = k % 2;
	} else return false;
	toasts_save(shell);
	return true;
}
