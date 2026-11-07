// A window frame drawn by the compositor for guest windows: a 2 px border and a title bar.
// Lilac when the window has the keyboard, grey otherwise.
//
// Who draws the bar is the protocol's call (docs/decisions.md, "Who draws the title bar"):
// - full (the client takes server-side decoration): the title; its controls (for a docked
//   guest console, float, space; then maximize, close) are the tmux panes' pill (controls.h),
//   floating in over the bar's right end when the pointer comes near;
// - minimal (the client draws its own bar): a slim strip, and in the pill only the shell's own
//   (console, float, space); the app's maximize, minimize and close are mapped by the shell.
// While a docked guest shows its console the frame is only a handle: one button over the
// pane's top-right corner, back to the app.
#pragma once
#include <stdbool.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_scene.h>

#include "text.h"

#define FRAME_BORDER 2

struct frame;

enum frame_part {
	FRAME_NONE, FRAME_TITLE, FRAME_CONSOLE, FRAME_FLOAT, FRAME_SPACE, FRAME_MAXIMIZE, FRAME_CLOSE, FRAME_MINIMIZE,
};

// The frame's nodes go into tree, under the window, which sits below the title bar.
// The controls fade with timers on loop.
struct frame *frame_create(struct wlr_scene_tree *tree, struct text_font *font, struct wl_event_loop *loop);
void frame_destroy(struct frame *f);
int frame_title_height(const struct frame *f);
// layout.conf's title-bar: a fixed strip on apps without a bar of their own (true), or the floating title and controls
void frame_set_fixed_bar(bool fixed);
// content: the window's size; draws the frame around it
void frame_layout(struct frame *f, int content_width, int content_height);
void frame_set_title(struct frame *f, const char *title);
void frame_set_focused(struct frame *f, bool focused);
int frame_border(const struct frame *f);                      // 0 without a frame or without its border
void frame_set_borderless(struct frame *f, bool borderless);   // no border: it fills the screen
void frame_set_maximized(struct frame *f, bool maximized);   // which glyph the button shows
// A docked guest (in a tmux pane) has the buttons of the tmux model: float the pane (or tile
// it again), a space of its own (or back), and its console.
void frame_set_docked(struct frame *f, bool docked, bool floating);
void frame_set_space(struct frame *f, bool in_space);
// A solid rectangle under the window (frame coordinates), for the pane's padding; w or h 0 removes it.
void frame_set_backdrop(struct frame *f, int x, int y, int w, int h, const float color[4]);
// The client draws its own bar: the slim strip. The title height changes; lay out again.
void frame_set_minimal(struct frame *f, bool minimal);
bool frame_minimal(const struct frame *f);
// A dialog: its size is its own, so it has no maximize: minimize and close are its buttons.
void frame_set_dialog(struct frame *f, bool dialog);
// The palette changed: draw it all again.
void frame_repaint(struct frame *f);
// The window is full screen: no frame at all.
void frame_set_hidden(struct frame *f, bool hidden);
// The pane's console shows instead of the app: only the handle is left.
void frame_set_console(struct frame *f, bool console);
// what is at (x, y), relative to the frame's top-left corner
enum frame_part frame_part_at(const struct frame *f, double x, double y);
// The pointer is at (x, y), relative to the frame (far away: it left): the controls float in
// when it is near the bar's right end. True when it is over one of them.
bool frame_hover(struct frame *f, double x, double y);
