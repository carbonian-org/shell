// The sheets (sheets.c): the drawer, widgets, quick settings, launcher, hot spot and monitor, the terminals that slide in over the session, and the widgets' grip. Moved verbatim out of carbonian-shell.c.
// 
// Owners (architecture.md S1 to S3): each struct sheet is in struct shell; the module owns its timer (created in sheet_init, kept for the life of the shell), the lilac edge rects and the hot spot's dim and shadow rects (children of the panel's frame tree or of shell->above, destroyed with the tree or in sheet_gone), and the widgets strip and grip. It creates no wl_listener of its own.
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
#include "xr.h"
#include "keyhints.h"
#include "pens.h"
#include "rules.h"
#include "style.h"
#include "toasts.h"
#include "bell.h"
#include "capture.h"
#include "gestures.h"
#include "sheets.h"

// ---- the sheets: the drawer (from the right) and the widgets (from the top) ----
//
// Each is a terminal on tmux's session of its name, built by its script from its .conf (one pane
// per slot). The drawer: Super+N, a click on the clock, a three-finger tap (tmux runs
// "carbonian-drawer toggle", a SIGUSR2); it covers the right edge down to the status line. The
// widgets: Super+W, three fingers down (following them), "carbonian-widgets toggle" (SIGUSR1);
// they cover the space down to the status line. A click outside closes a sheet; three fingers
// up close the widgets. One sheet at a time. They stay running when closed.

#define SHEET_MS 280

static int drawer_width_percent(void) {
	char path[512];
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && *xdg) snprintf(path, sizeof path, "%s/carbonian/drawer.conf", xdg);
	else snprintf(path, sizeof path, "%s/.config/carbonian/drawer.conf", home ? home : "");
	FILE *f = fopen(path, "r");
	if (f == NULL) f = fopen("/etc/carbonian/drawer.conf", "r");
	int pct = 31;
	if (f != NULL) {
		char line[256];
		while (fgets(line, sizeof line, f)) {
			int v;
			if (sscanf(line, " width %d", &v) == 1 && v >= 10 && v <= 90) pct = v;
		}
		fclose(f);
	}
	return pct;
}

// widgets.conf (/etc/carbonian, then the user's, which wins): "enabled no" turns the widgets panel off. It is
// never started, nothing opens it (keys, gesture, hot zone, carbonian-ctl, the signal) and the overview leaves
// its tile out: its programs cost nothing (a Pi 2 saves some 30 MB). Read once; again on "carbonian-ctl
// widgets reload". The slot lines (name height command) are carbonian-widgets' and are not read here.
bool widgets_enabled(bool reload) {
	static int on = -1;
	if (on >= 0 && !reload) return on;
	on = 1;
	char user[512] = "";
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && *xdg) snprintf(user, sizeof user, "%s/carbonian/widgets.conf", xdg);
	else if (home) snprintf(user, sizeof user, "%s/.config/carbonian/widgets.conf", home);
	const char *files[] = {"/etc/carbonian/widgets.conf", user};
	for (int i = 0; i < 2; i++) {
		FILE *f = files[i][0] ? fopen(files[i], "r") : NULL;
		if (f == NULL) continue;
		char line[256], key[64], val[32], more[8];
		while (fgets(line, sizeof line, f)) {
			// "enabled no" (or enabled=no); a slot line has a third word and is not this
			for (char *e = line; *e; e++) if (*e == '=') *e = ' ';
			if (line[0] == '#' || sscanf(line, "%63s %31s %7s", key, val, more) != 2 || strcmp(key, "enabled") != 0) continue;
			if (strcmp(val, "no") == 0 || strcmp(val, "off") == 0) on = 0;
			else if (strcmp(val, "yes") == 0 || strcmp(val, "on") == 0) on = 1;   // anything else: ignored
		}
		fclose(f);
	}
	return on;
}

// where the status line is for the screen a panel opens on. The main screen's is tmux's (status_row); another screen (a second monitor, a phone used as
// a screen) has a terminal of its own with its status line along the bottom: the main screen's row must never be used for it, or the panel is placed from
// two screens at once (its x from one, its y from the other: it opens at their junction)
static bool panel_on_main(struct shell *shell) {
	return shell->panel_screen == NULL || shell->panel_screen == shell->primary;
}

static bool panel_status_row(struct shell *shell, const struct dock_state *st, int *y) {
	if (st == NULL) return false;
	if (panel_on_main(shell)) return status_row(shell, st, y);
	if (st->cell_h <= 0) return false;
	struct wlr_box sc = output_box(shell, shell->panel_screen);
	*y = sc.y + sc.height - (int)ceil(st->cell_h);
	return true;
}

// where it sits when open: down to tmux's status line (or from under it, when it is on top);
// the drawer at the right edge, the widgets across
static struct wlr_box sheet_box(struct sheet *sheet) {
	struct shell *shell = sheet->shell;
	struct wlr_box screen = output_box(shell, shell->panel_screen), b = screen;
	if (sheet->edge == 'c') {   // 72 x 18 cells, in the middle, a little above it
		const struct dock_state *st = shell->dock ? dock_get(shell->dock) : NULL;
		double cw = st && st->cell_w > 0 ? st->cell_w : 10, ch = st && st->cell_h > 0 ? st->cell_h : 22;
		b.width = (int)ceil(72 * cw);
		b.height = (int)ceil(18 * ch);
		b.x = screen.x + (screen.width - b.width) / 2;
		b.y = screen.y + (screen.height - b.height) * 2 / 5;
		return b;
	}
	if (sheet->edge == 'q') {   // 64 x 32 cells (the panel's size), over the status line's right end
		const struct dock_state *st = shell->dock ? dock_get(shell->dock) : NULL;
		double cw = st && st->cell_w > 0 ? st->cell_w : 10, ch = st && st->cell_h > 0 ? st->cell_h : 22;
		b.width = (int)ceil(64 * cw);
		b.height = (int)ceil(32 * ch);
		int y = screen.y + screen.height - ch;
		if (st != NULL) panel_status_row(shell, st, &y);
		b.x = screen.x + screen.width - b.width - 2 * cw;
		b.y = y - b.height - ch / 2;
		if (st != NULL && st->status_top && panel_on_main(shell)) b.y = y + ch + ch / 2;
		return b;
	}
	if (sheet->edge == 'h') {   // the hot spot: 80% of the screen, in the middle
		int pct = sheet->shell->hotspot_size_pct > 0 ? sheet->shell->hotspot_size_pct : 80;   // hotspot.conf "size"
		b.width = screen.width * pct / 100;
		b.height = screen.height * pct / 100;
		b.x = screen.x + (screen.width - b.width) / 2;
		b.y = screen.y + (screen.height - b.height) / 2;
		return b;
	}
	if (sheet->edge == 'r') {
		b.width = screen.width * drawer_width_percent() / 100;
		b.x = screen.x + screen.width - b.width;
	}
	// the widgets come down over the whole screen, the status line too (as on the Mac): no strips
	// of different sizes above and below them, whichever side the status line is on
	if (sheet->edge == 't') {
		b.height -= GRIP_STRIP;   // the strip under it holds the grip, so the pill covers none of its content
		return b;
	}
	int y;
	const struct dock_state *st = shell->dock ? dock_get(shell->dock) : NULL;
	if (st != NULL && panel_status_row(shell, st, &y)) {
		if (st->status_top && panel_on_main(shell)) {
			b.y = y + st->cell_h;
			b.height = screen.y + screen.height - b.y;
		} else {
			b.height = y - screen.y;
		}
	}
	return b;
}

// the accent line around a panel, at an opacity (the panel's own, as it fades)
static void sheet_edges_alpha(struct sheet *sheet, float o) {
	float c[4];
	palette_rgba(PAL_ACCENT, c);
	for (int i = 0; i < 4; i++) c[i] *= o;   // premultiplied
	for (int i = 0; i < sheet->nedges; i++) wlr_scene_rect_set_color(sheet->edges[i], c);
	if (sheet->edge != 'h') return;
	// the hot spot also dims what is under it and casts a shadow, both fading in with it
	static const float shadow_a[3] = {0.18f, 0.10f, 0.05f};
	float d[4] = {0, 0, 0, 0.38f * o};
	if (sheet->dim != NULL) wlr_scene_rect_set_color(sheet->dim, d);
	for (int i = 0; i < 3; i++) {
		float sh[4] = {0, 0, 0, shadow_a[i] * o};
		if (sheet->shadow[i] != NULL) wlr_scene_rect_set_color(sheet->shadow[i], sh);
	}
}

// the hot spot's dimmed screen: one rect over the whole screen in use, just under the panel
static void sheet_dim_fit(struct sheet *sheet) {
	if (sheet->edge != 'h') return;
	struct wlr_box sc = output_box(sheet->shell, sheet->shell->panel_screen);
	if (sheet->dim == NULL) {
		float none[4] = {0, 0, 0, 0};
		sheet->dim = wlr_scene_rect_create(sheet->shell->above, sc.width, sc.height, none);
		if (sheet->dim == NULL) return;
		if (!sheet->open) wlr_scene_node_set_enabled(&sheet->dim->node, false);
	}
	wlr_scene_rect_set_size(sheet->dim, sc.width, sc.height);
	wlr_scene_node_set_position(&sheet->dim->node, sc.x, sc.y);
}

// the widgets' strip and grip (see grip_hit): children of the panel's tree, so they slide with it; the
// colours again at each placement (a palette may have changed)
static void sheet_grip(struct sheet *sheet) {
	struct shell *shell = sheet->shell;
	if (sheet != &shell->widgets || sheet->top == NULL) return;
	if (shell->widgets_strip == NULL) {
		float none[4] = {0, 0, 0, 0};
		shell->widgets_strip = wlr_scene_rect_create(sheet->top->frame_tree, 1, GRIP_STRIP, none);
		shell->widgets_grip = wlr_scene_rect_create(sheet->top->frame_tree, GRIP_W, GRIP_H, none);
		if (shell->widgets_strip == NULL || shell->widgets_grip == NULL) return;
	}
	struct wlr_box b = sheet_box(sheet);
	float c[4];
	palette_rgba(PAL_BG, c);
	wlr_scene_rect_set_color(shell->widgets_strip, c);
	wlr_scene_rect_set_size(shell->widgets_strip, b.width, GRIP_STRIP);
	wlr_scene_node_set_position(&shell->widgets_strip->node, 0, b.height);
	palette_rgba(PAL_ACCENT, c);
	for (int i = 0; i < 4; i++) c[i] *= 0.85f;   // premultiplied
	wlr_scene_rect_set_color(shell->widgets_grip, c);
	wlr_scene_node_set_position(&shell->widgets_grip->node, (b.width - GRIP_W) / 2, b.height + (GRIP_STRIP - GRIP_H) / 2);
}

static void sheet_place(struct sheet *sheet, float out) {   // out: 0 open, 1 off screen
	if (sheet->top == NULL) return;
	sheet_grip(sheet);
	struct wlr_box b = sheet_box(sheet);
	int x = b.x, y = b.y;
	if (sheet->edge == 'q' || sheet->edge == 'c' || sheet->edge == 'h' || anim_reduced) {   // it rises a little as it fades in
		float o = 1 - out;
		wlr_scene_node_for_each_buffer(&sheet->top->frame_tree->node, set_buffer_opacity, &o);
		sheet_edges_alpha(sheet, o);
		wlr_scene_node_set_position(&sheet->top->frame_tree->node, x, y + (anim_reduced ? 0 : (int)lroundf(out * 24)));
		return;
	}
	float whole = 1;   // after a reduced fade: whole again
	wlr_scene_node_for_each_buffer(&sheet->top->frame_tree->node, set_buffer_opacity, &whole);
	sheet_edges_alpha(sheet, 1);
	if (sheet->edge == 'r') x += (int)lroundf(out * (b.width + 2));
	else y -= (int)lroundf(out * (b.y - output_box(sheet->shell, sheet->shell->panel_screen).y + b.height + 2));
	wlr_scene_node_set_position(&sheet->top->frame_tree->node, x, y);
}

static float sheet_out(struct sheet *sheet) {   // how far out it is now (0..1)
	if (sheet->held >= 0) return sheet->held;
	if (!sheet->start) return sheet->open ? 0 : 1;
	float t = anim_t(now_ms() - sheet->start, SHEET_MS);
	if (t > 1) t = 1;
	float to = sheet->open ? 0 : 1;
	return sheet->from + (to - sheet->from) * ease_in_out(t);
}

int sheet_tick(void *data) {
	struct sheet *sheet = data;
	if (sheet->top == NULL || !sheet->start) return 0;
	sheet_place(sheet, sheet_out(sheet));
	if (anim_t(now_ms() - sheet->start, SHEET_MS) < 1) {
		wl_event_source_timer_update(sheet->timer, 16);
	} else {
		sheet->start = 0;
		if (!sheet->open) {
			wlr_scene_node_set_enabled(&sheet->top->frame_tree->node, false);
			if (sheet->dim != NULL) wlr_scene_node_set_enabled(&sheet->dim->node, false);
			toplevel_suspend(sheet->top, true);   // wholly off screen: its terminal stops drawing
			process_cursor_motion(sheet->shell, (uint32_t)now_ms());   // over what it uncovered
		}
	}
	return 0;
}

static bool toplevel_alive(struct shell *shell, struct toplevel *want) {
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (top == want) return true;
	}
	return false;
}

// the sheets, all of them (one shows at a time)
static struct sheet *sheet_n(struct shell *shell, int i) {
	return i == 0 ? &shell->drawer : i == 1 ? &shell->widgets : i == 2 ? &shell->quick :
		i == 3 ? &shell->launcher : i == 4 ? &shell->hotspot : i == 5 ? &shell->monitor : NULL;
}

static void sheets_close_others(struct sheet *sheet) {
	for (int i = 0; sheet_n(sheet->shell, i); i++) {
		struct sheet *o = sheet_n(sheet->shell, i);
		if (o != sheet && o->open) sheet_set(o, false);
	}
}

// slide from where it is now (the fingers may have it part way)
static void sheet_slide(struct sheet *sheet, float from) {
	if (sheet->top == NULL) return;
	sheet->from = from;
	sheet->start = now_ms();
	wl_event_source_timer_update(sheet->timer, 1);
}

void sheet_set(struct sheet *sheet, bool open) {
	struct shell *shell = sheet->shell;
	if (open && sheet == &shell->widgets && !widgets_enabled(false)) return;   // widgets.conf: enabled no
	if (open && !sheet->open) {
		// the screen in use: a panel opened from another panel stays on that panel's screen
		bool from_panel = false;
		struct wlr_surface *focused = shell->seat->keyboard_state.focused_surface;
		struct toplevel *t;
		wl_list_for_each(t, &shell->toplevels, link) {
			if (t->sheet && t->xdg_toplevel->base->surface == focused) from_panel = true;
		}
		if (!from_panel) {
			shell->panel_screen = focus_screen(shell);
		}
		// its size for the screen it opens on, as that screen is now (another screen, another
		// scale: the terminal's cells changed)
		sheet_resize(sheet);
	}
	if (shell->greeter != NULL || shell->dock == NULL) return;
	if (open == sheet->open && sheet->held < 0) return;
	float from = sheet_out(sheet);
	sheet->held = -1;
	sheet->open = open;
	if (open) {
		sheets_close_others(sheet);   // one at a time
		struct toplevel *cur = wl_list_empty(&shell->toplevels) ? NULL :
			wl_container_of(shell->toplevels.next, cur, link);
		sheet->back = cur != NULL && !cur->sheet ? cur : NULL;
		if (sheet->top == NULL) {   // the first time: start it; it slides in once it maps
			if (sheet->pid == 0) sheet->pid = spawn(sheet->command);
			return;
		}
		toplevel_suspend(sheet->top, false);   // before it shows: it draws what changed while hidden
		wlr_scene_node_set_enabled(&sheet->top->frame_tree->node, true);
		if (sheet->dim != NULL) {   // the hot spot's dimmed screen, just under it
			wlr_scene_node_set_enabled(&sheet->dim->node, true);
			wlr_scene_node_raise_to_top(&sheet->dim->node);
		}
		wlr_scene_node_raise_to_top(&sheet->top->frame_tree->node);
		focus_toplevel(sheet->top);
	} else if (sheet->top != NULL) {
		struct wlr_buffer **slot = sheet == &shell->widgets ? &shell->widgets_picture :
			sheet == &shell->hotspot ? &shell->hotspot_picture : sheet == &shell->monitor ? &shell->monitor_picture : NULL;
		if (slot != NULL) {   // the overview shows the widgets, the hot spot and the monitor as they were
			struct wlr_texture *tex = wlr_surface_get_texture(sheet->top->xdg_toplevel->base->surface);
			struct wlr_buffer *small = tex == NULL || tex->width == 0 ? NULL :
				gpu_small(shell, (int)tex->width, (int)tex->height, &(struct thumb_part){tex, 0, 0}, 1,
					OVERVIEW_THUMB_W, OVERVIEW_THUMB_W * (int)tex->height / (int)tex->width);
			if (small == NULL) {   // no GPU picture: copied (slow)
				pixman_image_t *full = texture_image(tex), *scaled = full ? scaled_image(full, OVERVIEW_THUMB_W) : NULL;
				if (scaled) small = image_buffer(scaled);
				if (full) pixman_image_unref(full);
				if (scaled) pixman_image_unref(scaled);
			}
			if (small != NULL) {
				if (*slot) wlr_buffer_unlock(*slot);
				*slot = small;
			}
		}
		struct toplevel *back = sheet->back;
		if (back == NULL || !toplevel_alive(shell, back) || back->console || back->minimized) back = terminal_toplevel(shell);
		focus_toplevel(back);
		if (shell->dock) dock_refresh(shell->dock);   // the keyboard follows tmux again
	}
	sheet_slide(sheet, from);
}

struct sheet *sheet_of_pid(struct shell *shell, pid_t pid) {
	if (shell->drawer.pid != 0 && pid == shell->drawer.pid) return &shell->drawer;
	if (shell->widgets.pid != 0 && pid == shell->widgets.pid) return &shell->widgets;
	if (shell->quick.pid != 0 && pid == shell->quick.pid) return &shell->quick;
	if (shell->launcher.pid != 0 && pid == shell->launcher.pid) return &shell->launcher;
	if (shell->hotspot.pid != 0 && pid == shell->hotspot.pid) return &shell->hotspot;
	if (shell->monitor.pid != 0 && pid == shell->monitor.pid) return &shell->monitor;
	return NULL;
}

// its terminal's first commit: the sheet's size, off screen; a lilac line on its inner edge
// a panel's size again (the screen or its scale changed): the terminal, and the line around it
void sheet_resize(struct sheet *sheet) {
	if (sheet->top == NULL) return;
	struct wlr_box b = sheet_box(sheet);
	wlr_xdg_toplevel_set_size(sheet->top->xdg_toplevel, b.width, b.height);
	if (sheet->nedges == 4) {
		int bw = sheet->bw > 0 ? sheet->bw : 2;
		wlr_scene_rect_set_size(sheet->edges[0], b.width + 2 * bw, bw);
		wlr_scene_rect_set_size(sheet->edges[1], b.width + 2 * bw, bw);
		wlr_scene_rect_set_size(sheet->edges[2], bw, b.height);
		wlr_scene_rect_set_size(sheet->edges[3], bw, b.height);
		wlr_scene_node_set_position(&sheet->edges[0]->node, -bw, -bw);
		wlr_scene_node_set_position(&sheet->edges[1]->node, -bw, b.height);
		wlr_scene_node_set_position(&sheet->edges[2]->node, -bw, 0);
		wlr_scene_node_set_position(&sheet->edges[3]->node, b.width, 0);
		if (sheet->edge == 'h') {
			static const int grow[3] = {8, 18, 30};
			for (int i = 0; i < 3; i++) {
				if (sheet->shadow[i] == NULL) continue;
				wlr_scene_rect_set_size(sheet->shadow[i], b.width + 2 * (bw + grow[i]), b.height + 2 * (bw + grow[i]));
				wlr_scene_node_set_position(&sheet->shadow[i]->node, -bw - grow[i], -bw - grow[i] + 8);
			}
			sheet_dim_fit(sheet);
		}
	}
	sheet_place(sheet, sheet_out(sheet));
}

void sheet_configure(struct sheet *sheet, struct toplevel *toplevel) {
	struct shell *shell = sheet->shell;
	toplevel->sheet = sheet;
	toplevel->floating = false;
	sheet->top = toplevel;
	wlr_scene_node_reparent(&toplevel->frame_tree->node, shell->above);
	struct wlr_box b = sheet_box(sheet);
	wlr_xdg_toplevel_set_tiled(toplevel->xdg_toplevel, WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT);
	wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, b.width, b.height);
	float lilac[4];
	palette_rgba(PAL_ACCENT, lilac);
	if (sheet->edge == 'q' || sheet->edge == 'c' || sheet->edge == 'h') {
		int bw = sheet->edge == 'h' ? 4 : 2;   // the hot spot's edge is thicker
		sheet->bw = bw;
		struct wlr_scene_rect *e[4] = {
			wlr_scene_rect_create(toplevel->frame_tree, b.width + 2 * bw, bw, lilac),
			wlr_scene_rect_create(toplevel->frame_tree, b.width + 2 * bw, bw, lilac),
			wlr_scene_rect_create(toplevel->frame_tree, bw, b.height, lilac),
			wlr_scene_rect_create(toplevel->frame_tree, bw, b.height, lilac),
		};
		for (int i = 0; i < 4; i++) sheet->edges[i] = e[i];
		sheet->nedges = 4;
		wlr_scene_node_set_position(&e[0]->node, -bw, -bw);
		wlr_scene_node_set_position(&e[1]->node, -bw, b.height);
		wlr_scene_node_set_position(&e[2]->node, -bw, 0);
		wlr_scene_node_set_position(&e[3]->node, b.width, 0);
		if (sheet->edge == 'h') {
			// the shadow: three black layers under the panel, each wider and fainter, a little lower
			static const int grow[3] = {8, 18, 30};
			float none[4] = {0, 0, 0, 0};
			for (int i = 0; i < 3; i++) {
				sheet->shadow[i] = wlr_scene_rect_create(toplevel->frame_tree, b.width + 2 * (bw + grow[i]),
					b.height + 2 * (bw + grow[i]), none);
				if (sheet->shadow[i] == NULL) continue;
				wlr_scene_node_set_position(&sheet->shadow[i]->node, -bw - grow[i], -bw - grow[i] + 8);
				wlr_scene_node_lower_to_bottom(&sheet->shadow[i]->node);
			}
			sheet_dim_fit(sheet);
		}
		sheet_place(sheet, 1);
		if (!sheet->open) {   // started ahead: hidden
			wlr_scene_node_set_enabled(&toplevel->frame_tree->node, false);
			if (sheet->dim != NULL) wlr_scene_node_set_enabled(&sheet->dim->node, false);
		}
		return;
	}
	struct wlr_scene_rect *edge = sheet->edge == 'r' ?
		wlr_scene_rect_create(toplevel->frame_tree, 2, b.height, lilac) :
		wlr_scene_rect_create(toplevel->frame_tree, b.width, 2, lilac);
	sheet->edges[0] = edge;
	sheet->nedges = 1;
	if (sheet->edge == 'r') wlr_scene_node_set_position(&edge->node, -2, 0);
	else wlr_scene_node_set_position(&edge->node, 0, b.height);
	sheet_place(sheet, 1);
	if (!sheet->open) wlr_scene_node_set_enabled(&toplevel->frame_tree->node, false);   // started ahead: hidden
}

void sheet_mapped(struct toplevel *toplevel) {
	struct sheet *sheet = toplevel->sheet;
	struct shell *shell = sheet->shell;
	if (sheet->dim != NULL && sheet->open) wlr_scene_node_raise_to_top(&sheet->dim->node);
	wlr_scene_node_raise_to_top(&toplevel->frame_tree->node);
	if (!sheet->open) {   // started ahead, or closed again while it started: it waits, hidden
		wlr_scene_node_set_enabled(&toplevel->frame_tree->node, false);
		if (sheet->dim != NULL) wlr_scene_node_set_enabled(&sheet->dim->node, false);
		toplevel_suspend(toplevel, true);   // after its first frame: nothing to draw until it opens
		wl_list_remove(&toplevel->link);   // at the bottom of the list: the keyboard stays where it is
		wl_list_insert(shell->toplevels.prev, &toplevel->link);
		return;
	}
	toplevel_suspend(toplevel, false);
	focus_toplevel(toplevel);
	sheet_slide(sheet, 1);
}

// its terminal went away (tmux or foot quit): it starts again at the next opening
void sheet_gone(struct toplevel *toplevel) {
	struct sheet *sheet = toplevel->sheet;
	struct shell *shell = sheet->shell;
	if (sheet->top != toplevel) return;
	sheet->top = NULL;
	sheet->open = false;
	sheet->start = 0;
	sheet->held = -1;
	sheet->pid = 0;
	sheet->nedges = 0;   // they went with its tree
	if (sheet == &shell->widgets) shell->widgets_strip = shell->widgets_grip = NULL;
	for (int i = 0; i < 3; i++) sheet->shadow[i] = NULL;
	if (sheet->dim != NULL) wlr_scene_node_destroy(&sheet->dim->node);
	sheet->dim = NULL;
	struct toplevel *term = terminal_toplevel(shell);
	if (term != NULL) focus_toplevel(term);
}

// a few seconds into the session the sheets start, hidden, so they open at once the first time
int sheets_warm(void *data) {
	struct shell *shell = data;
	startup_mark("panels started (warm)");
	struct sheet *sheets[] = {&shell->drawer, &shell->widgets, &shell->quick, &shell->launcher};
	for (int i = 0; i < 4; i++) {
		if (sheets[i] == &shell->widgets && !widgets_enabled(false)) continue;   // turned off: never started
		if (shell->greeter == NULL && shell->child != 0 && shell->dock != NULL &&
				sheets[i]->top == NULL && sheets[i]->pid == 0) {
			sheets[i]->pid = spawn(sheets[i]->command);
		}
	}
	return 0;
}

int handle_drawer_signal(int signal, void *data) {
	struct shell *shell = data;
	sheet_set(&shell->drawer, !shell->drawer.open);
	return 0;
}

// carbonian-palette changed the palette (SIGRTMIN+3): what the compositor draws takes it now; the
// terminals are recoloured by carbonian-palette itself
int handle_palette_signal(int signal, void *data) {
	struct shell *shell = data;
	if (!palette_load()) return 0;
	xr_palette_changed();   // the VR home's floor
	corner_glow_drop(shell);   // the hot corner's glow is in the accent: drawn again at its next use
	float c[4];
	palette_rgba(PAL_BG, c);
	wlr_scene_rect_set_color(shell->background, c);
	palette_rgba(PAL_BG, c);
	wlr_scene_rect_set_color(shell->bar_fill, c);
	screen_covers(shell);
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (top->frame) frame_repaint(top->frame);
	}
	palette_rgba(PAL_ACCENT, c);
	for (int i = 0; sheet_n(shell, i); i++) {
		struct sheet *s = sheet_n(shell, i);
		for (int k = 0; k < s->nedges; k++) wlr_scene_rect_set_color(s->edges[k], c);
	}
	if (shell->handles) pane_handles_repaint(shell->handles);
	if (shell->greeter) greeter_repaint(shell->greeter);
	if (shell->dock) dock_refresh(shell->dock);   // the floating panes' frames are drawn again with it
	return 0;
}
