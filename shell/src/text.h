// Text for the compositor: a character grid filled from ANSI text (colours, bold, cursor
// moves), drawn with fcft (the font library foot uses) into a pixman image.
#pragma once
#include <pixman.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TEXT_DEFAULT 255   // cell colour index: terminal default (fg 7, no bg)

struct text_cell {
	uint32_t cp;           // 0 = empty
	uint8_t fg, bg;        // ANSI indices 0..15, or TEXT_DEFAULT
	bool bold;
};

struct text_grid {
	int cols, rows;
	struct text_cell *cells;
	// the parser's state
	int row, col;
	uint8_t fg, bg;
	bool bold;
	// what was written: the bounding box of non-empty cells
	int min_row, min_col, max_row, max_col;
};

struct text_grid *text_grid_create(int cols, int rows);
void text_grid_destroy(struct text_grid *grid);
void text_grid_clear(struct text_grid *grid);
void text_grid_move(struct text_grid *grid, int row, int col);
void text_grid_style(struct text_grid *grid, uint8_t fg, uint8_t bg, bool bold);
// Feed UTF-8 text with the ANSI subset fastfetch and the Carbonian screens use: SGR colours and
// bold, cursor up/down/forward/back, column, position; \n moves to the next line's start.
void text_grid_feed(struct text_grid *grid, const char *text, size_t len);
void text_grid_puts(struct text_grid *grid, const char *utf8);

struct text_font;
struct text_font *text_font_create(const char *name, int pixel_size);  // e.g. "JetBrains Mono", 24
void text_font_destroy(struct text_font *font);
int text_font_cell_width(const struct text_font *font);
int text_font_cell_height(const struct text_font *font);

// Draw cells [r0..r1] x [c0..c1] of the grid at pixel (x, y): cell (r0, c0) lands on (x, y).
// palette: 16 colours 0xRRGGBB; alpha 0..1 scales the glyphs (for pulses and fades of parts).
void text_render(const struct text_grid *grid, struct text_font *font, const uint32_t palette[16],
	pixman_image_t *dst, int x, int y, int r0, int c0, int r1, int c1, float alpha);
