// winclient: a bare Wayland test client for the window tests (tests/windows.sh). No toolkit: wayland-client,
// the xdg-shell protocol and wl_shm buffers. It makes windows of the kinds real apps make (fixed size, min and
// max, a parent, a dialog, a title set late, a size changed later, a popup, a CSD shadow), draws a solid colour
// with the window's size written on it, and prints what the compositor says to stdout, one line per event:
//   wN configure WxH states=activated,... | wN map WxH | wN commit WxH | wN title "T" | wN closed
//   pN configure x=X y=Y WxH | pN map | pN done
// Options of a window; --next starts the next window (N is its position, 1 first). Global: --seconds N
// (default: until killed), --quiet.
//   --title T  --app-id A  --size WxH  --min WxH  --max WxH  --fixed (min = max = size)  --color RRGGBB
//   --shadow N         a CSD margin: the buffer is N larger on each side, set_window_geometry names the inside
//   --parent N         xdg_toplevel.set_parent to window N (created after N is mapped)
//   --dialog [--modal] a xdg_dialog_v1 on the toplevel
//   --title-late MS T  the title becomes T MS after the first commit
//   --resize-after MS WxH   the client picks another size MS after the window mapped
//   --popup WxH        a popup of this size once the window mapped, against --popup-rect X,Y,W,H (window
//                      coordinates; default 0,0,1,1) with --popup-anchor, --popup-gravity (top, bottom_left, ...;
//                      default bottom_right / bottom_right) and --popup-adjust (slide_x,slide_y,flip_x,flip_y,
//                      resize_x,resize_y, comma separated; default none)
//   --fullscreen  --maximize   ask for it before the first commit
//   --minimize-after MS   xdg_toplevel.set_minimized MS after the window mapped (prints wN minimize)
//   --activate-after MS   MS after the map, an xdg-activation token for the window and activate with it (the app
//                         asking for the keyboard; prints wN activate)
//   --fullscreen-after MS  --unfullscreen-after MS   xdg_toplevel.set_fullscreen / unset_fullscreen MS after the
//                         map (a video going full screen and back); each may be given several times (a quick
//                         toggle); prints wN fullscreen / wN unfullscreen
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"
#include "xdg-dialog-v1-client-protocol.h"
#include "xdg-activation-v1-client-protocol.h"

#define MAXW 8

struct win;
struct popup {
	struct win *win;
	struct wl_surface *surface;
	struct xdg_surface *xs;
	struct xdg_popup *xp;
	int w, h, x, y;
	bool mapped;
};

struct timer { long at; int kind; };   // at: ms since start
enum { T_TITLE, T_RESIZE, T_MINIMIZE, T_ACTIVATE, T_FS, T_UNFS, T_QUIT };
#define MAXFS 8

struct win {
	int n;
	struct wl_surface *surface;
	struct xdg_surface *xs;
	struct xdg_toplevel *xt;
	struct xdg_dialog_v1 *dialog;
	// options
	const char *title, *app_id, *late_title;
	int w, h, minw, minh, maxw, maxh, shadow, parent;
	bool fixed, is_dialog, modal, fullscreen, maximize;
	long late_ms, resize_ms, minimize_ms, activate_ms;
	long fs_ms[MAXFS]; int fs_kind[MAXFS], nfs;   // --fullscreen-after / --unfullscreen-after, in order
	int rw, rh;
	uint32_t color;
	int pw, ph, prx, pry, prw, prh;     // popup
	uint32_t panchor, pgravity, padjust;
	// state
	int cur_w, cur_h;                    // size of the window's geometry we draw
	bool configured, mapped, created;
	int cfg_w, cfg_h;
	struct popup popup;
};

static struct wl_display *display;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *wm;
static struct xdg_wm_dialog_v1 *wm_dialog;
static struct xdg_activation_v1 *activation;
static struct win wins[MAXW];
static int nwins;
static struct { long at; int kind; struct win *w; bool done; } timers[(5 + MAXFS) * MAXW + 1];
static int ntimers;
static long t0;
static bool quiet;
static bool running = true;

static long now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static void out(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void out(const char *fmt, ...) {
	if (quiet) return;
	va_list ap;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	putchar('\n');
	fflush(stdout);
}

// ---- drawing: a solid colour, a 4 px light frame, and "WxH" in a 3x5 digit font ----
static const char *font[11] = {   // 0-9 and x; 15 bits row by row, 3 per row
	"111101101101111", "010110010010111", "111001111100111", "111001111001111", "101101111001001",
	"111100111001111", "111100111101111", "111001001001001", "111101111101111", "111101111001111", "000000101010101",
};
static void glyph(uint32_t *px, int stride, int x0, int y0, int ch, int sc, uint32_t col, int bw, int bh) {
	int g = ch == 'x' ? 10 : ch - '0';
	if (g < 0 || g > 10) return;
	for (int r = 0; r < 5; r++) for (int c = 0; c < 3; c++) {
		if (font[g][r * 3 + c] != '1') continue;
		for (int dy = 0; dy < sc; dy++) for (int dx = 0; dx < sc; dx++) {
			int x = x0 + c * sc + dx, y = y0 + r * sc + dy;
			if (x >= 0 && y >= 0 && x < bw && y < bh) px[y * stride + x] = col;
		}
	}
}

static struct wl_buffer *make_buffer(int bw, int bh, uint32_t color, int gx, int gy, int gw, int gh) {
	int stride = bw * 4, size = stride * bh;
	int fd = memfd_create("winclient", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0) { perror("memfd"); exit(1); }
	uint32_t *px = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (px == MAP_FAILED) { perror("mmap"); exit(1); }
	for (int i = 0; i < bw * bh; i++) px[i] = 0xff000000u | color;
	uint32_t light = 0xffffffffu;
	for (int y = gy; y < gy + gh; y++) for (int x = gx; x < gx + gw; x++)
		if (x - gx < 4 || y - gy < 4 || gx + gw - x <= 4 || gy + gh - y <= 4) px[y * bw + x] = light;
	char text[32];
	snprintf(text, sizeof text, "%dx%d", gw, gh);
	int sc = gw >= 200 ? 6 : gw >= 90 ? 3 : 1, len = (int)strlen(text);
	int tx = gx + (gw - len * 4 * sc) / 2, ty = gy + (gh - 5 * sc) / 2;
	for (int i = 0; i < len; i++) glyph(px, bw, tx + i * 4 * sc, ty, text[i], sc, 0xff101010u, bw, bh);
	munmap(px, size);
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
	struct wl_buffer *buf = wl_shm_pool_create_buffer(pool, 0, bw, bh, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	return buf;
}

static void buffer_release(void *data, struct wl_buffer *b) { wl_buffer_destroy(b); }
static const struct wl_buffer_listener buffer_listener = {buffer_release};

// draws and commits a window at its current geometry size
static void draw(struct win *w) {
	int s = w->shadow, bw = w->cur_w + 2 * s, bh = w->cur_h + 2 * s;
	struct wl_buffer *b = make_buffer(bw, bh, w->color, s, s, w->cur_w, w->cur_h);
	wl_buffer_add_listener(b, &buffer_listener, NULL);
	wl_surface_attach(w->surface, b, 0, 0);
	if (s > 0) xdg_surface_set_window_geometry(w->xs, s, s, w->cur_w, w->cur_h);
	wl_surface_damage_buffer(w->surface, 0, 0, bw, bh);
	wl_surface_commit(w->surface);
	out("w%d commit %dx%d", w->n, w->cur_w, w->cur_h);
}

// ---- popup ----
static void popup_draw(struct popup *p) {
	struct wl_buffer *b = make_buffer(p->w, p->h, 0xc06020, 0, 0, p->w, p->h);
	wl_buffer_add_listener(b, &buffer_listener, NULL);
	wl_surface_attach(p->surface, b, 0, 0);
	wl_surface_damage_buffer(p->surface, 0, 0, p->w, p->h);
	wl_surface_commit(p->surface);
}
static void popup_cfg(void *d, struct xdg_popup *xp, int32_t x, int32_t y, int32_t w, int32_t h) {
	struct popup *p = d;
	p->x = x; p->y = y;
	if (w > 0) p->w = w;
	if (h > 0) p->h = h;
	out("p%d configure x=%d y=%d %dx%d", p->win->n, x, y, w, h);
}
static void popup_done(void *d, struct xdg_popup *xp) { struct popup *p = d; out("p%d done", p->win->n); }
static void popup_repo(void *d, struct xdg_popup *xp, uint32_t t) {}
static const struct xdg_popup_listener popup_listener = {popup_cfg, popup_done, popup_repo};
static void popup_xs_cfg(void *d, struct xdg_surface *xs, uint32_t serial) {
	struct popup *p = d;
	xdg_surface_ack_configure(xs, serial);
	popup_draw(p);
	if (!p->mapped) { p->mapped = true; out("p%d map %dx%d", p->win->n, p->w, p->h); }
}
static const struct xdg_surface_listener popup_xs_listener = {popup_xs_cfg};

static void open_popup(struct win *w) {
	struct popup *p = &w->popup;
	p->win = w;
	p->w = w->pw; p->h = w->ph;
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(wm);
	xdg_positioner_set_size(pos, w->pw, w->ph);
	xdg_positioner_set_anchor_rect(pos, w->prx, w->pry, w->prw, w->prh);
	xdg_positioner_set_anchor(pos, w->panchor);
	xdg_positioner_set_gravity(pos, w->pgravity);
	xdg_positioner_set_constraint_adjustment(pos, w->padjust);
	p->surface = wl_compositor_create_surface(compositor);
	p->xs = xdg_wm_base_get_xdg_surface(wm, p->surface);
	xdg_surface_add_listener(p->xs, &popup_xs_listener, p);
	p->xp = xdg_surface_get_popup(p->xs, w->xs, pos);
	xdg_popup_add_listener(p->xp, &popup_listener, p);
	xdg_positioner_destroy(pos);
	wl_surface_commit(p->surface);
}

// ---- toplevel ----
static void add_timer(struct win *w, long ms, int kind) {
	timers[ntimers].at = now_ms() - t0 + ms;
	timers[ntimers].kind = kind;
	timers[ntimers].w = w;
	timers[ntimers].done = false;
	ntimers++;
}

static void create_window(struct win *w);

static void xt_configure(void *d, struct xdg_toplevel *xt, int32_t cw, int32_t ch, struct wl_array *states) {
	struct win *w = d;
	char st[160] = "";
	uint32_t *s;
	wl_array_for_each(s, states) {
		const char *n = *s == XDG_TOPLEVEL_STATE_MAXIMIZED ? "maximized" : *s == XDG_TOPLEVEL_STATE_FULLSCREEN ? "fullscreen" :
			*s == XDG_TOPLEVEL_STATE_RESIZING ? "resizing" : *s == XDG_TOPLEVEL_STATE_ACTIVATED ? "activated" :
			*s == XDG_TOPLEVEL_STATE_TILED_LEFT ? "tiled_left" : *s == XDG_TOPLEVEL_STATE_TILED_RIGHT ? "tiled_right" :
			*s == XDG_TOPLEVEL_STATE_TILED_TOP ? "tiled_top" : *s == XDG_TOPLEVEL_STATE_TILED_BOTTOM ? "tiled_bottom" :
			*s == XDG_TOPLEVEL_STATE_SUSPENDED ? "suspended" : "other";
		if (st[0]) strncat(st, ",", sizeof st - strlen(st) - 1);
		strncat(st, n, sizeof st - strlen(st) - 1);
	}
	w->cfg_w = cw;
	w->cfg_h = ch;
	out("w%d configure %dx%d states=%s", w->n, cw, ch, st[0] ? st : "-");
}
static void xt_close(void *d, struct xdg_toplevel *xt) { struct win *w = d; out("w%d closed", w->n); running = false; }
static void xt_bounds(void *d, struct xdg_toplevel *xt, int32_t w, int32_t h) {}
static void xt_caps(void *d, struct xdg_toplevel *xt, struct wl_array *a) {}
static const struct xdg_toplevel_listener xt_listener = {xt_configure, xt_close, xt_bounds, xt_caps};

static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) {
	struct win *w = d;
	xdg_surface_ack_configure(xs, serial);
	// the compositor's size when it gives one and ours is not fixed; else the one we want
	if (!w->fixed && w->cfg_w > 0 && w->cfg_h > 0) { w->cur_w = w->cfg_w; w->cur_h = w->cfg_h; }
	else if (w->cur_w == 0) { w->cur_w = w->w; w->cur_h = w->h; }
	// an honest client keeps its own limits whatever the compositor asks
	if (w->minw && w->cur_w < w->minw) w->cur_w = w->minw;
	if (w->minh && w->cur_h < w->minh) w->cur_h = w->minh;
	if (w->maxw && w->cur_w > w->maxw) w->cur_w = w->maxw;
	if (w->maxh && w->cur_h > w->maxh) w->cur_h = w->maxh;
	draw(w);
	w->configured = true;
	if (!w->mapped) {
		w->mapped = true;
		out("w%d map %dx%d", w->n, w->cur_w, w->cur_h);
		if (w->late_title) add_timer(w, w->late_ms, T_TITLE);
		if (w->rw) add_timer(w, w->resize_ms, T_RESIZE);
		if (w->minimize_ms > 0) add_timer(w, w->minimize_ms, T_MINIMIZE);
		if (w->activate_ms > 0) add_timer(w, w->activate_ms, T_ACTIVATE);
		for (int i = 0; i < w->nfs; i++) add_timer(w, w->fs_ms[i], w->fs_kind[i]);
		if (w->pw) open_popup(w);
		for (int i = 0; i < nwins; i++)   // the children wait for their parent
			if (wins[i].parent == w->n && !wins[i].created) create_window(&wins[i]);
	}
}
static const struct xdg_surface_listener xs_listener = {xs_configure};

static void create_window(struct win *w) {
	w->created = true;
	w->surface = wl_compositor_create_surface(compositor);
	w->xs = xdg_wm_base_get_xdg_surface(wm, w->surface);
	xdg_surface_add_listener(w->xs, &xs_listener, w);
	w->xt = xdg_surface_get_toplevel(w->xs);
	xdg_toplevel_add_listener(w->xt, &xt_listener, w);
	xdg_toplevel_set_title(w->xt, w->title);
	xdg_toplevel_set_app_id(w->xt, w->app_id);
	if (w->minw || w->minh) xdg_toplevel_set_min_size(w->xt, w->minw, w->minh);
	if (w->maxw || w->maxh) xdg_toplevel_set_max_size(w->xt, w->maxw, w->maxh);
	if (w->parent > 0) xdg_toplevel_set_parent(w->xt, wins[w->parent - 1].xt);
	if (w->is_dialog && wm_dialog) {
		w->dialog = xdg_wm_dialog_v1_get_xdg_dialog(wm_dialog, w->xt);
		if (w->modal) xdg_dialog_v1_set_modal(w->dialog);
	}
	if (w->fullscreen) xdg_toplevel_set_fullscreen(w->xt, NULL);
	if (w->maximize) xdg_toplevel_set_maximized(w->xt);
	wl_surface_commit(w->surface);   // the initial commit: no buffer, the compositor answers with a configure
}

// xdg-activation: the token comes back in done; activate the window with it
static void token_done(void *d, struct xdg_activation_token_v1 *tok, const char *token) {
	struct win *w = d;
	xdg_activation_v1_activate(activation, token, w->surface);
	xdg_activation_token_v1_destroy(tok);
	out("w%d activate", w->n);
}
static const struct xdg_activation_token_v1_listener token_listener = {token_done};
static void activate_window(struct win *w) {
	if (activation == NULL) { out("w%d activate unavailable", w->n); return; }
	struct xdg_activation_token_v1 *tok = xdg_activation_v1_get_activation_token(activation);
	xdg_activation_token_v1_add_listener(tok, &token_listener, w);
	xdg_activation_token_v1_set_surface(tok, w->surface);
	xdg_activation_token_v1_commit(tok);
}

static void wm_ping(void *d, struct xdg_wm_base *b, uint32_t serial) { xdg_wm_base_pong(b, serial); }
static const struct xdg_wm_base_listener wm_listener = {wm_ping};

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	if (!strcmp(iface, "wl_compositor")) compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, "wl_shm")) shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, "xdg_wm_base")) {
		wm = wl_registry_bind(r, name, &xdg_wm_base_interface, ver < 6 ? ver : 6);   // 6: the suspended state
		xdg_wm_base_add_listener(wm, &wm_listener, NULL);
	} else if (!strcmp(iface, "xdg_wm_dialog_v1")) wm_dialog = wl_registry_bind(r, name, &xdg_wm_dialog_v1_interface, 1);
	else if (!strcmp(iface, "xdg_activation_v1")) activation = wl_registry_bind(r, name, &xdg_activation_v1_interface, 1);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t name) {}
static const struct wl_registry_listener reg_listener = {reg_global, reg_remove};

// ---- command line ----
static bool parse_wh(const char *s, int *w, int *h) { return sscanf(s, "%dx%d", w, h) == 2 && *w >= 0 && *h >= 0; }

static uint32_t name_list(const char *s, const char *const *names, const uint32_t *vals, int n) {
	char buf[128];
	snprintf(buf, sizeof buf, "%s", s);
	uint32_t r = 0;
	for (char *save, *tok = strtok_r(buf, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
		bool found = false;
		for (int i = 0; i < n; i++) if (!strcmp(tok, names[i])) { r |= vals[i]; found = true; }
		if (!found) { fprintf(stderr, "winclient: unknown name '%s'\n", tok); exit(2); }
	}
	return r;
}
static const char *const edge_names[] = {"none", "top", "bottom", "left", "right", "top_left", "bottom_left", "top_right", "bottom_right"};
static const uint32_t edge_vals[] = {0, 1, 2, 3, 4, 5, 6, 7, 8};
static const char *const adj_names[] = {"none", "slide_x", "slide_y", "flip_x", "flip_y", "resize_x", "resize_y"};
static const uint32_t adj_vals[] = {0, 1, 2, 4, 8, 16, 32};

static void usage(void) {
	fprintf(stderr, "usage: winclient [--seconds N] [--quiet] [window options] [--next window options]...\n"
		"see the head of tests/winclient/winclient.c\n");
	exit(2);
}

int main(int argc, char **argv) {
	int seconds = 0;
	struct win *w = &wins[0];
	nwins = 1;
	*w = (struct win){.n = 1, .title = "winclient", .app_id = "winclient", .w = 400, .h = 300, .color = 0x3070b0,
		.prw = 1, .prh = 1, .panchor = 8, .pgravity = 8};
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
#define NEXT (i + 1 < argc ? argv[++i] : (usage(), (char *)0))
		if (!strcmp(a, "--seconds")) seconds = atoi(NEXT);
		else if (!strcmp(a, "--quiet")) quiet = true;
		else if (!strcmp(a, "--next")) {
			if (nwins >= MAXW) usage();
			w = &wins[nwins];
			*w = (struct win){.n = ++nwins, .title = "winclient", .app_id = "winclient", .w = 400, .h = 300, .color = 0xb07030,
				.prw = 1, .prh = 1, .panchor = 8, .pgravity = 8};
		}
		else if (!strcmp(a, "--title")) w->title = NEXT;
		else if (!strcmp(a, "--app-id")) w->app_id = NEXT;
		else if (!strcmp(a, "--size")) { if (!parse_wh(NEXT, &w->w, &w->h)) usage(); }
		else if (!strcmp(a, "--min")) { if (!parse_wh(NEXT, &w->minw, &w->minh)) usage(); }
		else if (!strcmp(a, "--max")) { if (!parse_wh(NEXT, &w->maxw, &w->maxh)) usage(); }
		else if (!strcmp(a, "--fixed")) w->fixed = true;
		else if (!strcmp(a, "--color")) w->color = (uint32_t)strtoul(NEXT, NULL, 16);
		else if (!strcmp(a, "--shadow")) w->shadow = atoi(NEXT);
		else if (!strcmp(a, "--parent")) w->parent = atoi(NEXT);
		else if (!strcmp(a, "--dialog")) w->is_dialog = true;
		else if (!strcmp(a, "--modal")) w->modal = true;
		else if (!strcmp(a, "--fullscreen")) w->fullscreen = true;
		else if (!strcmp(a, "--maximize")) w->maximize = true;
		else if (!strcmp(a, "--title-late")) { w->late_ms = atol(NEXT); w->late_title = NEXT; }
		else if (!strcmp(a, "--minimize-after")) w->minimize_ms = atol(NEXT);
		else if (!strcmp(a, "--activate-after")) w->activate_ms = atol(NEXT);
		else if (!strcmp(a, "--fullscreen-after") || !strcmp(a, "--unfullscreen-after")) {
			if (w->nfs >= MAXFS) usage();
			w->fs_kind[w->nfs] = a[2] == 'f' ? T_FS : T_UNFS;
			w->fs_ms[w->nfs++] = atol(NEXT);
		}
		else if (!strcmp(a, "--resize-after")) { w->resize_ms = atol(NEXT); if (!parse_wh(NEXT, &w->rw, &w->rh)) usage(); }
		else if (!strcmp(a, "--popup")) { if (!parse_wh(NEXT, &w->pw, &w->ph)) usage(); }
		else if (!strcmp(a, "--popup-rect")) { if (sscanf(NEXT, "%d,%d,%d,%d", &w->prx, &w->pry, &w->prw, &w->prh) != 4) usage(); }
		else if (!strcmp(a, "--popup-anchor")) w->panchor = name_list(NEXT, edge_names, edge_vals, 9);
		else if (!strcmp(a, "--popup-gravity")) w->pgravity = name_list(NEXT, edge_names, edge_vals, 9);
		else if (!strcmp(a, "--popup-adjust")) w->padjust = name_list(NEXT, adj_names, adj_vals, 7);
		else usage();
	}
	for (int i = 0; i < nwins; i++) {
		struct win *x = &wins[i];
		if (x->fixed) { x->minw = x->maxw = x->w; x->minh = x->maxh = x->h; }
		if (x->parent >= x->n || x->parent < 0) { fprintf(stderr, "winclient: --parent must name an earlier window\n"); return 2; }
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	display = wl_display_connect(NULL);
	if (!display) { fprintf(stderr, "winclient: no Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(display);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(display);
	if (!compositor || !shm || !wm) { fprintf(stderr, "winclient: missing globals\n"); return 1; }
	out("globals dialog=%d", wm_dialog != NULL);
	t0 = now_ms();
	if (seconds > 0) add_timer(NULL, seconds * 1000L, T_QUIT);
	for (int i = 0; i < nwins; i++) if (wins[i].parent == 0) create_window(&wins[i]);

	while (running) {
		long next = -1, t = now_ms() - t0;
		for (int i = 0; i < ntimers; i++) {
			if (timers[i].done) continue;
			long d = timers[i].at - t;
			if (d <= 0) {
				timers[i].done = true;
				struct win *x = timers[i].w;
				if (timers[i].kind == T_QUIT) { running = false; continue; }
				if (timers[i].kind == T_TITLE) {
					xdg_toplevel_set_title(x->xt, x->late_title);
					wl_surface_commit(x->surface);
					out("w%d title \"%s\"", x->n, x->late_title);
				} else if (timers[i].kind == T_RESIZE) {
					x->cur_w = x->rw; x->cur_h = x->rh;
					x->fixed = true;   // from now on this is the size we want, whatever is configured
					draw(x);
					out("w%d resized %dx%d", x->n, x->rw, x->rh);
				} else if (timers[i].kind == T_MINIMIZE) {
					xdg_toplevel_set_minimized(x->xt);
					out("w%d minimize", x->n);
				} else if (timers[i].kind == T_ACTIVATE) {
					activate_window(x);
				} else if (timers[i].kind == T_FS) {
					xdg_toplevel_set_fullscreen(x->xt, NULL);
					out("w%d fullscreen", x->n);
				} else if (timers[i].kind == T_UNFS) {
					xdg_toplevel_unset_fullscreen(x->xt);
					out("w%d unfullscreen", x->n);
				}
				continue;
			}
			if (next < 0 || d < next) next = d;
		}
		while (wl_display_prepare_read(display) != 0) wl_display_dispatch_pending(display);
		wl_display_flush(display);
		struct pollfd pfd = {wl_display_get_fd(display), POLLIN, 0};
		int r = poll(&pfd, 1, next < 0 ? 1000 : (int)next);
		if (r > 0) wl_display_read_events(display); else wl_display_cancel_read(display);
		if (wl_display_dispatch_pending(display) < 0) { fprintf(stderr, "winclient: display error\n"); return 1; }
	}
	wl_display_flush(display);
	return 0;
}
