// The overview: every space at once, side by side, and the widgets above them (three fingers up,
// or Super+Up). Each space is shown by the picture taken when it was last left (the one on
// screen: now); a click or Enter goes to it, the widgets' picture opens them, Escape, a click
// outside or three fingers down come back.
#pragma once
#include <pixman.h>
#include <stdbool.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_scene.h>

#include "text.h"

#define OVERVIEW_WIDGETS -2         // overview_at: the widgets' picture
#define OVERVIEW_HOTSPOT -3         //   the hot spot's
#define OVERVIEW_MONITOR -4         //   the monitor's (every panel is <= OVERVIEW_WIDGETS)
#define OVERVIEW_THUMB_W 384        // the width pictures are kept at, px

struct overview;

struct overview *overview_create(struct wl_event_loop *loop, struct wlr_scene_tree *parent, struct text_font *font);
void overview_destroy(struct overview *o);

// keep the picture of space `index` (a tmux window index), about OVERVIEW_THUMB_W wide: a buffer
// the scene scales to its tile on the GPU; o takes the caller's lock on it
void overview_keep(struct overview *o, int index, struct wlr_buffer *picture);
// the picture kept of a space (not locked for the caller: a scene buffer takes its own), or NULL
struct wlr_buffer *overview_picture(const struct overview *o, int index);
// pictures kept while it is open: show them
void overview_refresh(struct overview *o);
// the widgets' tile at the next overview_show (widgets.conf "enabled no": left out, the keyboard goes along two)
void overview_set_widgets(struct overview *o, bool on);

// show the spaces (window indices, in order; `active` the one on screen) and the pictures of the widgets, the hot
// spot and the monitor (each may be NULL: then a plain tile) over the screen
void overview_show(struct overview *o, struct wlr_box screen, const int *spaces, int n, int active,
	struct wlr_buffer *widgets, struct wlr_buffer *hotspot, struct wlr_buffer *monitor);   // o locks them
void overview_hide(struct overview *o);
// told when it has faded out and left the screen (the pointer is over what it covered again)
void overview_on_hidden(struct overview *o, void (*hidden)(void *data), void *data);
bool overview_is_open(const struct overview *o);

// what is at (x, y), layout coordinates: a space's index, OVERVIEW_WIDGETS, _HOTSPOT, _MONITOR, or -1
int overview_at(const struct overview *o, double x, double y);
// the keyboard's choice: move it (-1, +1 along the row; up: the widgets, down: back to the row),
// and what it is
void overview_move(struct overview *o, int dx, int dy);
// trade the chosen space with its neighbour (-1 left, +1 right); -1: nothing moved, else
// from * 1000 + to (the window indices tmux swaps)
int overview_swap(struct overview *o, int dx);
int overview_choice(const struct overview *o);
// the pointer over one: it is the choice
void overview_hover(struct overview *o, double x, double y);

// What typing finds: the panes of every space, by the program they run, their title, their
// space's name. Given with each show; typing filters them, Up/Down picks one, Enter goes to it.
struct overview_item {
	int space;              // the window index
	char pane[16];
	char command[32];
	char title[64];
	char window_name[32];
};
void overview_items(struct overview *o, const struct overview_item *items, int n);
void overview_type(struct overview *o, const char *utf8);   // a character typed
bool overview_erase(struct overview *o);                    // backspace; false: nothing to erase
bool overview_searching(const struct overview *o);          // something typed
void overview_clear(struct overview *o);
void overview_pick(struct overview *o, int dy);             // move through the results
const struct overview_item *overview_found(const struct overview *o);   // the picked result
