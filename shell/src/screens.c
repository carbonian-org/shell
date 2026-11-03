// Virtual screens: `carbonian-ctl screen add NAME WxH [right-of|left-of|above|below OUTPUT] [scale S]`, `screen remove NAME`,
// `screen list`, and screens.conf. A virtual screen is an output of a wlr_headless_backend added to the
// multi backend the first time one is asked for; it is a screen like any other (a terminal of its own
// in extend mode, windows that move to it, the layout), only placed by screens.conf or the command.
//
// Owners (architecture.md S1 to S3): the headless backend is owned by the multi backend once added (it
// is destroyed with it, shell->headless only remembers it). Each struct vscreen is allocated in
// vscreen_add and freed by its own destroy listener, which is on the output's events.destroy and
// removes itself; vscreen_finish (main(), before the backend goes) destroys the outputs still there,
// so no listener of this module is left for wlroots 0.20 to assert on. The module has no timer and
// no buffer.
#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/backend/headless.h>
#include <wlr/backend/multi.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/util/log.h>

#include <sys/stat.h>

#include "screens.h"
#include "shell.h"

#define VSCREEN_MAX 8
#define NAME_LEN 32

struct vscreen {
	struct wl_list link;
	char name[NAME_LEN];
	char rel[NAME_LEN];        // the output it goes beside (empty: after the last one)
	char dir;                  // on which side of it: 'r' right-of (the default), 'l' left-of, 'a' above, 'b' below
	float scale;
	struct wlr_output *out;
	struct wl_listener destroy;
};

static struct wl_list vscreens = {&vscreens, &vscreens};
static struct vscreen *pending;   // the one vscreen_add is making: handle_new_output runs inside it

// ---- screens.conf: `screen NAME ID right-of OUTPUT scale S` (the user's file last, it wins) ----

struct conf_line {
	char name[NAME_LEN], id[64], rel[NAME_LEN];
	char dir;
	float scale;
	bool found;
};

// right-of, left-of, above, below: the side a screen goes on (0: not a side)
static char side_of(const char *k) {
	return strcmp(k, "right-of") == 0 ? 'r' : strcmp(k, "left-of") == 0 ? 'l' : strcmp(k, "above") == 0 ? 'a' : strcmp(k, "below") == 0 ? 'b' : 0;
}

static void conf_read(const char *path, const char *key, struct conf_line *c) {
	FILE *f = path[0] ? fopen(path, "r") : NULL;
	if (f == NULL) return;
	char line[400];
	while (fgets(line, sizeof line, f)) {
		char *save = NULL, *tok = strtok_r(line, " \t\r\n", &save);
		if (tok == NULL || tok[0] == '#' || strcmp(tok, "screen") != 0) continue;
		char *name = strtok_r(NULL, " \t\r\n", &save), *id = strtok_r(NULL, " \t\r\n", &save);
		if (name == NULL || id == NULL || (strcmp(name, key) != 0 && strcmp(id, key) != 0)) continue;
		memset(c, 0, sizeof *c);
		c->found = true;
		c->scale = 1;
		snprintf(c->name, sizeof c->name, "%s", name);
		snprintf(c->id, sizeof c->id, "%s", id);
		char *k;
		while ((k = strtok_r(NULL, " \t\r\n", &save)) != NULL) {
			char *v = strtok_r(NULL, " \t\r\n", &save);
			if (v == NULL) break;
			if (side_of(k)) { snprintf(c->rel, sizeof c->rel, "%s", v); c->dir = side_of(k); }
			else if (strcmp(k, "scale") == 0) {
				float s = strtof(v, NULL);
				if (s >= 0.5f && s <= 4) c->scale = s;
			}
		}
	}
	fclose(f);
}

static void conf_find(const char *key, struct conf_line *c) {
	memset(c, 0, sizeof *c);
	c->scale = 1;
	char user[512] = "";
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && xdg[0]) snprintf(user, sizeof user, "%s/carbonian/screens.conf", xdg);
	else if (home) snprintf(user, sizeof user, "%s/.config/carbonian/screens.conf", home);
	conf_read("/etc/carbonian/screens.conf", key, c);
	conf_read(user, key, c);
}

// ---- the screens ----

static struct vscreen *by_name(const char *name) {
	struct vscreen *v;
	wl_list_for_each(v, &vscreens, link) if (strcmp(v->name, name) == 0) return v;
	return NULL;
}

static void vscreen_destroyed(struct wl_listener *listener, void *data) {
	struct vscreen *v = wl_container_of(listener, v, destroy);
	wl_list_remove(&v->destroy.link);
	wl_list_remove(&v->link);
	if (pending == v) pending = NULL;
	free(v);
}

bool vscreen_claim(struct shell *shell, struct wlr_output *o, float *scale) {
	if (pending == NULL || shell->headless == NULL || o->backend != shell->headless) return false;
	struct vscreen *v = pending;
	pending = NULL;
	v->out = o;
	wlr_output_set_name(o, v->name);
	v->destroy.notify = vscreen_destroyed;
	wl_signal_add(&o->events.destroy, &v->destroy);
	*scale = v->scale;
	return true;
}

static bool valid_name(const char *s) {
	size_t n = strlen(s);
	if (n == 0 || n >= NAME_LEN) return false;
	for (size_t i = 0; i < n; i++) if (!isalnum((unsigned char)s[i]) && s[i] != '-' && s[i] != '_') return false;
	return true;
}

static struct output *output_named(struct shell *shell, const char *name) {
	struct output *o;
	wl_list_for_each(o, &shell->outputs, link) if (strcmp(o->wlr_output->name, name) == 0) return o;
	return NULL;
}

static const char *vscreen_add(struct shell *shell, const char *name, const char *size, char **save, char *out, size_t n) {
	int w, h;
	char junk;
	if (name == NULL || size == NULL || sscanf(size, "%dx%d%c", &w, &h, &junk) != 2 || w < 64 || h < 64 || w > 8192 || h > 8192)
		return "error: screen add NAME WxH [right-of|left-of|above|below OUTPUT] [scale S]";
	struct conf_line c;
	conf_find(name, &c);
	const char *real = c.found ? c.name : name;   // named by its device id: screens.conf gives the name
	if (!valid_name(real)) return "error: a name is letters, digits, - and _ (31 at most)";
	// `replace`: a device that comes back (its daemon died and left the screen behind) takes its own place again
	bool replace = *save != NULL && strstr(*save, "replace") != NULL;
	struct vscreen *old = by_name(real);
	if (replace && old != NULL) {
		wlr_output_destroy(old->out);   // its destroy listeners run: ours frees it, the shell lays out again
		old = NULL;
	}
	if (old != NULL || output_named(shell, real) != NULL) return "error: that name is a screen already";
	if (wl_list_length(&vscreens) >= VSCREEN_MAX) return "error: too many virtual screens";
	char rel[NAME_LEN] = "", dir = c.dir ? c.dir : 'r';
	float scale = c.scale;
	snprintf(rel, sizeof rel, "%s", c.rel);
	char *k;
	while ((k = strtok_r(NULL, " \t\r\n", save)) != NULL) {
		if (strcmp(k, "replace") == 0) continue;
		char *v = strtok_r(NULL, " \t\r\n", save);
		if (v == NULL) return "error: right-of|left-of|above|below OUTPUT, or scale S";
		if (side_of(k)) {
			if (strlen(v) >= sizeof rel) return "error: no such screen";
			snprintf(rel, sizeof rel, "%s", v);
			dir = side_of(k);
		} else if (strcmp(k, "scale") == 0) {
			scale = strtof(v, NULL);
			if (scale < 0.5f || scale > 4) return "error: a scale from 0.5 to 4";
		} else {
			return "error: right-of|left-of|above|below OUTPUT, or scale S";
		}
	}
	if (rel[0] && output_named(shell, rel) == NULL) return "error: right-of: no such screen";

	if (shell->headless == NULL) {
		struct wl_event_loop *loop = wl_display_get_event_loop(shell->display);
		struct wlr_backend *hb = wlr_headless_backend_create(loop);
		if (hb == NULL) return "error: the headless backend could not be made";
		if (!wlr_multi_backend_add(shell->backend, hb)) {
			wlr_backend_destroy(hb);
			return "error: the headless backend could not be added";
		}
		// the multi backend started long ago and does not start what is added to it
		if (!wlr_backend_start(hb)) {
			wlr_multi_backend_remove(shell->backend, hb);
			wlr_backend_destroy(hb);
			return "error: the headless backend would not start";
		}
		shell->headless = hb;
	}
	struct vscreen *v = calloc(1, sizeof *v);
	if (v == NULL) return "error: out of memory";
	snprintf(v->name, sizeof v->name, "%s", real);
	snprintf(v->rel, sizeof v->rel, "%s", rel);
	v->dir = dir;
	v->scale = scale;
	wl_list_insert(vscreens.prev, &v->link);   // creation order: a later one can go beside an earlier one
	pending = v;
	struct wlr_output *o = wlr_headless_add_output(shell->headless, (unsigned)w, (unsigned)h);
	if (o == NULL || v->out == NULL) {
		pending = NULL;
		wl_list_remove(&v->link);
		free(v);
		if (o != NULL) wlr_output_destroy(o);
		return "error: the screen could not be made";
	}
	screens_apply(shell);
	snprintf(out, n, "ok added %s %dx%d", v->name, w, h);
	return out;
}

const char *vscreen_ctl(struct shell *shell, const char *arg, char **save, char *out, size_t n) {
	if (arg == NULL || strcmp(arg, "list") == 0) {
		int len = snprintf(out, n, "ok screens=%d", wl_list_length(&vscreens));
		struct vscreen *v;
		wl_list_for_each(v, &vscreens, link) {
			if (len < 0 || (size_t)len >= n) break;
			struct wlr_box b = {0};
			bool placed = wlr_output_layout_get(shell->output_layout, v->out) != NULL;
			if (placed) wlr_output_layout_get_box(shell->output_layout, v->out, &b);
			len += snprintf(out + len, n - (size_t)len, "\nscreen %s %dx%d@%d,%d %s=%s scale=%.4g %s", v->name,
				v->out->width, v->out->height, b.x, b.y, v->dir == 'l' ? "left-of" : v->dir == 'a' ? "above" : v->dir == 'b' ? "below" : "right-of", v->rel[0] ? v->rel : "-", v->scale, placed ? "on" : "off");
		}
		return out;
	}
	if (strcmp(arg, "add") == 0) {
		char *name = strtok_r(NULL, " \t\r\n", save), *size = strtok_r(NULL, " \t\r\n", save);
		return vscreen_add(shell, name, size, save, out, n);
	}
	if (strcmp(arg, "remove") == 0) {
		char *name = strtok_r(NULL, " \t\r\n", save);
		if (name == NULL) return "error: screen remove NAME";
		struct vscreen *v = by_name(name);
		if (v == NULL) return "error: no such virtual screen (screen list)";
		snprintf(out, n, "ok removed %s", name);
		wlr_output_destroy(v->out);   // its destroy listeners run: ours frees v, the shell's lays out again
		return out;
	}
	return "error: screen add NAME WxH [right-of|left-of|above|below OUTPUT] [scale S] | remove NAME | list";
}

void vscreen_place(struct shell *shell, struct output *out, int *x, int *y) {
	struct vscreen *v;
	wl_list_for_each(v, &vscreens, link) {
		if (v->out != out->wlr_output) continue;
		if (!v->rel[0]) return;
		struct output *r = output_named(shell, v->rel);
		if (r == NULL || r == out || wlr_output_layout_get(shell->output_layout, r->wlr_output) == NULL) return;
		struct wlr_box b = {0};
		wlr_output_layout_get_box(shell->output_layout, r->wlr_output, &b);
		int w = 0, h = 0;
		wlr_output_effective_resolution(out->wlr_output, &w, &h);
		switch (v->dir) {
		case 'l': *x = b.x - w; *y = b.y; break;
		case 'a': *x = b.x; *y = b.y - h; break;
		case 'b': *x = b.x; *y = b.y + b.height; break;
		default: *x = b.x + b.width; *y = b.y; break;
		}
		return;
	}
}

void vscreen_finish(struct shell *shell) {
	(void)shell;
	while (!wl_list_empty(&vscreens)) {
		struct vscreen *v = wl_container_of(vscreens.next, v, link);
		wlr_output_destroy(v->out);   // vscreen_destroyed takes v off the list
	}
}

// ---- the layout: where each screen is, free of the order they came in (carbonian-arrange drags them; `display place`) ----
// ~/.config/carbonian/positions: `KEY X Y` per line (KEY as the displays file names a screen: make/model/serial, or the name of a virtual one).
// A screen with a line goes there; the others are placed as before. Mirror mode ignores them.

struct pos {
	char key[200];
	int x, y;
};
static struct pos positions[32];
static int n_pos;
static bool pos_loaded;

static void screen_key(struct wlr_output *o, char *key, size_t n) {   // as output_key in carbonian-shell.c
	if (o->make || o->model || o->serial) snprintf(key, n, "%s/%s/%s", o->make ? o->make : "", o->model ? o->model : "", o->serial ? o->serial : "");
	else snprintf(key, n, "%s", o->name);
	for (char *c = key; *c; c++) if (*c == ' ' || *c == '\t') *c = '_';
}

static void pos_path(char *path, size_t n) {
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && xdg[0]) snprintf(path, n, "%s/carbonian/positions", xdg);
	else if (home) snprintf(path, n, "%s/.config/carbonian/positions", home);
	else path[0] = 0;
}

static void pos_load(void) {
	if (pos_loaded) return;
	pos_loaded = true;
	char path[512], line[400];
	pos_path(path, sizeof path);
	FILE *f = path[0] ? fopen(path, "r") : NULL;
	if (f == NULL) return;
	while (n_pos < 32 && fgets(line, sizeof line, f)) {
		struct pos p;
		if (line[0] == '#' || sscanf(line, "%199s %d %d", p.key, &p.x, &p.y) != 3) continue;
		positions[n_pos++] = p;
	}
	fclose(f);
}

static void pos_save(void) {
	char path[512], dir[512], tmp[530];
	pos_path(path, sizeof path);
	if (!path[0]) return;
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) { *slash = 0; mkdir(dir, 0755); }
	snprintf(tmp, sizeof tmp, "%s.new", path);
	FILE *f = fopen(tmp, "w");
	if (f == NULL) return;
	fputs("# where each screen is: KEY X Y (carbonian-arrange writes it; carbonian-ctl display place NAME auto forgets a line)\n", f);
	for (int i = 0; i < n_pos; i++) fprintf(f, "%s %d %d\n", positions[i].key, positions[i].x, positions[i].y);
	fclose(f);
	rename(tmp, path);
}

// screens_apply: a screen the user has placed
bool layout_position(struct shell *shell, struct output *out, int *x, int *y) {
	(void)shell;
	pos_load();
	char key[200];
	screen_key(out->wlr_output, key, sizeof key);
	for (int i = 0; i < n_pos; i++) {
		if (strcmp(positions[i].key, key) != 0) continue;
		*x = positions[i].x;
		*y = positions[i].y;
		return true;
	}
	return false;
}

// the pointer crosses from a screen to another only where their edges touch: a layout where one does not touch the others (all of it joined, edge to edge)
// leaves a screen the mouse cannot reach, and the mouse trapped on it
static bool boxes_touch(const struct wlr_box *a, const struct wlr_box *b) {
	bool vertical = (a->x + a->width == b->x || b->x + b->width == a->x) && a->y < b->y + b->height && a->y + a->height > b->y;
	bool horizontal = (a->y + a->height == b->y || b->y + b->height == a->y) && a->x < b->x + b->width && a->x + a->width > b->x;
	return vertical || horizontal;
}

static bool boxes_connected(const struct wlr_box *b, int n) {
	bool seen[32] = {false};
	int stack[32], top = 0, found = 0;
	if (n <= 1) return true;
	stack[top++] = 0;
	seen[0] = true;
	while (top > 0) {
		int i = stack[--top];
		found++;
		for (int j = 0; j < n; j++) {
			if (!seen[j] && boxes_touch(&b[i], &b[j])) {
				seen[j] = true;
				stack[top++] = j;
			}
		}
	}
	return found == n;
}

// carbonian-ctl display layout | place NAME X Y | place NAME auto
const char *layout_ctl(struct shell *shell, const char *verb, char **save, char *out, size_t n) {
	if (strcmp(verb, "layout") == 0) {
		int len = snprintf(out, n, "ok layout");
		struct output *o;
		wl_list_for_each_reverse(o, &shell->outputs, link) {
			struct wlr_box b = {0};
			if (!o->wlr_output->enabled || wlr_output_layout_get(shell->output_layout, o->wlr_output) == NULL) continue;
			wlr_output_layout_get_box(shell->output_layout, o->wlr_output, &b);
			if (len < 0 || (size_t)len >= n) break;
			len += snprintf(out + len, n - (size_t)len, "\nscreen %s %d %d %d %d %s%s", o->wlr_output->name, b.x, b.y, b.width, b.height,
				o == shell->primary ? "primary" : "-", o->virt ? " virtual" : "");
		}
		return out;
	}
	char *name = strtok_r(NULL, " \t\r\n", save), *xs = strtok_r(NULL, " \t\r\n", save), *ys = strtok_r(NULL, " \t\r\n", save);
	if (name == NULL || xs == NULL) return "error: display place NAME X Y | place NAME auto | layout";
	struct output *o, *target = NULL;
	wl_list_for_each(o, &shell->outputs, link) if (strcmp(o->wlr_output->name, name) == 0) target = o;
	if (target == NULL) return "error: no such screen";
	pos_load();
	char key[200];
	screen_key(target->wlr_output, key, sizeof key);
	if (strcmp(xs, "auto") == 0) {
		for (int i = 0; i < n_pos; i++) if (strcmp(positions[i].key, key) == 0) positions[i] = positions[--n_pos];
	} else {
		char junk;
		int x, y;
		if (ys == NULL || sscanf(xs, "%d%c", &x, &junk) != 1 || sscanf(ys, "%d%c", &y, &junk) != 1 || abs(x) > 100000 || abs(y) > 100000)
			return "error: display place NAME X Y (pixels)";
		int w = 0, h = 0;
		wlr_output_effective_resolution(target->wlr_output, &w, &h);
		wl_list_for_each(o, &shell->outputs, link) {   // screens do not overlap: a place that would is refused
			struct wlr_box b = {0};
			if (o == target || !o->wlr_output->enabled || wlr_output_layout_get(shell->output_layout, o->wlr_output) == NULL) continue;
			wlr_output_layout_get_box(shell->output_layout, o->wlr_output, &b);
			if (x < b.x + b.width && x + w > b.x && y < b.y + b.height && y + h > b.y) {
				snprintf(out, n, "error: that overlaps %s", o->wlr_output->name);
				return out;
			}
		}
		struct wlr_box all[32];
		int na = 0;
		wl_list_for_each(o, &shell->outputs, link) {   // with this screen where it is asked to go, does every screen still touch another?
			if (!o->wlr_output->enabled || wlr_output_layout_get(shell->output_layout, o->wlr_output) == NULL || na == 32) continue;
			if (o == target) all[na++] = (struct wlr_box){x, y, w, h};
			else wlr_output_layout_get_box(shell->output_layout, o->wlr_output, &all[na++]);
		}
		if (!boxes_connected(all, na)) return "error: that would leave a screen the mouse cannot reach (every screen must touch another, edge to edge)";
		int i = 0;
		while (i < n_pos && strcmp(positions[i].key, key) != 0) i++;
		if (i == n_pos) {
			if (n_pos == 32) return "error: too many placed screens";
			n_pos++;
		}
		snprintf(positions[i].key, sizeof positions[i].key, "%s", key);
		positions[i].x = x;
		positions[i].y = y;
	}
	pos_save();
	screens_apply(shell);
	return "ok";
}
