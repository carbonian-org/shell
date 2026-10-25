// The session lock (lock.c): ext-session-lock. The locker (carbonian-lock, swaylock in the palette) draws; the compositor keeps everything else out of sight and out of reach. The background covers every screen the moment the lock is asked for, before the locker's first frame; if the locker dies without unlocking, the session stays locked and a new locker is started. Moved verbatim out of carbonian-shell.c.
// 
// Owners (architecture.md S1 to S3): shell->lock_tree (the covering rects, created in lock_cover) and shell->lock with its wl_listeners (new_surface, unlock, destroy: added in new_lock, removed in lock_detach) belong to this module. main() adds the new_lock listener of the lock manager and removes it in its teardown (unlisten).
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

static void lock_cover(struct shell *shell) {
	if (shell->lock_tree == NULL) {
		shell->lock_tree = wlr_scene_tree_create(&shell->scene->tree);
		float bg[4];
		palette_rgba(PAL_BG, bg);
		struct output *out;
		wl_list_for_each(out, &shell->outputs, link) {
			struct wlr_box b = {0};
			wlr_output_layout_get_box(shell->output_layout, out->wlr_output, &b);
			if (wlr_box_empty(&b)) continue;
			struct wlr_scene_rect *r = wlr_scene_rect_create(shell->lock_tree, b.width, b.height, bg);
			wlr_scene_node_set_position(&r->node, b.x, b.y);
		}
	}
	wlr_scene_node_raise_to_top(&shell->lock_tree->node);
}

static void lock_focus(struct shell *shell, struct wlr_surface *surface) {
	struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(shell->seat);
	if (keyboard != NULL) {
		wlr_seat_keyboard_notify_enter(shell->seat, surface, keyboard->keycodes, keyboard->num_keycodes, &keyboard->modifiers);
	} else {
		wlr_seat_keyboard_notify_enter(shell->seat, surface, NULL, 0, NULL);
	}
}

static void lock_new_surface(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, lock_new_surface);
	struct wlr_session_lock_surface_v1 *ls = data;
	struct wlr_box b = {0};
	wlr_output_layout_get_box(shell->output_layout, ls->output, &b);
	struct wlr_scene_tree *t = wlr_scene_subsurface_tree_create(shell->lock_tree, ls->surface);
	if (t != NULL) wlr_scene_node_set_position(&t->node, b.x, b.y);
	wlr_session_lock_surface_v1_configure(ls, b.width, b.height);
	// the keyboard goes to the locker on the screen in use (the first one until then)
	struct wlr_surface *focused = shell->seat->keyboard_state.focused_surface;
	struct output *fs = focus_screen(shell);
	if (focused == NULL || wlr_session_lock_surface_v1_try_from_wlr_surface(focused) == NULL ||
			(fs != NULL && fs->wlr_output == ls->output)) {
		lock_focus(shell, ls->surface);
	}
}

static void lock_detach(struct shell *shell) {
	wl_list_remove(&shell->lock_new_surface.link);
	wl_list_remove(&shell->lock_unlock.link);
	wl_list_remove(&shell->lock_destroy.link);
	shell->lock = NULL;
}

static void lock_unlock(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, lock_unlock);
	(void)data;
	lock_detach(shell);
	shell->locked = false;
	if (shell->lock_tree != NULL) {
		wlr_scene_node_destroy(&shell->lock_tree->node);
		shell->lock_tree = NULL;
	}
	wlr_seat_keyboard_clear_focus(shell->seat);
	focus_toplevel(session_terminal(shell));
	process_cursor_motion(shell, (uint32_t)now_ms());
}

static void lock_destroy(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, lock_destroy);
	(void)data;
	lock_detach(shell);
	if (!shell->locked) return;
	// the locker died locked: still locked; another one, at most once a second
	wlr_log(WLR_ERROR, "the locker went away without unlocking: the session stays locked");
	wlr_seat_keyboard_clear_focus(shell->seat);
	if (now_ms() - shell->lock_respawned > 1000) {
		shell->lock_respawned = now_ms();
		spawn("exec carbonian-lock");
	}
}

void new_lock(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, new_lock);
	struct wlr_session_lock_v1 *lock = data;
	if (shell->lock != NULL || shell->greeter_mode) {   // one locker at a time
		wlr_session_lock_v1_destroy(lock);
		return;
	}
	shell->lock = lock;
	shell->locked = true;
	lock_cover(shell);
	wlr_seat_keyboard_clear_focus(shell->seat);
	wlr_seat_pointer_clear_focus(shell->seat);
	shell->lock_new_surface.notify = lock_new_surface;
	wl_signal_add(&lock->events.new_surface, &shell->lock_new_surface);
	shell->lock_unlock.notify = lock_unlock;
	wl_signal_add(&lock->events.unlock, &shell->lock_unlock);
	shell->lock_destroy.notify = lock_destroy;
	wl_signal_add(&lock->events.destroy, &shell->lock_destroy);
	wlr_session_lock_v1_send_locked(lock);
}
