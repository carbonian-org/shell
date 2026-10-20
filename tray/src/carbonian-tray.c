// carbonian-tray: the Carbonian tray, in tmux's status line.
//
//   carbonian-tray                     the StatusNotifierWatcher and its host (D-Bus starts it when
//                                   the first app registers an icon): it keeps the items and
//                                   writes them, as glyphs, into tmux's @carbonian-tray option
//   carbonian-tray activate N          a left click on the Nth icon: the app's Activate
//   carbonian-tray menu N CLIENT       a right click: the app's menu as a tmux menu on CLIENT
//   carbonian-tray item N ID           a menu entry chosen
//
// The glyphs come from /etc/carbonian/tray-glyphs.conf (app id -> Nerd Font glyph, and a letter
// for the bare console); an app not listed shows the first letter of its name.
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <systemd/sd-bus.h>

extern char **environ;

#define WATCHER "org.kde.StatusNotifierWatcher"
#define WATCHER_PATH "/StatusNotifierWatcher"
#define ITEM "org.kde.StatusNotifierItem"
#define TRAY "org.carbonian.Tray"
#define MAX_ITEMS 32

struct item {
	char service[128];      // the bus name it lives on
	char path[128];         // its object
	char registered[300];   // what it registered as (for the watcher's list)
	char id[64], title[128], status[16], menu[128];
	sd_bus_slot *signals;   // its NewIcon, NewStatus... ask for a refresh
	bool fresh;             // its properties read (after the reply to its registration)
};

static struct item items[MAX_ITEMS];
static int nitems;
static sd_bus *bus;

// ---- the glyphs ----

// the glyph, and the letter for the bare console
static void glyph_for(const struct item *it, char *out, size_t size, char *letter, size_t lsize) {
	FILE *f = fopen("/etc/carbonian/tray-glyphs.conf", "r");
	const char *cfg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	char user[512];
	if (cfg && *cfg) snprintf(user, sizeof user, "%s/carbonian/tray-glyphs.conf", cfg);
	else snprintf(user, sizeof user, "%s/.config/carbonian/tray-glyphs.conf", home ? home : "");
	FILE *u = fopen(user, "r");
	FILE *files[2] = {u, f};   // the user's first
	for (int k = 0; k < 2; k++) {
		if (files[k] == NULL) continue;
		char line[256];
		while (fgets(line, sizeof line, files[k])) {
			char id[64], glyph[32], fallback[8] = "";
			if (line[0] == '#' || sscanf(line, "%63s %31s %7s", id, glyph, fallback) < 2) continue;
			if (strcasecmp(id, it->id) == 0) {
				snprintf(out, size, "%s", glyph);
				snprintf(letter, lsize, "%s", fallback[0] ? fallback : "?");
				if (u) fclose(u);
				if (f) fclose(f);
				return;
			}
		}
	}
	if (u) fclose(u);
	if (f) fclose(f);
	const char *name = it->title[0] ? it->title : it->id[0] ? it->id : "?";
	snprintf(out, size, "%c", toupper((unsigned char)name[0]));
	snprintf(letter, lsize, "%.7s", out);
}

// ---- tmux ----

static void run(char *const argv[]) {
	pid_t pid;
	if (posix_spawnp(&pid, argv[0], NULL, NULL, argv, environ) == 0) waitpid(pid, NULL, 0);
}

// the icons into @carbonian-tray: each a status range, so tmux knows which one was clicked
static void render(void) {
	char out[4096] = "";
	size_t o = 0;
	for (int i = 0; i < nitems && o + 200 < sizeof out; i++) {
		const struct item *it = &items[i];
		if (strcmp(it->status, "Passive") == 0) continue;
		// the notifications' bell has its own place, by the date (tmux.conf, @carbonian-notes)
		if (strcmp(it->id, "carbonian-notify") == 0) continue;
		char glyph[32], letter[8];
		glyph_for(it, glyph, sizeof glyph, letter, sizeof letter);
		// tmux draws the status line for each terminal: the glyph in foot, the letter on the
		// Linux console (its font has no Nerd Font)
		o += (size_t)snprintf(out + o, sizeof out - o,
			"#[range=user|tray%d]#[fg=%s] #{?#{==:#{client_termname},linux},%s,%s} #[norange default]", i,
			strcmp(it->status, "NeedsAttention") == 0 ? "magenta,bold" : "white", letter, glyph);
	}
	if (o) snprintf(out + o, sizeof out - o, " ");
	char *argv[] = {"tmux", "set-option", "-g", "@carbonian-tray", out, NULL};
	run(argv);
	char *refresh[] = {"tmux", "refresh-client", "-S", NULL};
	run(refresh);
}

// ---- the items ----

static void get_string(struct item *it, const char *prop, char *out, size_t size) {
	sd_bus_error err = SD_BUS_ERROR_NULL;
	char *s = NULL;
	if (sd_bus_get_property_string(bus, it->service, it->path, ITEM, prop, &err, &s) >= 0 && s) {
		snprintf(out, size, "%s", s);
	}
	free(s);
	sd_bus_error_free(&err);
}

static void item_refresh(struct item *it) {
	get_string(it, "Id", it->id, sizeof it->id);
	get_string(it, "Title", it->title, sizeof it->title);
	get_string(it, "Status", it->status, sizeof it->status);
	sd_bus_error err = SD_BUS_ERROR_NULL;
	char *menu = NULL;
	sd_bus_message *reply = NULL;
	if (sd_bus_get_property(bus, it->service, it->path, ITEM, "Menu", &err, &reply, "o") >= 0 &&
			sd_bus_message_read(reply, "o", &menu) >= 0 && menu) {
		snprintf(it->menu, sizeof it->menu, "%s", menu);
	}
	sd_bus_message_unref(reply);
	sd_bus_error_free(&err);
}

static int on_item_signal(sd_bus_message *m, void *data, sd_bus_error *err) {
	const char *sender = sd_bus_message_get_sender(m);
	for (int i = 0; i < nitems; i++) {
		if (sender && strcmp(items[i].service, sender) == 0) item_refresh(&items[i]);
	}
	render();
	return 0;
}

static void item_remove(int i) {
	sd_bus_emit_signal(bus, WATCHER_PATH, WATCHER, "StatusNotifierItemUnregistered", "s", items[i].registered);
	sd_bus_slot_unref(items[i].signals);
	memmove(&items[i], &items[i + 1], (size_t)(nitems - i - 1) * sizeof items[0]);
	nitems--;
}

// an app went away: its icons too
static int on_name_owner(sd_bus_message *m, void *data, sd_bus_error *err) {
	const char *name, *old_owner, *new_owner;
	if (sd_bus_message_read(m, "sss", &name, &old_owner, &new_owner) < 0 || new_owner[0]) return 0;
	bool changed = false;
	for (int i = nitems - 1; i >= 0; i--) {
		if (strcmp(items[i].service, name) == 0 || strcmp(items[i].service, old_owner) == 0) {
			item_remove(i);
			changed = true;
		}
	}
	if (changed) render();
	return 0;
}

// ---- the watcher ----

static int method_register_item(sd_bus_message *m, void *data, sd_bus_error *err) {
	const char *arg, *sender = sd_bus_message_get_sender(m);
	int r = sd_bus_message_read(m, "s", &arg);
	if (r < 0) return r;
	struct item it = {0};
	// apps register a bus name (the item at /StatusNotifierItem) or an object path on their own
	if (arg[0] == '/') {
		snprintf(it.service, sizeof it.service, "%s", sender);
		snprintf(it.path, sizeof it.path, "%s", arg);
	} else {
		snprintf(it.service, sizeof it.service, "%s", arg);
		snprintf(it.path, sizeof it.path, "/StatusNotifierItem");
	}
	snprintf(it.registered, sizeof it.registered, "%s%s", it.service, it.path);
	for (int i = 0; i < nitems; i++) {
		if (strcmp(items[i].registered, it.registered) == 0) return sd_bus_reply_method_return(m, "");
	}
	if (nitems == MAX_ITEMS) return sd_bus_reply_method_return(m, "");
	// its properties come after the reply: an app that registers with a blocking call cannot
	// answer them until it has it
	snprintf(it.status, sizeof it.status, "Active");
	items[nitems] = it;
	struct item *slot = &items[nitems++];
	sd_bus_match_signal(bus, &slot->signals, slot->service, slot->path, ITEM, NULL, on_item_signal, NULL);
	sd_bus_emit_signal(bus, WATCHER_PATH, WATCHER, "StatusNotifierItemRegistered", "s", it.registered);
	return sd_bus_reply_method_return(m, "");
}

static int method_register_host(sd_bus_message *m, void *data, sd_bus_error *err) {
	return sd_bus_reply_method_return(m, "");
}

static int prop_items(sd_bus *b, const char *path, const char *iface, const char *prop,
		sd_bus_message *reply, void *data, sd_bus_error *err) {
	int r = sd_bus_message_open_container(reply, 'a', "s");
	for (int i = 0; r >= 0 && i < nitems; i++) r = sd_bus_message_append(reply, "s", items[i].registered);
	return r < 0 ? r : sd_bus_message_close_container(reply);
}

static int prop_true(sd_bus *b, const char *path, const char *iface, const char *prop,
		sd_bus_message *reply, void *data, sd_bus_error *err) {
	return sd_bus_message_append(reply, "b", 1);
}

static int prop_version(sd_bus *b, const char *path, const char *iface, const char *prop,
		sd_bus_message *reply, void *data, sd_bus_error *err) {
	return sd_bus_message_append(reply, "i", 0);
}

// ---- clicks, from tmux through carbonian-tray's commands ----

static int item_index(sd_bus_message *m, uint32_t *n) {
	int r = sd_bus_message_read(m, "u", n);
	if (r < 0) return r;
	return *n < (uint32_t)nitems ? 0 : -ENOENT;
}

static int method_activate(sd_bus_message *m, void *data, sd_bus_error *err) {
	uint32_t n;
	if (item_index(m, &n) < 0) return sd_bus_reply_method_return(m, "");
	sd_bus_call_method_async(bus, NULL, items[n].service, items[n].path, ITEM, "Activate", NULL, NULL, "ii", 0, 0);
	return sd_bus_reply_method_return(m, "");
}

// the app's dbusmenu, flattened into a tmux display-menu (submenus open as their own menu)
static void strip_mnemonic(char *out, size_t size, const char *label) {
	size_t o = 0;
	for (const char *s = label; *s && o + 3 < size; s++) {
		if (*s == '_' && s[1] != '_') continue;
		if (*s == '#') out[o++] = '#';
		if (*s == '\'' || *s == '"') continue;
		out[o++] = *s;
	}
	out[o] = 0;
}

static int method_menu(sd_bus_message *m, void *data, sd_bus_error *err) {
	uint32_t n;
	int32_t parent;
	const char *client, *pane;
	int r = sd_bus_message_read(m, "uiss", &n, &parent, &client, &pane);
	if (r < 0) return r;
	if (n >= (uint32_t)nitems) return sd_bus_reply_method_return(m, "");
	struct item *it = &items[n];
	if (!it->menu[0] || strcmp(it->menu, "/NO_DBUSMENU") == 0) {   // no menu: the app's own
		sd_bus_call_method_async(bus, NULL, it->service, it->path, ITEM, "ContextMenu", NULL, NULL, "ii", 0, 0);
		return sd_bus_reply_method_return(m, "");
	}
	sd_bus_message *reply = NULL;
	sd_bus_error e = SD_BUS_ERROR_NULL;
	const char *props[] = {"label", "enabled", "visible", "type", "children-display", NULL};
	sd_bus_message *call = NULL;
	r = sd_bus_message_new_method_call(bus, &call, it->service, it->menu, "com.canonical.dbusmenu", "GetLayout");
	if (r >= 0) r = sd_bus_message_append(call, "ii", parent, 1);
	if (r >= 0) r = sd_bus_message_append_strv(call, (char **)props);
	if (r >= 0) r = sd_bus_call(bus, call, 2000000, &e, &reply);
	sd_bus_message_unref(call);
	sd_bus_error_free(&e);
	if (r < 0) return sd_bus_reply_method_return(m, "");

	char *argv[256];
	char store[64][512];
	int a = 0, k = 0;
	argv[a++] = "tmux"; argv[a++] = "display-menu"; argv[a++] = "-O";   // stays open: a click chooses
	argv[a++] = "-c"; argv[a++] = (char *)client;
	argv[a++] = "-t"; argv[a++] = (char *)pane;   // a menu is drawn over a pane: without one, nothing shows
	argv[a++] = "-x"; argv[a++] = "R"; argv[a++] = "-y"; argv[a++] = "S";
	argv[a++] = "-T"; snprintf(store[k], sizeof store[k], "#[fg=magenta,bold] %s ", it->title[0] ? it->title : it->id);
	argv[a++] = store[k++];
	uint32_t rev;
	int32_t root_id;
	// (u (ia{sv}av)): the revision, then the root: its id, properties and children
	if (sd_bus_message_read(reply, "u", &rev) < 0 || sd_bus_message_enter_container(reply, 'r', "ia{sv}av") < 0 ||
			sd_bus_message_read(reply, "i", &root_id) < 0 || sd_bus_message_skip(reply, "a{sv}") < 0 ||
			sd_bus_message_enter_container(reply, 'a', "v") < 0) {
		sd_bus_message_unref(reply);
		return sd_bus_reply_method_return(m, "");
	}
	while (k + 3 < 64 && a + 4 < 255 && sd_bus_message_enter_container(reply, 'v', "(ia{sv}av)") > 0) {
		int32_t id;
		char label[256] = "", type[32] = "";
		bool enabled = true, visible = true, submenu = false;
		sd_bus_message_enter_container(reply, 'r', "ia{sv}av");
		sd_bus_message_read(reply, "i", &id);
		sd_bus_message_enter_container(reply, 'a', "{sv}");
		while (sd_bus_message_enter_container(reply, 'e', "sv") > 0) {
			const char *key, *s;
			int b;
			sd_bus_message_read(reply, "s", &key);
			if ((strcmp(key, "label") == 0 || strcmp(key, "type") == 0 || strcmp(key, "children-display") == 0) &&
					sd_bus_message_enter_container(reply, 'v', "s") > 0) {
				sd_bus_message_read(reply, "s", &s);
				if (strcmp(key, "label") == 0) snprintf(label, sizeof label, "%s", s);
				else if (strcmp(key, "type") == 0) snprintf(type, sizeof type, "%s", s);
				else submenu = strcmp(s, "submenu") == 0;
				sd_bus_message_exit_container(reply);
			} else if ((strcmp(key, "enabled") == 0 || strcmp(key, "visible") == 0) &&
					sd_bus_message_enter_container(reply, 'v', "b") > 0) {
				sd_bus_message_read(reply, "b", &b);
				if (strcmp(key, "enabled") == 0) enabled = b;
				else visible = b;
				sd_bus_message_exit_container(reply);
			} else {
				sd_bus_message_skip(reply, "v");
			}
			sd_bus_message_exit_container(reply);
		}
		sd_bus_message_exit_container(reply);
		sd_bus_message_skip(reply, "av");
		sd_bus_message_exit_container(reply);   // the struct
		sd_bus_message_exit_container(reply);   // the variant
		if (!visible) continue;
		if (strcmp(type, "separator") == 0) {
			argv[a++] = "";
			continue;
		}
		strip_mnemonic(store[k], sizeof store[k], label);
		if (submenu) strncat(store[k], "  ›", sizeof store[k] - strlen(store[k]) - 1);
		if (!enabled) {   // a dimmed entry: tmux shows a label starting with "-" as disabled
			memmove(store[k] + 1, store[k], strlen(store[k]) + 1);
			store[k][0] = '-';
		}
		argv[a++] = store[k++];
		argv[a++] = "";
		snprintf(store[k], sizeof store[k], "run-shell -b \"carbonian-tray %s %u %d #{client_name} #{pane_id}\"",
			submenu ? "submenu" : "item", n, id);
		argv[a++] = store[k++];
	}
	sd_bus_message_unref(reply);
	argv[a] = NULL;
	run(argv);
	return sd_bus_reply_method_return(m, "");
}

static int method_item(sd_bus_message *m, void *data, sd_bus_error *err) {
	uint32_t n;
	int32_t id;
	int r = sd_bus_message_read(m, "ui", &n, &id);
	if (r < 0) return r;
	if (n < (uint32_t)nitems && items[n].menu[0]) {
		sd_bus_call_method_async(bus, NULL, items[n].service, items[n].menu, "com.canonical.dbusmenu", "Event",
			NULL, NULL, "isvu", id, "clicked", "i", 0, 0);
	}
	return sd_bus_reply_method_return(m, "");
}

static const sd_bus_vtable watcher_vtable[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_METHOD("RegisterStatusNotifierItem", "s", "", method_register_item, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("RegisterStatusNotifierHost", "s", "", method_register_host, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_PROPERTY("RegisteredStatusNotifierItems", "as", prop_items, 0, 0),
	SD_BUS_PROPERTY("IsStatusNotifierHostRegistered", "b", prop_true, 0, 0),
	SD_BUS_PROPERTY("ProtocolVersion", "i", prop_version, 0, 0),
	SD_BUS_SIGNAL("StatusNotifierItemRegistered", "s", 0),
	SD_BUS_SIGNAL("StatusNotifierItemUnregistered", "s", 0),
	SD_BUS_SIGNAL("StatusNotifierHostRegistered", "", 0),
	SD_BUS_VTABLE_END,
};

static const sd_bus_vtable tray_vtable[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_METHOD("Activate", "u", "", method_activate, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("Menu", "uiss", "", method_menu, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("Item", "ui", "", method_item, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_VTABLE_END,
};

static int daemon_main(void) {
	int r = sd_bus_open_user(&bus);
	if (r < 0) {
		fprintf(stderr, "carbonian-tray: no session bus: %s\n", strerror(-r));
		return 1;
	}
	if ((r = sd_bus_add_object_vtable(bus, NULL, WATCHER_PATH, WATCHER, watcher_vtable, NULL)) < 0 ||
			(r = sd_bus_add_object_vtable(bus, NULL, WATCHER_PATH, TRAY, tray_vtable, NULL)) < 0) {
		fprintf(stderr, "carbonian-tray: %s\n", strerror(-r));
		return 1;
	}
	if ((r = sd_bus_request_name(bus, WATCHER, 0)) < 0) {
		fprintf(stderr, "carbonian-tray: %s is taken (another tray?): %s\n", WATCHER, strerror(-r));
		return 1;
	}
	char host[64];
	snprintf(host, sizeof host, "org.kde.StatusNotifierHost-%d", (int)getpid());
	sd_bus_request_name(bus, host, 0);
	sd_bus_match_signal(bus, NULL, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
		"NameOwnerChanged", on_name_owner, NULL);
	sd_bus_emit_signal(bus, WATCHER_PATH, WATCHER, "StatusNotifierHostRegistered", "");
	render();   // empty until the first app registers
	sd_bus_set_method_call_timeout(bus, 2000000);   // an app that does not answer never stalls the tray
	for (;;) {
		r = sd_bus_process(bus, NULL);
		if (r < 0) break;
		if (r > 0) continue;
		bool changed = false;   // idle: read the items registered since
		for (int i = 0; i < nitems; i++) {
			if (!items[i].fresh) {
				items[i].fresh = true;
				item_refresh(&items[i]);
				changed = true;
			}
		}
		if (changed) {
			render();
			continue;
		}
		if (sd_bus_wait(bus, UINT64_MAX) < 0) break;
	}
	return 0;
}

static int client_call(const char *method, const char *sig, uint32_t n, int32_t id, const char *client,
		const char *pane) {
	sd_bus *b = NULL;
	if (sd_bus_open_user(&b) < 0) return 1;
	sd_bus_error err = SD_BUS_ERROR_NULL;
	int r;
	if (strcmp(sig, "u") == 0) r = sd_bus_call_method(b, WATCHER, WATCHER_PATH, TRAY, method, &err, NULL, "u", n);
	else if (strcmp(sig, "ui") == 0) r = sd_bus_call_method(b, WATCHER, WATCHER_PATH, TRAY, method, &err, NULL, "ui", n, id);
	else r = sd_bus_call_method(b, WATCHER, WATCHER_PATH, TRAY, method, &err, NULL, "uiss", n, id, client, pane);
	if (r < 0) fprintf(stderr, "carbonian-tray: %s\n", err.message ? err.message : strerror(-r));
	sd_bus_error_free(&err);
	sd_bus_unref(b);
	return r < 0;
}

int main(int argc, char **argv) {
	if (argc == 1 || (argc == 2 && strcmp(argv[1], "daemon") == 0)) return daemon_main();
	uint32_t n = argc > 2 ? (uint32_t)strtoul(argv[2], NULL, 10) : 0;
	if (strcmp(argv[1], "activate") == 0 && argc == 3) return client_call("Activate", "u", n, 0, NULL, NULL);
	// tmux draws a menu over a pane: the client and its pane come from the click (tmux.conf)
	if (strcmp(argv[1], "menu") == 0 && argc == 5) return client_call("Menu", "uiss", n, 0, argv[3], argv[4]);
	if (strcmp(argv[1], "submenu") == 0 && argc == 6)
		return client_call("Menu", "uiss", n, atoi(argv[3]), argv[4], argv[5]);
	if (strcmp(argv[1], "item") == 0 && argc >= 4) return client_call("Item", "ui", n, atoi(argv[3]), NULL, NULL);
	fprintf(stderr, "usage: carbonian-tray [daemon] | activate N | menu N CLIENT PANE | item N ID\n");
	return 2;
}
