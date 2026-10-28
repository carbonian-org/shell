// The space slide (slide.c): when tmux switches windows the old space slides out and the new one in, as pictures, and the guests move once they have drawn themselves at the new size. Moved verbatim out of carbonian-shell.c.
// 
// Owners (architecture.md S1 to S3): the slide pictures (shell->slide_*) are taken in slide_begin and released in slide_finish; shell->slide_timer is created on the first slide and kept for the life of the shell. The module adds no wl_listener.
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
#include "sheets.h"
#include "ctl.h"
#include "lock.h"
#include "animations.h"
#include "hotcorner.h"
#include "overview_glue.h"
#include "thumbs.h"
#include "slide.h"

// A guest whose pane went to the space coming in moves there once it has drawn itself at the
// new size, so it never slides in stretched or cut; until then it stays with the picture.
static void slide_arrive(struct toplevel *top) {
	struct shell *shell = top->shell;
	top->arriving = false;
	top->leaving = false;
	wlr_scene_node_reparent(&top->frame_tree->node, shell->live);
	const struct dock_pane *pane = dock_pane_by_id(shell->dock, top->pane);
	if (pane != NULL) dock_place(top, pane);
}

static void slide_go(struct shell *shell) {
	shell->slide_hold = false;
	shell->slide_start = now_ms();
	wl_event_source_timer_update(shell->slide_timer, 1);
}

static void slide_arrive_all(struct shell *shell) {
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (top->arriving) slide_arrive(top);
	}
	if (shell->slide_hold) slide_go(shell);
}

// a guest committed: if it was waiting for its new size, it may come in now
void slide_guest_commit(struct toplevel *top) {
	if (!top->arriving || top->xdg_toplevel->base->current.configure_serial < top->arrive_serial) return;
	struct shell *shell = top->shell;
	slide_arrive(top);
	struct toplevel *other;
	wl_list_for_each(other, &shell->toplevels, link) {
		if (other->arriving) return;
	}
	if (shell->slide_hold) slide_go(shell);
}


static void slide_finish(struct shell *shell) {
	if (shell->slide_start && shell->frames > 0 && access("/tmp/carbonian-debug-slide", F_OK) == 0) {
		fprintf(stderr, "slide: %d frames, %.1f ms apart on average, worst %ld ms\n", shell->frames,
			(double)shell->frame_sum / shell->frames, shell->frame_worst);
	}
	shell->frames = 0;
	shell->frame_last = shell->frame_sum = shell->frame_worst = 0;
	shell->slide_pending = false;
	shell->slide_hold = false;
	shell->slide_start = 0;
	if (shell->snap) {
		wlr_scene_node_destroy(&shell->snap->node);
		shell->snap = NULL;
	}
	if (shell->status) {
		canvas_destroy(shell->status);
		shell->status = NULL;
	}
	float one = 1;   // a reduced slide faded what it held: whole again before it goes back
	wlr_scene_node_for_each_buffer(&shell->leaving->node, set_buffer_opacity, &one);
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (top->leaving) {
			wlr_scene_node_reparent(&top->frame_tree->node, shell->live);
			top->leaving = false;
		}
		top->arriving = false;
	}
	wlr_scene_node_set_position(&shell->leaving->node, 0, 0);
	wlr_scene_node_set_position(&shell->live->node, 0, 0);
	wlr_scene_node_set_enabled(&shell->live->node, true);
	shell->slide_from = 0;
	if (shell->dock) dock_apply(shell, dock_get(shell->dock));   // the ones that left hide now
}

int slide_tick(void *data) {
	struct shell *shell = data;
	long now = now_ms();
	bool more = false;
	if (shell->slide_pending) {
		if (now > shell->slide_deadline) slide_finish(shell);
		else more = true;
	}
	if (shell->slide_hold) {   // a guest coming in is late with its new size: it comes as it is
		if (now > shell->slide_hold_until) slide_arrive_all(shell);
		more = true;
	}
	status_update(shell);
	if (shell->slide_start) {
		float t = anim_t(now - shell->slide_start, SLIDE_MS);
		if (t > 1) t = 1;
		float e = ease_in_out(t);
		int W = screen_box(shell).width, from = shell->slide_from;
		int out = (int)lroundf(from + (-shell->slide_dir * W - from) * e);   // a swipe left it at `from`
		if (anim_reduced) {   // no motion: the old space fades out over the new one
			float o = 1 - e;
			wlr_scene_node_for_each_buffer(&shell->leaving->node, set_buffer_opacity, &o);
			out = 0;
		}
		wlr_scene_node_set_position(&shell->leaving->node, out, 0);
		wlr_scene_node_set_position(&shell->live->node, anim_reduced ? 0 : out + shell->slide_dir * W, 0);
		if (t >= 1) slide_finish(shell);
		else more = true;
	}
	if (shell->dots) {
		long in = now - shell->dots_start, out = shell->dots_until - now;
		float a = in < 180 ? in / 180.0f : out < 350 ? out / 350.0f : 1;
		if (out <= 0) {
			canvas_destroy(shell->dots);
			shell->dots = NULL;
		} else {
			canvas_set_opacity(shell->dots, a < 0 ? 0 : a);
			more = true;
		}
	}
	if (more) wl_event_source_timer_update(shell->slide_timer, 16);
	return 0;
}

// tmux said the session switched windows: the picture now, the direction with the answer
void slide_begin(void *data) {
	struct shell *shell = data;
	if (access("/tmp/carbonian-debug-slide", F_OK) == 0) {
		fprintf(stderr, "slide_begin: window %d, pending %d, start %ld\n", shell->window_index,
			shell->slide_pending, shell->slide_start);
	}
	if (shell->greeter != NULL) return;
	if (shell->slide_pending || shell->slide_hold || shell->slide_start) slide_finish(shell);   // a switch on a switch
	struct toplevel *term = terminal_toplevel(shell);
	if (term == NULL) return;
	// the session just began: the terminal is still fading in, and a slide would show a picture of
	// it at full strength over the fade (it blinked); the first window needs no slide
	if (term->fade != NULL) return;
	// a swipe may have the space part way out: the picture is taken where it would be at rest,
	// and the outgoing side starts where the space was
	shell->slide_from = shell->live->node.x;
	wlr_scene_node_set_position(&shell->live->node, 0, 0);
	if (shell->overview == NULL && shell->frame_font != NULL) {
		shell->overview = overview_create(wl_display_get_event_loop(shell->display), shell->above, shell->frame_font);
	}
	if (shell->overview != NULL && shell->window_index >= 0) {   // for the overview: as it was left
		overview_keep(shell->overview, shell->window_index, space_picture(shell));
	}
	if (shell->swipe_timer) wl_event_source_timer_update(shell->swipe_timer, 0);
	swipe_peek_hide(shell);
	wlr_scene_node_set_position(&shell->live->node, 0, 0);
	wlr_scene_node_set_position(&shell->leaving->node, shell->slide_from, 0);
	shell->snap = picture_of(term, shell->leaving);
	if (shell->snap == NULL) {
		wlr_scene_node_set_position(&shell->leaving->node, 0, 0);
		shell->slide_from = 0;
		return;
	}
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {   // the guests on screen go with the picture
		if (access("/tmp/carbonian-debug-slide", F_OK) == 0 && top->docked) {
			fprintf(stderr, "slide_begin guest %s: enabled %d, in live %d\n", top->pane,
				top->frame_tree->node.enabled, top->frame_tree->node.parent == shell->live);
		}
		if (top->docked && top->frame_tree->node.enabled && top->frame_tree->node.parent == shell->live) {
			wlr_scene_node_reparent(&top->frame_tree->node, shell->leaving);
			top->leaving = true;
		}
	}
	wlr_scene_node_set_enabled(&shell->live->node, false);   // the picture covers until we know the way
	shell->slide_pending = true;
	shell->slide_deadline = now_ms() + 300;
	wl_event_source_timer_update(shell->slide_timer, 16);
}

// with tmux's answer: which window is on screen now, so which way to slide
void slide_follow(struct shell *shell, const struct dock_state *st) {
	if (!st->valid) return;
	int active = -1, count = 0, pos = 0;
	int seen[DOCK_MAX_PANES];
	for (int i = 0; i < st->npanes; i++) {
		if (st->panes[i].window_active) active = st->panes[i].window_index;
		bool dup = false;
		for (int j = 0; j < count; j++) dup |= seen[j] == st->panes[i].window_index;
		if (!dup) seen[count++] = st->panes[i].window_index;
	}
	for (int j = 0; j < count; j++) pos += seen[j] < active;
	int before = shell->window_index;
	shell->window_index = active;
	if (access("/tmp/carbonian-debug-slide", F_OK) == 0 && shell->slide_pending) {
		fprintf(stderr, "slide_follow: %d -> %d\n", before, active);
	}
	if (!shell->slide_pending) return;
	if (before < 0 || active < 0 || active == before) {
		slide_finish(shell);
		return;
	}
	shell->slide_pending = false;
	shell->slide_dir = active > before ? 1 : -1;
	// a guest whose pane went to the new window (a space of its own, or home) comes in with it,
	// once it has its new size: the slide waits for it (a little)
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (!top->leaving) continue;
		const struct dock_pane *pane = dock_pane_by_id(shell->dock, top->pane);
		if (pane == NULL || !pane->window_active) continue;
		// full screen has its size already: the whole screen, not its pane's
		uint32_t serial = top->fullscreen ? 0 : dock_resize(top, pane);
		if (serial == 0) {
			slide_arrive(top);
		} else {
			top->arriving = true;
			top->arrive_serial = serial;
			shell->slide_hold = true;
		}
	}
	int W = screen_box(shell).width;
	wlr_scene_node_set_position(&shell->live->node, shell->slide_dir * W, 0);   // off screen yet
	wlr_scene_node_set_enabled(&shell->live->node, true);
	status_hold(shell, st);
	(void)pos;   // the dots (draw_dots) are off: the status line shows the spaces already
	shell->dots_start = now_ms();
	shell->dots_until = shell->dots_start + SLIDE_MS + DOTS_AFTER_MS + 250;
	if (shell->slide_hold) {
		shell->slide_hold_until = now_ms() + 250;
		wl_event_source_timer_update(shell->slide_timer, 1);
	} else {
		slide_go(shell);
	}
}
