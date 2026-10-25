// Touchpad gestures (gestures.c): three-finger swipes between spaces and the overview, pinch and hold. Moved verbatim out of carbonian-shell.c.
// 
// Owners (architecture.md S1 to S3): the module owns the swipe peek and new-space canvases kept in struct shell and the shell->swipe_* state, with the swipe_back timer; it changes none of who frees what. The libinput gesture listeners are wl_listeners of struct shell: main() adds them and removes them in its teardown (unlisten).
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <math.h>
#include <getopt.h>
#include <signal.h>
#include <stdbool.h>
#include <ctype.h>
#include <dirent.h>
#include <fnmatch.h>
#include <dlfcn.h>
#include <stdio.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/backend.h>
#include <wlr/render/gles2.h>
#include <wlr/render/pixman.h>
#include <wlr/backend/session.h>
#include <drm_fourcc.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_linux_dmabuf_v1.h>
#include <xf86drm.h>
#include <wlr/render/pass.h>
#include <wlr/render/swapchain.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <libinput.h>
#include <wlr/backend/libinput.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_switch.h>
#include <wlr/types/wlr_output_management_v1.h>
#include <wlr/types/wlr_cursor_shape_v1.h>
#include <wlr/types/wlr_foreign_toplevel_management_v1.h>
#include <wlr/types/wlr_xdg_foreign_registry.h>
#include <wlr/types/wlr_xdg_foreign_v1.h>
#include <wlr/types/wlr_xdg_foreign_v2.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_idle_notify_v1.h>
#include <wlr/types/wlr_relative_pointer_v1.h>
#include <wlr/types/wlr_pointer_constraints_v1.h>
#include <wlr/util/region.h>
#include <wlr/types/wlr_session_lock_v1.h>
#include <wlr/render/color.h>
#include <wlr/types/wlr_gamma_control_v1.h>
#include <wlr/types/wlr_keyboard_shortcuts_inhibit_v1.h>
#include <wlr/types/wlr_tearing_control_v1.h>
#include <wlr/types/wlr_security_context_v1.h>
#include <wlr/types/wlr_content_type_v1.h>
#include <wlr/types/wlr_alpha_modifier_v1.h>
#include <wlr/types/wlr_virtual_pointer_v1.h>
#include <wlr/types/wlr_output_power_management_v1.h>
#include <wlr/types/wlr_xdg_dialog_v1.h>
#include <wlr/types/wlr_xdg_system_bell_v1.h>
#include <wlr/types/wlr_xdg_toplevel_icon_v1.h>
#include <wlr/types/wlr_xdg_toplevel_tag_v1.h>
#include <wlr/types/wlr_ext_image_copy_capture_v1.h>
#include <wlr/types/wlr_ext_image_capture_source_v1.h>
#include <wlr/types/wlr_ext_data_control_v1.h>
#include <wlr/types/wlr_linux_drm_syncobj_v1.h>
#include <wlr/backend.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_tablet_v2.h>
#include <wlr/types/wlr_tablet_tool.h>
#include <wlr/types/wlr_pointer_gestures_v1.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_server_decoration.h>
#include <wlr/types/wlr_single_pixel_buffer_v1.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/log.h>
#include <xkbcommon/xkbcommon.h>
#include "anim.h"
#include "canvas.h"
#include "dock.h"
#include "ime.h"
#include "frame.h"
#include "greeter.h"
#include "handoff.h"
#include "overview.h"
#include "panes.h"
#include "shutdown.h"
#include "palette.h"
#include "controls.h"
#include "shell.h"
#include "keyhints.h"
#include "pens.h"
#include "rules.h"
#include "style.h"
#include "toasts.h"
#include "bell.h"
#include "capture.h"
#include "gestures.h"

// ---- touchpad gestures ----
//
// Three fingers sideways move between spaces, the way the trackpad does it on a Mac: the space
// follows the fingers, and past an eighth of the screen (or flicked) the next one slides in;
// short of that, it springs back. Where there is no space that way it only gives a little. Every
// other gesture (two fingers, a pinch, four fingers, a hold) is the client's, through
// pointer-gestures. The space switch itself is tmux's: select-window, then the usual slide.

#define SWIPE_SCALE 1.6            // px of travel per px of finger movement
#define SWIPE_COMMIT 0.12          // of the screen's width
#define SWIPE_SMOOTH_MS 45.0       // time constant of the low-pass on a dragged space (ms)
#define SWIPE_BACK_MS 220
#define SWIPE_NEW_REACH 0.30       // past the last space the space gives this far (of the width)...
#define SWIPE_NEW_ARM 0.12         // ...and from here on, letting go makes a new one

static int space_neighbour(struct shell *shell, int dir) {
	// the window index next to the one on screen, that way, or -1 (no wrap: an edge is an edge)
	if (shell->dock == NULL) return -1;
	const struct dock_state *st = dock_get(shell->dock);
	int active = -1, best = -1;
	for (int i = 0; i < st->npanes; i++) {
		if (st->panes[i].window_active) active = st->panes[i].window_index;
	}
	if (active < 0) return -1;
	for (int i = 0; i < st->npanes; i++) {
		int w = st->panes[i].window_index;
		if (dir > 0 && w > active && (best < 0 || w < best)) best = w;
		if (dir < 0 && w < active && (best < 0 || w > best)) best = w;
	}
	return best;
}

static bool shell_gestures_ready(struct shell *shell) {
	return shell->greeter == NULL && shell->dock != NULL && !shell->drawer.open && !shell->quick.open &&
		!shell->launcher.open && !shell->hotspot.open && !shell->monitor.open &&
		!shell->slide_pending && !shell->slide_start && terminal_toplevel(shell) != NULL;
}


// The fingers move the space: the status line stays where it is, as it does in a slide
// (status_hold): its row, copied from the terminal, held still over the moving space.
static void swipe_status_hold(struct shell *shell) {
	if (shell->status != NULL || shell->dock == NULL) return;
	const struct dock_state *st = dock_get(shell->dock);
	struct toplevel *term = terminal_toplevel(shell);
	int y;
	if (term == NULL || !status_row(shell, st, &y)) return;
	struct wlr_texture *tex = wlr_surface_get_texture(term->xdg_toplevel->base->surface);
	if (tex == NULL) return;
	int tx, ty;
	wlr_scene_node_coords(&term->scene_tree->node, &tx, &ty);
	tx -= shell->live->node.x;
	ty -= shell->live->node.y;
	int w = (int)tex->width, h = (int)tex->height, row = y - ty;
	int b0 = st->status_top ? 0 : row, b1 = st->status_top ? row + st->cell_h : h;
	if (b0 < 0 || b1 > h || b1 <= b0) return;
	shell->status = canvas_create(shell->above, w, b1 - b0);
	shell->status_row_y = b0;
	shell->status_seen = shell->term_commits;
	canvas_set_position(shell->status, tx, ty + b0);
	if (!band_copy(shell->status, tex, b0)) {
		canvas_destroy(shell->status);
		shell->status = NULL;
	}
}

// Past the last space the fingers find a new one: "new space" shows in the gap they open, faint,
// then in the accent once letting go would make it (tmux new-window, then the usual slide).
static void swipe_new_hide(struct shell *shell) {
	if (shell->swipe_new != NULL) canvas_destroy(shell->swipe_new);
	shell->swipe_new = NULL;
	shell->swipe_new_armed = false;
}

static void swipe_new_show(struct shell *shell, double gap) {
	struct wlr_box box = screen_box(shell);
	if (shell->frame_font == NULL || gap < 8) {
		swipe_new_hide(shell);
		return;
	}
	bool armed = gap >= box.width * SWIPE_NEW_ARM;
	const char *label = "+ new space";
	int cols = (int)strlen(label) + 4;
	int cw = text_font_cell_width(shell->frame_font), ch = text_font_cell_height(shell->frame_font);
	int w = cols * cw, h = ch * 2;
	if (shell->swipe_new == NULL || armed != shell->swipe_new_armed) {
		if (shell->swipe_new == NULL) shell->swipe_new = canvas_create(shell->above, w, h);
		if (shell->swipe_new == NULL) return;
		canvas_clear(shell->swipe_new);
		const uint32_t *palette = pal.ansi;
		if (armed) {
			controls_capsule(shell->swipe_new->image, false, PAL_ACCENT, 0, 0, w, h);
		} else {
			uint32_t bg = palette[0];
			pixman_color_t c = {.red = (uint16_t)(((bg >> 16) & 0xff) * 257), .green = (uint16_t)(((bg >> 8) & 0xff) * 257),
				.blue = (uint16_t)((bg & 0xff) * 257), .alpha = 0xffff};
			pixman_image_fill_rectangles(PIXMAN_OP_SRC, shell->swipe_new->image, &c, 1,
				&(pixman_rectangle16_t){0, 0, (uint16_t)w, (uint16_t)h});
		}
		struct text_grid *g = text_grid_create(cols, 1);
		text_grid_style(g, armed ? 0 : TEXT_DEFAULT, TEXT_DEFAULT, armed);
		text_grid_move(g, 0, 2);
		text_grid_puts(g, label);
		text_render(g, shell->frame_font, palette, shell->swipe_new->image, 0, ch / 2, 0, 0, 0, cols - 1, 1);
		text_grid_destroy(g);
		canvas_commit(shell->swipe_new);
		shell->swipe_new_armed = armed;
	}
	// in the middle of the gap, at half the screen's height; it fades in as the gap opens
	canvas_set_position(shell->swipe_new, box.x + box.width - (int)lround(gap / 2) - w / 2, box.y + box.height / 2 - h / 2);
	float o = (float)(gap / (box.width * SWIPE_NEW_ARM));
	canvas_set_opacity(shell->swipe_new, armed ? 1 : o * 0.8f);
}

// The next space comes in behind the one the fingers drag: the picture kept of it when it was last left
// (what the overview shows), at the edge the dragged space uncovers. Gone when the slide takes over.
void swipe_peek_hide(struct shell *shell) {
	if (shell->swipe_peek != NULL) wlr_scene_node_destroy(&shell->swipe_peek->node);
	shell->swipe_peek = NULL;
}

static void swipe_peek_show(struct shell *shell, int to, int dir) {
	struct toplevel *term = terminal_toplevel(shell);
	struct wlr_buffer *pic = shell->overview != NULL && to >= 0 ? overview_picture(shell->overview, to) : NULL;
	if (pic == NULL || term == NULL) {
		swipe_peek_hide(shell);
		return;
	}
	struct wlr_box box = screen_box(shell);
	if (shell->swipe_peek == NULL) {
		shell->swipe_peek = wlr_scene_buffer_create(&shell->scene->tree, pic);
		wlr_scene_node_place_below(&shell->swipe_peek->node, &shell->live->node);
	} else {
		wlr_scene_buffer_set_buffer(shell->swipe_peek, pic);
	}
	shell->swipe_peek_dir = dir;
	wlr_scene_buffer_set_dest_size(shell->swipe_peek, box.width, terminal_height(shell));
	wlr_scene_node_set_position(&shell->swipe_peek->node, box.x + shell->live->node.x + dir * box.width,
		box.y + shell->term_y);
}

int swipe_back_tick(void *data) {
	struct shell *shell = data;
	float t = anim_t(now_ms() - shell->swipe_back_start, SWIPE_BACK_MS);
	if (t > 1) t = 1;
	float e = 1 - (1 - t) * (1 - t) * (1 - t);   // ease out
	if (!shell->slide_pending && !shell->slide_start) {
		wlr_scene_node_set_position(&shell->live->node, (int)lroundf(shell->swipe_back_from * (1 - e)), 0);
		if (shell->swipe_peek != NULL) {
			wlr_scene_node_set_position(&shell->swipe_peek->node, screen_box(shell).x + shell->live->node.x +
				shell->swipe_peek_dir * screen_box(shell).width, screen_box(shell).y + shell->term_y);
		}
	}
	if (t >= 1) swipe_peek_hide(shell);
	if (t < 1) {
		wl_event_source_timer_update(shell->swipe_timer, 16);
	} else if (!shell->slide_pending && !shell->slide_start && shell->status != NULL) {
		canvas_destroy(shell->status);   // back at rest: the terminal's own status row again
		shell->status = NULL;
	}
	return 0;
}

static void swipe_spring_back(struct shell *shell) {
	shell->swipe_back_from = shell->live->node.x;
	shell->swipe_back_start = now_ms();
	if (shell->swipe_back_from != 0) wl_event_source_timer_update(shell->swipe_timer, 1);
}

void handle_swipe_begin(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, swipe_begin);
	struct wlr_pointer_swipe_begin_event *event = data;
	shell->swipe_ours = event->fingers == 3 && !shell->locked && (shell_gestures_ready(shell) || overview_up(shell));
	struct output *over = output_at(shell, ptr_x(shell), ptr_y(shell));
	shell->swipe_screen = over != NULL && over->term != NULL && !overview_up(shell) ? over : NULL;
	if (shell->swipe_ours) {
		shell->swipe_axis = 0;
		shell->swipe_fired = false;
		shell->swipe_dx = shell->swipe_dy = 0;
		shell->swipe_to = 0;
		shell->swipe_dir = 0;
		shell->swipe_sx = 0;
		shell->swipe_ms = 0;
		swipe_new_hide(shell);
		swipe_peek_hide(shell);
		wl_event_source_timer_update(shell->swipe_timer, 0);
		return;
	}
	wlr_pointer_gestures_v1_send_swipe_begin(shell->gestures, shell->seat, event->time_msec, event->fingers);
}

void handle_swipe_update(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, swipe_update);
	struct wlr_pointer_swipe_update_event *event = data;
	if (!shell->swipe_ours) {
		wlr_pointer_gestures_v1_send_swipe_update(shell->gestures, shell->seat, event->time_msec, event->dx, event->dy);
		return;
	}
	shell->swipe_dx += event->dx * SWIPE_SCALE;
	shell->swipe_dy += event->dy * SWIPE_SCALE;
	// the axis is taken once one way clearly wins: fingers pulled slowly drift sideways, and a
	// tremor at the start must not turn a pull down into a drag of the space; if it stays unclear,
	// the larger movement decides a little later
	double ax = fabs(shell->swipe_dx), ay = fabs(shell->swipe_dy), len = hypot(ax, ay);
	if (shell->swipe_axis == 0 && len > 24) {
		if (ax > 1.5 * ay) shell->swipe_axis = 'h';
		else if (ay > 1.5 * ax) shell->swipe_axis = 'v';
		else if (len > 64) shell->swipe_axis = ax >= ay ? 'h' : 'v';
	}
	if (shell->swipe_axis == 'v') {
		// up and down are decided once, a little way in, and then play to the end, like the
		// overview: the fingers do not drag the panel (a fade tracking them flickered)
		//   down: the overview closes, or the widgets come down; up: the widgets go back, or the
		//   overview opens
		if (shell->swipe_fired || fabs(shell->swipe_dy) < 60) return;
		shell->swipe_fired = true;
		struct sheet *w = &shell->widgets;
		if (shell->swipe_dy > 0) {
			if (overview_up(shell)) overview_close(shell);
			else if (!w->open) sheet_set(w, true);
		} else {
			if (w->open) sheet_set(w, false);
			else if (!overview_up(shell)) overview_open(shell);
		}
		return;
	}
	if (shell->swipe_screen != NULL) return;   // that screen changes space at the end: no slide there
	if (shell->swipe_axis != 'h' || shell->widgets.open || overview_up(shell) || shell->slide_pending || shell->slide_start) return;
	// the space follows the fingers; towards an edge with nothing past it, it only gives a little.
	// The way is fixed once the fingers are 16 px off centre and turns only after 40 px the other
	// way (a hand's tremor around the middle moves nothing), and the picture goes to where the
	// fingers are by a low-pass (an exponential lerp, the same at any rate of updates)
	double dx = shell->swipe_dx;
	int want = dx < 0 ? 1 : -1;   // fingers left: the next one
	if (shell->swipe_dir == 0) {
		if (fabs(dx) > 16) shell->swipe_dir = want;
	} else if (want != shell->swipe_dir && fabs(dx) > 40) {
		shell->swipe_dir = want;
	}
	if (shell->swipe_dir == 0) return;
	swipe_status_hold(shell);
	int W = screen_box(shell).width, dir = shell->swipe_dir;
	double x = dir > 0 ? fmin(dx, 0) : fmax(dx, 0);   // not back past where it began
	bool add = dir > 0 && space_neighbour(shell, dir) < 0;   // past the last space: a new one
	if (add) x = -W * SWIPE_NEW_REACH * (1 - exp(-fabs(x) / (W * 0.25)));
	else if (space_neighbour(shell, dir) < 0) x = (x < 0 ? -1 : 1) * 60 * (1 - exp(-fabs(x) / 120));
	if (x > W) x = W;
	if (x < -W) x = -W;
	double dt = shell->swipe_ms ? (double)(event->time_msec - shell->swipe_ms) : 16;
	shell->swipe_ms = event->time_msec;
	shell->swipe_sx += (x - shell->swipe_sx) * (1 - exp(-fmax(dt, 1) / SWIPE_SMOOTH_MS));
	x = shell->swipe_sx;
	wlr_scene_node_set_position(&shell->live->node, (int)lround(x), 0);
	swipe_new_show(shell, add ? -x : 0);
	if (add || space_neighbour(shell, dir) < 0) swipe_peek_hide(shell);
	else swipe_peek_show(shell, space_neighbour(shell, dir), dir);
}

void handle_swipe_end(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, swipe_end);
	struct wlr_pointer_swipe_end_event *event = data;
	if (!shell->swipe_ours) {
		wlr_pointer_gestures_v1_send_swipe_end(shell->gestures, shell->seat, event->time_msec, event->cancelled);
		return;
	}
	shell->swipe_ours = false;
	if (shell->swipe_screen != NULL) {
		struct output *o = shell->swipe_screen;
		shell->swipe_screen = NULL;
		if (shell->swipe_axis == 'h' && !event->cancelled && fabs(shell->swipe_dx) > 80) {
			screen_slide(shell, o, shell->swipe_dx < 0 ? "next-window" : "previous-window", shell->swipe_dx < 0 ? 1 : -1);
		}
		return;
	}
	if (shell->swipe_axis == 'v') return;   // decided on the way (handle_swipe_update)
	bool add = shell->swipe_new_armed;
	swipe_new_hide(shell);
	if (shell->swipe_axis == 'h' && !event->cancelled && !overview_up(shell) && !shell->slide_pending && !shell->slide_start) {
		if (add) {   // the new space slides in from where the fingers left this one
			dock_command(shell->dock, "new-window", NULL);
			return;
		}
		int W = screen_box(shell).width, dir = shell->swipe_dir != 0 ? shell->swipe_dir : shell->swipe_dx < 0 ? 1 : -1;
		int to = space_neighbour(shell, dir);
		if (to >= 0 && fabs(shell->swipe_dx) > W * SWIPE_COMMIT) {
			char target[16];
			snprintf(target, sizeof target, ":%d", to);
			dock_command(shell->dock, "select-window", "-t", target, NULL);   // the slide takes it from here
			return;
		}
	}
	swipe_spring_back(shell);
}

void handle_pinch_begin(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, pinch_begin);
	struct wlr_pointer_pinch_begin_event *event = data;
	wlr_pointer_gestures_v1_send_pinch_begin(shell->gestures, shell->seat, event->time_msec, event->fingers);
}

void handle_pinch_update(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, pinch_update);
	struct wlr_pointer_pinch_update_event *event = data;
	wlr_pointer_gestures_v1_send_pinch_update(shell->gestures, shell->seat, event->time_msec,
		event->dx, event->dy, event->scale, event->rotation);
}

void handle_pinch_end(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, pinch_end);
	struct wlr_pointer_pinch_end_event *event = data;
	wlr_pointer_gestures_v1_send_pinch_end(shell->gestures, shell->seat, event->time_msec, event->cancelled);
}

void handle_hold_begin(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, hold_begin);
	struct wlr_pointer_hold_begin_event *event = data;
	wlr_pointer_gestures_v1_send_hold_begin(shell->gestures, shell->seat, event->time_msec, event->fingers);
}

void handle_hold_end(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, hold_end);
	struct wlr_pointer_hold_end_event *event = data;
	wlr_pointer_gestures_v1_send_hold_end(shell->gestures, shell->seat, event->time_msec, event->cancelled);
}
