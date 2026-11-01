// Key hints: hold Super alone and the Super shortcuts show, on the screen in use. Moved verbatim
// out of carbonian-shell.c.
//
// Owners (architecture.md S1 to S3):
//  - shell->hints (the card's canvas, a scene node under shell->above): created by hints_show,
//    destroyed by hints_hide, nothing else frees it.
//  - shell->hints_timer: created by keyhints_key on the first Super press, fired into hints_show.
//    It lives as long as the shell; there is no teardown today (the display's destruction ends the
//    loop and the scene), and the module adds no wl_listener.
//  - ~/.config/carbonian/key-hints: read by hints_load at start, written by hints_save when the
//    control socket's `hints` verb changes it (the verb stays in carbonian-shell.c).
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_scene.h>
#include <xkbcommon/xkbcommon.h>

#include "canvas.h"
#include "keyhints.h"
#include "palette.h"
#include "shell.h"
#include "text.h"

// ---- key hints: hold Super alone and the Super shortcuts show, on the screen in use ----
//
// On by default; the quick settings (or carbonian-ctl hints on|off) turn it off, kept in
// ~/.config/carbonian/key-hints. Any other key before the moment passes (a shortcut being
// typed) and nothing shows; Super let go, they go.
#define HINTS_HOLD_MS 900

static const char *const hint_keys[][2] = {
	{"Space", "launcher"}, {"Enter", "new space"},
	{"← →", "previous / next space"}, {"↑", "every space"},
	{"A", "quick settings"}, {"W  ↓", "widgets"},
	{"N", "notifications"}, {"P", "screens"},
	{"F", "maximize"}, {"Q", "close"},
#if CARBONIAN_FLOATING
	{"T", "float / tile"},
#endif
	{"M", "a space of its own"},
	{",", "rename this tab"},
	{"`", "app / its console"}, {"Shift ← →", "space to the other screen"},
	{"Alt ← →", "the other screen"},
	{"L", "lock"},
	{"Ctrl Alt ⌫", "rescue (hold)"},
};

static void hints_path(char *path, size_t n) {
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && xdg[0]) snprintf(path, n, "%s/carbonian/key-hints", xdg);
	else if (home) snprintf(path, n, "%s/.config/carbonian/key-hints", home);
	else path[0] = 0;
}

void hints_load(struct shell *shell) {
	char path[512], word[16] = "";
	hints_path(path, sizeof path);
	FILE *f = path[0] ? fopen(path, "r") : NULL;
	shell->hints_off = false;
	if (f == NULL) return;
	if (fscanf(f, "%15s", word) == 1) shell->hints_off = strcmp(word, "off") == 0;
	fclose(f);
}

void hints_save(struct shell *shell) {
	char path[512];
	hints_path(path, sizeof path);
	if (!path[0]) return;
	char dir[512];
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) { *slash = 0; mkdir(dir, 0755); }
	FILE *f = fopen(path, "w");
	if (f == NULL) return;
	fprintf(f, "%s\n", shell->hints_off ? "off" : "on");
	fclose(f);
}

void hints_hide(struct shell *shell) {
	shell->hints_armed = false;
	if (shell->hints_timer != NULL) wl_event_source_timer_update(shell->hints_timer, 0);
	if (shell->hints != NULL) canvas_destroy(shell->hints);
	shell->hints = NULL;
}

static int hints_show(void *data) {
	struct shell *shell = data;
	if (!shell->hints_armed || shell->frame_font == NULL || shell->hints != NULL) return 0;
	bool widgets = widgets_enabled(false);   // widgets.conf "enabled no": their line is left out
	int n = (int)(sizeof hint_keys / sizeof hint_keys[0]) - (widgets ? 0 : 1), rows = (n + 1) / 2;
	const int KEYW = 14, LABW = 24, GAP = 4, PAD = 3;
	int cols = PAD + 2 * (KEYW + LABW) + GAP + PAD;
	struct text_grid *g = text_grid_create(cols, rows + 7);   // the keys, then two lines for what is not a Super key
	if (g == NULL) return 0;
	text_grid_move(g, 1, PAD);
	text_grid_style(g, 5, 0, true);   // the accent
	text_grid_puts(g, "Super +");
	for (int k = 0, i = 0; i < n; k++) {
		if (!widgets && strcmp(hint_keys[k][1], "widgets") == 0) continue;
		int r = 3 + i / 2, c = PAD + (i % 2) * (KEYW + LABW + GAP);
		text_grid_move(g, r, c);
		text_grid_style(g, 15, 0, true);
		text_grid_puts(g, hint_keys[k][0]);
		text_grid_move(g, r, c + KEYW);
		text_grid_style(g, 7, 0, false);
		text_grid_puts(g, hint_keys[k][1]);
		i++;
	}
	// what is not a Super key: the screenshots, and the pointer's two places
	text_grid_move(g, 3 + rows + 1, PAD);
	text_grid_style(g, 15, 0, true);
	text_grid_puts(g, "Print");
	text_grid_style(g, 7, 0, false);
	text_grid_puts(g, "  screenshot of an area  \xc2\xb7  ");
	text_grid_style(g, 15, 0, true);
	text_grid_puts(g, "Shift Print");
	text_grid_style(g, 7, 0, false);
	text_grid_puts(g, "  of the screen");
	text_grid_move(g, 3 + rows + 2, PAD);
	text_grid_style(g, 7, 0, false);
	text_grid_puts(g, "lower left corner: hot spot  \xc2\xb7  click cpu / mem in the status line: monitor");
	int cw = text_font_cell_width(shell->frame_font), ch = text_font_cell_height(shell->frame_font);
	int w = cols * cw, h = (rows + 7) * ch;
	struct canvas *c = canvas_create(shell->above, w, h);
	if (c == NULL) {
		text_grid_destroy(g);
		return 0;
	}
	const uint32_t *palette = pal.ansi;
	float a = 0.94f;
	pixman_color_t bg = {
		.red = (uint16_t)(((palette[0] >> 16) & 0xff) * 257 * a), .green = (uint16_t)(((palette[0] >> 8) & 0xff) * 257 * a),
		.blue = (uint16_t)((palette[0] & 0xff) * 257 * a), .alpha = (uint16_t)(0xffff * a),
	};
	pixman_color_t edge = {   // the palette's accent (ANSI magenta), as the panels' edges: not green
		.red = ((palette[5] >> 16) & 0xff) * 257, .green = ((palette[5] >> 8) & 0xff) * 257,
		.blue = (palette[5] & 0xff) * 257, .alpha = 0xffff,
	};
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, c->image, &bg, 1, &(pixman_rectangle16_t){0, 0, (uint16_t)w, (uint16_t)h});
	pixman_rectangle16_t edges[4] = {{0, 0, (uint16_t)w, 2}, {0, (int16_t)(h - 2), (uint16_t)w, 2},
		{0, 0, 2, (uint16_t)h}, {(int16_t)(w - 2), 0, 2, (uint16_t)h}};
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, c->image, &edge, 4, edges);
	text_render(g, shell->frame_font, palette, c->image, 0, 0, 0, 0, g->rows - 1, g->cols - 1, 1);
	text_grid_destroy(g);
	canvas_commit(c);
	struct wlr_box b = output_box(shell, focus_screen(shell));
	canvas_set_position(c, b.x + (b.width - w) / 2, b.y + (b.height - h) / 2);
	shell->hints = c;
	return 0;
}

// every key: Super alone arms the hints; anything else, or Super let go, puts them away
void keyhints_key(struct shell *shell, const xkb_keysym_t *syms, int nsyms, bool pressed) {
	if (shell->hints_off || shell->greeter_mode || shell->greeter != NULL) return;
	bool super = false;
	for (int i = 0; i < nsyms; i++) super |= syms[i] == XKB_KEY_Super_L || syms[i] == XKB_KEY_Super_R;
	if (pressed && super && !shell->hints_armed && shell->hints == NULL) {
		shell->hints_armed = true;
		if (shell->hints_timer == NULL) {
			shell->hints_timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), hints_show, shell);
		}
		wl_event_source_timer_update(shell->hints_timer, HINTS_HOLD_MS);
		return;
	}
	if (pressed && super) return;   // its repeat
	hints_hide(shell);
}
