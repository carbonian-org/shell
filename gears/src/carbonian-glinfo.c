// carbonian-glinfo: what OpenGL ES this machine has, straight from the GPU.
//
// Opens EGL on Mesa's surfaceless platform (the GPU's render node, no display server), so it
// works from ssh and in scripts; -w uses the Wayland display instead. Prints the EGL and GL
// identity, limits, the dmabuf formats the GPU imports, and with -v the extension lists.
// Exits non-zero when there is no hardware GL (or with -s, also accepts software rendering).
#define _POSIX_C_SOURCE 200809L
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wayland-client.h>

#ifndef EGL_PLATFORM_SURFACELESS_MESA
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD
#endif

static bool verbose;

// a space-separated extension list, wrapped and indented
static void print_list(const char *title, const char *list) {
	printf("%s:\n", title);
	if (list == NULL || *list == 0) {
		printf("    (none)\n");
		return;
	}
	int col = 4;
	printf("    ");
	const char *p = list;
	while (*p) {
		while (*p == ' ') p++;
		const char *e = strchr(p, ' ');
		int n = e ? (int)(e - p) : (int)strlen(p);
		if (n == 0) break;
		if (col + n + 2 > 96) {
			printf("\n    ");
			col = 4;
		}
		printf("%.*s%s", n, p, e && e[1] ? ", " : "");
		col += n + 2;
		p += n;
	}
	printf("\n");
}

static int count_list(const char *list) {
	int n = 0;
	for (const char *p = list; p && *p;) {
		while (*p == ' ') p++;
		if (!*p) break;
		n++;
		while (*p && *p != ' ') p++;
	}
	return n;
}

static void fourcc(EGLint f, char out[5]) {
	for (int i = 0; i < 4; i++) {
		char c = (char)((f >> (8 * i)) & 0xff);
		out[i] = c >= 0x20 && c < 0x7f ? c : '?';
	}
	out[4] = 0;
}

int main(int argc, char *argv[]) {
	bool use_wayland = false, allow_software = false;
	int c;
	while ((c = getopt(argc, argv, "wsvh")) != -1) {
		switch (c) {
		case 'w': use_wayland = true; break;
		case 's': allow_software = true; break;
		case 'v': verbose = true; break;
		default:
			printf("Usage: %s [-w] [-s] [-v]\n"
				"  -w  through the Wayland display instead of the GPU's render node\n"
				"  -s  software rendering counts as success\n"
				"  -v  list the EGL and GL extensions\n", argv[0]);
			return c == 'h' ? 0 : 2;
		}
	}

	PFNEGLGETPLATFORMDISPLAYEXTPROC get_platform_display =
		(PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	struct wl_display *wl = NULL;
	EGLDisplay dpy = EGL_NO_DISPLAY;
	const char *platform;
	if (use_wayland) {
		wl = wl_display_connect(NULL);
		if (wl == NULL) {
			fprintf(stderr, "carbonian-glinfo: no Wayland display ($WAYLAND_DISPLAY)\n");
			return 1;
		}
		dpy = get_platform_display ? get_platform_display(EGL_PLATFORM_WAYLAND_EXT, wl, NULL)
			: eglGetDisplay((EGLNativeDisplayType)wl);
		platform = "wayland";
	} else {
		if (get_platform_display) dpy = get_platform_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, NULL);
		platform = "surfaceless (render node)";
	}
	EGLint major, minor;
	if (dpy == EGL_NO_DISPLAY || !eglInitialize(dpy, &major, &minor)) {
		fprintf(stderr, "carbonian-glinfo: EGL could not open the %s platform\n", platform);
		return 1;
	}

	printf("EGL platform: %s\n", platform);
	printf("EGL vendor:   %s\n", eglQueryString(dpy, EGL_VENDOR));
	printf("EGL version:  %s\n", eglQueryString(dpy, EGL_VERSION));
	printf("EGL APIs:     %s\n", eglQueryString(dpy, EGL_CLIENT_APIS));
	const char *egl_ext = eglQueryString(dpy, EGL_EXTENSIONS);

	eglBindAPI(EGL_OPENGL_ES_API);
	static const EGLint config_attrs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE};
	EGLConfig config = NULL;
	EGLint n = 0;
	eglChooseConfig(dpy, config_attrs, &config, 1, &n);
	static const EGLint context_attrs[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
	EGLContext ctx = eglCreateContext(dpy, n > 0 ? config : EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, context_attrs);
	if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx)) {
		fprintf(stderr, "carbonian-glinfo: no OpenGL ES 2 context (EGL error 0x%x)\n", eglGetError());
		return 1;
	}

	const char *renderer = (const char *)glGetString(GL_RENDERER);
	printf("\nGL renderer:  %s\n", renderer);
	printf("GL vendor:    %s\n", glGetString(GL_VENDOR));
	printf("GL version:   %s\n", glGetString(GL_VERSION));
	printf("GLSL version: %s\n", glGetString(GL_SHADING_LANGUAGE_VERSION));

	GLint v[2];
	printf("\nLimits:\n");
	glGetIntegerv(GL_MAX_TEXTURE_SIZE, v);
	printf("    max texture size       %d\n", v[0]);
	glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, v);
	printf("    max renderbuffer size  %d\n", v[0]);
	glGetIntegerv(GL_MAX_VIEWPORT_DIMS, v);
	printf("    max viewport           %d x %d\n", v[0], v[1]);
	glGetIntegerv(GL_MAX_VERTEX_ATTRIBS, v);
	printf("    vertex attributes      %d\n", v[0]);
	glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, v);
	printf("    texture units          %d\n", v[0]);
	glGetIntegerv(GL_MAX_VARYING_VECTORS, v);
	printf("    varying vectors        %d\n", v[0]);

	// the formats a client may hand the compositor as dmabufs
	PFNEGLQUERYDMABUFFORMATSEXTPROC query_formats =
		(PFNEGLQUERYDMABUFFORMATSEXTPROC)eglGetProcAddress("eglQueryDmaBufFormatsEXT");
	if (query_formats && egl_ext && strstr(egl_ext, "EGL_EXT_image_dma_buf_import_modifiers")) {
		EGLint count = 0;
		query_formats(dpy, 0, NULL, &count);
		EGLint *formats = calloc(count > 0 ? count : 1, sizeof(EGLint));
		query_formats(dpy, count, formats, &count);
		printf("\nDmabuf formats (%d):\n    ", count);
		for (int i = 0; i < count; i++) {
			char f[5];
			fourcc(formats[i], f);
			printf("%s%s", f, i + 1 < count ? (i % 12 == 11 ? "\n    " : " ") : "\n");
		}
		free(formats);
	}

	const char *gl_ext = (const char *)glGetString(GL_EXTENSIONS);
	if (verbose) {
		printf("\n");
		print_list("EGL extensions", egl_ext);
		print_list("GL extensions", gl_ext);
	} else {
		printf("\nExtensions: %d EGL, %d GL (-v lists them)\n", count_list(egl_ext), count_list(gl_ext));
	}

	bool software = renderer && (strstr(renderer, "llvmpipe") || strstr(renderer, "softpipe") ||
		strstr(renderer, "Software"));
	if (software) printf("\nNote: this is software rendering, not the GPU.\n");

	eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	eglDestroyContext(dpy, ctx);
	eglTerminate(dpy);
	if (wl) wl_display_disconnect(wl);
	return software && !allow_software ? 3 : 0;
}
