// The hot zones (hotcorner.c): the pointer rests in a corner or in the middle of an edge of a screen and the zone's action toggles (a panel, or the overview); corners.conf and hotspot.conf (the zones, the rest time, the size, the glow).
//
// Owners (architecture.md S1 to S3): each shell->hot[i] owns its timer (created on the first entry into the zone, kept for the life of the shell) and its glow canvas (created in glow_get, destroyed in corner_glow_drop, which sheets.c calls when the palette changes). The module adds no wl_listener. Moved verbatim out of carbonian-shell.c, then generalised from one corner to eight zones.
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

// ---- the hot zones: the pointer rests in a corner or in the middle of an edge of a screen ----
//
// Eight zones, each with an action (corners.conf): the four corners and the middle of the four edges.
// The pointer pushed into a zone and held there a moment toggles its action (a panel, or the overview):
// resting there again closes it, a zone with another action closes what is open and opens its own,
// and a click outside closes a panel too. A zone acts once per visit: the pointer has to leave it
// before it can ask again. Each zone that has an action shows a faint glow in the accent colour that
// grows as the pointer nears it. The lower left corner opens the hot spot unless the files say
// otherwise. corners.conf (/etc/carbonian/, then ~/.config/carbonian/, which wins), one line each:
//   ZONE ACTION     ZONE: bottom-left, bottom-right, top-left, top-right, top-center,
//                   bottom-center, left-center, right-center
//                   ACTION: hotspot, widgets, drawer, quick, launcher, monitor, overview, none
//   dwell 280ms     glow on|off
// hotspot.conf (the hot spot's own file) still says `corner ZONE` for the hot spot, its program,
// size, and (older) dwell and glow. "carbonian-ctl hotspot reload" reads both again.
// docs/configuration.md has the convention.
#define HOTCORNER_PX 3       // a zone: this many px from the edge(s)
#define HOTEDGE_SPAN 110     // an edge's zone reaches this far each way from the middle (px)
#define HOTCORNER_MS 280     // the pointer rests there this long (the default)
#define HOTSPOT_SIZE 80      // the panel's share of the screen (the default)

#define CORNER_GLOW_R 55    // the glow's radius (px)
#define CORNER_GLOW_NEAR 85 // it starts to show when the pointer is this near the zone (px)

static const char *const zone_names[HOT_ZONES] = {"bottom-left", "bottom-right", "top-left", "top-right",
	"top-center", "bottom-center", "left-center", "right-center"};
static const char *const action_names[] = {"none", "hotspot", "widgets", "drawer", "quick", "launcher", "monitor", "overview"};

static int zone_of(const char *v) {
	for (int i = 0; i < HOT_ZONES; i++) if (strcmp(v, zone_names[i]) == 0) return i;
	if (strcmp(v, "top") == 0) return 4;
	if (strcmp(v, "bottom") == 0) return 5;
	if (strcmp(v, "left") == 0) return 6;
	if (strcmp(v, "right") == 0) return 7;
	return -1;
}

static int action_of(const char *v) {
	for (int i = 0; i < (int)(sizeof action_names / sizeof action_names[0]); i++) if (strcmp(v, action_names[i]) == 0) return i;
	if (strcmp(v, "off") == 0) return HOT_NONE;
	return -1;
}

void corner_glow_drop(struct shell *shell) {   // (the palette or a zone changed: drawn again at the next use)
	for (int i = 0; i < HOT_ZONES; i++) {
		if (shell->hot[i].glow != NULL) canvas_destroy(shell->hot[i].glow);
		shell->hot[i].glow = NULL;
	}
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

static void hot_dwell_glow(struct shell *shell, const char *key, const char *val) {
	if (strcmp(key, "dwell") == 0) {
		int ms = conf_duration_ms(val);
		if (ms >= 100 && ms <= 3000) shell->hotcorner_ms = ms;
	} else if (strcmp(key, "glow") == 0) {
		shell->corner_glow_off = strcmp(val, "off") == 0;
	}
}

static void hotspot_conf_read(struct shell *shell, const char *path) {
	FILE *f = fopen(path, "r");
	if (f == NULL) return;
	char line[256], key[32], val[64];
	while (fgets(line, sizeof line, f)) {
		char *eq = strchr(line, '=');   // "key=value" is read as "key value"
		if (eq != NULL && strchr(line, ' ') == NULL) *eq = ' ';
		if (sscanf(line, " %31s %63s", key, val) != 2 || key[0] == '#') continue;
		if (strcmp(key, "corner") == 0) {   // the hot spot's zone: only that one now
			int z = strcmp(val, "none") == 0 || strcmp(val, "off") == 0 ? -2 : zone_of(val);
			if (z == -1) continue;
			for (int i = 0; i < HOT_ZONES; i++) if (shell->hot[i].action == HOT_HOTSPOT) shell->hot[i].action = HOT_NONE;
			if (z >= 0) shell->hot[z].action = HOT_HOTSPOT;
		} else if (strcmp(key, "size") == 0) {
			int pct = atoi(val);   // "80%" or "80"
			if (pct >= 50 && pct <= 100) shell->hotspot_size_pct = pct;
		} else {
			hot_dwell_glow(shell, key, val);
		}
	}
	fclose(f);
}

static void corners_conf_read(struct shell *shell, const char *path) {
	FILE *f = fopen(path, "r");
	if (f == NULL) return;
	char line[256], key[32], val[64];
	while (fgets(line, sizeof line, f)) {
		if (sscanf(line, " %31s %63s", key, val) != 2 || key[0] == '#') continue;
		int z = zone_of(key), a = z >= 0 ? action_of(val) : -1;
		if (z >= 0 && a >= 0) shell->hot[z].action = a;
		else hot_dwell_glow(shell, key, val);
	}
	fclose(f);
}

static void conf_paths(const char *name, char *user, size_t n) {
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	user[0] = 0;
	if (xdg && xdg[0]) snprintf(user, n, "%s/carbonian/%s", xdg, name);
	else if (home) snprintf(user, n, "%s/.config/carbonian/%s", home, name);
}

// the defaults, then /etc/carbonian/hotspot.conf and the user's, then corners.conf and the user's
void hotspot_conf_load(struct shell *shell) {
	for (int i = 0; i < HOT_ZONES; i++) {
		shell->hot[i].shell = shell;
		shell->hot[i].action = i == 0 ? HOT_HOTSPOT : HOT_NONE;
	}
	shell->hotcorner_ms = HOTCORNER_MS;
	shell->corner_glow_off = false;
	shell->hotspot_size_pct = HOTSPOT_SIZE;
	char path[512];
	hotspot_conf_read(shell, "/etc/carbonian/hotspot.conf");
	conf_paths("hotspot.conf", path, sizeof path);
	if (path[0]) hotspot_conf_read(shell, path);
	corners_conf_read(shell, "/etc/carbonian/corners.conf");
	conf_paths("corners.conf", path, sizeof path);
	if (path[0]) corners_conf_read(shell, path);
	corner_glow_drop(shell);
}

// where zone z is on a screen (b), and where its glow's anchor sits in the glow's canvas (px, py)
static void zone_point(struct wlr_box b, int z, int *cx, int *cy) {
	switch (z) {
	case 0: *cx = b.x; *cy = b.y + b.height; break;
	case 1: *cx = b.x + b.width; *cy = b.y + b.height; break;
	case 2: *cx = b.x; *cy = b.y; break;
	case 3: *cx = b.x + b.width; *cy = b.y; break;
	case 4: *cx = b.x + b.width / 2; *cy = b.y; break;
	case 5: *cx = b.x + b.width / 2; *cy = b.y + b.height; break;
	case 6: *cx = b.x; *cy = b.y + b.height / 2; break;
	default: *cx = b.x + b.width; *cy = b.y + b.height / 2; break;
	}
}

static void glow_geometry(int z, int *w, int *h, int *ax, int *ay) {
	int R = CORNER_GLOW_R;
	bool right = z == 1 || z == 3 || z == 7, bottom = z == 0 || z == 1 || z == 5;
	*w = (z == 4 || z == 5) ? 2 * R : R;
	*h = (z == 6 || z == 7) ? 2 * R : R;
	*ax = (z == 4 || z == 5) ? R : right ? R : 0;
	*ay = (z == 6 || z == 7) ? R : bottom ? R : 0;
}

static struct canvas *glow_get(struct shell *shell, int z) {
	struct hot_zone *hz = &shell->hot[z];
	if (hz->glow != NULL) return hz->glow;
	int w, h, ax, ay;
	glow_geometry(z, &w, &h, &ax, &ay);
	struct canvas *c = canvas_create(shell->above, w, h);
	if (c == NULL) return NULL;
	float acc[4];
	palette_rgba(PAL_ACCENT, acc);
	canvas_clear(c);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			// distance from the zone's anchor (on the screen's edge), 0..1 over the radius
			double d = hypot(x + 0.5 - ax, y + 0.5 - ay) / CORNER_GLOW_R;
			if (d >= 1) continue;
			double a = 0.6 * (1 - d) * (1 - d);   // soft: quadratic falloff
			uint32_t A = (uint32_t)(a * 255), R = (uint32_t)(acc[0] * a * 255), G = (uint32_t)(acc[1] * a * 255),
				B = (uint32_t)(acc[2] * a * 255);
			c->data[y * (c->stride / 4) + x] = (A << 24) | (R << 16) | (G << 8) | B;   // premultiplied
		}
	}
	canvas_commit(c);
	canvas_set_opacity(c, 0);
	hz->glow = c;
	return c;
}

// the glow follows the pointer's distance to the zone on the screen it is on
static void glow_update(struct shell *shell, int z, struct wlr_output *wo, struct wlr_box b) {
	struct hot_zone *hz = &shell->hot[z];
	if (shell->corner_glow_off || hz->action == HOT_NONE) {
		if (hz->glow != NULL) canvas_set_opacity(hz->glow, 0);
		return;
	}
	int cx, cy;
	zone_point(b, z, &cx, &cy);
	double d = hypot(ptr_x(shell) - cx, ptr_y(shell) - cy);
	float o = d >= CORNER_GLOW_NEAR || wo == NULL ? 0 : (float)(1 - d / CORNER_GLOW_NEAR);
	if (hz->in) o = 1;
	if (o <= 0 && hz->glow == NULL) return;
	struct canvas *c = glow_get(shell, z);
	if (c == NULL) return;
	int w, h, ax, ay;
	glow_geometry(z, &w, &h, &ax, &ay);
	canvas_set_position(c, cx - ax, cy - ay);
	canvas_set_opacity(c, o * o);   // gentle at first, quicker near the zone
	if (o > 0) wlr_scene_node_raise_to_top(&c->node->node);
}

static struct sheet *action_sheet(struct shell *shell, int action) {
	switch (action) {
	case HOT_HOTSPOT: return &shell->hotspot;
	case HOT_WIDGETS: return &shell->widgets;
	case HOT_DRAWER: return &shell->drawer;
	case HOT_QUICK: return &shell->quick;
	case HOT_LAUNCHER: return &shell->launcher;
	case HOT_MONITOR: return &shell->monitor;
	}
	return NULL;
}

static int hotzone_fire(void *data) {
	struct hot_zone *hz = data;
	struct shell *shell = hz->shell;
	if (!hz->in) return 0;
	if (shell->greeter != NULL || shell->dock == NULL || shell->locked) return 0;
	if (hz->action == HOT_OVERVIEW) {
		if (overview_up(shell)) overview_close(shell);
		else overview_open(shell);   // opening it puts the panels away
		return 0;
	}
	struct sheet *s = action_sheet(shell, hz->action);
	if (s == NULL) return 0;
	bool was = overview_up(shell);
	if (was) overview_close(shell);
	sheet_set(s, was ? true : !s->open);   // opening one closes the one that was open
	return 0;
}

// is the pointer in zone z of the screen box b
static bool in_zone(struct shell *shell, struct wlr_box b, int z) {
	double x = ptr_x(shell), y = ptr_y(shell);
	bool left = x < b.x + HOTCORNER_PX, right = x >= b.x + b.width - HOTCORNER_PX;
	bool top = y < b.y + HOTCORNER_PX, bottom = y >= b.y + b.height - HOTCORNER_PX;
	switch (z) {
	case 0: return left && bottom;
	case 1: return right && bottom;
	case 2: return left && top;
	case 3: return right && top;
	case 4: return top && fabs(x - (b.x + b.width / 2.0)) <= HOTEDGE_SPAN;
	case 5: return bottom && fabs(x - (b.x + b.width / 2.0)) <= HOTEDGE_SPAN;
	case 6: return left && fabs(y - (b.y + b.height / 2.0)) <= HOTEDGE_SPAN;
	default: return right && fabs(y - (b.y + b.height / 2.0)) <= HOTEDGE_SPAN;
	}
}

void hotcorner_check(struct shell *shell) {
	struct wlr_output *wo = NULL;
	struct wlr_box b = {0};
	bool live = shell->greeter == NULL && !shell->greeter_mode && shell->dock != NULL && !shell->locked;
	if (live) {
		wo = wlr_output_layout_output_at(shell->output_layout, ptr_x(shell), ptr_y(shell));
		if (wo != NULL) wlr_output_layout_get_box(shell->output_layout, wo, &b);
	}
	for (int z = 0; z < HOT_ZONES; z++) {
		struct hot_zone *hz = &shell->hot[z];
		bool in = wo != NULL && hz->action != HOT_NONE && in_zone(shell, b, z);
		if (in != hz->in) {
			hz->in = in;
			if (hz->timer == NULL) {
				hz->timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), hotzone_fire, hz);
			}
			wl_event_source_timer_update(hz->timer, in ? shell->hotcorner_ms : 0);
		}
		glow_update(shell, z, wo, b);
	}
}
