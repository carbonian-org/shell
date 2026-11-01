// The overview's glue (overview_glue.c): the live previews drawn from tmux's capture-pane, opening and closing the overview, going to a space, reordering. The scene and the tiles are overview.c. Moved verbatim out of carbonian-shell.c.
// 
// Owners (architecture.md S1 to S3): shell->overview is created in main() and destroyed in its teardown; the preview text grids and the pictures it hands to overview_show are this module's: each picture it hands over is taken with its own lock by overview_show (overview.c) and released by overview.c, not here; overview_tick's timer is created in overview_open and removed in overview_close. The module adds no wl_listener.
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

static void overview_hidden(void *data);

// ---- the overview ----

// A space not on screen, live: tmux has its panes' text (capture-pane), the compositor draws it
// into a grid the window's size, small, with the docked guests' last frames where their panes are.
static struct text_grid *preview_grid(struct shell *shell, int space, bool fresh) {
	for (int i = 0; i < shell->npreviews; i++) {
		if (shell->previews[i].space != space) continue;
		if (fresh && shell->previews[i].grid) text_grid_clear(shell->previews[i].grid);
		return shell->previews[i].grid;
	}
	return NULL;
}

static void preview_draw(struct shell *shell, int k) {
	const struct dock_state *st = dock_get(shell->dock);
	struct text_grid *g = shell->previews[k].grid;
	if (shell->preview_font == NULL) shell->preview_font = text_font_create("JetBrains Mono", 9);
	int cw = text_font_cell_width(shell->preview_font), ch = text_font_cell_height(shell->preview_font);
	int w = g->cols * cw, h = g->rows * ch;
	pixman_image_t *img = pixman_image_create_bits(PIXMAN_a8r8g8b8, w, h, NULL, 0);
	const uint32_t *palette = pal.ansi;
	pixman_color_t bg = {
		.red = ((palette[0] >> 16) & 0xff) * 257, .green = ((palette[0] >> 8) & 0xff) * 257,
		.blue = (palette[0] & 0xff) * 257, .alpha = 0xffff,
	};
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, img, &bg, 1, &(pixman_rectangle16_t){0, 0, w, h});
	text_render(g, shell->preview_font, palette, img, 0, 0, 0, 0, g->rows - 1, g->cols - 1, 1);
	// the guests docked in its panes: their last frame, over the pane
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (!top->docked || top->console) continue;
		const struct dock_pane *p = dock_pane_by_id(shell->dock, top->pane);
		if (p == NULL || p->window_index != shell->previews[k].space) continue;
		struct wlr_texture *gt = wlr_surface_get_texture(top->xdg_toplevel->base->surface);
		int pw = p->width * cw, ph = p->height * ch;
		pixman_image_t *gs = gt == NULL ? NULL :
			gpu_thumb(shell, (int)gt->width, (int)gt->height, &(struct thumb_part){gt, 0, 0}, 1, pw, ph);
		if (gs != NULL) {
			pixman_image_composite32(PIXMAN_OP_SRC, gs, NULL, img, 0, 0, 0, 0, p->left * cw, p->top * ch, pw, ph);
			pixman_image_unref(gs);
			continue;
		}
		pixman_image_t *gi = texture_image(gt);
		if (gi == NULL) continue;
		pixman_transform_t t;
		pixman_transform_init_scale(&t, pixman_double_to_fixed((double)pixman_image_get_width(gi) / pw),
			pixman_double_to_fixed((double)pixman_image_get_height(gi) / ph));
		pixman_image_set_transform(gi, &t);
		pixman_image_set_filter(gi, PIXMAN_FILTER_GOOD, NULL, 0);
		pixman_image_composite32(PIXMAN_OP_SRC, gi, NULL, img, 0, 0, 0, 0, p->left * cw, p->top * ch, pw, ph);
		pixman_image_unref(gi);
	}
	(void)st;
	pixman_image_t *small = scaled_image(img, OVERVIEW_THUMB_W);
	overview_keep(shell->overview, shell->previews[k].space, image_buffer(small));
	pixman_image_unref(small);
	pixman_image_unref(img);
	overview_refresh(shell->overview);
}

static void preview_captured(void *data, const char *pane_id, const char *text) {
	struct shell *shell = data;
	if (shell->overview == NULL || !overview_is_open(shell->overview)) return;
	const struct dock_pane *p = dock_pane_by_id(shell->dock, pane_id);
	if (p == NULL) return;
	for (int k = 0; k < shell->npreviews; k++) {
		if (shell->previews[k].space != p->window_index) continue;
		struct text_grid *g = shell->previews[k].grid;
		int row = 0;
		for (const char *line = text; *line && row < p->height; row++) {
			const char *end = strchr(line, '\n');
			size_t len = end ? (size_t)(end - line) : strlen(line);
			text_grid_move(g, p->top + row, p->left);
			text_grid_style(g, TEXT_DEFAULT, TEXT_DEFAULT, false);
			text_grid_feed(g, line, len);
			line = end ? end + 1 : line + len;
		}
		if (--shell->previews[k].waiting <= 0) preview_draw(shell, k);
		return;
	}
}

// ask tmux for the text of every pane of every space not on screen; the current one is a
// picture of the screen itself
static void previews_ask(struct shell *shell) {
	const struct dock_state *st = dock_get(shell->dock);
	if (!st->valid) return;
	for (int i = 0; i < st->npanes; i++) {
		const struct dock_pane *p = &st->panes[i];
		if (p->window_active || p->floating) continue;
		int k = -1;
		for (int j = 0; j < shell->npreviews; j++) {
			if (shell->previews[j].space == p->window_index) k = j;
		}
		if (k < 0) {
			if (shell->npreviews == 16) continue;
			k = shell->npreviews++;
			shell->previews[k].space = p->window_index;
			shell->previews[k].grid = NULL;
		}
		struct text_grid *g = shell->previews[k].grid;
		if (g == NULL || g->cols != st->cols || g->rows != st->win_rows) {
			if (g) text_grid_destroy(g);
			shell->previews[k].grid = text_grid_create(st->cols, st->win_rows);
		}
		shell->previews[k].waiting = 0;
	}
	for (int k = 0; k < shell->npreviews; k++) {
		if (shell->previews[k].grid) text_grid_clear(shell->previews[k].grid);
	}
	for (int i = 0; i < st->npanes; i++) {
		const struct dock_pane *p = &st->panes[i];
		if (p->window_active || p->floating) continue;
		for (int k = 0; k < shell->npreviews; k++) {
			if (shell->previews[k].space == p->window_index) {
				shell->previews[k].waiting++;
				dock_capture(shell->dock, p->id);
			}
		}
	}
	(void)preview_grid;
}

static int overview_tick(void *data) {
	struct shell *shell = data;
	if (shell->overview == NULL || !overview_is_open(shell->overview)) return 0;
	const struct dock_state *st = dock_get(shell->dock);
	int active = -1;
	for (int i = 0; i < st->npanes; i++) {
		if (st->panes[i].window_active) active = st->panes[i].window_index;
	}
	if (active >= 0) overview_keep(shell->overview, active, space_picture(shell));
	previews_ask(shell);
	overview_refresh(shell->overview);
	wl_event_source_timer_update(shell->overview_timer, 1000);
	return 0;
}

void overview_open(struct shell *shell) {
	if (shell->dock == NULL || shell->greeter != NULL || shell->slide_pending || shell->slide_start) return;
	if (shell->overview == NULL) {
		shell->overview = overview_create(wl_display_get_event_loop(shell->display), shell->above, shell->frame_font);
	}
	overview_on_hidden(shell->overview, overview_hidden, shell);
	shell->ov_press = -1;
	shell->ov_drag = false;
	if (shell->drawer.open) sheet_set(&shell->drawer, false);
	if (shell->widgets.open) sheet_set(&shell->widgets, false);
	if (shell->quick.open) sheet_set(&shell->quick, false);
	if (shell->launcher.open) sheet_set(&shell->launcher, false);
	if (shell->hotspot.open) sheet_set(&shell->hotspot, false);
	if (shell->monitor.open) sheet_set(&shell->monitor, false);
	const struct dock_state *st = dock_get(shell->dock);
	int spaces[DOCK_MAX_PANES], n = 0, active = -1;
	for (int i = 0; i < st->npanes; i++) {
		int w = st->panes[i].window_index;
		bool seen = false;
		for (int j = 0; j < n; j++) seen |= spaces[j] == w;
		if (!seen) spaces[n++] = w;
		if (st->panes[i].window_active) active = w;
	}
	for (int i = 1; i < n; i++) {   // in order, as the dots show them
		for (int j = i; j > 0 && spaces[j - 1] > spaces[j]; j--) {
			int t = spaces[j];
			spaces[j] = spaces[j - 1];
			spaces[j - 1] = t;
		}
	}
	if (active >= 0) overview_keep(shell->overview, active, space_picture(shell));
	struct wlr_buffer *widgets = shell->widgets_picture;
	wlr_seat_pointer_clear_focus(shell->seat);
	overview_set_widgets(shell->overview, widgets_enabled(false));
	overview_show(shell->overview, screen_box(shell), spaces, n, active, widgets, shell->hotspot_picture, shell->monitor_picture);
	struct overview_item items[DOCK_MAX_PANES];
	int ni = 0;
	for (int i = 0; i < st->npanes && ni < DOCK_MAX_PANES; i++) {
		const struct dock_pane *p = &st->panes[i];
		struct overview_item *it = &items[ni++];
		it->space = p->window_index;
		snprintf(it->pane, sizeof it->pane, "%s", p->id);
		snprintf(it->command, sizeof it->command, "%s", p->command);
		snprintf(it->title, sizeof it->title, "%s", p->title);
		snprintf(it->window_name, sizeof it->window_name, "%s", p->window_name);
	}
	overview_items(shell->overview, items, ni);
	if (shell->overview_timer == NULL) {
		shell->overview_timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), overview_tick, shell);
		dock_on_capture(shell->dock, preview_captured);
	}
	previews_ask(shell);
	wl_event_source_timer_update(shell->overview_timer, 1000);
}

void overview_close(struct shell *shell) {
	if (shell->overview == NULL || !overview_is_open(shell->overview)) return;
	overview_hide(shell->overview);
	struct toplevel *term = terminal_toplevel(shell);
	if (term != NULL) focus_toplevel(term);
	if (shell->dock) dock_refresh(shell->dock);   // the keyboard follows tmux again
}

// the overview has faded out: the pointer is over the space again (a click there, unmoved, is
// the client's; while it faded it was over the overview)
static void overview_hidden(void *data) {
	struct shell *shell = data;
	process_cursor_motion(shell, (uint32_t)now_ms());
}

// go where the overview says: a space, or a panel (the widgets, the hot spot, the monitor)
void overview_go(struct shell *shell, int choice) {
	const struct overview_item *found = overview_searching(shell->overview) ? overview_found(shell->overview) : NULL;
	if (found != NULL && choice == found->space) {   // a program found by name: its space, its pane
		char target[16], pane[16];
		snprintf(target, sizeof target, ":%d", found->space);
		snprintf(pane, sizeof pane, "%s", found->pane);
		overview_close(shell);
		dock_command(shell->dock, "select-window", "-t", target, ";", "select-pane", "-t", pane, NULL);
		return;
	}
	overview_close(shell);
	if (choice == OVERVIEW_WIDGETS) {
		sheet_set(&shell->widgets, true);
	} else if (choice == OVERVIEW_HOTSPOT) {
		sheet_set(&shell->hotspot, true);
	} else if (choice == OVERVIEW_MONITOR) {
		sheet_set(&shell->monitor, true);
	} else if (choice >= 0) {
		char target[16];
		snprintf(target, sizeof target, ":%d", choice);
		dock_command(shell->dock, "select-window", "-t", target, NULL);
	}
}

// the chosen space trades places with its neighbour, in tmux too
void overview_reorder(struct shell *shell, int dx) {
	int sw = overview_swap(shell->overview, dx);
	if (sw < 0) return;
	char a[16], b[16];
	snprintf(a, sizeof a, ":%d", sw / 1000);
	snprintf(b, sizeof b, ":%d", sw % 1000);
	dock_command(shell->dock, "swap-window", "-d", "-s", a, "-t", b, NULL);
}

bool overview_up(struct shell *shell) {
	return shell->overview != NULL && overview_is_open(shell->overview);
}
