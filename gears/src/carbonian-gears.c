// carbonian-gears: the classic three gears (glxgears) for Wayland, in OpenGL ES 2 through EGL,
// in the Carbonian palette. A small check that GL clients render on the GPU and reach the
// compositor as dmabufs, and a demo. Prints the frame rate every 5 seconds like glxgears.
//
// The frame rate is held at 30 FPS (CARBONIAN_GEARS_FPS=60 for another rate, 0 for none): a demo
// has no business keeping a virtual GPU busy.
//
// Keys: Esc or q quits (evdev codes: no keymap needed).
#define _DEFAULT_SOURCE   // M_PI, clock_gettime
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-egl.h>

#include "xdg-shell-client-protocol.h"

// the chosen Carbonian palette (carbonian-palette): the background, and the gears in its accent, cyan
// and blue; Carbonian's own when the palette file is not there
static unsigned BACKGROUND = 0x120e18;
static unsigned gear_colors[3] = {0x9cc48a, 0x6fd3d0, 0x7aa2f7};

static void read_palette(void) {
	FILE *f = fopen("/var/lib/carbonian/palette/palette", "r");
	if (f == NULL) return;
	char line[128];
	int n;
	unsigned v;
	while (fgets(line, sizeof line, f)) {
		if (sscanf(line, "color%d=#%x", &n, &v) != 2) continue;
		if (n == 0) BACKGROUND = v;
		else if (n == 5) gear_colors[0] = v;
		else if (n == 6) gear_colors[1] = v;
		else if (n == 4) gear_colors[2] = v;
	}
	fclose(f);
}

static struct {
	struct wl_display *display;
	struct wl_compositor *compositor;
	struct xdg_wm_base *wm_base;
	struct wl_seat *seat;
	struct wl_keyboard *keyboard;
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *toplevel;
	struct wl_egl_window *egl_window;
	EGLDisplay egl_display;
	EGLContext egl_context;
	EGLSurface egl_surface;
	int width, height, pending_width, pending_height;
	bool configured, running;
} app = {.width = 600, .height = 600, .running = true};

// ---- matrices (column-major, as GL wants them) ----

typedef float mat4[16];

static void mat_identity(mat4 m) {
	memset(m, 0, sizeof(mat4));
	m[0] = m[5] = m[10] = m[15] = 1;
}

static void mat_multiply(mat4 r, const mat4 a, const mat4 b) {
	mat4 t;
	for (int c = 0; c < 4; c++)
		for (int row = 0; row < 4; row++) {
			float s = 0;
			for (int k = 0; k < 4; k++) s += a[k * 4 + row] * b[c * 4 + k];
			t[c * 4 + row] = s;
		}
	memcpy(r, t, sizeof(mat4));
}

static void mat_translate(mat4 m, float x, float y, float z) {
	mat4 t;
	mat_identity(t);
	t[12] = x;
	t[13] = y;
	t[14] = z;
	mat_multiply(m, m, t);
}

static void mat_rotate(mat4 m, float degrees, float x, float y, float z) {
	float a = degrees * (float)M_PI / 180, c = cosf(a), s = sinf(a), l = sqrtf(x * x + y * y + z * z);
	x /= l; y /= l; z /= l;
	mat4 r = {
		x * x * (1 - c) + c,     y * x * (1 - c) + z * s, x * z * (1 - c) - y * s, 0,
		x * y * (1 - c) - z * s, y * y * (1 - c) + c,     y * z * (1 - c) + x * s, 0,
		x * z * (1 - c) + y * s, y * z * (1 - c) - x * s, z * z * (1 - c) + c,     0,
		0, 0, 0, 1,
	};
	mat_multiply(m, m, r);
}

static void mat_frustum(mat4 m, float l, float r, float b, float t, float n, float f) {
	memset(m, 0, sizeof(mat4));
	m[0] = 2 * n / (r - l);
	m[5] = 2 * n / (t - b);
	m[8] = (r + l) / (r - l);
	m[9] = (t + b) / (t - b);
	m[10] = -(f + n) / (f - n);
	m[11] = -1;
	m[14] = -2 * f * n / (f - n);
}

// ---- gear geometry: flat-shaded triangles, 6 floats per vertex (position, normal) ----

struct mesh {
	float *v;
	int count, cap;   // vertices
	GLuint vbo;
};

static void vertex(struct mesh *m, float x, float y, float z, const float n[3]) {
	if (m->count == m->cap) m->v = realloc(m->v, sizeof(float) * 6 * (m->cap = m->cap ? m->cap * 2 : 1024));
	float *p = m->v + 6 * m->count++;
	p[0] = x; p[1] = y; p[2] = z; p[3] = n[0]; p[4] = n[1]; p[5] = n[2];
}

// a quad from four corners (x, y, z each), as two triangles
static void quad(struct mesh *m, const float c[4][3], const float n[3]) {
	static const int order[6] = {0, 1, 2, 2, 1, 3};
	for (int i = 0; i < 6; i++) vertex(m, c[order[i]][0], c[order[i]][1], c[order[i]][2], n);
}

// an outer face from (r_a, a) to (r_b, b), across the gear's width
static void side(struct mesh *m, float ra, float a, float rb, float b, float w, const float n[3]) {
	float x0 = ra * cosf(a), y0 = ra * sinf(a), x1 = rb * cosf(b), y1 = rb * sinf(b);
	const float c[4][3] = {{x0, y0, w / 2}, {x0, y0, -w / 2}, {x1, y1, w / 2}, {x1, y1, -w / 2}};
	quad(m, c, n);
}

static void edge_normal(float ra, float a, float rb, float b, float n[3]) {
	float ux = rb * cosf(b) - ra * cosf(a), uy = rb * sinf(b) - ra * sinf(a), l = sqrtf(ux * ux + uy * uy);
	n[0] = uy / l;
	n[1] = -ux / l;
	n[2] = 0;
}

static void gear(struct mesh *m, float inner, float outer, float width, int teeth, float depth) {
	float r0 = inner, r1 = outer - depth / 2, r2 = outer + depth / 2, da = 2 * (float)M_PI / teeth / 4;
	for (int i = 0; i < teeth; i++) {
		float a = i * 2 * (float)M_PI / teeth, n[3];
		for (int face = 0; face < 2; face++) {          // front and back
			float z = face == 0 ? width / 2 : -width / 2;
			const float fn[3] = {0, 0, face == 0 ? 1.0f : -1.0f};
			float s[5] = {a, a + da, a + 2 * da, a + 3 * da, a + 4 * da};
			const float ring1[4][3] = {
				{r0 * cosf(s[0]), r0 * sinf(s[0]), z}, {r1 * cosf(s[0]), r1 * sinf(s[0]), z},
				{r0 * cosf(s[3]), r0 * sinf(s[3]), z}, {r1 * cosf(s[3]), r1 * sinf(s[3]), z}};
			const float ring2[4][3] = {
				{r0 * cosf(s[3]), r0 * sinf(s[3]), z}, {r1 * cosf(s[3]), r1 * sinf(s[3]), z},
				{r0 * cosf(s[4]), r0 * sinf(s[4]), z}, {r1 * cosf(s[4]), r1 * sinf(s[4]), z}};
			const float tooth[4][3] = {
				{r1 * cosf(s[0]), r1 * sinf(s[0]), z}, {r2 * cosf(s[1]), r2 * sinf(s[1]), z},
				{r1 * cosf(s[3]), r1 * sinf(s[3]), z}, {r2 * cosf(s[2]), r2 * sinf(s[2]), z}};
			quad(m, ring1, fn);
			quad(m, ring2, fn);
			quad(m, tooth, fn);
		}
		edge_normal(r1, a, r2, a + da, n);
		side(m, r1, a, r2, a + da, width, n);                       // rising flank
		n[0] = cosf(a + 1.5f * da); n[1] = sinf(a + 1.5f * da); n[2] = 0;
		side(m, r2, a + da, r2, a + 2 * da, width, n);              // top land
		edge_normal(r2, a + 2 * da, r1, a + 3 * da, n);
		side(m, r2, a + 2 * da, r1, a + 3 * da, width, n);          // falling flank
		n[0] = cosf(a + 3.5f * da); n[1] = sinf(a + 3.5f * da);
		side(m, r1, a + 3 * da, r1, a + 4 * da, width, n);          // root
		n[0] = -cosf(a + 2 * da); n[1] = -sinf(a + 2 * da);
		side(m, r0, a, r0, a + 4 * da, width, n);                   // bore
	}
	glGenBuffers(1, &m->vbo);
	glBindBuffer(GL_ARRAY_BUFFER, m->vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(float) * 6 * m->count, m->v, GL_STATIC_DRAW);
	free(m->v);
	m->v = NULL;
}

// ---- GL ----

static const char *vertex_src =
	"attribute vec3 position;\n"
	"attribute vec3 normal;\n"
	"uniform mat4 mvp, mv;\n"
	"uniform vec3 color;\n"
	"varying vec3 shade;\n"
	"void main() {\n"
	"  vec3 n = normalize((mv * vec4(normal, 0.0)).xyz);\n"
	"  vec3 l = normalize(vec3(5.0, 5.0, 10.0));\n"
	"  float d = max(dot(n, l), 0.0);\n"
	"  float s = pow(max(dot(n, normalize(l + vec3(0.0, 0.0, 1.0))), 0.0), 24.0);\n"
	"  shade = color * (0.22 + 0.78 * d) + vec3(0.35 * s);\n"
	"  gl_Position = mvp * vec4(position, 1.0);\n"
	"}\n";

static const char *fragment_src =
	"precision mediump float;\n"
	"varying vec3 shade;\n"
	"void main() { gl_FragColor = vec4(shade, 1.0); }\n";

static GLuint program;
static GLint u_mvp, u_mv, u_color;
static struct mesh gears[3];

static GLuint compile(GLenum type, const char *src) {
	GLuint s = glCreateShader(type);
	glShaderSource(s, 1, &src, NULL);
	glCompileShader(s);
	GLint ok;
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[1024];
		glGetShaderInfoLog(s, sizeof log, NULL, log);
		fprintf(stderr, "carbonian-gears: shader: %s\n", log);
		exit(1);
	}
	return s;
}

static void gl_init(void) {
	program = glCreateProgram();
	glAttachShader(program, compile(GL_VERTEX_SHADER, vertex_src));
	glAttachShader(program, compile(GL_FRAGMENT_SHADER, fragment_src));
	glBindAttribLocation(program, 0, "position");
	glBindAttribLocation(program, 1, "normal");
	glLinkProgram(program);
	glUseProgram(program);
	u_mvp = glGetUniformLocation(program, "mvp");
	u_mv = glGetUniformLocation(program, "mv");
	u_color = glGetUniformLocation(program, "color");
	glEnable(GL_DEPTH_TEST);
	glEnableVertexAttribArray(0);
	glEnableVertexAttribArray(1);
	gear(&gears[0], 1.0f, 4.0f, 1.0f, 20, 0.7f);
	gear(&gears[1], 0.5f, 2.0f, 2.0f, 10, 0.7f);
	gear(&gears[2], 1.3f, 2.0f, 0.5f, 10, 0.7f);
}

static void draw(float angle) {
	glViewport(0, 0, app.width, app.height);
	glClearColor(((BACKGROUND >> 16) & 0xff) / 255.0f, ((BACKGROUND >> 8) & 0xff) / 255.0f,
		(BACKGROUND & 0xff) / 255.0f, 1);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

	mat4 proj, view;
	// the scene fits the shorter side (glxgears fits the width and cuts wide windows)
	float a = (float)app.width / app.height;
	if (a >= 1) mat_frustum(proj, -a, a, -1, 1, 5, 60);
	else mat_frustum(proj, -1, 1, -1 / a, 1 / a, 5, 60);
	mat_identity(view);
	mat_translate(view, 0, 0, -40);
	mat_rotate(view, 20, 1, 0, 0);
	mat_rotate(view, 30, 0, 1, 0);

	static const float place[3][3] = {{-3, -2, 0}, {3.1f, -2, 0}, {-3.1f, 4.2f, 0}};
	const float spin[3] = {angle, -2 * angle - 9, -2 * angle - 25};
	for (int i = 0; i < 3; i++) {
		mat4 mv, mvp;
		memcpy(mv, view, sizeof mv);
		mat_translate(mv, place[i][0], place[i][1], place[i][2]);
		mat_rotate(mv, spin[i], 0, 0, 1);
		mat_multiply(mvp, proj, mv);
		glUniformMatrix4fv(u_mvp, 1, GL_FALSE, mvp);
		glUniformMatrix4fv(u_mv, 1, GL_FALSE, mv);
		unsigned c = gear_colors[i];
		glUniform3f(u_color, ((c >> 16) & 0xff) / 255.0f, ((c >> 8) & 0xff) / 255.0f, (c & 0xff) / 255.0f);
		glBindBuffer(GL_ARRAY_BUFFER, gears[i].vbo);
		glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void *)0);
		glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void *)(3 * sizeof(float)));
		glDrawArrays(GL_TRIANGLES, 0, gears[i].count);
	}
}

// ---- Wayland ----

static void wm_ping(void *data, struct xdg_wm_base *wm, uint32_t serial) {
	xdg_wm_base_pong(wm, serial);
}
static const struct xdg_wm_base_listener wm_listener = {.ping = wm_ping};

static void xdg_surface_configure(void *data, struct xdg_surface *s, uint32_t serial) {
	xdg_surface_ack_configure(s, serial);
	if (app.pending_width > 0 && app.pending_height > 0 &&
			(app.pending_width != app.width || app.pending_height != app.height)) {
		app.width = app.pending_width;
		app.height = app.pending_height;
		if (app.egl_window) wl_egl_window_resize(app.egl_window, app.width, app.height, 0, 0);
	}
	app.configured = true;
}
static const struct xdg_surface_listener xdg_surface_listener = {.configure = xdg_surface_configure};

static void toplevel_configure(void *data, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *states) {
	app.pending_width = w;
	app.pending_height = h;
}
static void toplevel_close(void *data, struct xdg_toplevel *t) { app.running = false; }
static void toplevel_bounds(void *data, struct xdg_toplevel *t, int32_t w, int32_t h) {}
static void toplevel_caps(void *data, struct xdg_toplevel *t, struct wl_array *caps) {}
static const struct xdg_toplevel_listener toplevel_listener = {
	.configure = toplevel_configure, .close = toplevel_close,
	.configure_bounds = toplevel_bounds, .wm_capabilities = toplevel_caps,
};

static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t f, int32_t fd, uint32_t s) { close(fd); }
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) {}
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) {}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	if (state == WL_KEYBOARD_KEY_STATE_PRESSED && (key == KEY_ESC || key == KEY_Q)) app.running = false;
}
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t a, uint32_t b, uint32_t c, uint32_t g) {}
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t rate, int32_t delay) {}
static const struct wl_keyboard_listener kb_listener = {
	.keymap = kb_keymap, .enter = kb_enter, .leave = kb_leave, .key = kb_key,
	.modifiers = kb_mods, .repeat_info = kb_repeat,
};

static void seat_caps(void *data, struct wl_seat *seat, uint32_t caps) {
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && app.keyboard == NULL) {
		app.keyboard = wl_seat_get_keyboard(seat);
		wl_keyboard_add_listener(app.keyboard, &kb_listener, NULL);
	}
}
static void seat_name(void *data, struct wl_seat *seat, const char *name) {}
static const struct wl_seat_listener seat_listener = {.capabilities = seat_caps, .name = seat_name};

static void registry_global(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t version) {
	if (strcmp(iface, wl_compositor_interface.name) == 0) {
		app.compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	} else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
		app.wm_base = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
		xdg_wm_base_add_listener(app.wm_base, &wm_listener, NULL);
	} else if (strcmp(iface, wl_seat_interface.name) == 0 && app.seat == NULL) {
		app.seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
		wl_seat_add_listener(app.seat, &seat_listener, NULL);
	}
}
static void registry_remove(void *data, struct wl_registry *r, uint32_t name) {}
static const struct wl_registry_listener registry_listener = {
	.global = registry_global, .global_remove = registry_remove,
};

// the main loop may be blocked in eglSwapBuffers (a covered window gets no frame callbacks):
// leave cleanly if it notices within a second, else just go
static void on_alarm(int sig) { _exit(0); }
static void on_signal(int sig) {
	if (!app.running) _exit(0);   // a second signal
	app.running = false;
	alarm(1);
}

static double now(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

int main(void) {
	read_palette();
	app.display = wl_display_connect(NULL);
	if (app.display == NULL) {
		fprintf(stderr, "carbonian-gears: no Wayland display ($WAYLAND_DISPLAY)\n");
		return 1;
	}
	struct wl_registry *registry = wl_display_get_registry(app.display);
	wl_registry_add_listener(registry, &registry_listener, NULL);
	wl_display_roundtrip(app.display);
	if (app.compositor == NULL || app.wm_base == NULL) {
		fprintf(stderr, "carbonian-gears: the compositor lacks wl_compositor or xdg_wm_base\n");
		return 1;
	}

	app.surface = wl_compositor_create_surface(app.compositor);
	app.xdg_surface = xdg_wm_base_get_xdg_surface(app.wm_base, app.surface);
	xdg_surface_add_listener(app.xdg_surface, &xdg_surface_listener, NULL);
	app.toplevel = xdg_surface_get_toplevel(app.xdg_surface);
	xdg_toplevel_add_listener(app.toplevel, &toplevel_listener, NULL);
	xdg_toplevel_set_title(app.toplevel, "carbonian-gears");
	xdg_toplevel_set_app_id(app.toplevel, "carbonian-gears");
	wl_surface_commit(app.surface);
	while (!app.configured && wl_display_dispatch(app.display) != -1) {}

	app.egl_display = eglGetDisplay((EGLNativeDisplayType)app.display);
	EGLint major, minor;
	if (app.egl_display == EGL_NO_DISPLAY || !eglInitialize(app.egl_display, &major, &minor)) {
		fprintf(stderr, "carbonian-gears: no EGL for this display\n");
		return 1;
	}
	eglBindAPI(EGL_OPENGL_ES_API);
	static const EGLint config_attrs[] = {
		EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
		EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_DEPTH_SIZE, 16, EGL_NONE,
	};
	EGLConfig config;
	EGLint n;
	if (!eglChooseConfig(app.egl_display, config_attrs, &config, 1, &n) || n < 1) {
		fprintf(stderr, "carbonian-gears: no suitable EGL config\n");
		return 1;
	}
	static const EGLint context_attrs[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
	app.egl_context = eglCreateContext(app.egl_display, config, EGL_NO_CONTEXT, context_attrs);
	app.egl_window = wl_egl_window_create(app.surface, app.width, app.height);
	app.egl_surface = eglCreateWindowSurface(app.egl_display, config, (EGLNativeWindowType)app.egl_window, NULL);
	if (app.egl_context == EGL_NO_CONTEXT || app.egl_surface == EGL_NO_SURFACE ||
			!eglMakeCurrent(app.egl_display, app.egl_surface, app.egl_surface, app.egl_context)) {
		fprintf(stderr, "carbonian-gears: could not set up the GL context\n");
		return 1;
	}
	eglSwapInterval(app.egl_display, 1);   // one frame per compositor frame
	printf("GL_RENDERER   = %s\nGL_VERSION    = %s\nGL_VENDOR     = %s\n",
		glGetString(GL_RENDERER), glGetString(GL_VERSION), glGetString(GL_VENDOR));
	fflush(stdout);
	gl_init();

	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	signal(SIGALRM, on_alarm);
	double start = now(), last = start, report = start;
	float angle = 0;
	int frames = 0;
	const char *fps_env = getenv("CARBONIAN_GEARS_FPS");
	double fps_limit = fps_env ? atof(fps_env) : 30.0;
	double period = fps_limit > 0 ? 1.0 / fps_limit : 0, next = now();
	while (app.running) {
		if (wl_display_dispatch_pending(app.display) == -1) break;
		double t = now();
		angle = fmodf(angle + 70.0f * (float)(t - last), 360.0f);   // degrees per second
		last = t;
		draw(angle);
		if (!eglSwapBuffers(app.egl_display, app.egl_surface)) break;
		frames++;
		if (period > 0) {               // the next frame is due one period after the last was
			next += period;
			double wait = next - now();
			if (wait > 0) {
				struct timespec ts = {(time_t)wait, (long)((wait - (time_t)wait) * 1e9)};
				nanosleep(&ts, NULL);
			} else {
				next = now();           // late (a slow frame): do not try to catch up
			}
		}
		if (t - report >= 5.0) {
			printf("%d frames in %.1f seconds = %.3f FPS\n", frames, t - report, frames / (t - report));
			fflush(stdout);
			report = t;
			frames = 0;
		}
	}

	eglMakeCurrent(app.egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	eglDestroySurface(app.egl_display, app.egl_surface);
	eglDestroyContext(app.egl_display, app.egl_context);
	eglTerminate(app.egl_display);
	wl_egl_window_destroy(app.egl_window);
	xdg_toplevel_destroy(app.toplevel);
	xdg_surface_destroy(app.xdg_surface);
	wl_surface_destroy(app.surface);
	wl_display_disconnect(app.display);
	return 0;
}
