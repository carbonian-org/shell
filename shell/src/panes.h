// Pane handles: the mouse side of tmux's layout, drawn over the session's terminal. Near the
// middle of any edge of a pane, a small pill shows inside it, against that edge, with two
// buttons: split it side by side, or one above the other; the new panes have theirs, so a pane
// can be cut again and again. Near a pane's top-right corner its controls float in, as a
// window's: float it (or tile it again), send it to a space of its own (or back), zoom it (or
// restore it), close it. Over the border between two panes the pointer turns into a resize arrow
// and the border lights up; the drag itself is tmux's (MouseDrag1Border), the compositor only
// shows where it is. tmux stays the one place that knows the layout (see dock.h).
#pragma once
#include <stdbool.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_scene.h>

#include "dock.h"

struct pane_handles;

// `covered` says whether a pane shows a docked guest (then it has the guest's frame instead).
// The handles go in `parent`, over everything; a floating pane's frame (a shadow, its border's
// colour spilling out, a thicker bar on its left) goes in `space`, the tree that slides with the
// terminal, just over it.
struct pane_handles *pane_handles_create(struct wl_event_loop *loop, struct wlr_scene_tree *parent,
	struct wlr_scene_tree *space, struct dock *dock, bool (*covered)(void *data, const char *pane),
	void *data);

// tmux answered: the next pane_handles_frames has the layout as it is now (a frame put
// aside during a drag waits for it).
void pane_handles_new_layout(struct pane_handles *h);

// The floating panes' frames, where tmux has the panes now: (gx, gy) as for motion, `term` the
// terminal's node (the frames go just over it); `show` false hides them.
void pane_handles_frames(struct pane_handles *h, bool show, int gx, int gy, struct wlr_scene_node *term);
void pane_handles_destroy(struct pane_handles *h);

// The pointer moved to (x, y), layout coordinates. `on` is false when the handles have nothing
// to do there (not over the session's terminal, a slide, the drawer); (gx, gy) is where the
// terminal's text grid starts (the window area's first cell). Returns the cursor the handles
// want ("col-resize", "row-resize", "pointer"), or NULL for the client's own.
const char *pane_handles_motion(struct pane_handles *h, bool on, double x, double y, int gx, int gy);

// A button press at the last position: true when it was a handle's (a split): it is not the
// client's then, nor is its release.
bool pane_handles_press(struct pane_handles *h);
// The palette changed: everything is drawn again when next shown.
void pane_handles_repaint(struct pane_handles *h);
// A button release: true when its press was a handle's.
bool pane_handles_release(struct pane_handles *h);
