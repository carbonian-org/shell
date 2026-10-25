// Pens (tablet-v2): to an app that speaks tablet, the pen as it is (pressure, tilt, its buttons);
// to any other, a mouse (the tip is the left button). Moved verbatim out of carbonian-shell.c.
//
// Owners (architecture.md S1 to S3): the module owns no buffer and no timer. The tablet tool
// object that tool_v2 creates (wlr_tablet_tool_create) is kept in the wlr_tablet_tool's `data`
// and is wlroots' to free with the tool; the module never frees it. The four callbacks are
// wl_listeners of struct shell (tool_axis, tool_proximity, tool_tip, tool_button); main() adds them
// and removes them in its teardown (unlisten), the module adds none of its own.
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_tablet_tool.h>
#include <wlr/types/wlr_tablet_v2.h>
#include <tablet-unstable-v2-protocol.h>

#include "pens.h"
#include "shell.h"
#include "style.h"

// ---- pens (tablet-v2): to an app that speaks tablet, the pen as it is (pressure, tilt, its
// buttons); to any other, a mouse (the tip is the left button) ----

static struct wlr_tablet_v2_tablet_tool *tool_v2(struct shell *shell, struct wlr_tablet_tool *tool) {
	if (tool->data == NULL) tool->data = wlr_tablet_tool_create(shell->tablets, shell->seat, tool);
	return tool->data;
}

// the surface under the pointer, and where on it
static struct wlr_surface *surface_under(struct shell *shell, double *sx, double *sy) {
	struct wlr_scene_node *node = wlr_scene_node_at(&shell->scene->tree.node, ptr_x(shell), ptr_y(shell), sx, sy);
	if (node == NULL || node->type != WLR_SCENE_NODE_BUFFER) return NULL;
	struct wlr_scene_surface *ss = wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(node));
	if (ss == NULL) return NULL;
	if (shell->locked && (shell->lock_tree == NULL || !node_in_tree(node, shell->lock_tree))) return NULL;
	return ss->surface;
}

void tool_axis(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, tool_axis);
	struct wlr_tablet_tool_axis_event *ev = data;
	idle_activity(shell);
	double x = (ev->updated_axes & WLR_TABLET_TOOL_AXIS_X) ? ev->x : NAN;
	double y = (ev->updated_axes & WLR_TABLET_TOOL_AXIS_Y) ? ev->y : NAN;
	wlr_cursor_warp_absolute(shell->cursor, &ev->tablet->base, x, y);
	struct wlr_tablet_v2_tablet *tab = ev->tablet->base.data;
	struct wlr_tablet_v2_tablet_tool *t = tool_v2(shell, ev->tool);
	double sx, sy;
	struct wlr_surface *surface = surface_under(shell, &sx, &sy);
	if (tab != NULL && t != NULL && surface != NULL && wlr_surface_accepts_tablet_v2(surface, tab)) {
		if (t->focused_surface != surface) wlr_tablet_v2_tablet_tool_notify_proximity_in(t, tab, surface);
		wlr_tablet_v2_tablet_tool_notify_motion(t, sx, sy);
		if (ev->updated_axes & WLR_TABLET_TOOL_AXIS_PRESSURE) wlr_tablet_v2_tablet_tool_notify_pressure(t, ev->pressure);
		if (ev->updated_axes & WLR_TABLET_TOOL_AXIS_DISTANCE) wlr_tablet_v2_tablet_tool_notify_distance(t, ev->distance);
		if (ev->updated_axes & (WLR_TABLET_TOOL_AXIS_TILT_X | WLR_TABLET_TOOL_AXIS_TILT_Y)) {
			wlr_tablet_v2_tablet_tool_notify_tilt(t, ev->tilt_x, ev->tilt_y);
		}
		if (ev->updated_axes & WLR_TABLET_TOOL_AXIS_ROTATION) wlr_tablet_v2_tablet_tool_notify_rotation(t, ev->rotation);
		if (ev->updated_axes & WLR_TABLET_TOOL_AXIS_SLIDER) wlr_tablet_v2_tablet_tool_notify_slider(t, ev->slider);
		if (ev->updated_axes & WLR_TABLET_TOOL_AXIS_WHEEL) wlr_tablet_v2_tablet_tool_notify_wheel(t, ev->wheel_delta, 0);
		return;
	}
	if (t != NULL && t->focused_surface != NULL) wlr_tablet_v2_tablet_tool_notify_proximity_out(t);
	process_cursor_motion(shell, ev->time_msec);
	wlr_seat_pointer_notify_frame(shell->seat);
}

void tool_proximity(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, tool_proximity);
	struct wlr_tablet_tool_proximity_event *ev = data;
	struct wlr_tablet_v2_tablet_tool *t = tool_v2(shell, ev->tool);
	if (ev->state == WLR_TABLET_TOOL_PROXIMITY_OUT) {
		if (t != NULL && t->focused_surface != NULL) wlr_tablet_v2_tablet_tool_notify_proximity_out(t);
		return;
	}
	wlr_cursor_warp_absolute(shell->cursor, &ev->tablet->base, ev->x, ev->y);
	process_cursor_motion(shell, ev->time_msec);
}

void tool_tip(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, tool_tip);
	struct wlr_tablet_tool_tip_event *ev = data;
	idle_activity(shell);
	struct wlr_tablet_v2_tablet_tool *t = tool_v2(shell, ev->tool);
	if (t != NULL && t->focused_surface != NULL) {
		if (ev->state == WLR_TABLET_TOOL_TIP_DOWN) wlr_tablet_v2_tablet_tool_notify_down(t);
		else wlr_tablet_v2_tablet_tool_notify_up(t);
		return;
	}
	// a mouse: the tip is the left button (through the same path as a click: frames, focus)
	struct wlr_pointer_button_event b = {
		.time_msec = ev->time_msec, .button = 0x110 /* BTN_LEFT */,
		.state = ev->state == WLR_TABLET_TOOL_TIP_DOWN ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED,
	};
	wl_signal_emit_mutable(&shell->cursor->events.button, &b);
}

void tool_button(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, tool_button);
	struct wlr_tablet_tool_button_event *ev = data;
	struct wlr_tablet_v2_tablet_tool *t = tool_v2(shell, ev->tool);
	if (t != NULL && t->focused_surface != NULL) {
		wlr_tablet_v2_tablet_tool_notify_button(t, ev->button,
			ev->state == WLR_BUTTON_PRESSED ? ZWP_TABLET_PAD_V2_BUTTON_STATE_PRESSED : ZWP_TABLET_PAD_V2_BUTTON_STATE_RELEASED);
		return;
	}
	wlr_seat_pointer_notify_button(shell->seat, ev->time_msec, ev->button,
		ev->state == WLR_BUTTON_PRESSED ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED);
	wlr_seat_pointer_notify_frame(shell->seat);
}

