// The Carbonian login screen drawn by the compositor: see greeter.h.
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE   // explicit_bzero
#include "greeter.h"

#include <errno.h>
#include <math.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "canvas.h"
#include "handoff.h"
#include "palette.h"
#include "text.h"

#define CARBONIAN_SESSION "/usr/bin/carbonian-session"
#define FONT "JetBrains Mono"
#define FIELD_MAX 256
#define FIELD_COLS 64          // the fields canvas: login, password, a gap, the message
#define FIELD_ROWS 4
#define FRAME_MS 16
#define FADE_IN_MS 450
#define SHARDS_OUT_MS 650     // the boot's shards dissolve...
#define SHARDS_LEAD_MS 250    // ...and the banner starts after them
#define FADE_OUT_MS 450
#define LETTER_MS 28           // the verdict is typed in letter by letter...
#define BLINK_OFF_MS 110       // ...then blinks twice
#define BLINK_ON_MS 140
#define GRANTED_HOLD_MS 500
#define CURSOR_BLINK_MS 530

// the banner grid: larger than any banner, fed from row 60 so cursor-up never clips
#define GRID_COLS 400
#define GRID_ROWS 120
#define GRID_ROW0 60
#define GRID_COL0 0      // a newline returns to column 0 anyway; cursor-back stops there

#define palette (pal.ansi)    // the chosen palette (palette.h)

enum field { F_USER, F_PASS };
enum msg_kind { MSG_INFO, MSG_ERROR, MSG_DENIED, MSG_GRANTED };
enum request { R_NONE, R_CREATE, R_AUTH, R_START, R_CANCEL };
enum anim { A_NONE, A_FADE_IN, A_STAMP, A_FADE_OUT };

struct greeter {
	struct wl_event_loop *loop;
	struct wl_event_source *timer;
	void (*done)(void *data);
	void *done_data;

	struct text_font *font;
	int cw, ch;

	struct wlr_scene_tree *parent;
	int width, height;              // the screen
	struct text_grid *banner;
	struct canvas *banner_canvas;   // just the banner's box
	struct text_grid *fields;
	struct canvas *fields_canvas;   // FIELD_COLS x FIELD_ROWS cells under the info column
	struct canvas *shards;          // the boot's shards, handed over (only at the first start)

	// the form
	enum field active;
	char user[FIELD_MAX], pass[FIELD_MAX];
	size_t passlen;                 // in characters, for the dots
	char msg[512];
	enum msg_kind msg_kind;
	bool checking;                  // the password is with greetd: pulse
	int info_col;                   // the banner's info column (OS, Build, Host): it never pulses
	bool locked;                    // no typing (a request or an animation is on)
	bool leaving;                   // stopping: fade out, then just wait to be closed

	// greetd
	int sock;
	struct wl_event_source *sock_source;
	enum request pending;
	bool recreate_after_cancel;     // wrong password: ask again for the same user
	// greetd takes ~1.2 s on a Pi 2 to ask for the password (a worker, PAM): the password
	// field opens at once and takes keys meanwhile; Enter or Esc wait for the question
	bool queued_submit, queued_cancel;

	// animations
	enum anim anim;
	long anim_start;
	char stamp[64];                 // "A C C E S S   G R A N T E D"
	long checking_start;
	long blink_start;               // the cursor's phase restarts on every key
};

static long now_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static float smoothstep(float t) {
	if (t < 0) t = 0;
	if (t > 1) t = 1;
	return t * t * (3 - 2 * t);
}

// ---- drawing ----

// the logo's purple (magenta, bright magenta) dimmed towards the background by k
static void pulse_palette(uint32_t out[16], float k) {
	memcpy(out, palette, sizeof(uint32_t) * 16);
	uint32_t bg = palette[0];
	for (int e = 5; e <= 13; e += 8) {
		uint32_t c = palette[e], r = 0;
		for (int s = 0; s <= 16; s += 8) {
			int b = (bg >> s) & 0xff, v = (c >> s) & 0xff;
			r |= (uint32_t)(b + (v - b) * k) << s;
		}
		out[e] = r;
	}
}

static void puts_ansi(struct text_grid *t, const char *s);

// The login screen's own composition (it used to read the console's banner, with a table of
// OS / Build / Host / TTY and the fields hung under it): the crystal on the left; on its right, at the
// height of its middle, a block with the system's name, the machine, and under them the fields, all on
// one left edge. The crystal is 24 cells wide and 16 tall; the block is 7 rows (name, machine, a gap,
// login, password, a gap, the message) and starts 4 rows down, so its middle is the crystal's.
static const char *const CRYSTAL[] = {
	"\033[90m              .",
	"\033[90m             /\033[35m^\033[90m\\",
	"\033[90m            /\033[35m/|\\\033[90m\\",
	"\033[90m           /\033[35m/ | \\\033[90m\\",
	"\033[90m          /\033[35m/ \033[97m.\033[35m|\033[97m.\033[35m \\\033[90m\\",
	"\033[90m         /\033[35m/  /\033[97m|\033[35m\\  \\\033[90m\\",
	"\033[90m        /\033[35m/  / \033[97m|\033[35m \\  \\\033[90m\\",
	"\033[90m       /\033[35m/__/  \033[97m|\033[35m  \\__\\\033[90m\\",
	"\033[90m       \\\033[35m\\  \\  \033[97m|\033[35m  /  /\033[90m/",
	"\033[90m        \\\033[35m\\  \\ \033[97m|\033[35m /  /\033[90m/",
	"\033[90m         \\\033[35m\\  \\\033[97m|\033[35m/  /\033[90m/",
	"\033[90m          \\\033[35m\\ \033[97m'|'\033[35m /\033[90m/",
	"\033[90m           \\\033[35m\\ \033[97m|\033[35m /\033[90m/",
	"\033[90m            \\\033[35m\\\033[97m|\033[35m/\033[90m/",
	"\033[90m             \\\033[35m'\033[90m/",
	"\033[90m              '",
};
#define CRYSTAL_ROWS ((int)(sizeof CRYSTAL / sizeof CRYSTAL[0]))
#define CRYSTAL_COLS 24
#define INFO_GAP 6        // between the crystal and the text
#define BLOCK_ROW0 4      // the block's first row, in the crystal's rows
#define FIELDS_ROW0 7     // login and password: three rows under the block's top

// a value read from a file ("KEY=value" of os-release, or a one-line file), without its quotes and
// newline; "" when there is none
static void read_value(char *dst, size_t cap, const char *path, const char *key) {
	dst[0] = 0;
	FILE *f = fopen(path, "r");
	if (f == NULL) return;
	char line[256];
	while (fgets(line, sizeof line, f)) {
		char *v = line;
		if (key != NULL) {
			size_t kl = strlen(key);
			if (strncmp(line, key, kl) != 0 || line[kl] != '=') continue;
			v = line + kl + 1;
		}
		size_t n = strcspn(v, "\r\n");
		v[n] = 0;
		if (key != NULL && n >= 2 && v[0] == '"' && v[n - 1] == '"') { v[n - 1] = 0; v++; }
		snprintf(dst, cap, "%.*s", (int)cap - 1, v);
		break;
	}
	fclose(f);
}

static void compose_banner(struct greeter *g) {
	struct text_grid *b = g->banner;
	text_grid_clear(b);
	for (int i = 0; i < CRYSTAL_ROWS; i++) {
		text_grid_move(b, GRID_ROW0 + i, GRID_COL0);
		puts_ansi(b, CRYSTAL[i]);
	}
	char name[128], model[128], host[128], line[512];
	read_value(name, sizeof name, "/etc/os-release", "PRETTY_NAME");
	if (name[0] == 0) snprintf(name, sizeof name, "Carbonian");
	read_value(model, sizeof model, "/sys/class/dmi/id/product_name", NULL);
	if (model[0] == 0) read_value(model, sizeof model, "/proc/device-tree/model", NULL);
	if (gethostname(host, sizeof host) != 0) host[0] = 0;
	g->info_col = GRID_COL0 + CRYSTAL_COLS + INFO_GAP;
	text_grid_move(b, GRID_ROW0 + BLOCK_ROW0, g->info_col);
	snprintf(line, sizeof line, "\033[1;35m%s\033[0m", name);
	puts_ansi(b, line);
	text_grid_move(b, GRID_ROW0 + BLOCK_ROW0 + 1, g->info_col);
	snprintf(line, sizeof line, "\033[90m%s%s%s\033[0m", model, model[0] && host[0] ? "  \xc2\xb7  " : "", host);
	puts_ansi(b, line);
}

static void draw_banner(struct greeter *g) {
	struct text_grid *b = g->banner;
	struct canvas *c = g->banner_canvas;
	canvas_clear(c);
	uint32_t pulsed[16];
	float k = 1;
	if (g->checking) k = 0.6f + 0.4f * cosf((now_ms() - g->checking_start) * 0.35f / 60);
	pulse_palette(pulsed, k);
	int split = g->info_col > b->min_col && g->info_col <= b->max_col ? g->info_col : b->max_col + 1;
	text_render(b, g->font, pulsed, c->image, 0, 0, b->min_row, b->min_col, b->max_row, split - 1, 1);
	if (split <= b->max_col) {   // the info: still
		text_render(b, g->font, palette, c->image, (split - b->min_col) * g->cw, 0,
			b->min_row, split, b->max_row, b->max_col, 1);
	}
	canvas_commit(c);
}

static void puts_ansi(struct text_grid *t, const char *s) {
	text_grid_feed(t, s, strlen(s));
}

// the fields, as carbonian-greet draws them on the console, plus a bar cursor
static void draw_fields(struct greeter *g) {
	struct text_grid *t = g->fields;
	text_grid_clear(t);
	char line[1024];
	snprintf(line, sizeof line, "\033[1;35m%s\033[0m \033[90mlogin\033[0m     \033[97m%s\033[0m",
		g->active == F_USER ? "»" : " ", g->user);
	text_grid_move(t, 0, 0);
	puts_ansi(t, line);
	if (g->active == F_PASS) {
		text_grid_move(t, 1, 0);
		puts_ansi(t, "\033[1;35m»\033[0m \033[90mpassword\033[0m  \033[35m");
		for (size_t i = 0; i < g->passlen && i < 40; i++) puts_ansi(t, "·");
	}
	if (g->msg[0] || g->checking) {
		static const char *dots[] = {"checking", "checking.", "checking..", "checking..."};
		const char *m = g->checking ? dots[((now_ms() - g->checking_start) / 300) % 4] : g->msg;
		static const char *style[] = {"\033[90m", "\033[1;31m", "\033[90m·  \033[1;31m", "\033[90m·  \033[1;95m"};
		enum msg_kind k = g->checking ? MSG_INFO : g->msg_kind;
		snprintf(line, sizeof line, "  %s%s%s\033[0m", style[k], m, k >= MSG_DENIED ? "\033[90m  ·" : "");
		text_grid_move(t, 3, 0);
		puts_ansi(t, line);
	}

	struct canvas *c = g->fields_canvas;
	canvas_clear(c);
	text_render(t, g->font, palette, c->image, 0, 0, 0, 0, FIELD_ROWS - 1, FIELD_COLS - 1, 1);

	// the cursor: a thin lilac bar after the active field, blinking while idle
	bool on = ((now_ms() - g->blink_start) / CURSOR_BLINK_MS) % 2 == 0;
	if (!g->locked && on) {
		int col = 12 + (g->active == F_USER ? (int)strlen(g->user) : (int)(g->passlen < 40 ? g->passlen : 40));
		int row = g->active == F_USER ? 0 : 1;
		uint32_t rgb = palette[13];
		pixman_color_t color = {
			.red = ((rgb >> 16) & 0xff) * 257, .green = ((rgb >> 8) & 0xff) * 257,
			.blue = (rgb & 0xff) * 257, .alpha = 0xffff,
		};
		int w = g->cw / 8 > 2 ? g->cw / 8 : 2;
		pixman_image_fill_rectangles(PIXMAN_OP_SRC, c->image, &color, 1,
			&(pixman_rectangle16_t){col * g->cw, row * g->ch + g->ch / 8, w, g->ch - g->ch / 4});
	}
	canvas_commit(c);
}

static bool banner_changed(struct greeter *g);
static void layout(struct greeter *g);

static void set_opacity(struct greeter *g, float o) {
	canvas_set_opacity(g->banner_canvas, o);
	canvas_set_opacity(g->fields_canvas, o);
}

static void set_msg(struct greeter *g, const char *m, enum msg_kind k) {
	snprintf(g->msg, sizeof g->msg, "%s", m ? m : "");
	g->msg_kind = k;
}

// ---- the animation clock: one timer, ticking while anything moves ----

static void start_anim(struct greeter *g, enum anim a) {
	g->anim = a;
	g->anim_start = now_ms();
	wl_event_source_timer_update(g->timer, 1);
}

static void stamp(struct greeter *g, const char *word, enum msg_kind kind) {
	size_t n = 0;                       // "ACCESS DENIED" -> "A C C E S S   D E N I E D"
	for (const char *c = word; *c && n + 3 < sizeof g->stamp; c++) {
		if (c != word) g->stamp[n++] = ' ';
		g->stamp[n++] = *c;
	}
	g->stamp[n] = 0;
	g->msg_kind = kind;
	g->msg[0] = 0;
	g->locked = true;
	start_anim(g, A_STAMP);
}

static int on_timer(void *data) {
	struct greeter *g = data;
	long t = now_ms() - g->anim_start;
	bool more = g->checking;

	switch (g->anim) {
	case A_FADE_IN: {
		long lead = g->shards ? SHARDS_LEAD_MS : 0;
		if (g->shards) canvas_set_opacity(g->shards, 1 - smoothstep((float)t / SHARDS_OUT_MS));
		set_opacity(g, smoothstep((float)(t - lead) / FADE_IN_MS));
		if (t < lead + FADE_IN_MS || (g->shards && t < SHARDS_OUT_MS)) {
			more = true;
			break;
		}
		if (g->shards) {
			canvas_destroy(g->shards);
			g->shards = NULL;
		}
		g->anim = A_NONE;
		break;
	}
	case A_STAMP: {
		// type the letters (the gaps come free), then blink twice; granted then fades out
		size_t len = strlen(g->stamp), letters = 0, shown = 0;
		for (size_t i = 0; i < len; i++) if (g->stamp[i] != ' ') letters++;
		long typed = (long)letters * LETTER_MS, blink = 2 * (BLINK_OFF_MS + BLINK_ON_MS);
		if (t < typed) {
			size_t want = (size_t)(t / LETTER_MS) + 1;
			for (size_t i = 0, l = 0; i < len; i++) if (g->stamp[i] != ' ' && ++l == want) { shown = i + 1; break; }
			memcpy(g->msg, g->stamp, shown);
			g->msg[shown] = 0;
		} else if (t < typed + blink) {
			long p = (t - typed) % (BLINK_OFF_MS + BLINK_ON_MS);
			if (p < BLINK_OFF_MS) g->msg[0] = 0;
			else snprintf(g->msg, sizeof g->msg, "%s", g->stamp);
		} else {
			snprintf(g->msg, sizeof g->msg, "%s", g->stamp);
			if (g->msg_kind == MSG_GRANTED) {
				if (t >= typed + blink + GRANTED_HOLD_MS) {
					draw_fields(g);
					start_anim(g, A_FADE_OUT);
					return 0;
				}
			} else {
				g->anim = A_NONE;
				g->locked = g->pending != R_NONE && g->pending != R_CREATE;
				g->blink_start = now_ms();
			}
		}
		if (g->anim == A_STAMP) more = true;
		draw_fields(g);
		break;
	}
	case A_FADE_OUT:
		set_opacity(g, 1 - smoothstep((float)t / FADE_OUT_MS));
		if (t < FADE_OUT_MS) {
			more = true;
		} else {
			g->anim = A_NONE;
			if (!g->leaving) g->done(g->done_data);
			return 0;
		}
		break;
	case A_NONE:
		break;
	}

	if (g->checking) {
		draw_banner(g);
		draw_fields(g);
	}
	// idle: wake for the cursor blink only
	wl_event_source_timer_update(g->timer, more ? FRAME_MS
		: CURSOR_BLINK_MS - (now_ms() - g->blink_start) % CURSOR_BLINK_MS);
	if (!more && g->anim == A_NONE && !g->checking) {
		if (g->pending == R_NONE && banner_changed(g)) {   // e.g. the IP showed up after boot
			layout(g);
			draw_banner(g);
		}
		draw_fields(g);
	}
	return 0;
}

// ---- greetd (greetd-ipc(7): a native-endian u32 length, then JSON) ----

static int write_all(int fd, const void *p, size_t n) {
	const char *c = p;
	while (n) {
		ssize_t w = write(fd, c, n);
		if (w <= 0) { if (w < 0 && errno == EINTR) continue; return -1; }
		c += w; n -= w;
	}
	return 0;
}

static int read_all(int fd, void *p, size_t n) {
	char *c = p;
	while (n) {
		ssize_t r = read(fd, c, n);
		if (r <= 0) { if (r < 0 && errno == EINTR) continue; return -1; }
		c += r; n -= r;
	}
	return 0;
}

// append s as a JSON string literal
static void json_str(char *dst, size_t cap, const char *s) {
	size_t n = strlen(dst);
	if (n + 2 >= cap) return;
	dst[n++] = '"';
	for (; *s && n + 7 < cap; s++) {
		unsigned char c = (unsigned char)*s;
		if (c == '"' || c == '\\') { dst[n++] = '\\'; dst[n++] = (char)c; }
		else if (c < 0x20) n += snprintf(dst + n, cap - n, "\\u%04x", c);
		else dst[n++] = (char)c;
	}
	dst[n++] = '"';
	dst[n] = 0;
}

// value of a string field in a flat JSON object (enough for greetd's replies)
static void json_get(const char *js, const char *key, char *dst, size_t cap) {
	char pat[64];
	snprintf(pat, sizeof pat, "\"%s\"", key);
	dst[0] = 0;
	const char *p = strstr(js, pat);
	if (!p) return;
	p += strlen(pat);
	while (*p == ' ' || *p == ':') p++;
	if (*p != '"') return;
	p++;
	size_t n = 0;
	while (*p && *p != '"' && n + 1 < cap) {
		if (*p == '\\' && p[1]) {
			p++;
			char c = *p == 'n' || *p == 't' ? ' ' : *p == 'u' ? '?' : *p;
			if (*p == 'u') p += strlen(p) > 4 ? 4 : 0;
			dst[n++] = c;
			p++;
		} else dst[n++] = *p++;
	}
	dst[n] = 0;
}

static void send_request(struct greeter *g, enum request r, const char *json) {
	uint32_t len = (uint32_t)strlen(json);
	g->pending = r;
	g->locked = true;
	if (g->sock < 0 || write_all(g->sock, &len, 4) || write_all(g->sock, json, len)) {
		g->pending = R_NONE;
		g->locked = false;
		set_msg(g, g->sock < 0 ? "no greetd here ($GREETD_SOCK)" : "greetd went away", MSG_ERROR);
	}
}

static void create_session(struct greeter *g) {
	char js[1024] = "{\"type\":\"create_session\",\"username\":";
	json_str(js, sizeof js, g->user);
	strcat(js, "}");
	send_request(g, R_CREATE, js);
	if (g->pending == R_CREATE) {
		g->active = F_PASS;
		g->locked = g->anim == A_STAMP;
		g->blink_start = now_ms();
	}
}

static void cancel_session(struct greeter *g, bool recreate) {
	g->recreate_after_cancel = recreate;
	send_request(g, R_CANCEL, "{\"type\":\"cancel_session\"}");
}

// the Carbonian session (carbonian-shell + foot) when installed, else the login shell
static void start_session(struct greeter *g) {
	char st[1024] = "{\"type\":\"start_session\",\"cmd\":[";
	if (access(CARBONIAN_SESSION, X_OK) == 0) {
		json_str(st, sizeof st, CARBONIAN_SESSION);
		strcat(st, "],\"env\":[\"TERM=linux\"]}");
	} else {
		struct passwd *pw = getpwnam(g->user);
		json_str(st, sizeof st, pw && pw->pw_shell && *pw->pw_shell ? pw->pw_shell : "/bin/sh");
		strcat(st, ",\"-l\"],\"env\":[\"TERM=linux\"]}");
	}
	send_request(g, R_START, st);
}

static void submit_password(struct greeter *g) {
	char resp[FIELD_MAX * 6 + 64] = "{\"type\":\"post_auth_message_response\",\"response\":";
	json_str(resp, sizeof resp, g->pass);
	strcat(resp, "}");
	explicit_bzero(g->pass, sizeof g->pass);
	send_request(g, R_AUTH, resp);
	explicit_bzero(resp, sizeof resp);
}

static void start_checking(struct greeter *g) {
	g->checking = true;
	g->checking_start = now_ms();
	wl_event_source_timer_update(g->timer, 1);
}

static void stop_checking(struct greeter *g) {
	if (g->checking) {
		g->checking = false;
		draw_banner(g);   // the purple back at full strength
	}
}

static void handle_reply(struct greeter *g, const char *r) {
	enum request was = g->pending;
	g->pending = R_NONE;
	g->locked = g->anim == A_STAMP;
	char kind[64], text[512];
	json_get(r, "type", kind, sizeof kind);

	if (was == R_CANCEL) {
		if (g->recreate_after_cancel) {
			g->recreate_after_cancel = false;
			create_session(g);
		} else {
			g->active = F_USER;
		}
		return;
	}
	if (!strcmp(kind, "success")) {
		if (was == R_START) {
			stop_checking(g);
			stamp(g, "ACCESS GRANTED", MSG_GRANTED);
		} else {
			start_session(g);          // authenticated: start it (still pulsing)
		}
		return;
	}
	if (!strcmp(kind, "error")) {
		char type[64];
		json_get(r, "error_type", type, sizeof type);
		json_get(r, "description", text, sizeof text);
		stop_checking(g);
		explicit_bzero(g->pass, sizeof g->pass);
		g->passlen = 0;
		g->queued_submit = g->queued_cancel = false;
		if (!strcmp(type, "auth_error")) {
			stamp(g, "ACCESS DENIED", MSG_DENIED);
			cancel_session(g, true);
		} else {
			set_msg(g, *text ? text : "login failed", MSG_ERROR);
			g->active = F_USER;
			cancel_session(g, false);
		}
		return;
	}
	if (!strcmp(kind, "auth_message")) {
		char type[32];
		json_get(r, "auth_message_type", type, sizeof type);
		json_get(r, "auth_message", text, sizeof text);
		if (!strcmp(type, "secret") || !strcmp(type, "visible")) {
			if (g->queued_cancel) {               // Esc was pressed while greetd got ready
				g->queued_cancel = false;
				cancel_session(g, false);
				return;
			}
			g->active = F_PASS;
			if (g->queued_submit) {               // Enter was: send what was typed ahead
				g->queued_submit = false;
				submit_password(g);
				return;
			}
			if (was != R_CREATE) {                // a further question: a fresh field
				explicit_bzero(g->pass, sizeof g->pass);
				g->passlen = 0;
			}
			stop_checking(g);
			g->blink_start = now_ms();
			return;
		}
		// info / error from PAM: show it and acknowledge
		set_msg(g, text, !strcmp(type, "error") ? MSG_ERROR : MSG_INFO);
		send_request(g, R_AUTH, "{\"type\":\"post_auth_message_response\",\"response\":null}");
		return;
	}
	stop_checking(g);
	set_msg(g, "unexpected reply from greetd", MSG_ERROR);
	g->active = F_USER;
	cancel_session(g, false);
}

static int on_socket(int fd, uint32_t mask, void *data) {
	struct greeter *g = data;
	uint32_t len;
	char *body = NULL;
	if ((mask & WL_EVENT_READABLE) && read_all(fd, &len, 4) == 0 && len <= 65536 &&
			(body = malloc(len + 1)) != NULL && read_all(fd, body, len) == 0) {
		body[len] = 0;
		handle_reply(g, body);
		free(body);
	} else {
		free(body);
		wl_event_source_remove(g->sock_source);
		g->sock_source = NULL;
		close(g->sock);
		g->sock = -1;
		g->pending = R_NONE;
		stop_checking(g);
		g->locked = false;
		set_msg(g, "greetd went away", MSG_ERROR);
	}
	draw_fields(g);
	return 0;
}

static void connect_greetd(struct greeter *g) {
	g->sock = -1;
	const char *path = getenv("GREETD_SOCK");
	if (path == NULL) return;
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	strncpy(a.sun_path, path, sizeof a.sun_path - 1);
	if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof a)) {
		if (fd >= 0) close(fd);
		return;
	}
	g->sock = fd;
	g->sock_source = wl_event_loop_add_fd(g->loop, fd, WL_EVENT_READABLE, on_socket, g);
}

// ---- keys ----

static void append_utf8(char *buf, size_t cap, uint32_t cp) {
	size_t n = strlen(buf);
	char u[4];
	int k = cp < 0x80 ? (u[0] = cp, 1)
		: cp < 0x800 ? (u[0] = 0xc0 | cp >> 6, u[1] = 0x80 | (cp & 0x3f), 2)
		: cp < 0x10000 ? (u[0] = 0xe0 | cp >> 12, u[1] = 0x80 | (cp >> 6 & 0x3f), u[2] = 0x80 | (cp & 0x3f), 3)
		: (u[0] = 0xf0 | cp >> 18, u[1] = 0x80 | (cp >> 12 & 0x3f), u[2] = 0x80 | (cp >> 6 & 0x3f), u[3] = 0x80 | (cp & 0x3f), 4);
	if (n + k < cap) {
		memcpy(buf + n, u, k);
		buf[n + k] = 0;
	}
}

static void backspace_utf8(char *buf) {
	size_t n = strlen(buf);
	while (n > 0 && ((unsigned char)buf[--n] & 0xc0) == 0x80) {}
	buf[n] = 0;
}

void greeter_key(struct greeter *g, uint32_t c) {
	if (g == NULL || g->locked || g->anim == A_FADE_OUT) return;
	g->blink_start = now_ms();
	char *buf = g->active == F_USER ? g->user : g->pass;
	if (c != '\r' && c != '\n' && c != 0) g->msg[0] = 0;   // typing clears the last message

	if (c == '\r' || c == '\n') {
		if (g->active == F_USER) {
			if (g->user[0]) create_session(g);
		} else {
			start_checking(g);
			if (g->pending == R_CREATE) {
				g->queued_submit = true;
				g->locked = true;
			} else {
				submit_password(g);
			}
		}
	} else if (c == 0x1b) {                       // Esc in the password: back to the login name
		if (g->active == F_PASS) {
			explicit_bzero(g->pass, sizeof g->pass);
			g->passlen = 0;
			g->active = F_USER;
			if (g->pending == R_CREATE) {
				g->queued_cancel = true;
				g->locked = true;
			} else {
				cancel_session(g, false);
			}
		}
	} else if (c == 0x08 || c == 0x7f) {
		backspace_utf8(buf);
		if (g->active == F_PASS && g->passlen) g->passlen--;
	} else if (c == 0x15 || c == 0x03) {          // Ctrl-U, Ctrl-C
		explicit_bzero(buf, FIELD_MAX);
		if (g->active == F_PASS) g->passlen = 0;
	} else if (c >= 0x20 && c != 0x7f) {
		size_t before = strlen(buf);
		append_utf8(buf, FIELD_MAX, c);
		if (g->active == F_PASS && strlen(buf) != before) g->passlen++;
	}
	draw_fields(g);
}

bool greeter_fading(const struct greeter *g) {
	return g != NULL && g->anim == A_FADE_OUT;
}

void greeter_leave(struct greeter *g) {
	if (g == NULL || g->anim == A_FADE_OUT) return;
	g->locked = true;
	g->leaving = true;
	if (g->checking) {
		g->checking = false;
		draw_banner(g);
	}
	start_anim(g, A_FADE_OUT);
}

// ---- lifetime ----

static void layout(struct greeter *g);

struct greeter *greeter_create(struct wl_event_loop *loop, struct wlr_scene_tree *parent,
		int width, int height, bool handoff, void (*done)(void *data), void *data) {
	struct greeter *g = calloc(1, sizeof(*g));
	g->loop = loop;
	g->done = done;
	g->done_data = data;
	// the console's grid for this screen (console-font, "rows cols"): the login screen draws the
	// banner on the same cells, so text is as tall as on the console and the picture is the same;
	// without it, ~24 px text on a 1080p screen, scaled with the height
	int px = height / 45 > 12 ? height / 45 : 12, rows = 0, cols = 0;
	FILE *gf = fopen("/run/carbonian/console-grid", "r");
	if (gf) {
		if (fscanf(gf, "%d %d", &rows, &cols) != 2) rows = cols = 0;
		fclose(gf);
	}
	g->font = text_font_create(FONT, px);
	if (g->font == NULL) {
		free(g);
		return NULL;
	}
	if (rows > 0 && cols > 0) {
		// the font size whose cells come closest to the console's (cell height grows with it)
		int want = height / rows;
		for (int i = 0; i < 3; i++) {
			int ch = text_font_cell_height(g->font);
			if (ch <= 0 || ch == want) break;
			int npx = px * want / ch;
			if (npx == px) npx += ch < want ? 1 : -1;
			if (npx < 8) break;
			struct text_font *nf = text_font_create(FONT, npx);
			if (nf == NULL) break;
			text_font_destroy(g->font);
			g->font = nf;
			px = npx;
		}
	}
	g->cw = text_font_cell_width(g->font);
	g->ch = text_font_cell_height(g->font);

	struct handoff h;
	if (handoff && handoff_load(&h, width, height)) {
		g->shards = canvas_create(parent, h.w, h.h);
		memcpy(g->shards->data, h.px, (size_t)h.w * h.h * 4);
		canvas_set_position(g->shards, h.x, h.y);
		canvas_commit(g->shards);
		handoff_free(&h);
	}
	handoff_mark_seen();

	g->parent = parent;
	g->width = width;
	g->height = height;
	g->banner = text_grid_create(GRID_COLS, GRID_ROWS);
	g->fields = text_grid_create(FIELD_COLS, FIELD_ROWS);
	layout(g);
	set_opacity(g, 0);

	connect_greetd(g);
	g->timer = wl_event_loop_add_timer(loop, on_timer, g);
	g->blink_start = now_ms();
	draw_banner(g);
	draw_fields(g);
	start_anim(g, A_FADE_IN);
	return g;
}

// (re)read the banner and place it and the fields
static void layout(struct greeter *g) {
	int width = g->width, height = g->height;
	compose_banner(g);
	struct text_grid *b = g->banner;

	// the picture centred, a little above the middle; the fields in its block, on the info column's edge
	int bw = (b->max_col - b->min_col + 1) * g->cw, bh = (b->max_row - b->min_row + 1) * g->ch;
	int bx = (width - bw) / 2, by = (height - bh) / 2 - 2 * g->ch;
	int prow = GRID_ROW0 + FIELDS_ROW0, pcol = g->info_col;
	int fx = bx + (pcol - b->min_col) * g->cw, fy = by + (prow - b->min_row) * g->ch;

	float opacity = g->banner_canvas ? g->banner_canvas->node->opacity : 0;
	if (g->banner_canvas) canvas_destroy(g->banner_canvas);
	g->banner_canvas = canvas_create(g->parent, bw, bh);
	canvas_set_position(g->banner_canvas, bx, by);
	canvas_set_opacity(g->banner_canvas, opacity);
	if (g->fields_canvas == NULL) {
		g->fields_canvas = canvas_create(g->parent, FIELD_COLS * g->cw, FIELD_ROWS * g->ch);
	}
	canvas_set_position(g->fields_canvas, fx, fy);
}

static bool banner_changed(struct greeter *g) {   // (the picture is composed here: nothing to watch)
	(void)g;
	return false;
}

void greeter_destroy(struct greeter *g) {
	if (g == NULL) return;
	explicit_bzero(g->pass, sizeof g->pass);
	wl_event_source_remove(g->timer);
	if (g->sock_source) wl_event_source_remove(g->sock_source);
	if (g->sock >= 0) close(g->sock);
	canvas_destroy(g->banner_canvas);
	canvas_destroy(g->fields_canvas);
	if (g->shards) canvas_destroy(g->shards);
	text_grid_destroy(g->banner);
	text_grid_destroy(g->fields);
	text_font_destroy(g->font);
	free(g);
}

void greeter_repaint(struct greeter *g) {
	draw_banner(g);
	draw_fields(g);
}
