// Animation speed and curve (animations.c): the speed (normal, fast, reduced, off; animations.conf and carbonian-ctl anim) and the easing curve of every animation (animations.conf curve). Moved verbatim out of carbonian-shell.c.
// 
// Owners (architecture.md S1 to S3): the module owns two file-level variables, anim_mode and anim_curve, and writes the speed file; it creates no timer, buffer or listener, so there is no teardown.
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


// ---- animation speed (anim.h): normal, fast, off ----
float anim_factor = 1;
bool anim_reduced = false;
static int anim_mode = 0;   // index in anim_names
const char *const anim_names[] = {"normal", "fast", "reduced", "off"};
static const float anim_factors[] = {1, 0.5f, 0.6f, 0};

void anim_set(int mode) {
	anim_mode = mode;
	anim_factor = anim_factors[mode];
	anim_reduced = mode == 2;
}

// GTK and the apps that read GNOME's settings (and the settings portal) animate less too
void anim_tell_apps(void) {
	char cmd[160];
	snprintf(cmd, sizeof cmd, "gsettings set org.gnome.desktop.interface enable-animations %s >/dev/null 2>&1",
		anim_mode >= 2 ? "false" : "true");
	spawn(cmd);
}

static void anim_path(char *path, size_t n) {
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && xdg[0]) snprintf(path, n, "%s/carbonian/animations", xdg);
	else if (home) snprintf(path, n, "%s/.config/carbonian/animations", home);
	else path[0] = 0;
}

int anim_index(void) {
	return anim_mode;
}

// the curve every animation follows (animations.conf: /etc/carbonian, then ~/.config/carbonian):
//   curve ease-out | ease-in-out | snappy | soft | linear | bezier X1 Y1 X2 Y2   (CSS's cubic-bezier)
static struct { bool bezier; float x1, y1, x2, y2; } anim_curve;   // not bezier: the cubic ease-out

static void anim_curve_set(const char *name, const float *p) {
	anim_curve.bezier = true;
	if (strcmp(name, "ease-out") == 0) anim_curve.bezier = false;
	else if (strcmp(name, "linear") == 0) { anim_curve.x1 = 0; anim_curve.y1 = 0; anim_curve.x2 = 1; anim_curve.y2 = 1; }
	else if (strcmp(name, "ease-in-out") == 0) { anim_curve.x1 = 0.65f; anim_curve.y1 = 0; anim_curve.x2 = 0.35f; anim_curve.y2 = 1; }
	else if (strcmp(name, "snappy") == 0) { anim_curve.x1 = 0.2f; anim_curve.y1 = 0.9f; anim_curve.x2 = 0.1f; anim_curve.y2 = 1; }
	else if (strcmp(name, "soft") == 0) { anim_curve.x1 = 0.25f; anim_curve.y1 = 0.1f; anim_curve.x2 = 0.25f; anim_curve.y2 = 1; }
	else if (strcmp(name, "bezier") == 0 && p != NULL) {
		anim_curve.x1 = fminf(fmaxf(p[0], 0), 1); anim_curve.x2 = fminf(fmaxf(p[2], 0), 1);   // time stays monotonic
		anim_curve.y1 = fminf(fmaxf(p[1], 0), 1); anim_curve.y2 = fminf(fmaxf(p[3], 0), 1);   // no overshoot past the edges
	}
}

static void anim_curve_load(void) {
	anim_curve.bezier = false;
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	char user[512] = "";
	if (xdg && xdg[0]) snprintf(user, sizeof user, "%s/carbonian/animations.conf", xdg);
	else if (home) snprintf(user, sizeof user, "%s/.config/carbonian/animations.conf", home);
	const char *files[] = {"/etc/carbonian/animations.conf", user};   // the user's last: it wins
	for (int i = 0; i < 2; i++) {
		FILE *f = files[i][0] ? fopen(files[i], "r") : NULL;
		if (f == NULL) continue;
		char line[200];
		while (fgets(line, sizeof line, f)) {
			char key[32], name[32];
			float p[4] = {0};
			if (line[0] == '#' || sscanf(line, "%31s %31s %f %f %f %f", key, name, &p[0], &p[1], &p[2], &p[3]) < 2) continue;
			if (strcmp(key, "curve") == 0) anim_curve_set(name, p);
		}
		fclose(f);
	}
}

void anim_load(struct shell *shell) {
	anim_set(0);
	anim_curve_load();
	if (shell->greeter_mode) return;   // the login screen: always its own pace
	char path[512], word[16] = "";
	anim_path(path, sizeof path);
	FILE *f = path[0] ? fopen(path, "r") : NULL;
	if (f == NULL) return;
	if (fscanf(f, "%15s", word) == 1) {
		for (int i = 0; i < ANIM_MODES; i++) if (strcmp(word, anim_names[i]) == 0) anim_set(i);
	}
	fclose(f);
}

void anim_save(void) {
	char path[512];
	anim_path(path, sizeof path);
	if (!path[0]) return;
	char dir[512];
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) { *slash = 0; mkdir(dir, 0755); }
	FILE *f = fopen(path, "w");
	if (f == NULL) return;
	fprintf(f, "%s\n", anim_names[anim_index()]);
	fclose(f);
}


void sheet_set(struct sheet *sheet, bool open);

float ease_out(float t) {
	if (t > 1) t = 1;
	if (t < 0) t = 0;
	if (!anim_curve.bezier) return 1 - (1 - t) * (1 - t) * (1 - t);
	// a cubic Bezier from (0,0) to (1,1): find the parameter whose x is t, answer its y
	float s = t;
	for (int i = 0; i < 8; i++) {
		float u = 1 - s;
		float x = 3 * u * u * s * anim_curve.x1 + 3 * u * s * s * anim_curve.x2 + s * s * s - t;
		float dx = 3 * u * u * anim_curve.x1 + 6 * u * s * (anim_curve.x2 - anim_curve.x1) + 3 * s * s * (1 - anim_curve.x2);
		if (fabsf(x) < 1e-4f || fabsf(dx) < 1e-6f) break;
		s -= x / dx;
		s = fminf(fmaxf(s, 0), 1);
	}
	float u = 1 - s;
	return 3 * u * u * s * anim_curve.y1 + 3 * u * s * s * anim_curve.y2 + s * s * s;
}
