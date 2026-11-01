// The VR home's keyboard (docs/vr.md): a picture the shell draws and feeds to carbonian-vr-home as a panel of its
// own (xr.c, PANEL_KEYBOARD), and a keyboard of the compositor's own (a wlr_keyboard with the session's layout, from
// XKB_DEFAULT_LAYOUT & co.) that the keys go through, as a physical one's do: the shortcuts, the dead keys and the
// input method see them the same. The labels are what the layout types now (Shift and AltGr change them).
// Shift, Ctrl, Alt and AltGr hold until the next key (a tap), or stay (a second tap within DOUBLE_MS) until tapped
// again. A key pointed at is lit; a key typed flashes in the accent.
#define _GNU_SOURCE
#include "vkbd.h"

#include <linux/input-event-codes.h>
#include <pixman.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/types/wlr_keyboard.h>
#include <xkbcommon/xkbcommon.h>

#include "palette.h"
#include "shell.h"
#include "text.h"

#define U 64          // a key's unit, pixels
#define GAP 6
#define MARGIN 10
#define COLS 15       // units in a row
#define ROWS 5
#define FLASH_MS 140
#define DOUBLE_MS 450

struct key {
	uint32_t code;    // evdev
	float w;          // units
	const char *name; // drawn instead of what it types (NULL: what it types)
};

#define K(c) {KEY_##c, 1, NULL}
static const struct key rows[ROWS][16] = {
	{{KEY_ESC, 1, "Esc"}, K(1), K(2), K(3), K(4), K(5), K(6), K(7), K(8), K(9), K(0), K(MINUS), K(EQUAL),
		{KEY_BACKSPACE, 2, "⌫"}},
	{{KEY_TAB, 1.5, "Tab"}, K(Q), K(W), K(E), K(R), K(T), K(Y), K(U), K(I), K(O), K(P), K(LEFTBRACE),
		K(RIGHTBRACE), {KEY_BACKSLASH, 1.5, NULL}},
	{{KEY_LEFTCTRL, 1.75, "Ctrl"}, K(A), K(S), K(D), K(F), K(G), K(H), K(J), K(K), K(L), K(SEMICOLON),
		K(APOSTROPHE), {KEY_ENTER, 2.25, "Enter"}},
	{{KEY_LEFTSHIFT, 1.25, "Shift"}, K(102ND), K(Z), K(X), K(C), K(V), K(B), K(N), K(M), K(COMMA), K(DOT),
		K(SLASH), K(RO), {KEY_RIGHTSHIFT, 1.75, "Shift"}},
	{{KEY_LEFTALT, 1.25, "Alt"}, {KEY_RIGHTALT, 1.25, "AltGr"}, K(GRAVE), {KEY_SPACE, 6, ""}, {KEY_LEFT, 1, "←"},
		{KEY_UP, 1, "↑"}, {KEY_DOWN, 1, "↓"}, {KEY_RIGHT, 1, "→"}, {KEY_DELETE, 1.5, "Del"}},
};
#undef K

enum { MOD_CTRL, MOD_SHIFT, MOD_ALT, MOD_ALTGR, MODS };
static const uint32_t mod_code[MODS] = {KEY_LEFTCTRL, KEY_LEFTSHIFT, KEY_LEFTALT, KEY_RIGHTALT};

static struct {
	bool ready;
	struct wlr_keyboard kb;
	struct text_font *font;
	struct text_grid *grid;
	int hover_r, hover_k;      // the key pointed at (-1: none)
	int flash_r, flash_k;
	long flash_until;
	int mod[MODS];             // 0 up, 1 held for the next key, 2 held until tapped again
	long mod_tapped[MODS];
	bool dirty;
} kb = {.hover_r = -1, .flash_r = -1};

static const struct wlr_keyboard_impl impl = {.name = "carbonian-vr-keyboard"};

static long ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

void vkbd_size(int *w, int *h) {
	*w = COLS * U + 2 * MARGIN;
	*h = ROWS * U + 2 * MARGIN;
}

bool vkbd_start(struct shell *shell) {
	if (!kb.ready) {
		wlr_keyboard_init(&kb.kb, &impl, "carbonian-vr-keyboard");
		shell_add_keyboard(shell, &kb.kb.base);   // the session's layout, the shell's handling of keys
		kb.font = text_font_create("JetBrains Mono", 26);
		kb.grid = text_grid_create(8, 1);
		kb.ready = kb.font != NULL && kb.grid != NULL;
	}
	kb.dirty = true;
	return kb.ready;
}

static void key(uint32_t code, bool down) {
	struct wlr_keyboard_key_event e = {
		.time_msec = (uint32_t)ms(),
		.keycode = code,
		.update_state = true,
		.state = down ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED,
	};
	wlr_keyboard_notify_key(&kb.kb, &e);
}

// every modifier up (the home ended, the keyboard put away)
void vkbd_reset(void) {
	if (!kb.ready) return;
	for (int m = 0; m < MODS; m++) {
		if (kb.mod[m]) key(mod_code[m], false);
		kb.mod[m] = 0;
	}
	kb.hover_r = -1;
	kb.dirty = true;
}

static int mod_of(uint32_t code) {
	switch (code) {
	case KEY_LEFTCTRL: return MOD_CTRL;
	case KEY_LEFTSHIFT: case KEY_RIGHTSHIFT: return MOD_SHIFT;
	case KEY_LEFTALT: return MOD_ALT;
	case KEY_RIGHTALT: return MOD_ALTGR;
	}
	return -1;
}

// the key under (u, v), 0..1 across and down the picture
static bool key_at(double u, double v, int *r, int *k) {
	int w, h;
	vkbd_size(&w, &h);
	double x = u * w - MARGIN, y = v * h - MARGIN;
	if (x < 0 || y < 0) return false;
	int row = (int)(y / U);
	if (row >= ROWS) return false;
	double at = 0;
	for (int i = 0; i < 16 && rows[row][i].code; i++) {
		if (x >= at * U && x < (at + rows[row][i].w) * U) {
			*r = row;
			*k = i;
			return true;
		}
		at += rows[row][i].w;
	}
	return false;
}

void vkbd_hover(double u, double v) {
	int r = -1, k = -1;
	if (u < 0 || !key_at(u, v, &r, &k)) r = k = -1;
	if (r != kb.hover_r || k != kb.hover_k) kb.dirty = true;
	kb.hover_r = r;
	kb.hover_k = k;
}

// the trigger on the key pointed at: typed (pressed and released), or a modifier tapped
void vkbd_press(void) {
	if (!kb.ready || kb.hover_r < 0) return;
	uint32_t code = rows[kb.hover_r][kb.hover_k].code;
	long now = ms();
	int m = mod_of(code);
	if (m >= 0) {
		int was = kb.mod[m];
		if (was == 0) kb.mod[m] = 1;
		else if (was == 1 && now - kb.mod_tapped[m] < DOUBLE_MS) kb.mod[m] = 2;
		else kb.mod[m] = 0;
		kb.mod_tapped[m] = now;
		if ((was == 0) != (kb.mod[m] == 0)) key(mod_code[m], kb.mod[m] != 0);
	} else {
		key(code, true);
		key(code, false);
		for (int i = 0; i < MODS; i++) {   // the ones held for this key let go
			if (kb.mod[i] == 1) {
				kb.mod[i] = 0;
				key(mod_code[i], false);
			}
		}
	}
	kb.flash_r = kb.hover_r;
	kb.flash_k = kb.hover_k;
	kb.flash_until = now + FLASH_MS;
	kb.dirty = true;
}

bool vkbd_dirty(void) {
	if (kb.flash_r >= 0 && ms() >= kb.flash_until) {
		kb.flash_r = -1;
		kb.dirty = true;
	}
	return kb.ready && kb.dirty;
}

static pixman_color_t colour(uint32_t rgb) {
	return (pixman_color_t){((rgb >> 16) & 255) * 257, ((rgb >> 8) & 255) * 257, (rgb & 255) * 257, 0xffff};
}

static void fill(pixman_image_t *img, uint32_t rgb, int x, int y, int w, int h) {
	pixman_color_t c = colour(rgb);
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, img, &c, 1,
		&(pixman_rectangle16_t){(int16_t)x, (int16_t)y, (uint16_t)w, (uint16_t)h});
}

// what a key shows: its name, or what the layout types with it now (a dead key: its accent)
static void label(uint32_t code, const char *name, char *out, size_t n) {
	if (name != NULL) {
		snprintf(out, n, "%s", name);
		return;
	}
	out[0] = 0;
	xkb_keycode_t kc = code + 8;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(kb.kb.xkb_state, kc);
	switch (sym) {
	case XKB_KEY_dead_acute: snprintf(out, n, "´"); return;
	case XKB_KEY_dead_grave: snprintf(out, n, "`"); return;
	case XKB_KEY_dead_tilde: snprintf(out, n, "~"); return;
	case XKB_KEY_dead_circumflex: snprintf(out, n, "^"); return;
	case XKB_KEY_dead_diaeresis: snprintf(out, n, "¨"); return;
	case XKB_KEY_dead_cedilla: snprintf(out, n, "¸"); return;
	}
	if (xkb_keysym_to_utf8(sym, out, n) <= 0) out[0] = 0;
	if ((unsigned char)out[0] < 0x20) out[0] = 0;   // a control character: nothing to draw
}

static int codepoints(const char *s) {
	int n = 0;
	for (; *s; s++) n += ((unsigned char)*s & 0xc0) != 0x80;
	return n;
}

void vkbd_draw(uint8_t *dst, int w, int h) {
	kb.dirty = false;
	pixman_image_t *img = pixman_image_create_bits(PIXMAN_a8r8g8b8, w, h, (uint32_t *)dst, w * 4);
	if (img == NULL) return;
	fill(img, PAL_BG, 0, 0, w, h);
	int cw = text_font_cell_width(kb.font), ch = text_font_cell_height(kb.font);
	for (int r = 0; r < ROWS; r++) {
		double at = 0;
		for (int i = 0; i < 16 && rows[r][i].code; i++) {
			const struct key *k = &rows[r][i];
			int x = MARGIN + (int)(at * U) + GAP / 2, y = MARGIN + r * U + GAP / 2;
			int kw = (int)(k->w * U) - GAP, kh = U - GAP;
			at += k->w;
			int m = mod_of(k->code);
			bool flash = r == kb.flash_r && i == kb.flash_k;
			uint32_t bg = flash || (m >= 0 && kb.mod[m] == 1) ? PAL_ACCENT :
				m >= 0 && kb.mod[m] == 2 ? PAL_HIGHLIGHT :
				r == kb.hover_r && i == kb.hover_k ? pal.surface_2 : pal.surface;
			fill(img, bg, x, y, kw, kh);
			fill(img, pal.line, x, y + kh - 3, kw, 3);   // a lip: the key stands up
			char text[32];
			label(k->code, k->name, text, sizeof text);
			int len = codepoints(text);
			if (len == 0 || len > 8) continue;
			bool lit = bg == PAL_ACCENT || bg == PAL_HIGHLIGHT;
			text_grid_clear(kb.grid);
			text_grid_style(kb.grid, lit ? 0 : 7, TEXT_DEFAULT, false);
			text_grid_puts(kb.grid, text);
			text_render(kb.grid, kb.font, pal.ansi, img, x + (kw - len * cw) / 2, y + (kh - 3 - ch) / 2, 0, 0, 0,
				len - 1, 1.0f);
		}
	}
	pixman_image_unref(img);
}

void vkbd_finish(void) {
	if (!kb.ready) return;
	vkbd_reset();
	wlr_keyboard_finish(&kb.kb);
	text_grid_destroy(kb.grid);
	text_font_destroy(kb.font);
	kb.ready = false;
}
