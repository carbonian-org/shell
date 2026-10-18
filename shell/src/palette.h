// The palette the compositor draws with: the one chosen with carbonian-palette, read from
// /var/lib/carbonian/palette/palette at start and again on SIGRTMIN+3 (carbonian-palette sends it on a
// change), else the built-in one (carbonian-palette.h). Slot 0 is the background of everything,
// 5 the accent and 13 its light form, 7 the text, 8 the muted lines; the tones are the steps
// between background and text the frames, pills and panels use.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define PALETTE_FILE "/var/lib/carbonian/palette/palette"

struct carbonian_palette {
	uint32_t ansi[16];          // 0xrrggbb
	uint32_t surface;           // raised: a frame's title, pills, menus
	uint32_t surface_2;         // hovered
	uint32_t line;              // dividers, selection
	uint32_t idle_bg, idle_fg;  // the panes that step back
	uint32_t ramp_1, ramp_2, ramp_3;
	uint32_t second_1, second_2;
};

extern struct carbonian_palette pal;

#define PAL_BG (pal.ansi[0])
#define PAL_FG (pal.ansi[7])
#define PAL_MUTED (pal.ansi[8])
#define PAL_ACCENT (pal.ansi[5])
#define PAL_HIGHLIGHT (pal.ansi[13])

// read the palette file (the built-in palette for what it does not say); true when it changed
bool palette_load(void);
// a colour as wlroots wants it (0..1, opaque)
void palette_rgba(uint32_t rgb, float out[4]);
