// The screen's look: night light (gamma tables), colour filter, styles (the CRT look, the curve),
// the user's post shaders, and where the pointer is on a curved picture (ptr_x/ptr_y). Moved
// verbatim out of carbonian-shell.c; the verbs night, filter and style of the control socket
// (style_ctl_*) are the old bodies of ctl_run.
//
// Owners (architecture.md S1 to S3):
//  - shell->night_timer, shell->filter_timer, shell->post_timer: created lazily by night_kick,
//    filter_go and crt_go, re-armed by their own tick functions. No teardown today (the display's
//    destruction ends the loop); the module adds no wl_listener.
//  - each output's `night` colour transform (struct output, ref counted): set by night_gamma, which
//    gives every output its own reference; the core releases it with the output.
//  - FILTERS, CRTS, CRT_OV_*: static tables read from filters.conf and style.conf, not freed.
//  - the shader text read by shader_read: malloc'd and freed in crt_go, after the renderer has
//    taken it.
//  - the hooks (filter_set, crt_set, curve_set, post_*, scanout_set) are function pointers found
//    by dlsym in filter_init; NULL on a stock wlroots, and every use checks them.
//  - ~/.config/carbonian/{night,filter,style}: read at start (night_load, filter_init), written when
//    the control socket changes them.
#define _POSIX_C_SOURCE 200809L
#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wlr/render/color.h>
#include <wlr/render/gles2.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/util/log.h>

#include "anim.h"
#include "shell.h"
#include "style.h"

// ---- a curved screen: where the pointer is on the picture is not where it is in the layout. The renderer
// shows, at a position c of an output (-1..1 on each axis), what is at s = c * (1 + k * (cy^2, cx^2)) of the
// layout; the pointer sits where the user sees it (the cursor's position), and acts on what is there ----
static void ptr_map(struct shell *shell, double *x, double *y) {
	*x = shell->cursor->x;
	*y = shell->cursor->y;
	if (shell->crt_curve <= 0) return;
	struct wlr_output *wo = wlr_output_layout_output_at(shell->output_layout, *x, *y);
	if (wo == NULL) return;
	struct wlr_box b = {0};
	wlr_output_layout_get_box(shell->output_layout, wo, &b);
	if (b.width <= 0 || b.height <= 0) return;
	double cx = (*x - b.x) / b.width * 2 - 1, cy = (*y - b.y) / b.height * 2 - 1, k = shell->crt_curve;
	double sx = cx * (1 + k * cy * cy), sy = cy * (1 + k * cx * cx);
	sx = sx < -1 ? -1 : (sx > 1 ? 1 : sx);
	sy = sy < -1 ? -1 : (sy > 1 ? 1 : sy);
	*x = b.x + (sx + 1) / 2 * (b.width - 1);
	*y = b.y + (sy + 1) / 2 * (b.height - 1);
}

double ptr_x(struct shell *shell) { double x, y; ptr_map(shell, &x, &y); return x; }
double ptr_y(struct shell *shell) { double x, y; ptr_map(shell, &x, &y); return y; }

// ---- night light: the screens' gamma tables, warmer (a colour temperature, 6500 K is neutral);
// on, off, or between two times of day; changes fade over two seconds ----

#define NIGHT_FADE_MS 2000

static void kelvin_rgb(double k, double *r, double *g, double *b) {   // the usual blackbody fit
	double t = k / 100;
	*r = t <= 66 ? 1 : fmin(1, 329.698727446 * pow(t - 60, -0.1332047592) / 255);
	*g = t <= 66 ? fmin(1, (99.4708025861 * log(t) - 161.1195681661) / 255) : fmin(1, 288.1221695283 * pow(t - 60, -0.0755148492) / 255);
	*b = t >= 66 ? 1 : t <= 19 ? 0 : fmin(1, (138.5177312231 * log(t - 10) - 305.0447927307) / 255);
}

static void night_gamma(struct shell *shell, double kelvin) {
	double r, g, b, nr, ng, nb;
	kelvin_rgb(kelvin, &r, &g, &b);
	kelvin_rgb(6500, &nr, &ng, &nb);   // 6500 K: the colours as they are
	r = fmin(1, r / nr); g = fmin(1, g / ng); b = fmin(1, b / nb);
	// one table for every screen, given to the scene with each frame (wlr_scene_output_commit):
	// never a commit of its own, which raced the screens' page flips
	struct wlr_color_transform *tr = NULL;
	if (kelvin < 6499) {
		enum { N = 256 };
		uint16_t lut[3 * N];
		for (int i = 0; i < N; i++) {
			double v = (double)i / (N - 1) * 65535;
			lut[i] = (uint16_t)(v * r);
			lut[N + i] = (uint16_t)(v * g);
			lut[2 * N + i] = (uint16_t)(v * b);
		}
		tr = wlr_color_transform_init_lut_3x1d(N, lut, lut + N, lut + 2 * N);
	}
	struct output *o;
	wl_list_for_each(o, &shell->outputs, link) {
		if (o->night != NULL) wlr_color_transform_unref(o->night);
		o->night = tr != NULL ? wlr_color_transform_ref(tr) : NULL;
		o->night_dirty = true;
		if (o->wlr_output->enabled) wlr_output_schedule_frame(o->wlr_output);
	}
	if (tr != NULL) wlr_color_transform_unref(tr);
	shell->night_cur = kelvin;
}

static bool night_now(struct shell *shell) {
	if (shell->night_mode != 2) return shell->night_mode == 1;
	time_t t = time(NULL);
	struct tm lt;
	localtime_r(&t, &lt);
	int m = lt.tm_hour * 60 + lt.tm_min;
	return shell->night_from <= shell->night_to ? (m >= shell->night_from && m < shell->night_to)
		: (m >= shell->night_from || m < shell->night_to);
}

static int night_tick(void *data) {
	struct shell *shell = data;
	double goal = night_now(shell) ? shell->night_temp : 6500;
	if (goal != shell->night_goal) {   // a new goal: fade there from where it is
		shell->night_goal = goal;
		shell->night_start_k = shell->night_cur;
		shell->night_fade_start = now_ms();
	}
	if (shell->night_cur != goal) {
		double t = (now_ms() - shell->night_fade_start) / (double)NIGHT_FADE_MS;
		if (t >= 1 || anim_factor == 0) t = 1;
		night_gamma(shell, shell->night_start_k + (goal - shell->night_start_k) * t);
		wl_event_source_timer_update(shell->night_timer, t >= 1 ? 30000 : 50);
		return 0;
	}
	wl_event_source_timer_update(shell->night_timer, 30000);   // auto: the time is looked at again
	return 0;
}

static void night_path(char *path, size_t n) {
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && xdg[0]) snprintf(path, n, "%s/carbonian/night", xdg);
	else if (home) snprintf(path, n, "%s/.config/carbonian/night", home);
	else path[0] = 0;
}

// ~/.config/carbonian/night: "off", "on 4000", or "auto 4000 20:00 06:30"
void night_load(struct shell *shell) {
	shell->night_mode = 0;
	shell->night_temp = 4000;
	shell->night_from = 20 * 60;
	shell->night_to = 6 * 60 + 30;
	shell->night_cur = shell->night_goal = 6500;
	if (shell->greeter_mode) return;
	char path[512], mode[8] = "";
	int k = 0, h1 = 0, m1 = 0, h2 = 0, m2 = 0;
	night_path(path, sizeof path);
	FILE *f = path[0] ? fopen(path, "r") : NULL;
	if (f == NULL) return;
	int got = fscanf(f, "%7s %d %d:%d %d:%d", mode, &k, &h1, &m1, &h2, &m2);
	fclose(f);
	shell->night_mode = strcmp(mode, "on") == 0 ? 1 : strcmp(mode, "auto") == 0 ? 2 : 0;
	if (got >= 2 && k >= 1500 && k <= 6500) shell->night_temp = k;
	if (got >= 6) { shell->night_from = h1 * 60 + m1; shell->night_to = h2 * 60 + m2; }
}

static void night_save(struct shell *shell) {
	char path[512], dir[512];
	night_path(path, sizeof path);
	if (!path[0]) return;
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) { *slash = 0; mkdir(dir, 0755); }
	FILE *f = fopen(path, "w");
	if (f == NULL) return;
	static const char *names[] = {"off", "on", "auto"};
	fprintf(f, "%s %d %02d:%02d %02d:%02d\n", names[shell->night_mode], shell->night_temp,
		shell->night_from / 60, shell->night_from % 60, shell->night_to / 60, shell->night_to % 60);
	fclose(f);
}

void night_kick(struct shell *shell) {
	if (shell->night_timer == NULL) {
		shell->night_timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), night_tick, shell);
	}
	wl_event_source_timer_update(shell->night_timer, 1);
}

// a screen turned on again (power, a mode, hotplug) has a neutral table: warm again at once
void night_reapply(struct shell *shell) {
	if (shell->night_cur < 6500) night_gamma(shell, shell->night_cur);
}

// ---- colour filter: everything the screens show in grey, e-ink, sepia...: rgb' = M * rgb + S * alpha
// in the GLES2 renderer's shaders (Carbonian's wlroots patch: wlr_gles2_renderer_set_color_filter;
// the stock wlroots has none, and then the filter says so). No extra pass over the screen. Changes
// fade over a third of a second; direct scanout (which would bypass the renderer) is off while
// a filter is on. The choice is one word in ~/.config/carbonian/filter ----

#define FILTER_FADE_MS 350
#define LUM(g) (g) * 0.2126f, (g) * 0.7152f, (g) * 0.0722f

struct filter_def {
	char name[32];
	float m[9], s[3];
};

static const struct filter_def FILTERS_BUILTIN[] = {
	{"off",       {1, 0, 0, 0, 1, 0, 0, 0, 1}, {0, 0, 0}},
	{"grayscale", {LUM(1), LUM(1), LUM(1)}, {0, 0, 0}},
	// e-ink: grey on paper: blacks lifted to a dark grey, whites pulled down to a warm light grey
	{"eink",      {LUM(0.80f), LUM(0.80f), LUM(0.77f)}, {0.100f, 0.095f, 0.080f}},
	{"sepia",     {0.291f, 0.569f, 0.140f, 0.258f, 0.508f, 0.124f, 0.201f, 0.395f, 0.097f}, {0, 0, 0}},
	{"invert",    {-1, 0, 0, 0, -1, 0, 0, 0, -1}, {1, 1, 1}},
};
#define MAX_FILTERS 24

// the table in use: the built-in ones, then those of filters.conf (a name already there is replaced;
// "off" never is)
static struct filter_def FILTERS[MAX_FILTERS];
static int NFILTERS;

// filters.conf (/etc/carbonian, then ~/.config/carbonian), one per line:
//   filter NAME m11 m12 m13 m21 m22 m23 m31 m32 m33 [s1 s2 s3]     rgb' = M * rgb + S * alpha
static void filters_load(void) {
	NFILTERS = (int)(sizeof FILTERS_BUILTIN / sizeof FILTERS_BUILTIN[0]);
	memcpy(FILTERS, FILTERS_BUILTIN, sizeof FILTERS_BUILTIN);
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	char user[512] = "";
	if (xdg && xdg[0]) snprintf(user, sizeof user, "%s/carbonian/filters.conf", xdg);
	else if (home) snprintf(user, sizeof user, "%s/.config/carbonian/filters.conf", home);
	const char *files[] = {"/etc/carbonian/filters.conf", user};
	for (int k = 0; k < 2; k++) {
		FILE *f = files[k][0] ? fopen(files[k], "r") : NULL;
		if (f == NULL) continue;
		char line[300];
		while (fgets(line, sizeof line, f)) {
			char key[16], name[32];
			float v[12] = {0};
			if (line[0] == '#') continue;
			int got = sscanf(line, "%15s %31s %f %f %f %f %f %f %f %f %f %f %f %f", key, name,
				&v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &v[9], &v[10], &v[11]);
			if (got < 11 || strcmp(key, "filter") != 0 || strcmp(name, "off") == 0 ||
					strcmp(name, "next") == 0 || strcmp(name, "toggle") == 0 || strcmp(name, "reload") == 0) continue;
			int at = -1;
			for (int i = 1; i < NFILTERS; i++) if (strcmp(FILTERS[i].name, name) == 0) at = i;
			if (at < 0) {
				if (NFILTERS >= MAX_FILTERS) continue;
				at = NFILTERS++;
			}
			snprintf(FILTERS[at].name, sizeof FILTERS[at].name, "%s", name);
			memcpy(FILTERS[at].m, v, sizeof FILTERS[at].m);
			memcpy(FILTERS[at].s, v + 9, sizeof FILTERS[at].s);   // zeros when the line has no shift
		}
		fclose(f);
	}
}

static void filter_apply(struct shell *shell, const float *m, const float *sh) {
	if (shell->filter_set == NULL) return;
	shell->filter_set(shell->renderer, m, sh);
	struct output *o;
	wl_list_for_each(o, &shell->outputs, link) {   // nothing on screen changed as far as the scene knows
		struct wlr_scene_output *so = wlr_scene_get_scene_output(shell->scene, o->wlr_output);
		if (so != NULL) wlr_damage_ring_add_whole(&so->damage_ring);
		if (o->wlr_output->enabled) wlr_output_schedule_frame(o->wlr_output);
	}
}

static int filter_tick(void *data) {
	struct shell *shell = data;
	const struct filter_def *to = &FILTERS[shell->filter];
	double t = (now_ms() - shell->filter_start) / (double)FILTER_FADE_MS;
	if (t >= 1) {
		memcpy(shell->filter_cur_m, to->m, sizeof to->m);
		memcpy(shell->filter_cur_s, to->s, sizeof to->s);
		filter_apply(shell, to->m, to->s);
		if (shell->scanout_set != NULL) shell->scanout_set(shell->scene, shell->filter == 0 && shell->crt == 0);
		return 0;
	}
	double e = t * t * (3 - 2 * t);
	for (int i = 0; i < 9; i++) shell->filter_cur_m[i] = shell->filter_from_m[i] + (to->m[i] - shell->filter_from_m[i]) * e;
	for (int i = 0; i < 3; i++) shell->filter_cur_s[i] = shell->filter_from_s[i] + (to->s[i] - shell->filter_from_s[i]) * e;
	filter_apply(shell, shell->filter_cur_m, shell->filter_cur_s);
	wl_event_source_timer_update(shell->filter_timer, 16);
	return 0;
}

// go to filter index i: fade there from where the screens are now (or at once)
static void filter_go(struct shell *shell, int i, bool fade) {
	shell->filter = i;
	if (shell->filter_timer == NULL) {
		shell->filter_timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), filter_tick, shell);
	}
	memcpy(shell->filter_from_m, shell->filter_cur_m, sizeof shell->filter_cur_m);
	memcpy(shell->filter_from_s, shell->filter_cur_s, sizeof shell->filter_cur_s);
	shell->filter_start = fade ? now_ms() : now_ms() - FILTER_FADE_MS;
	if (i != 0 && shell->scanout_set != NULL) shell->scanout_set(shell->scene, false);
	wl_event_source_timer_update(shell->filter_timer, 1);
}

static void filter_path(char *path, size_t n) {
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	path[0] = 0;
	if (xdg && xdg[0]) snprintf(path, n, "%s/carbonian/filter", xdg);
	else if (home) snprintf(path, n, "%s/.config/carbonian/filter", home);
}

static void filter_save(struct shell *shell) {
	char path[512], dir[512];
	filter_path(path, sizeof path);
	if (!path[0]) return;
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) { *slash = 0; mkdir(dir, 0755); }
	FILE *f = fopen(path, "w");
	if (f == NULL) return;
	fprintf(f, "%s\n", FILTERS[shell->filter].name);
	fclose(f);
}


// ---- styles: the CRT look: scanlines, a colour mask and darker corners over everything the screens show,
// computed per pixel in the same shaders as the colour filter (wlr_gles2_renderer_set_crt: no extra
// pass). A setting of its own, next to the palette, the colour filter and the night light: styles are
// named in style.conf; the choice is one word in ~/.config/carbonian/style ----

struct crt_def {
	char name[32];
	float scan, period, mask, vignette, boost, glow;   // boost: the light's gain (1: none), glow: the spill of light
	float curve;                                       // the tube's bow (0: flat; 0.04 is a gentle one)
	char shader[40];                                   // a post-processing shader of the user's (shaders/NAME.frag), or none
};

static const struct crt_def CRTS_BUILTIN[] = {
	{"off",       0,     3, 0,     0,     1,     0,     0, ""},
	{"scanlines", 0.30f, 3, 0,     0,     1,     0,     0, ""},      // a dark row every third one
	{"soft",      0.15f, 2, 0,     0.20f, 1,     0,     0, ""},      // a fine, light grain and a little shade in the corners
	{"crt",       0.35f, 3, 0.25f, 0.45f, 1,     0,     0, ""},      // the lot
	{"aperture",  0,     3, 0.55f, 0.25f, 1,     0,     0, ""},      // a colour mask in columns, no scanlines
	{"phosphor",  0.35f, 4, 0.12f, 0.40f, 1.18f, 0.30f, 0, ""},      // a dark row every fourth one, the light paid back, a glow
	{"tube",      0.35f, 4, 0.12f, 0.40f, 1.18f, 0.30f, 0.04f, ""},  // the same on a curved screen
};
#define MAX_CRTS 16
static struct crt_def CRTS[MAX_CRTS];
static int NCRTS;
// settings of their own in style.conf ("glow high", "boost 120%"): they replace that value of whatever style is on
// (negative: not set); the quick settings' more screen (carbonian-tweaks) writes them
static float CRT_OV_GLOW = -1, CRT_OV_BOOST = -1, CRT_OV_CURVE = -1;
static char CRT_OV_SHADER[40];   // "shader NAME|off" on a line of its own; empty: the style's own

// style.conf (/etc/carbonian, then ~/.config/carbonian), one per line:
//   style NAME  scan 30%  period 3  mask 0%  vignette 0%  boost 100%  glow 0%  curve 0%  shader NAME   (left out: zero; period 3, boost 100%)
static float crt_glow_word(const char *w) {   // off, low, medium, high, or a percentage
	if (strcmp(w, "off") == 0) return 0;
	if (strcmp(w, "low") == 0) return 0.15f;
	if (strcmp(w, "medium") == 0) return 0.30f;
	if (strcmp(w, "high") == 0) return 0.50f;
	return -2;
}

static float crt_value(const char *w) {
	char *end;
	float v = strtof(w, &end);
	if (end != w && *end == '%') v /= 100;
	return v;
}

static void crts_load(void) {
	NCRTS = (int)(sizeof CRTS_BUILTIN / sizeof CRTS_BUILTIN[0]);
	memcpy(CRTS, CRTS_BUILTIN, sizeof CRTS_BUILTIN);
	CRT_OV_GLOW = CRT_OV_BOOST = CRT_OV_CURVE = -1;
	CRT_OV_SHADER[0] = 0;
	char user[512] = "";
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && xdg[0]) snprintf(user, sizeof user, "%s/carbonian/style.conf", xdg);
	else if (home) snprintf(user, sizeof user, "%s/.config/carbonian/style.conf", home);
	const char *files[] = {"/etc/carbonian/style.conf", user};
	for (int i = 0; i < 2; i++) {
		FILE *f = files[i][0] ? fopen(files[i], "r") : NULL;
		if (f == NULL) continue;
		char line[256];
		while (fgets(line, sizeof line, f)) {
			if (line[0] == '#') continue;
			char *tok[24];
			int nt = 0;
			for (char *w = strtok(line, " \t\r\n"); w != NULL && nt < 24; w = strtok(NULL, " \t\r\n")) tok[nt++] = w;
			if (nt == 2 && strcmp(tok[0], "glow") == 0) {   // "glow low|medium|high|off|N%" over whatever style is on
				float g = crt_glow_word(tok[1]);
				if (g == -2) g = crt_value(tok[1]);
				CRT_OV_GLOW = g < 0 ? -1 : (g > 1 ? 1 : g);   // "style" (or anything else) leaves it to the style
				continue;
			}
			if (nt == 2 && strcmp(tok[0], "curve") == 0) {   // "curve off|subtle|medium|strong|N%" over whatever style is on
				float c = strcmp(tok[1], "off") == 0 ? 0 : strcmp(tok[1], "subtle") == 0 ? 0.025f :
					strcmp(tok[1], "medium") == 0 ? 0.05f : strcmp(tok[1], "strong") == 0 ? 0.08f : crt_value(tok[1]);
				CRT_OV_CURVE = (c >= 0 && c <= 0.2f && strcmp(tok[1], "style") != 0) ? c : -1;
				continue;
			}
			if (nt == 2 && strcmp(tok[0], "shader") == 0) {   // "shader NAME" (a file of shaders/), "off", or "style"
				snprintf(CRT_OV_SHADER, sizeof CRT_OV_SHADER, "%s", strcmp(tok[1], "style") == 0 ? "" : tok[1]);
				continue;
			}
			if (nt == 2 && strcmp(tok[0], "boost") == 0) {   // "boost 120%" the same
				float b = crt_value(tok[1]);
				CRT_OV_BOOST = (b >= 0.5f && b <= 2) ? b : -1;
				continue;
			}
			if (nt < 2 || strcmp(tok[0], "style") != 0 || strcmp(tok[1], "off") == 0) continue;
			struct crt_def d = {.period = 3, .boost = 1};
			snprintf(d.name, sizeof d.name, "%s", tok[1]);
			for (int k = 2; k + 1 < nt; k += 2) {
				float v = crt_value(tok[k + 1]);
				if (strcmp(tok[k], "scan") == 0) d.scan = v;
				else if (strcmp(tok[k], "period") == 0) d.period = v;
				else if (strcmp(tok[k], "mask") == 0) d.mask = v;
				else if (strcmp(tok[k], "vignette") == 0) d.vignette = v;
				else if (strcmp(tok[k], "boost") == 0) d.boost = v;
				else if (strcmp(tok[k], "glow") == 0) d.glow = v;
				else if (strcmp(tok[k], "curve") == 0) d.curve = v;
				else if (strcmp(tok[k], "shader") == 0) snprintf(d.shader, sizeof d.shader, "%s", tok[k + 1]);
			}
			int at = -1;
			for (int j = 1; j < NCRTS; j++) if (strcmp(CRTS[j].name, d.name) == 0) at = j;
			if (at < 0) {
				if (NCRTS >= MAX_CRTS) continue;
				at = NCRTS++;
			}
			CRTS[at] = d;
		}
		fclose(f);
	}
}

static void crt_path(char *path, size_t n) {
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	path[0] = 0;
	if (xdg && xdg[0]) snprintf(path, n, "%s/carbonian/style", xdg);
	else if (home) snprintf(path, n, "%s/.config/carbonian/style", home);
}

static void crt_save(struct shell *shell) {
	char path[512], dir[512];
	crt_path(path, sizeof path);
	if (!path[0]) return;
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) { *slash = 0; mkdir(dir, 0755); }
	FILE *f = fopen(path, "w");
	if (f == NULL) return;
	fprintf(f, "%s\n", CRTS[shell->crt].name);
	fclose(f);
}

// the user's shaders: shaders/NAME.frag in ~/.config/carbonian, /etc/carbonian, /usr/share/carbonian (the first
// that is there): a fragment shader for the second drawing (see /usr/share/carbonian/shaders/README). NAME is
// letters, digits, - _ . only; the file at most 64 KB. A shader that uses `time` gets 30 frames a second.
static char *shader_read(const char *name) {
	if (name[0] == 0 || strcmp(name, "off") == 0 || strlen(name) > 36) return NULL;
	for (const char *c = name; *c; c++) {
		if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '-' || *c == '_' || *c == '.')) return NULL;
	}
	if (name[0] == '.') return NULL;
	char user[512] = "", path[560];
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && xdg[0]) snprintf(user, sizeof user, "%s/carbonian/shaders", xdg);
	else if (home) snprintf(user, sizeof user, "%s/.config/carbonian/shaders", home);
	const char *dirs[] = {user, "/etc/carbonian/shaders", "/usr/share/carbonian/shaders"};
	for (int i = 0; i < 3; i++) {
		if (!dirs[i][0]) continue;
		snprintf(path, sizeof path, "%s/%s.frag", dirs[i], name);
		FILE *f = fopen(path, "r");
		if (f == NULL) continue;
		char *buf = malloc(65537);
		size_t n = buf ? fread(buf, 1, 65536, f) : 0;
		fclose(f);
		if (buf == NULL || n == 0) { free(buf); continue; }
		buf[n] = 0;
		return buf;
	}
	return NULL;
}

static int post_tick(void *data) {
	struct shell *shell = data;
	if (!shell->post_user) return 0;
	struct output *o;
	wl_list_for_each(o, &shell->outputs, link) {
		if (o->wlr_output->enabled) wlr_output_schedule_frame(o->wlr_output);
	}
	wl_event_source_timer_update(shell->post_timer, 33);
	return 0;
}

// go to style i: at once (the colour filter fades; this one is not a colour)
static void crt_go(struct shell *shell, int i) {
	shell->crt = i;
	struct crt_def e = CRTS[i];
	if (i != 0) {   // the settings of their own win over the style's value
		if (CRT_OV_GLOW >= 0) e.glow = CRT_OV_GLOW;
		if (CRT_OV_BOOST >= 0) e.boost = CRT_OV_BOOST;
		if (CRT_OV_CURVE >= 0) e.curve = CRT_OV_CURVE;
	}
	shell->crt_curve = shell->curve_set != NULL ? e.curve : 0;
	// a shader of the user's: the style's, or the one of the setting of its own
	const char *want = CRT_OV_SHADER[0] ? CRT_OV_SHADER : e.shader;
	if (i == 0) want = "";
	char *src = shell->post_shader_set != NULL ? shader_read(want) : NULL;
	if (shell->post_shader_set != NULL) shell->post_shader_set(shell->renderer, src);
	shell->post_user = src != NULL;
	snprintf(shell->post_shader, sizeof shell->post_shader, "%s", src != NULL ? want : "");
	if (want[0] && strcmp(want, "off") != 0 && src == NULL) wlr_log(WLR_ERROR, "style %s: no shader %s (shaders/%s.frag)", CRTS[i].name, want, want);
	bool animated = src != NULL && strstr(src, "time") != NULL;
	free(src);
	if (animated) {
		if (shell->post_timer == NULL) shell->post_timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), post_tick, shell);
		wl_event_source_timer_update(shell->post_timer, 33);
	} else if (shell->post_timer != NULL) {
		wl_event_source_timer_update(shell->post_timer, 0);
	}
	const struct crt_def *d = &e;
	if (shell->crt_set == NULL) return;
	shell->crt_set(shell->renderer, d->scan, d->period, d->mask, d->vignette, d->boost, d->glow);
	if (shell->scanout_set != NULL) shell->scanout_set(shell->scene, i == 0 && shell->filter == 0);
	struct output *o;
	wl_list_for_each(o, &shell->outputs, link) {
		struct wlr_scene_output *so = wlr_scene_get_scene_output(shell->scene, o->wlr_output);
		if (so != NULL) wlr_damage_ring_add_whole(&so->damage_ring);
		if (o->wlr_output->enabled) wlr_output_schedule_frame(o->wlr_output);
	}
}

// once the renderer exists: find the patch, then the saved choice, at once
void filter_init(struct shell *shell) {
	filters_load();
	for (int i = 0; i < 9; i++) shell->filter_cur_m[i] = (i % 4 == 0);   // identity
	void *self = dlopen(NULL, RTLD_NOW);
	if (self != NULL && wlr_renderer_is_gles2(shell->renderer)) {
		*(void **)&shell->filter_set = dlsym(self, "wlr_gles2_renderer_set_color_filter");
		*(void **)&shell->scanout_set = dlsym(self, "wlr_scene_set_direct_scanout");
		*(void **)&shell->crt_set = dlsym(self, "wlr_gles2_renderer_set_crt");
		*(void **)&shell->curve_set = dlsym(self, "wlr_gles2_renderer_set_curve");
		*(void **)&shell->post_on_set = dlsym(self, "wlr_gles2_renderer_set_post_on");
		*(void **)&shell->post_shader_set = dlsym(self, "wlr_gles2_renderer_set_post_shader");
		*(void **)&shell->post_error_get = dlsym(self, "wlr_gles2_renderer_get_post_error");
	}
	crts_load();
	if (shell->crt_set != NULL && !shell->greeter_mode) {
		char cpath[512], cword[32] = "";
		crt_path(cpath, sizeof cpath);
		FILE *cf = cpath[0] ? fopen(cpath, "r") : NULL;
		if (cf != NULL) {
			if (fscanf(cf, "%31s", cword) != 1) cword[0] = 0;
			fclose(cf);
		}
		for (int i = 1; i < NCRTS; i++) {
			if (strcmp(cword, CRTS[i].name) == 0) crt_go(shell, i);
		}
	}
	if (shell->filter_set == NULL || shell->greeter_mode) return;
	char path[512], word[32] = "";
	filter_path(path, sizeof path);
	FILE *f = path[0] ? fopen(path, "r") : NULL;
	if (f == NULL) return;
	if (fscanf(f, "%31s", word) != 1) word[0] = 0;
	fclose(f);
	for (int i = 1; i < NFILTERS; i++) {
		if (strcmp(word, FILTERS[i].name) == 0) filter_go(shell, i, false);
	}
}

// ---- the verbs of the control socket (the bodies that were in ctl_run) ----

// night [on|off|auto|toggle|next] [KELVIN]
const char *style_ctl_night(struct shell *shell, const char *arg, const char *arg2, char *out, size_t n) {
	if (arg != NULL) {
		if (strcmp(arg, "on") == 0) shell->night_mode = 1;
		else if (strcmp(arg, "off") == 0) shell->night_mode = 0;
		else if (strcmp(arg, "auto") == 0) shell->night_mode = 2;
		else if (strcmp(arg, "toggle") == 0) shell->night_mode = shell->night_mode ? 0 : 1;
		else if (strcmp(arg, "next") == 0) shell->night_mode = (shell->night_mode + 1) % 3;
		else return "error: on, off, auto, toggle or next, and a temperature (1500..6500 K)";
		if (arg2 != NULL) {
			int k = atoi(arg2);
			if (k < 1500 || k > 6500) return "error: a temperature from 1500 to 6500 K";
			shell->night_temp = k;
		}
		night_save(shell);
		night_kick(shell);
	}
	static const char *names[] = {"off", "on", "auto"};
	snprintf(out, n, "ok %s %d %02d:%02d %02d:%02d", names[shell->night_mode], shell->night_temp,
		shell->night_from / 60, shell->night_from % 60, shell->night_to / 60, shell->night_to % 60);
	return out;
}

// filter [NAME|next|toggle|reload]: the names are filters.conf's and the built-in ones
const char *style_ctl_filter(struct shell *shell, const char *arg, char *out, size_t n) {
	if (arg != NULL && strcmp(arg, "reload") == 0) {   // filters.conf again; the one on screen follows its (new) matrix
		char cur[32];
		snprintf(cur, sizeof cur, "%s", FILTERS[shell->filter].name);
		filters_load();
		int again = 0;
		for (int i = 0; i < NFILTERS; i++) if (strcmp(cur, FILTERS[i].name) == 0) again = i;
		if (shell->filter_set != NULL) filter_go(shell, again, false);
		snprintf(out, n, "ok %d filters", NFILTERS);
		return out;
	}
	if (arg != NULL) {
		if (shell->filter_set == NULL) return "error: this renderer has no colour filter (Carbonian's wlroots patch, GLES2)";
		int want = -1;
		if (strcmp(arg, "next") == 0) want = (shell->filter + 1) % NFILTERS;
		else if (strcmp(arg, "toggle") == 0) want = shell->filter ? 0 : 1;
		else for (int i = 0; i < NFILTERS; i++) if (strcmp(arg, FILTERS[i].name) == 0) want = i;
		if (want < 0) return "error: a filter of filters.conf (off, grayscale, eink, sepia, invert...), next, toggle or reload";
		filter_go(shell, want, true);
		filter_save(shell);
	}
	snprintf(out, n, "%s %s", shell->filter_set != NULL ? "ok" : "unavailable", FILTERS[shell->filter].name);
	return out;
}

// style [NAME|next|toggle|reload]: the styles are style.conf's and the built-in ones
const char *style_ctl_style(struct shell *shell, const char *arg, char *out, size_t n) {
	if (arg != NULL && strcmp(arg, "reload") == 0) {
		char cur[32];
		snprintf(cur, sizeof cur, "%s", CRTS[shell->crt].name);
		crts_load();
		int again = 0;
		for (int i = 0; i < NCRTS; i++) if (strcmp(cur, CRTS[i].name) == 0) again = i;
		crt_go(shell, again);
		snprintf(out, n, "ok %d styles", NCRTS);
		return out;
	}
	if (arg != NULL) {
		if (shell->crt_set == NULL) return "error: this renderer has no style (Carbonian's wlroots patch, GLES2)";
		int want = -1;
		if (strcmp(arg, "next") == 0) want = (shell->crt + 1) % NCRTS;
		else if (strcmp(arg, "toggle") == 0) want = shell->crt ? 0 : 3;
		else for (int i = 0; i < NCRTS; i++) if (strcmp(arg, CRTS[i].name) == 0) want = i;
		if (want < 0) return "error: a style of style.conf (off, scanlines, soft, crt, aperture, phosphor...), next, toggle or reload";
		crt_go(shell, want);
		crt_save(shell);
	}
	if (shell->crt != 0) {   // the values now, for whoever wants them (the quick settings' tile reads the name only)
		float g = CRT_OV_GLOW >= 0 ? CRT_OV_GLOW : CRTS[shell->crt].glow, b = CRT_OV_BOOST >= 0 ? CRT_OV_BOOST : CRTS[shell->crt].boost;
		const char *err = shell->post_error_get != NULL && shell->post_user ? shell->post_error_get(shell->renderer) : "";
		snprintf(out, n, "%s %.31s glow=%.0f%% boost=%.0f%% curve=%.0f%%%s%.39s%s%.120s", shell->crt_set != NULL ? "ok" : "unavailable", CRTS[shell->crt].name,
			g * 100, b * 100, shell->crt_curve * 100, shell->post_shader[0] ? " shader=" : "", shell->post_shader, err[0] ? " error=" : "", err);
	} else {
		snprintf(out, n, "%s %.31s", shell->crt_set != NULL ? "ok" : "unavailable", CRTS[shell->crt].name);
	}
	return out;
}
