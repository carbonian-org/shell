// Screen capture (capture.c): the Print key's area picker, wlr-screencopy sessions and ext-image-copy-capture. Moved verbatim out of carbonian-shell.c.
// 
// Owners (architecture.md S1 to S3): see each section below; the module adds its own timers, scene nodes and buffers as they were, and does not change who frees what.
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

// ---- the Print key: the screen dims, the pointer drags an area (a click: the whole screen it is on;
// Enter: the screen in use; Escape: nothing), then carbonian-shot takes it once a frame without the
// dimming is on screen ----

void shot_place(struct shell *shell) {
	struct wlr_box all = {0};
	wlr_output_layout_get_box(shell->output_layout, NULL, &all);
	struct wlr_box sel = {0};
	if (shell->shot_dragging) {
		double x0 = fmin(shell->shot_x0, ptr_x(shell)), y0 = fmin(shell->shot_y0, ptr_y(shell));
		sel.x = (int)x0;
		sel.y = (int)y0;
		sel.width = (int)fabs(ptr_x(shell) - shell->shot_x0);
		sel.height = (int)fabs(ptr_y(shell) - shell->shot_y0);
	}
	// four dim bands around the area (all of it dim before the drag)
	struct { int x, y, w, h; } band[4] = {
		{all.x, all.y, all.width, sel.width ? sel.y - all.y : all.height},
		{all.x, sel.y + sel.height, all.width, sel.width ? all.y + all.height - sel.y - sel.height : 0},
		{all.x, sel.y, sel.width ? sel.x - all.x : 0, sel.height},
		{sel.x + sel.width, sel.y, sel.width ? all.x + all.width - sel.x - sel.width : 0, sel.height},
	};
	for (int i = 0; i < 4; i++) {
		wlr_scene_rect_set_size(shell->shot_dim[i], band[i].w > 0 ? band[i].w : 0, band[i].h > 0 ? band[i].h : 0);
		wlr_scene_node_set_position(&shell->shot_dim[i]->node, band[i].x, band[i].y);
	}
	struct { int x, y, w, h; } edge[4] = {
		{sel.x - 2, sel.y - 2, sel.width + 4, 2}, {sel.x - 2, sel.y + sel.height, sel.width + 4, 2},
		{sel.x - 2, sel.y, 2, sel.height}, {sel.x + sel.width, sel.y, 2, sel.height},
	};
	for (int i = 0; i < 4; i++) {
		wlr_scene_node_set_enabled(&shell->shot_edge[i]->node, sel.width > 0);
		wlr_scene_rect_set_size(shell->shot_edge[i], edge[i].w, edge[i].h);
		wlr_scene_node_set_position(&shell->shot_edge[i]->node, edge[i].x, edge[i].y);
	}
}

void shot_begin(struct shell *shell) {
	if (shell->shot_selecting || shell->locked || shell->greeter_mode || shell->greeter != NULL) return;
	shell->shot_selecting = true;
	shell->shot_dragging = false;
	shell->shot_tree = wlr_scene_tree_create(&shell->scene->tree);
	float dim[4] = {0, 0, 0, 0.45f}, accent[4];
	palette_rgba(PAL_ACCENT, accent);
	for (int i = 0; i < 4; i++) {
		shell->shot_dim[i] = wlr_scene_rect_create(shell->shot_tree, 0, 0, dim);
		shell->shot_edge[i] = wlr_scene_rect_create(shell->shot_tree, 0, 0, accent);
	}
	shot_place(shell);
	wlr_seat_pointer_clear_focus(shell->seat);
	wlr_cursor_set_xcursor(shell->cursor, shell->cursor_mgr, "crosshair");
	shell->cursor_ours = true;
	shell->our_cursor = "crosshair";
}

static int shot_go(void *data) {
	struct shell *shell = data;
	if (shell->shot_cmd[0]) spawn(shell->shot_cmd);
	shell->shot_cmd[0] = 0;
	return 0;
}

void shot_end(struct shell *shell, const struct wlr_box *box) {
	if (!shell->shot_selecting) return;
	shell->shot_selecting = false;
	shell->shot_dragging = false;
	wlr_scene_node_destroy(&shell->shot_tree->node);
	shell->shot_tree = NULL;
	shell->cursor_ours = false;
	if (box == NULL || box->width < 1 || box->height < 1) return;
	snprintf(shell->shot_cmd, sizeof shell->shot_cmd, "exec carbonian-shot %d %d %d %d", box->x, box->y, box->width, box->height);
	// a frame without the dimming first: the picture is taken from the screen
	if (shell->shot_timer == NULL) shell->shot_timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), shot_go, shell);
	wl_event_source_timer_update(shell->shot_timer, 120);
}

void shot_screen_at(struct shell *shell, struct output *o) {
	struct wlr_box b = output_box(shell, o);
	shot_end(shell, &b);
}

// ---- the screen shared or recorded: a client asking wlr-screencopy for frame after frame (a
// portal's screencast, a recorder), not a single picture (grim) ----
// The timer looks every 200 ms only while someone asks or the screen counts as shared; otherwise it
// sleeps (it woke the compositor 5 times a second at idle) and share_kick wakes it: a screencopy
// copy always asks the screen for a frame (output_frame sees it waiting), an ext capture opens a session.

void share_kick(struct shell *shell) {
	if (shell->share_timer == NULL || shell->share_armed) return;
	shell->share_armed = true;
	wl_event_source_timer_update(shell->share_timer, 200);
}

int share_poll(void *data) {
	struct shell *shell = data;
	shell->share_armed = false;
	long now = now_ms();
	bool asking = shell->ext_captures > 0 || (shell->screencopy != NULL && !wl_list_empty(&shell->screencopy->frames));
	if (asking) {
		shell->share_streak++;
		shell->share_seen = now;
	} else {
		shell->share_streak = 0;
	}
	bool sharing = shell->sharing ? now - shell->share_seen < 2500 : shell->share_streak >= 4;
	if (sharing != shell->sharing) {
		shell->sharing = sharing;
		char cmd[160];
		snprintf(cmd, sizeof cmd, "tmux set-option -g @carbonian-sharing %d 2>/dev/null; tmux refresh-client -S 2>/dev/null", sharing ? 1 : 0);
		spawn(cmd);
	}
	if (asking || sharing) share_kick(shell);   // nobody: asleep until share_kick
	return 0;
}

// ---- ext-image-copy-capture: a session open is a screen being captured ----
struct capture_watch {
	struct shell *shell;
	struct wl_listener destroy;
	bool own;   // carbonian-screend, the shell's own program for a phone or tablet used as a screen: not a screen shared with somebody
};

// the client's program name, from /proc (the credentials of its socket)
static bool client_is(struct wl_client *client, const char *comm) {
	pid_t pid = 0;
	wl_client_get_credentials(client, &pid, NULL, NULL);
	// /proc/PID/comm is cut at 15 characters ("carbonian-screen" for carbonian-screend): the executable's name is read instead
	char path[64], exe[256] = "";
	snprintf(path, sizeof path, "/proc/%d/exe", (int)pid);
	ssize_t n = pid > 0 ? readlink(path, exe, sizeof exe - 1) : -1;
	if (n <= 0) return false;
	exe[n] = 0;
	const char *base = strrchr(exe, '/');
	return strcmp(base ? base + 1 : exe, comm) == 0;
}

static void capture_gone(struct wl_listener *listener, void *data) {
	struct capture_watch *w = wl_container_of(listener, w, destroy);
	(void)data;
	if (!w->own) w->shell->ext_captures--;
	wl_list_remove(&w->destroy.link);
	free(w);
}

void new_capture(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, new_capture);
	struct wlr_ext_image_copy_capture_session_v1 *session = data;
	struct capture_watch *w = calloc(1, sizeof *w);
	if (w == NULL) return;
	w->shell = shell;
	w->destroy.notify = capture_gone;
	wl_signal_add(&session->events.destroy, &w->destroy);
	w->own = client_is(wl_resource_get_client(session->resource), "carbonian-screend");
	if (w->own) return;   // the daemon of the extra screens captures their virtual outputs all the time: no "sharing" indicator for it
	shell->ext_captures++;
	share_kick(shell);
}
