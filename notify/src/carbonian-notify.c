// carbonian-notify: the Carbonian notification center.
//
//   carbonian-notify daemon   the org.freedesktop.Notifications server, started by D-Bus with the
//                          first notification: it keeps the history and shows each one for a
//                          moment in tmux's status line
//   carbonian-notify          the history as a list in the terminal (the drawer's top slot):
//                          j/k move, Enter opens (the app's default action), d dismisses one,
//                          D clears them all
//
// The history is $XDG_RUNTIME_DIR/carbonian-notify/history, one notification per line, written
// by the daemon only; the list watches it and asks the daemon (org.carbonian.NotifyCenter on the
// same bus name) to open or dismiss.
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include <systemd/sd-bus.h>

extern char **environ;

#define BUS_NAME "org.freedesktop.Notifications"
#define BUS_PATH "/org/freedesktop/Notifications"
#define CENTER "org.carbonian.NotifyCenter"
#define MAX_NOTES 200

struct note {
	uint32_t id;
	long when;
	int urgency;            // 0 low, 1 normal, 2 critical
	char app[64], summary[256], body[1024], action[64];
	char entry[64];         // the desktop-entry hint: the app's id, to take the window back on a click
};

static struct note notes[MAX_NOTES];   // oldest first
static int nnotes;
static sd_bus *daemon_bus;             // the daemon's: the bell is told when the history changes
static void sni_changed(sd_bus *bus);

// ---- the history file ----

static void history_path(char *out, size_t size, bool dir) {
	const char *run = getenv("XDG_RUNTIME_DIR");
	snprintf(out, size, "%s/carbonian-notify%s", run && *run ? run : "/tmp", dir ? "" : "/history");
}

static void put_field(FILE *f, const char *s) {   // tabs, newlines and backslashes escaped
	for (; *s; s++) {
		if (*s == '\t') fputs("\\t", f);
		else if (*s == '\n') fputs("\\n", f);
		else if (*s == '\\') fputs("\\\\", f);
		else fputc(*s, f);
	}
}

static void get_field(char *out, size_t size, const char *s, size_t len) {
	size_t o = 0;
	for (size_t i = 0; i < len && o + 1 < size; i++) {
		if (s[i] == '\\' && i + 1 < len) {
			i++;
			out[o++] = s[i] == 't' ? '\t' : s[i] == 'n' ? '\n' : s[i];
		} else {
			out[o++] = s[i];
		}
	}
	out[o] = 0;
}

static void history_save(void) {
	char dir[512], path[512], tmp[600];
	history_path(dir, sizeof dir, true);
	history_path(path, sizeof path, false);
	mkdir(dir, 0700);
	snprintf(tmp, sizeof tmp, "%s.new", path);
	FILE *f = fopen(tmp, "w");
	if (f == NULL) return;
	for (int i = 0; i < nnotes; i++) {
		struct note *n = &notes[i];
		fprintf(f, "%u\t%ld\t%d\t", n->id, n->when, n->urgency);
		put_field(f, n->app); fputc('\t', f);
		put_field(f, n->summary); fputc('\t', f);
		put_field(f, n->body); fputc('\t', f);
		put_field(f, n->action); fputc('\t', f);
		put_field(f, n->entry); fputc('\n', f);
	}
	fclose(f);
	rename(tmp, path);
	if (daemon_bus) sni_changed(daemon_bus);
}

static void history_load(void) {
	char path[512];
	history_path(path, sizeof path, false);
	nnotes = 0;
	FILE *f = fopen(path, "r");
	if (f == NULL) return;
	char *line = NULL;
	size_t cap = 0;
	while (getline(&line, &cap, f) > 0 && nnotes < MAX_NOTES) {
		char *field[8];
		int nf = 0;
		char *p = line;
		line[strcspn(line, "\n")] = 0;
		while (nf < 8) {
			field[nf++] = p;
			char *t = strchr(p, '\t');
			if (t == NULL) break;
			*t = 0;
			p = t + 1;
		}
		if (nf < 7) continue;   // an older history has no entry field
		struct note *n = &notes[nnotes++];
		n->id = (uint32_t)strtoul(field[0], NULL, 10);
		n->when = strtol(field[1], NULL, 10);
		n->urgency = atoi(field[2]);
		get_field(n->app, sizeof n->app, field[3], strlen(field[3]));
		get_field(n->summary, sizeof n->summary, field[4], strlen(field[4]));
		get_field(n->body, sizeof n->body, field[5], strlen(field[5]));
		get_field(n->action, sizeof n->action, field[6], strlen(field[6]));
		if (nf > 7) get_field(n->entry, sizeof n->entry, field[7], strlen(field[7]));
	}
	free(line);
	fclose(f);
}

static int note_index(uint32_t id) {
	for (int i = 0; i < nnotes; i++) {
		if (notes[i].id == id) return i;
	}
	return -1;
}

static void note_remove(int i) {
	memmove(&notes[i], &notes[i + 1], (size_t)(nnotes - i - 1) * sizeof notes[0]);
	nnotes--;
}

// ---- the daemon ----

static uint32_t next_id = 1;

static void run(char *const argv[]) {   // a quick command, waited for
	pid_t pid;
	if (posix_spawnp(&pid, argv[0], NULL, NULL, argv, environ) == 0) waitpid(pid, NULL, 0);
}

// copy for a tmux format: '#' doubled, one line, cut to max characters (UTF-8 aware)
static void tmux_text(char *out, size_t size, const char *s, int max) {
	size_t o = 0;
	int chars = 0;
	for (; *s && o + 4 < size; s++) {
		unsigned char c = (unsigned char)*s;
		if ((c & 0xc0) != 0x80 && ++chars > max) {
			memcpy(out + o, "…", 3);
			o += 3;
			break;
		}
		if (c == '\n' || c == '\t') c = ' ';
		if (c == '#') out[o++] = '#';
		out[o++] = (char)c;
	}
	out[o] = 0;
}

// the compositor draws the toast when it can (carbonian-shell's control socket): a card in a
// corner of the screen. One line, tab-separated; tabs and newlines in the text become spaces.
static void flat(char *out, size_t n, const char *in) {
	size_t o = 0;
	for (; in && *in && o + 1 < n; in++) out[o++] = (*in == '\t' || *in == '\n' || *in == '\r') ? ' ' : *in;
	out[o] = 0;
}

static bool toast_shell(const struct note *n) {
	const char *rt = getenv("XDG_RUNTIME_DIR");
	if (rt == NULL) return false;
	struct sockaddr_un addr = {.sun_family = AF_UNIX};
	snprintf(addr.sun_path, sizeof addr.sun_path, "%s/carbonian-shell.sock", rt);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0) return false;
	if (connect(fd, (struct sockaddr *)&addr, sizeof addr) < 0) {
		close(fd);
		return false;
	}
	char app[64], sum[200], body[400], line[800];
	flat(app, sizeof app, n->app);
	flat(sum, sizeof sum, n->summary);
	flat(body, sizeof body, n->body);
	int len = snprintf(line, sizeof line, "toast\t%u\t%d\t%s\t%s\t%s\n", n->id, n->urgency, app, sum, body);
	if (len >= (int)sizeof line) { line[sizeof line - 2] = '\n'; line[sizeof line - 1] = 0; len = (int)sizeof line - 1; }
	bool ok = write(fd, line, (size_t)len) == len;
	char reply[64] = "";
	if (ok) {
		struct timeval tv = {.tv_sec = 1};
		setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
		ssize_t r = read(fd, reply, sizeof reply - 1);
		ok = r > 2 && strncmp(reply, "ok", 2) == 0;
	}
	close(fd);
	return ok;
}

// a toast: by the compositor (above); without it, the notification for a moment in the status line
// of each terminal on tmux
static void toast(const struct note *n) {
	if (toast_shell(n)) return;
	char app[200], sum[600], body[600], msg[1600];
	tmux_text(app, sizeof app, n->app, 30);
	tmux_text(sum, sizeof sum, n->summary, 60);
	tmux_text(body, sizeof body, n->body, 80);
	// in tmux's message style (the Carbonian lilac bar): the app in bold, a critical one marked
	snprintf(msg, sizeof msg, "%s#[bold]%s#[nobold]   %s%s%s", n->urgency == 2 ? "#[bold]! " : "",
		app, sum, body[0] ? "   " : "", body);
	FILE *p = popen("tmux list-clients -F '#{client_control_mode} #{session_name} #{client_name}' 2>/dev/null", "r");
	if (p == NULL) return;
	char line[256];
	while (fgets(line, sizeof line, p)) {
		line[strcspn(line, "\n")] = 0;
		if (strncmp(line, "0 ", 2) != 0) continue;   // not the shell's control client
		if (strncmp(line + 2, "drawer ", 7) == 0) continue;   // the drawer shows the list itself
		const char *client = strchr(line + 2, ' ');
		if (client == NULL) continue;
		char *argv[] = {"tmux", "display-message", "-c", (char *)client + 1, "-d",
			n->urgency == 2 ? "10000" : "4000", msg, NULL};
		run(argv);
	}
	pclose(p);
}

static int emit_closed(sd_bus *bus, uint32_t id, uint32_t reason) {
	return sd_bus_emit_signal(bus, BUS_PATH, BUS_NAME, "NotificationClosed", "uu", id, reason);
}

static int method_notify(sd_bus_message *m, void *data, sd_bus_error *err) {
	const char *app, *icon, *summary, *body, *s;
	uint32_t replaces;
	int32_t expire;
	struct note n = {.urgency = 1};
	int r = sd_bus_message_read(m, "susss", &app, &replaces, &icon, &summary, &body);
	if (r < 0) return r;
	// actions: key, label, key, label...; Enter takes "default", else the first one
	if ((r = sd_bus_message_enter_container(m, 'a', "s")) < 0) return r;
	for (int i = 0; (r = sd_bus_message_read(m, "s", &s)) > 0; i++) {
		if (i % 2 == 0 && (n.action[0] == 0 || strcmp(s, "default") == 0)) {
			snprintf(n.action, sizeof n.action, "%s", s);
		}
	}
	if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0) return r;
	// hints: the urgency, and desktop-entry (which app it is)
	if ((r = sd_bus_message_enter_container(m, 'a', "{sv}")) < 0) return r;
	while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
		const char *key;
		if ((r = sd_bus_message_read(m, "s", &key)) < 0) return r;
		if (strcmp(key, "urgency") == 0 && sd_bus_message_enter_container(m, 'v', "y") > 0) {
			uint8_t u;
			if (sd_bus_message_read(m, "y", &u) > 0) n.urgency = u;
			sd_bus_message_exit_container(m);
		} else if (strcmp(key, "desktop-entry") == 0 && sd_bus_message_enter_container(m, 'v', "s") > 0) {
			const char *e;
			if (sd_bus_message_read(m, "s", &e) > 0) snprintf(n.entry, sizeof n.entry, "%s", e);
			sd_bus_message_exit_container(m);
		} else if ((r = sd_bus_message_skip(m, "v")) < 0) {
			return r;
		}
		if ((r = sd_bus_message_exit_container(m)) < 0) return r;
	}
	if (r < 0 || (r = sd_bus_message_exit_container(m)) < 0) return r;
	if ((r = sd_bus_message_read(m, "i", &expire)) < 0) return r;

	snprintf(n.app, sizeof n.app, "%s", app[0] ? app : "notification");
	snprintf(n.summary, sizeof n.summary, "%s", summary);
	snprintf(n.body, sizeof n.body, "%s", body);
	n.when = time(NULL);
	int i = replaces ? note_index(replaces) : -1;
	if (i >= 0) {   // an update of one already here: it moves to the top
		n.id = replaces;
		note_remove(i);
	} else {
		n.id = next_id++;
	}
	if (nnotes == MAX_NOTES) note_remove(0);
	notes[nnotes++] = n;
	history_save();
	toast(&n);
	return sd_bus_reply_method_return(m, "u", n.id);
}

static int method_close(sd_bus_message *m, void *data, sd_bus_error *err) {
	uint32_t id;
	int r = sd_bus_message_read(m, "u", &id);
	if (r < 0) return r;
	int i = note_index(id);
	if (i >= 0) {
		note_remove(i);
		history_save();
		emit_closed(sd_bus_message_get_bus(m), id, 3);
	}
	return sd_bus_reply_method_return(m, "");
}

static int method_capabilities(sd_bus_message *m, void *data, sd_bus_error *err) {
	sd_bus_message *reply;
	int r = sd_bus_message_new_method_return(m, &reply);
	if (r < 0) return r;
	char *caps[] = {"body", "actions", "persistence", NULL};
	r = sd_bus_message_append_strv(reply, caps);
	if (r >= 0) r = sd_bus_send(NULL, reply, NULL);
	sd_bus_message_unref(reply);
	return r;
}

static int method_info(sd_bus_message *m, void *data, sd_bus_error *err) {
	return sd_bus_reply_method_return(m, "ssss", "carbonian-notify", "Carbonian", VERSION, "1.2");
}

// a click on a notification takes the window of the app that sent it back to the screen: the app's id is the
// desktop-entry hint, else its name, as is and in lower case; wlrctl asks carbonian-shell (foreign-toplevel)
static void focus_app(const struct note *n) {
	char cand[4][64];
	int nc = 0;
	const char *src[2] = {n->entry, n->app};
	for (int i = 0; i < 2; i++) {
		if (src[i][0] == 0) continue;
		snprintf(cand[nc++], sizeof cand[0], "%s", src[i]);
		snprintf(cand[nc], sizeof cand[0], "%s", src[i]);
		for (char *c = cand[nc]; *c; c++) if (*c >= 'A' && *c <= 'Z') *c += 32;
		if (strcmp(cand[nc], cand[nc - 1]) != 0) nc++;
	}
	for (int i = 0; i < nc; i++) {
		char match[80];
		snprintf(match, sizeof match, "app_id:%s", cand[i]);
		char *argv[] = {"wlrctl", "toplevel", "focus", match, NULL};
		pid_t pid;
		int status;
		if (posix_spawnp(&pid, argv[0], NULL, NULL, argv, environ) != 0) return;
		if (waitpid(pid, &status, 0) > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0) return;
	}
}

// the list asks: open (the app's default action), dismiss one, clear all
static int method_invoke(sd_bus_message *m, void *data, sd_bus_error *err) {
	uint32_t id;
	int r = sd_bus_message_read(m, "u", &id);
	if (r < 0) return r;
	int i = note_index(id);
	if (i >= 0) {
		sd_bus *bus = sd_bus_message_get_bus(m);
		if (notes[i].action[0]) {
			sd_bus_emit_signal(bus, BUS_PATH, BUS_NAME, "ActionInvoked", "us", id, notes[i].action);
		}
		focus_app(&notes[i]);
		note_remove(i);
		history_save();
		emit_closed(bus, id, 2);
	}
	return sd_bus_reply_method_return(m, "");
}

static int method_dismiss(sd_bus_message *m, void *data, sd_bus_error *err) {
	uint32_t id;
	int r = sd_bus_message_read(m, "u", &id);
	if (r < 0) return r;
	int i = note_index(id);
	if (i >= 0) {
		note_remove(i);
		history_save();
		emit_closed(sd_bus_message_get_bus(m), id, 2);
	}
	return sd_bus_reply_method_return(m, "");
}

static int method_clear(sd_bus_message *m, void *data, sd_bus_error *err) {
	sd_bus *bus = sd_bus_message_get_bus(m);
	for (int i = 0; i < nnotes; i++) emit_closed(bus, notes[i].id, 2);
	nnotes = 0;
	history_save();
	return sd_bus_reply_method_return(m, "");
}

static const sd_bus_vtable notifications_vtable[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_METHOD("Notify", "susssasa{sv}i", "u", method_notify, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("CloseNotification", "u", "", method_close, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("GetCapabilities", "", "as", method_capabilities, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("GetServerInformation", "", "ssss", method_info, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_SIGNAL("NotificationClosed", "uu", 0),
	SD_BUS_SIGNAL("ActionInvoked", "us", 0),
	SD_BUS_VTABLE_END,
};

static const sd_bus_vtable center_vtable[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_METHOD("Invoke", "u", "", method_invoke, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("Dismiss", "u", "", method_dismiss, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("Clear", "", "", method_clear, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_VTABLE_END,
};

// ---- the bell in the tray (a StatusNotifierItem): it asks for attention while there are
// notifications; a click opens the drawer ----

#define SNI_PATH "/StatusNotifierItem"
#define SNI "org.kde.StatusNotifierItem"

static int sni_string(sd_bus *b, const char *path, const char *iface, const char *prop,
		sd_bus_message *reply, void *data, sd_bus_error *err) {
	const char *v = "";
	if (strcmp(prop, "Category") == 0) v = "Communications";
	else if (strcmp(prop, "Id") == 0) v = "carbonian-notify";
	else if (strcmp(prop, "Title") == 0) v = "Notifications";
	else if (strcmp(prop, "Status") == 0) v = nnotes > 0 ? "NeedsAttention" : "Active";
	else if (strcmp(prop, "IconName") == 0) v = nnotes > 0 ? "notification-new" : "notification";
	return sd_bus_message_append(reply, "s", v);
}

static int sni_menu(sd_bus *b, const char *path, const char *iface, const char *prop,
		sd_bus_message *reply, void *data, sd_bus_error *err) {
	return sd_bus_message_append(reply, "o", "/NO_DBUSMENU");
}

static int sni_false(sd_bus *b, const char *path, const char *iface, const char *prop,
		sd_bus_message *reply, void *data, sd_bus_error *err) {
	return sd_bus_message_append(reply, "b", 0);
}

static int sni_activate(sd_bus_message *m, void *data, sd_bus_error *err) {
	char *argv[] = {"carbonian-drawer", "toggle", NULL};
	pid_t pid;
	if (posix_spawnp(&pid, argv[0], NULL, NULL, argv, environ) == 0) waitpid(pid, NULL, 0);
	return sd_bus_reply_method_return(m, "");
}

static const sd_bus_vtable sni_vtable[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_PROPERTY("Category", "s", sni_string, 0, SD_BUS_VTABLE_PROPERTY_CONST),
	SD_BUS_PROPERTY("Id", "s", sni_string, 0, SD_BUS_VTABLE_PROPERTY_CONST),
	SD_BUS_PROPERTY("Title", "s", sni_string, 0, SD_BUS_VTABLE_PROPERTY_CONST),
	SD_BUS_PROPERTY("Status", "s", sni_string, 0, 0),
	SD_BUS_PROPERTY("IconName", "s", sni_string, 0, 0),
	SD_BUS_PROPERTY("Menu", "o", sni_menu, 0, SD_BUS_VTABLE_PROPERTY_CONST),
	SD_BUS_PROPERTY("ItemIsMenu", "b", sni_false, 0, SD_BUS_VTABLE_PROPERTY_CONST),
	SD_BUS_METHOD("Activate", "ii", "", sni_activate, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("SecondaryActivate", "ii", "", sni_activate, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("ContextMenu", "ii", "", sni_activate, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_SIGNAL("NewStatus", "s", 0),
	SD_BUS_SIGNAL("NewIcon", "", 0),
	SD_BUS_VTABLE_END,
};

static void sni_register(sd_bus *bus) {
	const char *me = NULL;
	sd_bus_get_unique_name(bus, &me);
	if (me) sd_bus_call_method_async(bus, NULL, "org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher",
		"org.kde.StatusNotifierWatcher", "RegisterStatusNotifierItem", NULL, NULL, "s", me);
}

// the tray (re)started: the bell registers again
static int on_watcher(sd_bus_message *m, void *data, sd_bus_error *err) {
	const char *name, *old_owner, *new_owner;
	if (sd_bus_message_read(m, "sss", &name, &old_owner, &new_owner) >= 0 && new_owner[0]) {
		sni_register(sd_bus_message_get_bus(m));
	}
	return 0;
}

static void sni_changed(sd_bus *bus) {
	// the bell by the date in tmux's status line: filled while there are notifications
	char cmd[160];
	snprintf(cmd, sizeof cmd, "tmux set-option -g @carbonian-notes %d 2>/dev/null && tmux refresh-client -S 2>/dev/null", nnotes);
	if (system(cmd) == -1) { /* no tmux: no status line to tell */ }
	sd_bus_emit_signal(bus, SNI_PATH, SNI, "NewStatus", "s", nnotes > 0 ? "NeedsAttention" : "Active");
	sd_bus_emit_signal(bus, SNI_PATH, SNI, "NewIcon", "");
}

static int daemon_main(void) {
	sd_bus *bus = NULL;
	int r = sd_bus_open_user(&bus);
	if (r < 0) {
		fprintf(stderr, "carbonian-notify: no session bus: %s\n", strerror(-r));
		return 1;
	}
	history_load();   // a restart keeps the session's history
	for (int i = 0; i < nnotes; i++) {
		if (notes[i].id >= next_id) next_id = notes[i].id + 1;
	}
	if ((r = sd_bus_add_object_vtable(bus, NULL, BUS_PATH, BUS_NAME, notifications_vtable, NULL)) < 0 ||
			(r = sd_bus_add_object_vtable(bus, NULL, BUS_PATH, CENTER, center_vtable, NULL)) < 0) {
		fprintf(stderr, "carbonian-notify: %s\n", strerror(-r));
		return 1;
	}
	if ((r = sd_bus_request_name(bus, BUS_NAME, 0)) < 0) {
		fprintf(stderr, "carbonian-notify: %s is taken (another notification server?): %s\n",
			BUS_NAME, strerror(-r));
		return 1;
	}
	sd_bus_add_object_vtable(bus, NULL, SNI_PATH, SNI, sni_vtable, NULL);
	sd_bus_add_match(bus, NULL, "type='signal',sender='org.freedesktop.DBus',member='NameOwnerChanged',"
		"arg0='org.kde.StatusNotifierWatcher'", on_watcher, NULL);
	sni_register(bus);
	daemon_bus = bus;
	sni_changed(bus);   // the bell by the date: how many there are from the start
	for (;;) {
		r = sd_bus_process(bus, NULL);
		if (r < 0) break;
		if (r > 0) continue;
		if (sd_bus_wait(bus, UINT64_MAX) < 0) break;
	}
	sd_bus_unref(bus);
	return 0;
}

// ---- the list ----

static struct termios saved_tty;
static volatile sig_atomic_t resized = 1;

static void tty_restore(void) {
	tcsetattr(STDIN_FILENO, TCSAFLUSH, &saved_tty);
	fputs("\033[?1006l\033[?1000l\033[?25h\033[?1049l", stdout);
	fflush(stdout);
}

static void on_winch(int sig) { resized = 1; }

// one line of at most width columns (a character, one column: good enough for this list)
static void put_cut(const char *s, int width) {
	int cols = 0;
	for (; *s && cols < width; s++) {
		unsigned char c = (unsigned char)*s;
		if (c == '\n' || c == '\t') c = ' ';
		if ((c & 0xc0) != 0x80) cols++;
		if (c < 0x20) continue;
		putchar(c);
	}
	while (*s && ((unsigned char)*s & 0xc0) == 0x80) putchar(*s++);   // finish the last character
}

static void when_text(char *out, size_t size, long when) {
	time_t now = time(NULL), t = (time_t)when;
	struct tm a, b;
	localtime_r(&now, &a);
	localtime_r(&t, &b);
	strftime(out, size, a.tm_yday == b.tm_yday && a.tm_year == b.tm_year ? "%H:%M" : "%a %d", &b);
}

static void draw(int sel, int top) {
	struct winsize ws = {0};
	ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws);
	int w = ws.ws_col > 4 ? ws.ws_col : 40, h = ws.ws_row > 3 ? ws.ws_row : 12;
	fputs("\033[H\033[2J", stdout);
	if (nnotes == 0) {
		fputs("\033[90m No notifications.\r\n They arrive here, and for a moment in the status line.\033[0m", stdout);
	}
	int rows = h - 1, row = 0;
	for (int k = top; k < nnotes && row + 3 <= rows; k++, row += 3) {
		const struct note *n = &notes[nnotes - 1 - k];   // newest first
		bool on = k == sel;
		char when[32];
		when_text(when, sizeof when, n->when);
		int wl = (int)strlen(when);
		printf("\033[%d;1H%s\033[%sm", row + 1, on ? "\033[35m▌\033[0m" : " ", n->urgency == 2 ? "31" : "36");
		put_cut(n->app, w - wl - 3);
		printf("\033[0m\033[%d;%dH\033[90m%s\033[0m", row + 1, w - wl, when);
		printf("\033[%d;1H%s\033[1m", row + 2, on ? "\033[35m▌\033[0m" : " ");
		put_cut(n->summary, w - 2);
		printf("\033[0m\033[%d;1H%s\033[90m", row + 3, on ? "\033[35m▌\033[0m" : " ");
		put_cut(n->body, w - 2);
		fputs("\033[0m", stdout);
	}
	printf("\033[%d;1H\033[90m", h);
	put_cut(" j/k move · ⏎ open · d dismiss · D clear all", w);
	fputs("\033[0m", stdout);
	fflush(stdout);
}

static void center_call(const char *method, bool with_id, uint32_t id) {
	sd_bus *bus = NULL;
	if (sd_bus_open_user(&bus) < 0) return;
	sd_bus_error err = SD_BUS_ERROR_NULL;
	if (with_id) sd_bus_call_method(bus, BUS_NAME, BUS_PATH, CENTER, method, &err, NULL, "u", id);
	else sd_bus_call_method(bus, BUS_NAME, BUS_PATH, CENTER, method, &err, NULL, "");
	sd_bus_error_free(&err);
	sd_bus_unref(bus);
}

static int list_main(void) {
	char dir[512];
	history_path(dir, sizeof dir, true);
	mkdir(dir, 0700);
	int ino = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (ino >= 0) inotify_add_watch(ino, dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE);

	tcgetattr(STDIN_FILENO, &saved_tty);
	struct termios raw = saved_tty;
	raw.c_lflag &= ~(ICANON | ECHO);
	raw.c_cc[VMIN] = 1;
	raw.c_cc[VTIME] = 0;
	tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
	atexit(tty_restore);
	signal(SIGWINCH, on_winch);
	fputs("\033[?1049h\033[?25l\033[?1000h\033[?1006h", stdout);   // the mouse too: a click opens, the wheel moves

	int sel = 0, top = 0;
	history_load();
	for (;;) {
		struct winsize ws = {0};
		ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws);
		int fit = ((ws.ws_row > 3 ? ws.ws_row : 12) - 1) / 3;
		if (fit < 1) fit = 1;
		if (sel >= nnotes) sel = nnotes > 0 ? nnotes - 1 : 0;
		if (sel < top) top = sel;
		if (sel >= top + fit) top = sel - fit + 1;
		draw(sel, top);
		resized = 0;

		struct pollfd fds[2] = {{STDIN_FILENO, POLLIN, 0}, {ino, POLLIN, 0}};
		// a minute at most: the times ("15:41", "Sat 17") stay right
		int r = poll(fds, ino >= 0 ? 2 : 1, 60000);
		if (r < 0 && errno != EINTR) break;
		if (ino >= 0 && r > 0 && (fds[1].revents & POLLIN)) {
			char buf[4096];
			while (read(ino, buf, sizeof buf) > 0) {}
			uint32_t keep = sel > 0 && sel < nnotes ? notes[nnotes - 1 - sel].id : 0;
			history_load();
			for (int k = 0; k < nnotes; k++) {   // the same one stays selected (at the top: the newest)
				if (notes[nnotes - 1 - k].id == keep) sel = k;
			}
		}
		if (r > 0 && (fds[0].revents & (POLLIN | POLLHUP))) {
			char key[32];
			ssize_t nk = read(STDIN_FILENO, key, sizeof key - 1);
			if (nk <= 0) break;
			key[nk] = 0;
			uint32_t id = sel < nnotes ? notes[nnotes - 1 - sel].id : 0;
			int mb, mx, my;
			char mend;
			if (nk >= 6 && key[0] == 27 && key[1] == '[' && key[2] == '<' &&
					sscanf(key + 3, "%d;%d;%d%c", &mb, &mx, &my, &mend) == 4) {   // SGR mouse: button;column;row, M down m up
				if (mend == 'M' && mb == 64) {
					if (sel > 0) sel--;
				} else if (mend == 'M' && mb == 65) {
					if (sel + 1 < nnotes) sel++;
				} else if (mend == 'M' && mb == 0) {   // left button: each note is three rows
					int k = top + (my - 1) / 3;
					if (my >= 1 && k < nnotes && (my - 1) / 3 < fit) {
						sel = k;
						center_call("Invoke", true, notes[nnotes - 1 - k].id);
					}
				}
			} else if (key[0] == 'j' || (nk >= 3 && key[0] == 27 && key[2] == 'B')) {
				if (sel + 1 < nnotes) sel++;
			} else if (key[0] == 'k' || (nk >= 3 && key[0] == 27 && key[2] == 'A')) {
				if (sel > 0) sel--;
			} else if (key[0] == 'g') {
				sel = 0;
			} else if (key[0] == 'G') {
				sel = nnotes > 0 ? nnotes - 1 : 0;
			} else if ((key[0] == '\r' || key[0] == '\n') && id) {
				center_call("Invoke", true, id);
			} else if (key[0] == 'd' && id) {
				center_call("Dismiss", true, id);
			} else if (key[0] == 'D' && nnotes) {
				center_call("Clear", false, 0);
			}
		}
	}
	return 0;
}

int main(int argc, char **argv) {
	if (argc > 1 && strcmp(argv[1], "daemon") == 0) return daemon_main();
	if (argc > 1) {
		fprintf(stderr, "usage: carbonian-notify [daemon]\n");
		return 2;
	}
	if (!isatty(STDIN_FILENO)) {
		fprintf(stderr, "carbonian-notify: the list needs a terminal\n");
		return 1;
	}
	return list_main();
}
