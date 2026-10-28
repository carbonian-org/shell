// The dock: see dock.h. tmux is followed through its control mode: one `tmux -C` client stays
// attached (it does not affect any window's size and gets no pane output), tmux pushes a
// notification whenever a layout, an active pane or a window changes, and the same connection
// carries the question "where is everything?" and the commands (select-pane, break-pane...).
#define _GNU_SOURCE
#include "dock.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define SAFETY_MS 2000       // a slow question now and then while a guest is docked
#define PREFIX_MS 250        // while a key table (the prefix) is armed: until it is over
#define SYNC_MS 400
#define RECONNECT_MS 1000    // at most one attach attempt per second

// The expected kind of each reply block, in the order the commands were sent. Every command of
// a "a ; b" line has a block of its own: the question is two blocks, clients then panes.
enum { KIND_OTHER = 0, KIND_CLIENTS = 1, KIND_PANES = 2, KIND_CAPTURE = 3 };
#define KINDS 128

struct dock {
	struct wl_event_loop *loop;
	dock_update_fn update;
	void *data;
	struct dock_state state;

	double scale;                   // dock_set_scale
	int fd;                         // the control client (a socketpair end), or -1
	struct wl_event_source *source;
	char in[65536];
	size_t in_len;
	char block[131072];             // the reply being read (a pane's text with its colours: large)
	size_t block_len;
	char clients_text[131072];        // the first half of the answer, until the panes arrive
	bool have_clients;
	bool in_block;
	unsigned char kinds[KINDS];
	char captures[KINDS][16];       // the panes asked for, in order (KIND_CAPTURE)
	int capture_head, capture_tail;
	void (*capture_fn)(void *data, const char *pane, const char *text);
	int kind_head, kind_tail;
	bool query_inflight;
	bool again;                     // asked while a question was in flight
	bool quiet;                     // answers are read by dock_refresh_sync: no callback
	long answers;
	long last_attempt;

	struct wl_event_source *timer;
	bool polling;

	char session[64];               // the tmux session the compositor owns ("" = whichever is latest)
	void (*window_changed)(void *data);

	int pad_x, pad_y;               // foot's pad
	bool pad_center;
};

static long now_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

// One client (the first that is not a control client) and every pane of every session; the
// fields are split on '|'. An option such as status-position expands in a format like any variable.
#define FMT_CLIENT "C|#{client_cell_width}|#{client_cell_height}|#{client_width}|#{client_height}" \
	"|#{client_key_table}|#{prefix}|#{status-position}|#{session_name}|#{client_control_mode}"
#define FMT_PANE "P|#{pane_id}|#{pane_pid}|#{window_id}|#{window_active}|#{pane_active}" \
	"|#{window_zoomed_flag}|#{pane_floating_flag}|#{pane_z}|#{pane_left}|#{pane_top}" \
	"|#{pane_width}|#{pane_height}|#{window_height}|#{session_name}|#{session_attached}|#{window_index}" \
	"|#{@carbonian-home}|#{@carbonian-holder}|#{pane_current_command}|#{window_name}|#{pane_title}"
#define QUERY "list-clients -F '" FMT_CLIENT "' ; list-panes -a -F '" FMT_PANE "'\n"

// ---- the answer ----

static int split(char *line, char *field[], int max) {
	int n = 0;
	char *p = line;
	while (n < max) {
		field[n++] = p;
		char *bar = strchr(p, '|');
		if (bar == NULL) break;
		*bar = 0;
		p = bar + 1;
	}
	return n;
}

static void copy(char *dst, size_t size, const char *src) {
	snprintf(dst, size, "%s", src);
}

// want: the session the dock follows (its terminal: other clients, on other sessions, are other
// screens' terminals and the panels)
static void parse(struct dock_state *st, char *text, const char *want, double scale) {
	memset(st, 0, sizeof(*st));
	char session[128] = "";
	int win_rows = 0;
	struct { char session[128]; struct dock_pane pane; int win_rows; } raw[DOCK_MAX_PANES];
	int nraw = 0;
	bool have_client = false;

	for (char *save, *line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		char *f[22];
		int n = split(line, f, 22);      // the last field, the title, keeps any '|' it has
		if (f[0][0] == 'C' && n >= 10 && !have_client && atoi(f[9]) == 0 &&
				(want == NULL || !want[0] || strcmp(f[8], want) == 0)) {
			have_client = true;
			st->cell_w = atoi(f[1]) / (scale > 0 ? scale : 1);
			st->cell_h = atoi(f[2]) / (scale > 0 ? scale : 1);
			st->cols = atoi(f[3]);
			st->rows = atoi(f[4]);
			st->key_table_root = strcmp(f[5], "root") == 0;
			// "C-b" is a plain C-letter prefix; anything else is left to the user
			st->prefix_key = (f[6][0] == 'C' && f[6][1] == '-' && f[6][2] && !f[6][3]) ? f[6][2] : 0;
			st->status_top = strcmp(f[7], "top") == 0;
			copy(session, sizeof session, f[8]);
		} else if (f[0][0] == 'P' && n >= 17 && nraw < DOCK_MAX_PANES) {
			struct dock_pane *p = &raw[nraw].pane;
			memset(p, 0, sizeof(*p));
			copy(p->id, sizeof p->id, f[1]);
			p->pid = atoi(f[2]);
			copy(p->window, sizeof p->window, f[3]);
			p->window_active = atoi(f[4]) != 0;
			p->active = atoi(f[5]) != 0;
			p->zoomed = atoi(f[6]) != 0;
			p->floating = atoi(f[7]) != 0;
			p->z = atoi(f[8]);
			p->left = atoi(f[9]);
			p->top = atoi(f[10]);
			p->width = atoi(f[11]);
			p->height = atoi(f[12]);
			p->window_index = atoi(f[16]);
			if (n >= 18) copy(p->home, sizeof p->home, f[17]);
			if (n >= 19) copy(p->holder, sizeof p->holder, f[18]);
			if (n >= 20) copy(p->command, sizeof p->command, f[19]);
			if (n >= 21) copy(p->window_name, sizeof p->window_name, f[20]);
			if (n >= 22) copy(p->title, sizeof p->title, f[21]);
			raw[nraw].win_rows = atoi(f[13]);
			copy(raw[nraw].session, sizeof raw[nraw].session, f[14]);
			nraw++;
		}
	}
	if (!have_client || st->cell_w <= 0 || st->cell_h <= 0) return;
	// only the panes of the attached session
	for (int i = 0; i < nraw; i++) {
		if (strcmp(raw[i].session, session) != 0) continue;
		st->panes[st->npanes++] = raw[i].pane;
		win_rows = raw[i].win_rows;
	}
	st->win_rows = win_rows > 0 ? win_rows : st->rows - 1;
	st->valid = st->npanes > 0;
}

// ---- the control connection ----

static void push_kind(struct dock *d, int kind) {
	int next = (d->kind_head + 1) % KINDS;
	if (next == d->kind_tail) {          // far behind: forget what we waited for
		d->kind_tail = d->kind_head = 0;
		d->query_inflight = false;
		next = 1;
	}
	d->kinds[d->kind_head] = kind;
	d->kind_head = next;
}

static int pop_kind(struct dock *d) {
	if (d->kind_tail == d->kind_head) return KIND_OTHER;
	int kind = d->kinds[d->kind_tail];
	d->kind_tail = (d->kind_tail + 1) % KINDS;
	return kind;
}

static bool send_line(struct dock *d, const char *line) {
	size_t len = strlen(line);
	return d->fd >= 0 && send(d->fd, line, len, MSG_NOSIGNAL) == (ssize_t)len;
}

static void disconnect(struct dock *d) {
	if (d->source) wl_event_source_remove(d->source);
	d->source = NULL;
	if (d->fd >= 0) close(d->fd);
	d->fd = -1;
	d->in_len = d->block_len = 0;
	d->in_block = false;
	d->kind_head = d->kind_tail = 0;
	d->query_inflight = d->again = d->have_clients = false;
	d->state.valid = false;
}

static int on_readable(int fd, uint32_t mask, void *data);

// attach a control client: no size of its own, no pane output
static bool connect_tmux(struct dock *d, bool force) {
	if (d->fd >= 0) return true;
	long now = now_ms();
	if (!force && d->last_attempt != 0 && now - d->last_attempt < RECONNECT_MS) return false;
	d->last_attempt = now;
	int sv[2];
	if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) < 0) return false;
	pid_t pid = fork();
	if (pid < 0) {
		close(sv[0]);
		close(sv[1]);
		return false;
	}
	if (pid == 0) {
		sigset_t none;
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		signal(SIGPIPE, SIG_DFL);   // the compositor ignores it (main); a child does not
		int null = open("/dev/null", O_WRONLY);
		dup2(sv[1], 0);
		dup2(sv[1], 1);
		if (null >= 0) dup2(null, 2);
		if (d->session[0]) {
			execlp("tmux", "tmux", "-C", "attach-session", "-t", d->session, "-f", "ignore-size,no-output", (char *)NULL);
		} else {
			execlp("tmux", "tmux", "-C", "attach-session", "-f", "ignore-size,no-output", (char *)NULL);
		}
		_exit(127);
	}
	close(sv[1]);                         // the child is reaped by the compositor's SIGCHLD handler
	fcntl(sv[0], F_SETFL, fcntl(sv[0], F_GETFL) | O_NONBLOCK);
	d->fd = sv[0];
	d->source = wl_event_loop_add_fd(d->loop, d->fd, WL_EVENT_READABLE, on_readable, d);
	push_kind(d, KIND_OTHER);             // the reply to the attach itself
	// the panes' titles (a floating pane's is on its frame): no notification of their own
	if (send_line(d, "refresh-client -B 'carbonian-titles:%*:#{pane_title}'\n")) push_kind(d, KIND_OTHER);
	// the status line moving to the top or the bottom (quick settings): every place follows
	if (send_line(d, "refresh-client -B 'carbonian-status::#{status-position}'\n")) push_kind(d, KIND_OTHER);
	return true;
}

static void send_query(struct dock *d) {
	if (send_line(d, QUERY)) {
		push_kind(d, KIND_CLIENTS);
		push_kind(d, KIND_PANES);
		d->query_inflight = true;
	}
}

static void arm_timer(struct dock *d) {
	int ms = !d->state.key_table_root && d->state.valid ? PREFIX_MS : d->polling ? SAFETY_MS : 0;
	wl_event_source_timer_update(d->timer, ms);
}

static void deliver(struct dock *d) {
	d->block[d->block_len] = 0;
	parse(&d->state, d->block, d->session, d->scale);
	d->answers++;
	d->query_inflight = false;
	if (!d->quiet && d->update) d->update(d->data, &d->state);
	arm_timer(d);
	if (d->again) {
		d->again = false;
		send_query(d);
	}
}

// what tmux says outside a reply: only changes of what the dock follows matter
static bool wants_query(const char *line) {
	static const char *names[] = {
		"%layout-change", "%window-pane-changed", "%session-window-changed", "%window-add",
		"%window-close", "%unlinked-window-add", "%unlinked-window-close", "%sessions-changed",
		"%session-changed", "%client-session-changed", "%subscription-changed", NULL,
	};
	size_t n = strcspn(line, " ");
	for (int i = 0; names[i]; i++) {
		if (strlen(names[i]) == n && strncmp(line, names[i], n) == 0) return true;
	}
	return false;
}

static void consume(struct dock *d, const char *data, size_t len) {
	if (d->in_len + len > sizeof(d->in)) d->in_len = 0;      // far behind: start over
	memcpy(d->in + d->in_len, data, len);
	d->in_len += len;
	bool changed = false;
	size_t start = 0;
	for (;;) {
		char *nl = memchr(d->in + start, '\n', d->in_len - start);
		if (nl == NULL) break;
		*nl = 0;
		char *line = d->in + start;
		size_t ll = strlen(line);
		if (ll && line[ll - 1] == '\r') line[ll - 1] = 0;
		start = nl - d->in + 1;

		if (strncmp(line, "%begin ", 7) == 0) {
			d->in_block = true;
			d->block_len = 0;
		} else if (d->in_block && (strncmp(line, "%end ", 5) == 0 || strncmp(line, "%error ", 7) == 0)) {
			d->in_block = false;
			int kind = pop_kind(d);
			bool ok = line[1] == 'e' && line[2] == 'n';      // %end, not %error
			if (kind == KIND_CAPTURE) {
				char pane[16] = "";
				if (d->capture_tail != d->capture_head) {
					snprintf(pane, sizeof pane, "%s", d->captures[d->capture_tail]);
					d->capture_tail = (d->capture_tail + 1) % KINDS;
				}
				d->block[d->block_len] = 0;
				if (ok && pane[0] && d->capture_fn) d->capture_fn(d->data, pane, d->block);
			} else if (kind == KIND_CLIENTS) {
				d->block[d->block_len] = 0;
				snprintf(d->clients_text, sizeof d->clients_text, "%s", ok ? d->block : "");
				d->have_clients = ok;
			} else if (kind == KIND_PANES) {
				size_t cl = strlen(d->clients_text);
				if (ok && d->have_clients && cl + d->block_len < sizeof(d->block)) {
					memmove(d->block + cl, d->block, d->block_len);     // clients first, then panes
					memcpy(d->block, d->clients_text, cl);
					d->block_len += cl;
					deliver(d);
				} else {
					d->query_inflight = false;
				}
				d->have_clients = false;
			}
		} else if (d->in_block) {
			size_t n = strlen(line);
			if (d->block_len + n + 1 < sizeof(d->block)) {
				memcpy(d->block + d->block_len, line, n);
				d->block[d->block_len + n] = '\n';
				d->block_len += n + 1;
			}
		} else if (line[0] == '%' && wants_query(line)) {
			if (strncmp(line, "%session-window-changed ", 24) == 0 && d->window_changed && !d->quiet) {
				d->window_changed(d->data);
			}
			changed = true;
		}
	}
	memmove(d->in, d->in + start, d->in_len - start);
	d->in_len -= start;
	if (changed && !d->quiet) dock_refresh(d);
}

static int on_readable(int fd, uint32_t mask, void *data) {
	struct dock *d = data;
	char buf[8192];
	bool eof = (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR)) != 0;
	for (;;) {
		ssize_t n = read(fd, buf, sizeof buf);
		if (n > 0) {
			consume(d, buf, n);
			if (d->fd < 0) return 0;
			continue;
		}
		if (n == 0) eof = true;
		break;
	}
	if (eof) disconnect(d);           // tmux went away (or never attached): the next guest tries again
	return 0;
}

void dock_on_window_change(struct dock *d, void (*fn)(void *data)) {
	d->window_changed = fn;
}

void dock_refresh(struct dock *d) {
	if (!connect_tmux(d, false)) return;
	if (d->query_inflight) {
		d->again = true;
		return;
	}
	send_query(d);
}

bool dock_refresh_sync(struct dock *d) {
	if (!connect_tmux(d, true)) return false;
	long before = d->answers, deadline = now_ms() + SYNC_MS;
	d->quiet = true;
	if (!d->query_inflight) send_query(d);
	while (d->fd >= 0 && d->answers == before) {
		long left = deadline - now_ms();
		if (left <= 0) break;
		struct pollfd p = { .fd = d->fd, .events = POLLIN };
		if (poll(&p, 1, (int)left) <= 0) break;
		char buf[8192];
		ssize_t n = read(d->fd, buf, sizeof buf);
		if (n > 0) consume(d, buf, n);
		else if (n == 0 || (errno != EAGAIN && errno != EINTR)) {
			disconnect(d);
			break;
		}
	}
	d->quiet = false;
	return d->answers != before && d->state.valid;
}

static int poll_tick(void *data) {
	struct dock *d = data;
	dock_refresh(d);
	arm_timer(d);
	return 0;
}

void dock_poll(struct dock *d, bool on) {
	d->polling = on;
	arm_timer(d);
}

void dock_hint(struct dock *d, int ms) {
	wl_event_source_timer_update(d->timer, ms);
}

void dock_command(struct dock *d, const char *arg, ...) {
	char line[512] = "";
	const char *argv[24];
	int n = 0;
	va_list ap;
	va_start(ap, arg);
	for (const char *a = arg; a != NULL && n < 22; a = va_arg(ap, const char *)) argv[n++] = a;
	va_end(ap);
	argv[n] = NULL;
	for (int i = 0; i < n; i++) {
		size_t len = strlen(line);
		snprintf(line + len, sizeof line - len, "%s%s", i ? " " : "", argv[i]);
	}
	size_t len = strlen(line);
	snprintf(line + len, sizeof line - len, "\n");
	if (d->fd >= 0 && send_line(d, line)) {
		push_kind(d, KIND_OTHER);
		return;
	}
	// no control connection: a plain tmux command
	pid_t pid = fork();
	if (pid == 0) {
		sigset_t none;
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		signal(SIGPIPE, SIG_DFL);   // the compositor ignores it (main); a child does not
		int null = open("/dev/null", O_RDWR);
		if (null >= 0) {
			dup2(null, 0);
			dup2(null, 1);
			dup2(null, 2);
		}
		const char *exec_argv[25] = { "tmux" };
		for (int i = 0; i < n; i++) exec_argv[i + 1] = argv[i];
		exec_argv[n + 1] = NULL;
		execvp("tmux", (char *const *)exec_argv);
		_exit(127);
	}
}

// The compositor owns the session: it creates it (the panes get its environment, with the
// Wayland display) before the terminal opens, so the terminal only attaches, and the control
// client is attached from the very start. Waits for tmux; called before the event loop runs.
bool dock_ensure_session(struct dock *d, const char *name) {
	snprintf(d->session, sizeof d->session, "%s", name);
	pid_t pid = fork();
	if (pid < 0) return false;
	if (pid == 0) {
		sigset_t none;
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		signal(SIGPIPE, SIG_DFL);   // the compositor ignores it (main); a child does not
		int null = open("/dev/null", O_RDWR);
		if (null >= 0) {
			dup2(null, 0);
			dup2(null, 1);
			dup2(null, 2);
		}
		// the first pane is the login's: it greets (carbonian-fetch.sh), then clears the mark
		execlp("tmux", "tmux", "new-session", "-d", "-s", name, "-e", "CARBONIAN_LOGIN_PANE=1", (char *)NULL);   // exists already: fails, fine
		_exit(127);
	}
	int status = 0;
	bool done = false;
	for (int i = 0; i < 100 && !done; i++) {          // up to 2 s
		done = waitpid(pid, &status, WNOHANG) == pid;
		if (!done) usleep(20000);
	}
	if (!done) return false;
	return connect_tmux(d, true);
}

// ---- panes and processes ----

static pid_t parent_of(pid_t pid) {
	char path[64], buf[512];
	snprintf(path, sizeof path, "/proc/%d/stat", (int)pid);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;
	ssize_t n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0) return 0;
	buf[n] = 0;
	char *close_paren = strrchr(buf, ')');       // the command name may contain anything
	int ppid = 0;
	if (close_paren == NULL || sscanf(close_paren + 1, " %*c %d", &ppid) != 1) return 0;
	return ppid;
}

// seconds since the process started, -1 if unknown
static double process_age(pid_t pid) {
	char path[64], buf[512];
	snprintf(path, sizeof path, "/proc/%d/stat", (int)pid);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0) return -1;
	buf[n] = 0;
	char *close_paren = strrchr(buf, ')');
	unsigned long long start = 0;
	if (close_paren == NULL || sscanf(close_paren + 1, " %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %*u %*u %*d %*d %*d %*d %*d %*d %llu", &start) != 1) return -1;
	FILE *f = fopen("/proc/uptime", "r");
	double up = 0;
	if (f == NULL) return -1;
	if (fscanf(f, "%lf", &up) != 1) up = -1;
	fclose(f);
	return up < 0 ? -1 : up - (double)start / (double)sysconf(_SC_CLK_TCK);
}

static bool is_shell(const char *command) {
	static const char *shells[] = {"zsh", "bash", "sh", "fish", "dash"};
	for (size_t i = 0; i < sizeof shells / sizeof *shells; i++) {
		if (strcmp(command, shells[i]) == 0) return true;
	}
	return false;
}

// the scope tmux started a pane's program in ("tmux-spawn-UUID.scope"): empty if there is none
static bool pane_scope(pid_t pid, char *out, size_t size) {
	char path[64], buf[512];
	snprintf(path, sizeof path, "/proc/%d/cgroup", (int)pid);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return false;
	ssize_t n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0) return false;
	buf[n] = 0;
	char *scope = strstr(buf, "tmux-spawn-");
	if (scope == NULL) return false;
	size_t len = strcspn(scope, ".\n");
	if (strncmp(scope + len, ".scope", 6) != 0) return false;
	snprintf(out, size, "%.*s", (int)len, scope);
	return true;
}

const struct dock_pane *dock_find_pane(const struct dock *d, pid_t pid) {
	pid_t first = pid;
	for (int depth = 0; pid > 1 && depth < 32; depth++, pid = parent_of(pid)) {
		for (int i = 0; i < d->state.npanes; i++) {
			if (d->state.panes[i].pid == pid) return &d->state.panes[i];
		}
	}
	// the parent chain is broken when the launcher exits and leaves the app running (VS Code's `code`
	// starts Electron detached): the app is still in its pane's scope
	char mine[128], other[128];
	if (pane_scope(first, mine, sizeof mine)) {
		for (int i = 0; i < d->state.npanes; i++) {
			if (pane_scope(d->state.panes[i].pid, other, sizeof other) && strcmp(mine, other) == 0)
				return &d->state.panes[i];
		}
	}
	// an app that left its launcher and moved to a scope of its own (VS Code: `code` ends, Electron
	// puts itself in app-com.microsoft.VSCode-PID.scope and clears its environment) has no trace of
	// its pane left. If it is new and nothing owns it (its parent is init), it is what the user just
	// typed in the pane in front of them
	if (parent_of(first) == 1 && process_age(first) >= 0 && process_age(first) < 10) {
		for (int i = 0; i < d->state.npanes; i++) {
			const struct dock_pane *p = &d->state.panes[i];
			if (p->window_active && p->active && !p->floating && is_shell(p->command)) return p;
		}
	}
	return NULL;
}

const struct dock_pane *dock_pane_by_id(const struct dock *d, const char *id) {
	for (int i = 0; i < d->state.npanes; i++) {
		if (strcmp(d->state.panes[i].id, id) == 0) return &d->state.panes[i];
	}
	return NULL;
}

// ---- foot's pad ----

static void read_pad(struct dock *d) {
	const char *home = getenv("HOME"), *xdg = getenv("XDG_CONFIG_HOME");
	char user[512];
	if (xdg && *xdg) snprintf(user, sizeof user, "%s/foot/foot.ini", xdg);
	else snprintf(user, sizeof user, "%s/.config/foot/foot.ini", home ? home : "");
	FILE *f = fopen(user, "r");
	if (f == NULL) f = fopen("/usr/share/carbonian/foot/foot.ini", "r");   // what carbonian-session passes
	if (f == NULL) return;
	char line[256];
	while (fgets(line, sizeof line, f)) {
		int x, y;
		if (strncmp(line, "pad=", 4) == 0 && sscanf(line + 4, "%dx%d", &x, &y) == 2) {
			d->pad_x = x;
			d->pad_y = y;
			d->pad_center = strstr(line, "center") != NULL;
		}
	}
	fclose(f);
}

void dock_grid_origin(const struct dock *d, int surface_w, int surface_h, int *x, int *y) {
	const struct dock_state *st = &d->state;
	*x = d->pad_x;
	*y = d->pad_y;
	if (st->valid) {   // foot splits what the pad leaves over (less than a cell) between the two sides
		double gx = surface_w - 2 * d->pad_x - st->cols * st->cell_w;
		double gy = surface_h - 2 * d->pad_y - st->rows * st->cell_h;
		*x += (int)(gx > 0 ? gx / 2 : 0);
		*y += (int)(gy > 0 ? gy / 2 : 0);
		if (d->pad_center) {
			*x = (surface_w - st->cols * st->cell_w) / 2;
			*y = (surface_h - st->rows * st->cell_h) / 2;
		}
	}
}

// ---- lifetime ----

struct dock *dock_create(struct wl_event_loop *loop, dock_update_fn update, void *data) {
	struct dock *d = calloc(1, sizeof(*d));
	d->loop = loop;
	d->update = update;
	d->data = data;
	d->fd = -1;
	d->scale = 1;
	d->timer = wl_event_loop_add_timer(loop, poll_tick, d);
	read_pad(d);
	return d;
}

void dock_set_scale(struct dock *d, double scale) {
	if (d != NULL && scale > 0) d->scale = scale;
}

void dock_destroy(struct dock *d) {
	if (d == NULL) return;
	disconnect(d);
	wl_event_source_remove(d->timer);
	free(d);
}

const struct dock_state *dock_get(const struct dock *d) {
	return &d->state;
}

void dock_float_pane(struct dock *d, const char *id) {
	if (!CARBONIAN_FLOATING) return;   // built without floating panes
	const struct dock_pane *pane = dock_pane_by_id(d, id);
	if (pane == NULL) return;
	const struct dock_state *st = &d->state;
	const char *tiled = NULL;   // another tiled pane of the same window, if there is one
	for (int i = 0; i < st->npanes; i++) {
		if (!st->panes[i].floating && strcmp(st->panes[i].window, pane->window) == 0 &&
				strcmp(st->panes[i].id, id) != 0) {
			tiled = st->panes[i].id;
			break;
		}
	}
	char pid[16];
	snprintf(pid, sizeof pid, "%s", id);   // the state may change under the commands
	if (!pane->floating) {
		if (tiled != NULL) {
			dock_command(d, "break-pane", "-W", "-s", pid, NULL);
		} else {
			dock_command(d, "split-window", "-d", "-t", pid, ";", "break-pane", "-W", "-s", pid, NULL);
		}
		// a floating pane has its title on its border
		dock_command(d, "set-option", "-p", "-t", pid, "pane-border-status", "top", NULL);
	} else if (tiled != NULL) {
		char t[16];
		snprintf(t, sizeof t, "%s", tiled);
		dock_command(d, "join-pane", "-s", pid, "-t", t, ";", "set-option", "-p", "-u", "-t", pid,
			"pane-border-status", NULL);
	} else {
		dock_command(d, "break-pane", "-s", pid, ";", "set-option", "-p", "-u", "-t", pid,
			"pane-border-status", NULL);
	}
	dock_refresh(d);
}

void dock_space_pane(struct dock *d, const char *id, bool keep_place) {
	const struct dock_pane *pane = dock_pane_by_id(d, id);
	if (pane == NULL) return;
	const struct dock_state *st = &d->state;
	char pid[16], win[16], home[16];
	snprintf(pid, sizeof pid, "%s", id);
	snprintf(win, sizeof win, "%s", pane->window);
	snprintf(home, sizeof home, "%s", pane->home);
	if (home[0]) {
		bool home_exists = false;
		const struct dock_pane *holder = NULL;
		for (int i = 0; i < st->npanes; i++) {
			if (strcmp(st->panes[i].window, home) == 0) home_exists = true;
			if (strcmp(st->panes[i].holder, pid) == 0) holder = &st->panes[i];
		}
		if (holder != NULL) {
			// into its holder's place: the window, its panes and their sizes as they were before it left
			char hid[16];
			snprintf(hid, sizeof hid, "%s", holder->id);
			bool idle = is_shell(holder->command);   // at its prompt: nothing of the user's runs there
			dock_command(d, "swap-pane", "-s", pid, "-t", hid, ";", "select-window", "-t", pid,
				";", "set-option", "-p", "-u", "-t", pid, "@carbonian-home", NULL);
			if (idle) {
				dock_command(d, "kill-pane", "-t", hid, NULL);   // alone in the space: the space closes too
			} else {   // something runs in it: it keeps the space as a window of its own
				dock_command(d, "set-option", "-p", "-u", "-t", hid, "@carbonian-holder", NULL);
			}
		} else if (home_exists) {
			dock_command(d, "join-pane", "-h", "-s", pid, "-t", home, ";", "select-window", "-t", home,
				";", "set-option", "-p", "-u", "-t", pid, "@carbonian-home", NULL);
		} else {   // its home is gone: this window is its home now
			dock_command(d, "set-option", "-p", "-u", "-t", pid, "@carbonian-home", NULL);
		}
	} else {
		int in_window = 0;
		for (int i = 0; i < st->npanes; i++) {
			if (strcmp(st->panes[i].window, win) == 0) in_window++;
		}
		dock_command(d, "set-option", "-p", "-t", pid, "@carbonian-home", win, NULL);
		if (in_window > 1 && (!keep_place || pane->floating)) {
			dock_command(d, "break-pane", "-s", pid, NULL);
		} else {
			// a new shell splits the pane and is its window's active pane (the window, as a target, names
			// it); without the pane, it has the pane's whole cell
			dock_command(d, "split-window", "-t", pid, ";", "set-option", "-p", "-t", win, "@carbonian-holder", pid,
				";", "break-pane", "-s", pid, NULL);
		}
	}
	dock_refresh(d);
}

void dock_on_capture(struct dock *d, void (*fn)(void *data, const char *pane, const char *text)) {
	d->capture_fn = fn;
}

void dock_capture(struct dock *d, const char *pane) {
	if (d->fd < 0) return;
	int next = (d->capture_head + 1) % KINDS;
	if (next == d->capture_tail) return;   // far behind: this one waits for the next round
	char line[64];
	snprintf(line, sizeof line, "capture-pane -p -e -t %s\n", pane);
	if (!send_line(d, line)) return;
	snprintf(d->captures[d->capture_head], sizeof d->captures[0], "%s", pane);
	d->capture_head = next;
	push_kind(d, KIND_CAPTURE);
}
