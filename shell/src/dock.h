// The dock: a graphical guest lives in the tmux pane it was started from. The compositor owns
// the tmux session and stays attached to it in control mode: tmux says when a layout, an
// active pane or a window changes, the compositor asks where every pane is (cells), turns that
// into pixels with the cell size the client reports, and puts the guest over the pane; tmux
// stays the one place that knows the layout, so splitting, zooming, floating a pane (tmux 3.8)
// or switching windows moves the guest too.
#pragma once
#include <stdbool.h>
#include <sys/types.h>
#include <wayland-server-core.h>

#define DOCK_MAX_PANES 64

struct dock_pane {
	char id[16];            // "%3"
	char window[16];        // "@1"
	pid_t pid;              // the pane's first process: the shell the guest was started from
	bool window_active;     // its window is the one on screen
	bool active;            // the active pane of its window
	bool zoomed;            // the window is zoomed (only the active pane is visible)
	bool floating;          // a tmux floating pane
	int window_index;       // the window's number in the session (its tab)
	int z;
	int left, top, width, height;   // cells, in the window area
	char home[16];          // sent to a space of its own from this window ("": it is home)
	char holder[16];        // a shell keeping the place of that pane (its id) while it is away
	char title[64];         // select-pane -T (Alt+r), or what the shell last set
	char command[32];       // the program it runs now (zsh, btop, nvim)
	char window_name[32];   // its window's (space's) name
};

struct dock_state {
	bool valid;             // tmux answered, and a client is attached
	double cell_w, cell_h;  // logical pixels: tmux tells the terminal's own (physical) ones, over its scale
	int cols, rows;         // the client's size, cells
	int win_rows;           // the window area: what is left after the status line
	bool status_top;
	bool key_table_root;    // false while the prefix (or a key table) is armed
	char prefix_key;        // 'b' for C-b; 0 when the prefix is not a plain C-letter
	struct dock_pane panes[DOCK_MAX_PANES];
	int npanes;
};

typedef void (*dock_update_fn)(void *data, const struct dock_state *state);

struct dock *dock_create(struct wl_event_loop *loop, dock_update_fn update, void *data);
// the main terminal's scale (fractional): tmux's cell sizes are in its buffer's pixels
void dock_set_scale(struct dock *d, double scale);
void dock_destroy(struct dock *d);
const struct dock_state *dock_get(const struct dock *d);

// Create the session `name` (it may exist already) and attach the control client to it. Call it
// before the event loop runs and before the terminal that attaches to the session is started.
bool dock_ensure_session(struct dock *d, const char *name);

// Called as soon as tmux says the session switched windows, before the answer to the question
// that follows: the compositor takes its picture of the outgoing space then.
void dock_on_window_change(struct dock *d, void (*fn)(void *data));

// Ask tmux (the answer arrives through update); several asks in a row make one more.
void dock_refresh(struct dock *d);
// Ask and wait for the answer (at most 300 ms); false when tmux did not answer.
bool dock_refresh_sync(struct dock *d);
// Ask now and then (every 2 s) while on (something is docked): a safety net, tmux's own
// notifications are what keep the guests in place.
void dock_poll(struct dock *d, bool on);
// Ask again in `ms`: tmux does not announce a key table (the prefix) being armed or left.
void dock_hint(struct dock *d, int ms);

// The pane whose shell is `pid` or one of its ancestors, or NULL.
const struct dock_pane *dock_find_pane(const struct dock *d, pid_t pid);
const struct dock_pane *dock_pane_by_id(const struct dock *d, const char *id);

// Where the terminal's text grid starts inside its surface (foot's pad), in pixels.
void dock_grid_origin(const struct dock *d, int surface_w, int surface_h, int *x, int *y);

// Float a tiled pane (tmux 3.8), or tile a floating one again. The window keeps a tiled pane
// under a floating one: a new shell next to it when it was the only one; a floating pane with no
// tiled one to go back to gets a window of its own.
void dock_float_pane(struct dock *d, const char *id);

// A space of its own: the pane goes to a window of its own and remembers where it came from
// (@carbonian-home). A new shell keeps its place (@carbonian-holder) when it was its window's only
// pane, or always with keep_place (full screen: it comes back to the very same place). Again, it
// goes back: into its holder's place (the holder closes, unless the user started something in it,
// which then keeps the space), or else next to the panes of the window it came from.
void dock_space_pane(struct dock *d, const char *id, bool keep_place);

// What a pane shows (capture-pane, with its colours): asked for now, delivered to fn when tmux
// answers; for the overview's pictures of the spaces not on screen.
void dock_on_capture(struct dock *d, void (*fn)(void *data, const char *pane, const char *text));
void dock_capture(struct dock *d, const char *pane);

// A tmux command (select-pane -t %3 ...), NULL-terminated: down the control connection, or a
// plain tmux when there is none.
void dock_command(struct dock *d, const char *arg, ...);
