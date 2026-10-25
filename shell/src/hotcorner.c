// The hot spot's hot corner (hotcorner.c): the pointer rests in a corner of a screen and the hot spot opens; hotspot.conf (size, corner, rest time) and the glow that shows as the pointer nears. Moved verbatim out of carbonian-shell.c.
// 
// Owners (architecture.md S1 to S3): shell->hotcorner_timer (created on the first entry into the corner, kept for the life of the shell), shell->hotcorner_glow (a canvas created in corner_glow_get and kept). The module adds no wl_listener.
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

// ---- the hot spot's hot corner: the pointer rests in a corner of a screen ----
//
// A panel of 80% of the screen over a shadow (carbonian-hotspot: a tmux session of its own, its
// program in hotspot.conf). The pointer pushed into the corner (the lower left one by default) and
// held there a moment opens it, and does again to close it; a click outside closes it too. It acts
// once per visit: the pointer has to leave the corner before it can ask again. hotspot.conf
// (/etc/carbonian/, then ~/.config/carbonian/, which wins) says, one "key value" per line, in this
// order (when, what, how it looks; the program is for carbonian-hotspot):
//   corner bottom-left|bottom-right|top-left|top-right|none     dwell 280ms
//   widgets-corner bottom-left|bottom-right|top-left|top-right|none   (default none: a second corner
//     that opens and closes the widgets panel the same way; the hot spot's corner wins if they are the same)
//   program <a terminal app>
//   size 80% (of the screen, 50-100)                            glow on|off
// and "carbonian-ctl hotspot reload" reads it again. docs/configuration.md has the convention.
#define HOTCORNER_PX 3       // the corner: this many px from the two edges
#define HOTCORNER_MS 280     // the pointer rests there this long (the default)
#define HOTSPOT_SIZE 80      // the panel's share of the screen (the default)

#define CORNER_GLOW_R 55    // the glow's radius (px)
#define CORNER_GLOW_NEAR 85 // it starts to show when the pointer is this near the corner (px)

void corner_glow_drop(struct shell *shell) {   // (the palette or the corner changed: drawn again at the next use)
	if (shell->corner_glow != NULL) canvas_destroy(shell->corner_glow);
	shell->corner_glow = NULL;
}

// a duration: "280ms", "0.3s" or a bare number of ms; -1 when it is not one
static int conf_duration_ms(const char *v) {
	char *end;
	double n = strtod(v, &end);
	if (end == v || n < 0) return -1;
	if (strcmp(end, "s") == 0) return (int)(n * 1000);
	if (*end == 0 || strcmp(end, "ms") == 0) return (int)n;
	return -1;
}

// a corner's name as 0 bottom-left, 1 bottom-right, 2 top-left, 3 top-right, -1 none; -2 when it is not one
static int corner_of(const char *v) {
	if (strcmp(v, "bottom-left") == 0) return 0;
	if (strcmp(v, "bottom-right") == 0) return 1;
	if (strcmp(v, "top-left") == 0) return 2;
	if (strcmp(v, "top-right") == 0) return 3;
	if (strcmp(v, "none") == 0 || strcmp(v, "off") == 0) return -1;
	return -2;
}

static void hotspot_conf_read(struct shell *shell, const char *path) {
	FILE *f = fopen(path, "r");
	if (f == NULL) return;
	char line[256], key[32], val[64];
	while (fgets(line, sizeof line, f)) {
		char *eq = strchr(line, '=');   // "key=value" is read as "key value"
		if (eq != NULL && strchr(line, ' ') == NULL) *eq = ' ';
		if (sscanf(line, " %31s %63s", key, val) != 2 || key[0] == '#') continue;
		if (strcmp(key, "corner") == 0) {
			if (strcmp(val, "bottom-left") == 0) shell->hotcorner_corner = 0;
			else if (strcmp(val, "bottom-right") == 0) shell->hotcorner_corner = 1;
			else if (strcmp(val, "top-left") == 0) shell->hotcorner_corner = 2;
			else if (strcmp(val, "top-right") == 0) shell->hotcorner_corner = 3;
			else if (strcmp(val, "none") == 0 || strcmp(val, "off") == 0) shell->hotcorner_corner = -1;
		} else if (strcmp(key, "widgets-corner") == 0) {
			int w = corner_of(val);
			if (w != -2) shell->widgets_corner = w;
		} else if (strcmp(key, "dwell") == 0) {
			int ms = conf_duration_ms(val);
			if (ms >= 100 && ms <= 3000) shell->hotcorner_ms = ms;
		} else if (strcmp(key, "glow") == 0) {
			shell->corner_glow_off = strcmp(val, "off") == 0;
		} else if (strcmp(key, "size") == 0) {
			int pct = atoi(val);   // "80%" or "80"
			if (pct >= 50 && pct <= 100) shell->hotspot_size_pct = pct;
		}
	}
	fclose(f);
}

// the defaults, then /etc/carbonian/hotspot.conf, then the user's
void hotspot_conf_load(struct shell *shell) {
	shell->hotcorner_corner = 0;
	shell->widgets_corner = -1;
	shell->hotcorner_ms = HOTCORNER_MS;
	shell->corner_glow_off = false;
	shell->hotspot_size_pct = HOTSPOT_SIZE;
	hotspot_conf_read(shell, "/etc/carbonian/hotspot.conf");
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	char path[512] = "";
	if (xdg && xdg[0]) snprintf(path, sizeof path, "%s/carbonian/hotspot.conf", xdg);
	else if (home) snprintf(path, sizeof path, "%s/.config/carbonian/hotspot.conf", home);
	if (path[0]) hotspot_conf_read(shell, path);
	corner_glow_drop(shell);
}

// where the corner is on a screen (b), and which way the glow's quarter disc opens
static void corner_point(struct shell *shell, struct wlr_box b, int *cx, int *cy) {
	int c = shell->hotcorner_corner;
	*cx = (c == 1 || c == 3) ? b.x + b.width : b.x;
	*cy = (c == 0 || c == 1) ? b.y + b.height : b.y;
}

static struct canvas *corner_glow_get(struct shell *shell) {
	if (shell->corner_glow != NULL) return shell->corner_glow;
	struct canvas *c = canvas_create(shell->above, CORNER_GLOW_R, CORNER_GLOW_R);
	if (c == NULL) return NULL;
	float acc[4];
	palette_rgba(PAL_ACCENT, acc);
	canvas_clear(c);
	int corner = shell->hotcorner_corner;
	double px = (corner == 1 || corner == 3) ? CORNER_GLOW_R : 0, py = (corner == 0 || corner == 1) ? CORNER_GLOW_R : 0;
	for (int y = 0; y < CORNER_GLOW_R; y++) {
		for (int x = 0; x < CORNER_GLOW_R; x++) {
			// distance from the screen's corner (the canvas' own corner), 0..1 over the radius
			double d = hypot(x + 0.5 - px, y + 0.5 - py) / CORNER_GLOW_R;
			if (d >= 1) continue;
			double a = 0.6 * (1 - d) * (1 - d);   // soft: quadratic falloff
			uint32_t A = (uint32_t)(a * 255), R = (uint32_t)(acc[0] * a * 255), G = (uint32_t)(acc[1] * a * 255),
				B = (uint32_t)(acc[2] * a * 255);
			c->data[y * (c->stride / 4) + x] = (A << 24) | (R << 16) | (G << 8) | B;   // premultiplied
		}
	}
	canvas_commit(c);
	canvas_set_opacity(c, 0);
	shell->corner_glow = c;
	return c;
}

// the glow follows the pointer's distance to the corner of the screen it is on
static void corner_glow_update(struct shell *shell, struct wlr_output *wo, struct wlr_box b) {
	if (shell->corner_glow_off || shell->hotcorner_corner < 0) {
		if (shell->corner_glow != NULL) canvas_set_opacity(shell->corner_glow, 0);
		return;
	}
	int cx, cy;
	corner_point(shell, b, &cx, &cy);
	double d = hypot(ptr_x(shell) - cx, ptr_y(shell) - cy);
	float o = d >= CORNER_GLOW_NEAR || wo == NULL ? 0 : (float)(1 - d / CORNER_GLOW_NEAR);
	if (shell->hotcorner_in) o = 1;
	if (o <= 0 && shell->corner_glow == NULL) return;
	struct canvas *c = corner_glow_get(shell);
	if (c == NULL) return;
	bool right = shell->hotcorner_corner == 1 || shell->hotcorner_corner == 3;
	bool bottom = shell->hotcorner_corner == 0 || shell->hotcorner_corner == 1;
	canvas_set_position(c, right ? b.x + b.width - CORNER_GLOW_R : b.x, bottom ? b.y + b.height - CORNER_GLOW_R : b.y);
	canvas_set_opacity(c, o * o);   // gentle at first, quicker near the corner
	if (o > 0) wlr_scene_node_raise_to_top(&c->node->node);
}

static int hotcorner_fire(void *data) {
	struct shell *shell = data;
	if (!shell->hotcorner_in) return 0;
	if (shell->greeter != NULL || shell->dock == NULL || shell->locked) return 0;
	sheet_set(&shell->hotspot, !shell->hotspot.open);
	return 0;
}

static int widgets_corner_fire(void *data) {
	struct shell *shell = data;
	if (!shell->widgets_corner_in) return 0;
	if (shell->greeter != NULL || shell->dock == NULL || shell->locked) return 0;
	sheet_set(&shell->widgets, !shell->widgets.open);
	return 0;
}

// is the pointer (x, y) in corner c of the box b
static bool in_corner(struct shell *shell, struct wlr_box b, int c) {
	bool left = ptr_x(shell) < b.x + HOTCORNER_PX, right = ptr_x(shell) >= b.x + b.width - HOTCORNER_PX;
	bool top = ptr_y(shell) < b.y + HOTCORNER_PX, bottom = ptr_y(shell) >= b.y + b.height - HOTCORNER_PX;
	return (c == 0 && left && bottom) || (c == 1 && right && bottom) || (c == 2 && left && top) || (c == 3 && right && top);
}

void hotcorner_check(struct shell *shell) {
	bool in = false, win = false;
	struct wlr_output *wo = NULL;
	struct wlr_box b = {0};
	if (shell->greeter == NULL && !shell->greeter_mode && shell->dock != NULL && !shell->locked) {
		wo = wlr_output_layout_output_at(shell->output_layout, ptr_x(shell), ptr_y(shell));
		if (wo != NULL) {
			wlr_output_layout_get_box(shell->output_layout, wo, &b);
			in = in_corner(shell, b, shell->hotcorner_corner);
			win = shell->widgets_corner >= 0 && shell->widgets_corner != shell->hotcorner_corner &&
				in_corner(shell, b, shell->widgets_corner);
		}
	}
	if (win != shell->widgets_corner_in) {
		shell->widgets_corner_in = win;
		if (shell->widgets_corner_timer == NULL) {
			shell->widgets_corner_timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), widgets_corner_fire, shell);
		}
		wl_event_source_timer_update(shell->widgets_corner_timer, win ? shell->hotcorner_ms : 0);
	}
	if (in != shell->hotcorner_in) {
		shell->hotcorner_in = in;
		if (shell->hotcorner_timer == NULL) {
			shell->hotcorner_timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), hotcorner_fire, shell);
		}
		wl_event_source_timer_update(shell->hotcorner_timer, in ? shell->hotcorner_ms : 0);
	}
	corner_glow_update(shell, wo, b);
}
