// The control socket (ctl.c): $XDG_RUNTIME_DIR/carbonian-shell.sock, one request and one reply per connection, and every verb carbonian-ctl sends. Moved verbatim out of carbonian-shell.c.
// 
// Owners (architecture.md S1 to S3): each connection is a struct ctl_client allocated in ctl_accept and freed in ctl_close, with its own wl_event_source (removed in ctl_close); a "watch" connection stays on the watchers list until it closes, and main() closes those left (ctl_watchers_close). The listening socket's event source is added in ctl_listen and goes with the display; main() unlinks the socket path. The module adds no wl_listener.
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
#include "screens.h"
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
#include "xr.h"

// ---- the control socket: $XDG_RUNTIME_DIR/carbonian-shell.sock ----
// One line in, one line out ("ok ..." or "error: ..."), and the connection closes: what
// carbonian-ctl says. The panels (drawer, widgets, quick, launcher) and the overview open or close
// (alone: the other way; or "open", "close"), "palette" reads the palette again, "state" tells
// what is open. The login screen has one too (its palette).
// "watch" is the one that stays: the state line now, then again each time it changes, until the
// other end closes. A panel's program that only works while its panel is shown (panelstate) keeps
// one open instead of asking "state" every second, which woke the compositor for each of them.
struct ctl_client {
	struct shell *shell;
	int fd;
	struct wl_event_source *source;
	char buf[2048];
	size_t len;
	bool watch;
	struct wl_list link;               // watchers
	char told[256];                    // the last state line this watcher got
};

static struct wl_list watchers = {&watchers, &watchers};

static void ctl_close(struct ctl_client *c) {
	if (c->watch) wl_list_remove(&c->link);
	wl_event_source_remove(c->source);
	close(c->fd);
	free(c);
}

// then, while the VR home runs, the areas it shows (a panel there is on screen too: pause-hidden lets it run)
static void state_line(struct shell *shell, char *out, size_t n) {
	int len = snprintf(out, n, "ok %s drawer=%d widgets=%d quick=%d launcher=%d overview=%d hotspot=%d monitor=%d",
		shell->greeter != NULL ? "login" : "session", shell->drawer.open, shell->widgets.open,
		shell->quick.open, shell->launcher.open, overview_up(shell), shell->hotspot.open, shell->monitor.open);
	if (xr_home_active() && len > 0 && (size_t)len < n) {
		snprintf(out + len, n - (size_t)len, " vr_widgets=%d vr_quick=%d vr_monitor=%d vr_hotspot=%d",
			xr_shows(shell->widgets.top), xr_shows(shell->quick.top), xr_shows(shell->monitor.top),
			xr_shows(shell->hotspot.top));
	}
}

// one line to a watcher; false: it is gone or not reading (a full socket), and it is closed
static bool watch_tell(struct ctl_client *c, const char *state) {
	char line[sizeof c->told + 1];
	int len = snprintf(line, sizeof line, "%s\n", state);
	if (send(c->fd, line, (size_t)len, MSG_NOSIGNAL | MSG_DONTWAIT) != len) {
		ctl_close(c);
		return false;
	}
	snprintf(c->told, sizeof c->told, "%s", state);
	return true;
}

void ctl_notify(struct shell *shell) {
	if (wl_list_empty(&watchers)) return;
	char now[256];
	state_line(shell, now, sizeof now);
	struct ctl_client *c, *tmp;
	wl_list_for_each_safe(c, tmp, &watchers, link) {
		if (strcmp(c->told, now) != 0) watch_tell(c, now);
	}
}

void ctl_watchers_close(void) {
	struct ctl_client *c, *tmp;
	wl_list_for_each_safe(c, tmp, &watchers, link) ctl_close(c);
}

static bool ctl_want(const char *arg, bool now, bool *want) {   // "open", "close", or the other way
	if (arg == NULL) *want = !now;
	else if (strcmp(arg, "open") == 0) *want = true;
	else if (strcmp(arg, "close") == 0) *want = false;
	else return false;
	return true;
}


static const char *ctl_run(struct shell *shell, char *line, char *out, size_t n) {
	if (strncmp(line, "toast\t", 6) == 0) {   // toast\tid\turgency\tapp\tsummary\tbody
		char *f[6] = {0}, *rest = line, *tok;
		int k = 0;
		while (k < 6 && rest != NULL) {
			tok = rest;
			char *tab = k < 5 ? strchr(rest, '\t') : NULL;   // the body keeps whatever follows
			if (tab) { *tab = 0; rest = tab + 1; } else rest = NULL;
			f[k++] = tok;
		}
		if (k < 5) return "error: toast\tid\turgency\tapp\tsummary\tbody";
		toast_add(shell, (uint32_t)strtoul(f[1], NULL, 10), atoi(f[2]), f[3], f[4], k > 5 ? f[5] : "");
		return "ok";
	}
	char *save = NULL, *verb = strtok_r(line, " \t\r", &save), *arg = strtok_r(NULL, " \t\r", &save);
	if (verb == NULL) return "error: nothing asked";
	if (strcmp(verb, "lock") == 0) {   // the locker draws (carbonian-lock); already locked: nothing
		if (shell->greeter_mode || shell->greeter != NULL) return "error: no session here";
		if (shell->locked) return "ok locked";
		spawn("exec carbonian-lock");
		return "ok locking";
	}
	if (strcmp(verb, "idle") == 0) {   // on: idle comes (lock, screens off); off: stay awake
		if (arg != NULL) {
			if (strcmp(arg, "on") == 0) shell->awake = false;
			else if (strcmp(arg, "off") == 0) shell->awake = true;
			else if (strcmp(arg, "toggle") == 0) shell->awake = !shell->awake;
			else return "error: on, off or toggle";
			awake_save(shell);
			idle_inhibit_update(shell, NULL);
		}
		return shell->awake ? "ok off" : "ok on";
	}
	if (strcmp(verb, "scale") == 0) {   // scale [SCREEN] [1|1.25|1.5|1.75|2|next]: the screen in use by default
		char *arg2 = strtok_r(NULL, " \t\r", &save);
		struct output *target = NULL, *o;
		const char *value = arg;
		if (arg != NULL) wl_list_for_each(o, &shell->outputs, link) if (strcmp(o->wlr_output->name, arg) == 0) target = o;
		if (target != NULL) value = arg2;
		if (target == NULL) target = focus_screen(shell) ? focus_screen(shell) : shell->primary;
		if (target == NULL) return "error: no screen";
		if (value != NULL) {
			static const float steps[] = {1, 1.25f, 1.5f, 1.75f, 2};
			float want = -1;
			if (strcmp(value, "next") == 0) {
				// the next scale that gives whole logical pixels for this mode, and round again
				struct wlr_output *w = target->wlr_output;
				int at = 0;
				for (int i = 0; i < 5; i++) if (fabsf(steps[i] - target->scale) < 0.01f) at = i;
				for (int k = 1; k <= 5 && want < 0; k++) {
					float c = steps[(at + k) % 5];
					float lw = w->width / c, lh = w->height / c;
					if (fabsf(lw - roundf(lw)) < 0.01f && fabsf(lh - roundf(lh)) < 0.01f) want = c;
				}
			} else {
				want = strtof(value, NULL);
			}
			if (want < 0.5f || want > 4) return "error: a scale from 0.5 to 4, or next";
			target->scale = want;
			scale_save(shell, target);
			screens_apply(shell);
		}
		snprintf(out, n, "ok %s %.4g", target->wlr_output->name, target->wlr_output->scale);
		return out;
	}
	if (strcmp(verb, "caps") == 0) {   // what this machine gives the shell (carbonian-hwcheck, the survey)
		struct wlr_renderer *r = shell->renderer;
		size_t k = (size_t)snprintf(out, n, "ok renderer=%s explicit-sync=%s colour-transform=%s screens=",
			wlr_renderer_is_gles2(r) ? "gles2" : wlr_renderer_is_pixman(r) ? "pixman" : "vulkan",
			shell->explicit_sync ? "yes" : "no", r->features.output_color_transform ? "yes" : "no");
		struct output *o;
		bool first = true;
		wl_list_for_each(o, &shell->outputs, link) {
			struct wlr_output *w = o->wlr_output;
			if (k >= n) break;
			k += (size_t)snprintf(out + k, n - k, "%s%s:%dx%d@%d:scale%.2f:gamma%zu:vrr-%s:%s:%s", first ? "" : ",",
				w->name, w->width, w->height, (w->refresh + 500) / 1000, w->scale, wlr_output_get_gamma_size(w),
				w->adaptive_sync_supported ? "yes" : "no", output_internal(w) ? "internal" : "external", w->enabled ? "on" : "off");
			first = false;
		}
		return out;
	}
	if (strcmp(verb, "shot") == 0) {   // the area picker (the Print key)
		shot_begin(shell);
		return "ok";
	}
	if (strcmp(verb, "night") == 0) {   // night [on|off|auto|toggle|next] [KELVIN]
		char *arg2 = strtok_r(NULL, " \t\r", &save);
		return style_ctl_night(shell, arg, arg2, out, n);
	}
	if (strcmp(verb, "space") == 0) {   // space: the docked app with the keyboard to a space of its own, or back (Super+M)
		struct toplevel *top = wl_list_empty(&shell->toplevels) ? NULL : wl_container_of(shell->toplevels.next, top, link);
		if (top == NULL || !top->floating || !top->docked) return "error: no docked app has the keyboard";
		dock_toggle_space(top);
		return "ok";
	}
	if (strcmp(verb, "rules") == 0) {   // rules [reload]: the window rules again; how many there are
		if (arg != NULL && strcmp(arg, "reload") == 0) rules_load(shell);
		snprintf(out, n, "ok %d rules", shell->nrules);
		return out;
	}
	if (strcmp(verb, "rename") == 0) {   // rename [NAME]: the current tab (a tmux window); without a name, the prompt
		if (shell->greeter != NULL || shell->dock == NULL) return "error: no session here";
		char cmd[256] = "exec carbonian-rename";
		if (arg != NULL && save != NULL && *save) arg[strlen(arg)] = ' ';   // strtok cut the name at its first space
		if (arg != NULL) {   // the rest of the line is the name; single-quoted for sh
			size_t k = strlen(cmd);
			k += (size_t)snprintf(cmd + k, sizeof cmd - k, " '");
			for (const char *p = arg; *p && k + 6 < sizeof cmd; p++) {
				if ((unsigned char)*p < 0x20) continue;
				if (*p == '\'') k += (size_t)snprintf(cmd + k, sizeof cmd - k, "'\\''");
				else cmd[k++] = *p;
			}
			snprintf(cmd + k, sizeof cmd - k, "'");
		}
		spawn(cmd);
		return "ok";
	}
	if (strcmp(verb, "tabs") == 0) {   // tabs reload: tabs.conf again (what names the tabs)
		if (arg == NULL || strcmp(arg, "reload") != 0) return "error: reload";
		spawn("exec /usr/lib/carbonian/tmux-tabs");
		return "ok reloaded";
	}
	if (strcmp(verb, "filter") == 0) {   // filter [NAME|next|toggle|reload]: the names are filters.conf's and the built-in ones
		return style_ctl_filter(shell, arg, out, n);
	}
	if (strcmp(verb, "style") == 0) {   // style [NAME|next|toggle|reload]: the styles are style.conf's and the built-in ones
		return style_ctl_style(shell, arg, out, n);
	}
	if (strcmp(verb, "vr") == 0 && arg != NULL && strcmp(arg, "home") == 0) {
		// the shell in VR (xr.c): "vr home on|off", or "vr home" for its state
		const char *what = strtok_r(NULL, " \t\r", &save);
		if (what != NULL) {
			if (strcmp(what, "on") == 0) { if (!xr_home_set(shell, true)) return "error: VR home could not start"; }
			else if (strcmp(what, "off") == 0) xr_home_set(shell, false);
			else if (strcmp(what, "recenter") == 0) xr_home_recenter();
			else if (strcmp(what, "stop") == 0) xr_home_stop();
			else if (strcmp(what, "mode") == 0) {
				// mode [hybrid|exclusive|auto|toggle]: exclusive: the screens say "look in the headset", all input VR's
				const char *m = strtok_r(NULL, " \t\r", &save);
				if (m == NULL) {
					snprintf(out, n, "ok %s", xr_home_mode_name());
					return out;
				}
				if (!xr_home_active()) return "error: the VR home is not on";
				if (strcmp(m, "hybrid") == 0) xr_home_mode(shell, 0);
				else if (strcmp(m, "exclusive") == 0) xr_home_mode(shell, 1);
				else if (strcmp(m, "auto") == 0) xr_home_mode(shell, 2);
				else if (strcmp(m, "toggle") == 0) xr_home_mode(shell, strcmp(xr_home_mode_name(), "exclusive") == 0 ? 0 : 1);
				else return "error: vr home mode hybrid, exclusive, auto or toggle";
				snprintf(out, n, "ok %s", xr_home_mode_name());
				return out;
			}
			else if (strcmp(what, "mouse") == 0) {   // mouse [on|off|toggle]: hybrid: the mouse in VR or here
				const char *m = strtok_r(NULL, " \t\r", &save);
				if (!xr_home_active()) return "error: the VR home is not on";
				xr_home_mouse(shell, m == NULL || strcmp(m, "toggle") == 0 ? -1 : strcmp(m, "on") == 0);
			}
			else if (strcmp(what, "reload") == 0) xr_home_reload();
			else if (strcmp(what, "floor") == 0) xr_home_floor();
			else if (strcmp(what, "animate") == 0) {
				// animate WORDS: the rest of the line (spin 30deg/s [x|y|z], bob 5cm 4s, move DX DY DZ 6s, pulse 10% 2s, stop)
				char *rest = save != NULL ? save : "";
				while (*rest == ' ' || *rest == '\t') rest++;
				size_t len = strlen(rest);
				while (len > 0 && (rest[len - 1] == '\r' || rest[len - 1] == '\n' || rest[len - 1] == ' ')) rest[--len] = 0;
				if (len == 0) return "error: vr home animate spin 30deg/s | bob 5cm 4s | move DX DY DZ 6s | pulse 10% 2s | stop";
				if (!xr_home_animate(rest)) return "error: the VR home is not on";
			}
			else if (strcmp(what, "open") == 0) {
				// open CMD: the rest of the line, run; its window (the next to come, within 20 s) in VR
				char *rest = save != NULL ? save : "";
				while (*rest == ' ' || *rest == '\t') rest++;
				size_t len = strlen(rest);
				while (len > 0 && (rest[len - 1] == '\r' || rest[len - 1] == '\n' || rest[len - 1] == ' ')) rest[--len] = 0;
				if (len == 0) return "error: vr home open COMMAND";
				if (!xr_home_open(rest)) return "error: the VR home is not on";
			}
			else if (strcmp(what, "pin") == 0) xr_home_pin(true);
			else if (strcmp(what, "unpin") == 0) xr_home_pin(false);
			else if (strcmp(what, "view") == 0) {
				// view [--real] FILE: a 3D file (OBJ, STL, PLY) in the home; the rest of the line is the file
				char *rest = save != NULL ? save : "";
				while (*rest == ' ' || *rest == '\t') rest++;
				bool real = strncmp(rest, "--real", 6) == 0 && (rest[6] == ' ' || rest[6] == '\t');
				if (real) {
					rest += 6;
					while (*rest == ' ' || *rest == '\t') rest++;
				}
				size_t len = strlen(rest);
				while (len > 0 && (rest[len - 1] == '\r' || rest[len - 1] == '\n' || rest[len - 1] == ' ')) rest[--len] = 0;
				if (len == 0) return "error: vr home view [--real] FILE";
				if (!xr_home_view(rest, real)) return "error: the VR home is not on";
			}
			else if (strcmp(what, "play") == 0) {
				// play [MODE] FILE: the rest of the line is the file (carbonian-ctl makes it absolute)
				static const char *modes[] = {"auto", "flat", "panel", "360", "360tb", "180", "180mono"};
				char *rest = save != NULL ? save : "";
				while (*rest == ' ' || *rest == '\t') rest++;
				int mode = 0;
				for (int m = 0; m < 7; m++) {
					size_t l = strlen(modes[m]);
					if (strncmp(rest, modes[m], l) == 0 && (rest[l] == ' ' || rest[l] == '\t')) {
						mode = m;
						rest += l;
						while (*rest == ' ' || *rest == '\t') rest++;
						break;
					}
				}
				size_t len = strlen(rest);
				while (len > 0 && (rest[len - 1] == '\r' || rest[len - 1] == '\n' || rest[len - 1] == ' ')) rest[--len] = 0;
				if (len == 0) return "error: vr home play [auto|flat|panel|360|360tb|180|180mono] FILE";
				if (!xr_home_play(rest, mode)) return "error: the VR home is not on";
			}
			else if (strcmp(what, "scale") == 0) {
				const char *w = strtok_r(NULL, " \t\r", &save);
				if (w == NULL) return "error: vr home scale WIDTH (metres)";
				xr_home_scale(strtof(w, NULL));
			}
			else return "error: vr home on, off, recenter, scale WIDTH, play [MODE] FILE, stop, view [--real] FILE, pin, unpin, mode [hybrid|exclusive|auto|toggle], mouse [on|off|toggle], reload, floor, animate WORDS or open COMMAND";
		}
		return xr_home_active() ? "ok home on" : "ok home off";
	}
	if (strcmp(verb, "vr") == 0) {   // VR mode: on while an XR session runs (the runtime's session hook)
		if (arg != NULL) {
			if (strcmp(arg, "on") == 0) vr_mode_set(shell, true);
			else if (strcmp(arg, "off") == 0) vr_mode_set(shell, false);
			else return "error: on or off";
		}
		return shell->vr_active ? "ok on" : "ok off";
	}
	if (strcmp(verb, "power") == 0) {   // the screens off and on again (idle), the layout kept
		if (arg == NULL) return shell->powered_off ? "ok off" : "ok on";
		bool off = strcmp(arg, "off") == 0;
		if (!off && strcmp(arg, "on") != 0) return "error: on or off";
		if (off == shell->powered_off) return off ? "ok off" : "ok on";
		struct output *o;
		wl_list_for_each(o, &shell->outputs, link) {
			struct wlr_box b = {0};
			wlr_output_layout_get_box(shell->output_layout, o->wlr_output, &b);
			if (wlr_box_empty(&b)) continue;   // left out by the mode: stays as it is
			if (off && o->wlr_output->enabled) {
				struct wlr_output_state st;
				wlr_output_state_init(&st);
				wlr_output_state_set_enabled(&st, false);
				wlr_output_commit_state(o->wlr_output, &st);
				wlr_output_state_finish(&st);
			} else if (!off && !o->wlr_output->enabled) {
				output_turn_on(shell, o->wlr_output, NULL);
			}
		}
		shell->powered_off = off;
		if (!off) night_reapply(shell);
		return off ? "ok off" : "ok on";
	}
	if (shell->locked && strcmp(verb, "state") != 0) return "error: locked";
	struct sheet *sheet = strcmp(verb, "drawer") == 0 ? &shell->drawer : strcmp(verb, "widgets") == 0 ? &shell->widgets :
		strcmp(verb, "quick") == 0 ? &shell->quick : strcmp(verb, "launcher") == 0 ? &shell->launcher :
		strcmp(verb, "hotspot") == 0 ? &shell->hotspot : strcmp(verb, "monitor") == 0 ? &shell->monitor : NULL;
	bool want;
	if (strcmp(verb, "hotspot") == 0 && arg != NULL && strcmp(arg, "reload") == 0) {   // hotspot.conf again
		hotspot_conf_load(shell);
		if (shell->hotspot.top != NULL) sheet_resize(&shell->hotspot);
		if (shell->monitor.top != NULL) sheet_resize(&shell->monitor);
		return "ok reloaded";
	}
	if (sheet == &shell->widgets && arg != NULL && strcmp(arg, "reload") == 0 && !widgets_enabled(true)) {
		// widgets.conf now says "enabled no": put the panel away and end its tmux session (its programs go;
		// the terminal goes with it, and sheet_gone forgets it)
		if (sheet->open) sheet_set(sheet, false);
		spawn("tmux kill-session -t widgets 2>/dev/null");
		return "ok reloaded (widgets off)";
	}
	if (sheet != NULL && arg != NULL && strcmp(arg, "reload") == 0) {   // a panel's programs start again (its tmux panes are respawned): after changing a widget
		char cmd[256];
		snprintf(cmd, sizeof cmd, "tmux list-panes -t '%s' -F '#{pane_id}' | while read p; do tmux respawn-pane -k -t \"$p\"; done", sheet->name);
		spawn(cmd);
		return "ok reloaded";
	}
	if (sheet != NULL || strcmp(verb, "overview") == 0) {
		if (shell->greeter != NULL || shell->dock == NULL) return "error: no session here";
		bool now = sheet != NULL ? sheet->open : overview_up(shell);
		if (!ctl_want(arg, now, &want)) return "error: open or close";
		if (sheet == &shell->widgets && want && !widgets_enabled(false)) return "error: the widgets are off (widgets.conf: enabled no)";
		if (sheet != NULL) sheet_set(sheet, want);
		else if (want != now) want ? overview_open(shell) : overview_close(shell);
		return want ? "ok open" : "ok closed";
	}
	if (strcmp(verb, "palette") == 0) {
		handle_palette_signal(0, shell);
		return "ok";
	}
	if (strcmp(verb, "dnd") == 0) {   // do not disturb: on, off, toggle
		if (arg != NULL) {
			if (strcmp(arg, "on") == 0) toasts_dnd_set(shell, true);
			else if (strcmp(arg, "off") == 0) toasts_dnd_set(shell, false);
			else if (strcmp(arg, "toggle") == 0) toasts_dnd_set(shell, !shell->dnd);
			else return "error: on, off or toggle";
		}
		return shell->dnd ? "ok on" : "ok off";
	}
	if (strcmp(verb, "toasts") == 0) {   // top|bottom, pile|queue, or next: the four in turn
		if (arg != NULL) {
			if (!toasts_style(shell, arg)) return "error: top, bottom, pile, queue or next";
		}
		snprintf(out, n, "ok %s %s", shell->toast_bottom ? "bottom" : "top", shell->toast_queue ? "queue" : "pile");
		return out;
	}
	if (strcmp(verb, "animations") == 0) {
		if (arg != NULL) {
			int found = -1;
			for (int i = 0; i < ANIM_MODES; i++) if (strcmp(arg, anim_names[i]) == 0) found = i;
			if (strcmp(arg, "next") == 0) found = (anim_index() + 1) % ANIM_MODES;
			if (found < 0) return "error: normal, fast, reduced, off or next";
			anim_set(found);
			anim_save();
			anim_tell_apps();
		}
		snprintf(out, n, "ok %s", anim_names[anim_index()]);
		return out;
	}
	if (strcmp(verb, "hints") == 0) {
		if (arg != NULL && strcmp(arg, "on") != 0 && strcmp(arg, "off") != 0) return "error: on or off";
		if (arg != NULL) {
			shell->hints_off = strcmp(arg, "off") == 0;
			hints_save(shell);
			if (shell->hints_off) hints_hide(shell);
		}
		return shell->hints_off ? "ok off" : "ok on";
	}
	if (strcmp(verb, "touchpad") == 0) {   // touchpad [on|off|toggle]
		if (arg != NULL && strcmp(arg, "on") != 0 && strcmp(arg, "off") != 0 && strcmp(arg, "toggle") != 0) return "error: on, off or toggle";
		if (arg != NULL) touchpad_set(strcmp(arg, "toggle") == 0 ? !touchpad_off : strcmp(arg, "off") == 0);
		return touchpad_off ? "ok off" : "ok on";
	}
	if (strcmp(verb, "screen") == 0) return vscreen_ctl(shell, arg, &save, out, n);   // screen add|remove|list
	if (strcmp(verb, "pointer") == 0) {   // where the pointer is, in layout pixels (read-only)
		snprintf(out, n, "ok pointer %.0f %.0f", shell->cursor->x, shell->cursor->y);
		return out;
	}
	if (strcmp(verb, "display") == 0 && arg != NULL && (strcmp(arg, "layout") == 0 || strcmp(arg, "place") == 0)) return layout_ctl(shell, arg, &save, out, n);
	if (strcmp(verb, "display") == 0) return screens_set(shell, arg, strtok_r(NULL, " \t\r", &save), out, n);
	if (strcmp(verb, "windows") == 0) {   // windows: one line per mapped window (read-only; tests/windows.sh)
		// pid=P id=N x= y= w= h= (the geometry, on screen) fx= fy= fw= fh= (with its frame) flags=a,b app_id=A title=T
		size_t used = (size_t)snprintf(out, n, "ok windows");
		struct toplevel *t;
		wl_list_for_each(t, &shell->toplevels, link) {
			if (t->sheet != NULL || used + 300 >= n) continue;
			struct wlr_xdg_toplevel *xt = t->xdg_toplevel;
			int x, y, fx, fy, B = frame_border(t->frame), T = t->frame ? frame_title_height(t->frame) : 0;
			wlr_scene_node_coords(&t->scene_tree->node, &x, &y);
			wlr_scene_node_coords(&t->frame_tree->node, &fx, &fy);
			int w = xt->base->geometry.width, h = xt->base->geometry.height;
			char flags[140] = "";
			const struct { bool on; const char *name; } fl[] = {
				{t->floating, "floating"}, {t->docked, "docked"}, {t->console, "console"}, {t->minimized, "minimized"},
				{t->maximized, "maximized"}, {t->fullscreen, "fullscreen"}, {t->screen_term, "screen_term"}, {xt->parent != NULL, "parent"},
				{wlr_xdg_dialog_v1_try_from_wlr_xdg_toplevel(xt) != NULL, "dialog"}, {t->frame != NULL, "frame"}};
			for (size_t i = 0; i < sizeof fl / sizeof fl[0]; i++)
				if (fl[i].on) snprintf(flags + strlen(flags), sizeof flags - strlen(flags), "%s%s", flags[0] ? "," : "", fl[i].name);
			used += (size_t)snprintf(out + used, n - used, "\nwin pid=%d id=%u x=%d y=%d w=%d h=%d fx=%d fy=%d fw=%d fh=%d flags=%s app_id=%s title=%s",
				(int)t->pid, wl_resource_get_id(xt->resource), x, y, w, h, fx, fy, w + 2 * B, h + 2 * B + T,
				flags[0] ? flags : "-", xt->app_id ? xt->app_id : "-", xt->title ? xt->title : "");
		}
		// the panels: sheet name=N open=0|1 shown=0|1 (its tree enabled) suspended=0|1 (the state last sent)
		struct sheet *sh[] = {&shell->drawer, &shell->widgets, &shell->quick, &shell->launcher, &shell->hotspot, &shell->monitor};
		for (size_t i = 0; i < sizeof sh / sizeof sh[0]; i++) {
			if (sh[i]->top == NULL || used + 100 >= n) continue;
			used += (size_t)snprintf(out + used, n - used, "\nsheet name=%s pid=%d open=%d shown=%d suspended=%d", sh[i]->name,
				(int)sh[i]->top->pid, sh[i]->open, sh[i]->top->frame_tree->node.enabled, sh[i]->top->xdg_toplevel->scheduled.suspended);
		}
		return out;
	}
	if (strcmp(verb, "state") == 0) {
		state_line(shell, out, n);
		return out;
	}
	return "error: unknown (widgets, drawer, quick, launcher, hotspot, monitor, overview, palette, display, hints, touchpad, animations, toasts, toast, dnd, windows, state, watch)";
}

static int ctl_readable(int fd, uint32_t mask, void *data) {
	struct ctl_client *c = data;
	ssize_t r = (mask & WL_EVENT_READABLE) ? read(fd, c->buf + c->len, sizeof c->buf - 1 - c->len) : 0;
	if (r <= 0) {
		ctl_close(c);
		return 0;
	}
	if (c->watch) {   // a watcher has nothing more to ask: what it sends is dropped
		c->len = 0;
		return 0;
	}
	c->len += (size_t)r;
	c->buf[c->len] = 0;
	char *nl = strchr(c->buf, '\n');
	if (nl == NULL && c->len < sizeof c->buf - 1) return 0;   // the rest of the line is coming
	if (nl != NULL) *nl = 0;
	if (strcmp(c->buf, "watch") == 0 || strcmp(c->buf, "watch\r") == 0) {
		c->watch = true;
		c->len = 0;
		wl_list_insert(&watchers, &c->link);
		char now[256];
		state_line(c->shell, now, sizeof now);
		watch_tell(c, now);   // false: already closed
		return 0;
	}
	char out[4096];
	const char *reply = ctl_run(c->shell, c->buf, out, sizeof out);
	char line[4160];
	int len = snprintf(line, sizeof line, "%s\n", reply);
	if (write(fd, line, (size_t)len) < 0) { /* it went away: nothing to tell */ }
	struct shell *shell = c->shell;
	ctl_close(c);
	ctl_notify(shell);   // a panel opened or closed by this command (the screens may be off: no frame)
	return 0;
}

static int ctl_accept(int fd, uint32_t mask, void *data) {
	struct shell *shell = data;
	int cfd = accept(fd, NULL, NULL);
	if (cfd < 0) return 0;
	fcntl(cfd, F_SETFD, FD_CLOEXEC);
	fcntl(cfd, F_SETFL, O_NONBLOCK);
	struct ctl_client *c = calloc(1, sizeof(*c));
	if (c == NULL) {
		close(cfd);
		return 0;
	}
	c->shell = shell;
	c->fd = cfd;
	c->source = wl_event_loop_add_fd(wl_display_get_event_loop(shell->display), cfd, WL_EVENT_READABLE,
		ctl_readable, c);
	return 0;
}

// the socket, owner only; path gets where it is (empty when there is none)
void ctl_listen(struct shell *shell, char *path, size_t n) {
	const char *rt = getenv("XDG_RUNTIME_DIR");
	struct sockaddr_un addr = {.sun_family = AF_UNIX};
	path[0] = 0;
	if (rt == NULL || snprintf(addr.sun_path, sizeof addr.sun_path, "%s/carbonian-shell.sock", rt) >= (int)sizeof addr.sun_path)
		return;
	// another carbonian-shell answers there (one started by hand inside a session): its socket is left
	// alone, or this shell would take it and, failing to start, unlink it on its way out (main), leaving
	// the session that runs deaf to carbonian-ctl, its panels and its widgets
	int probe = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (probe >= 0) {
		bool live = connect(probe, (struct sockaddr *)&addr, sizeof addr) == 0;
		close(probe);
		if (live) {
			wlr_log(WLR_ERROR, "control socket %s: another carbonian-shell answers there; left to it", addr.sun_path);
			return;
		}
	}
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0) return;
	unlink(addr.sun_path);
	mode_t old = umask(0177);
	bool ok = bind(fd, (struct sockaddr *)&addr, sizeof addr) == 0 && listen(fd, 8) == 0;
	umask(old);
	if (!ok) {
		wlr_log(WLR_ERROR, "control socket %s: %s", addr.sun_path, strerror(errno));
		close(fd);
		return;
	}
	wl_event_loop_add_fd(wl_display_get_event_loop(shell->display), fd, WL_EVENT_READABLE, ctl_accept, shell);
	snprintf(path, n, "%s", addr.sun_path);
}
