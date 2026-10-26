// Window controls, one look for all: the small pill of buttons that floats in when the pointer
// comes near a corner, over a tmux pane (panes.c) or a guest window's title bar (frame.c). The
// same buttons in the same order, the same glyphs, lit the same way.
#pragma once
#include <pixman.h>
#include <stdbool.h>
#include <stdint.h>

enum control { CONTROL_CONSOLE, CONTROL_FLOAT, CONTROL_SPACE, CONTROL_MAX, CONTROL_CLOSE, CONTROL_MIN };

#define CONTROLS_MAX 5

struct controls {
	int n;                              // the buttons, left to right
	enum control kind[CONTROLS_MAX];
	int hover;                          // the one under the pointer (an index), or -1
	bool floating;                      // the float button tiles it again (four tiles)
	bool away;                          // in a space of its own: the arrow points back home
	bool zoomed;                        // maximized: two squares (restore)
	bool close_off;                     // close does nothing here (the session's only pane): dim
};

// the pill's width for buttons of height h
int controls_width(int h, int n);
// draw the pill at (0, 0) of img, h tall, over what is there (clear it first)
void controls_draw(pixman_image_t *img, int h, const struct controls *c);
// the button at (x, y), relative to the pill, or -1
int controls_at(int h, int n, double x, double y);
// the console glyph: a prompt (>_), or (back) a window with its bar
void controls_console_glyph(pixman_image_t *img, uint32_t rgb, int x, int y, int s, int t, bool back);
// a rectangle with round ends (radius h/2), lying flat or (vert) standing
void controls_capsule(pixman_image_t *img, bool vert, uint32_t rgb, int x, int y, int w, int h);
