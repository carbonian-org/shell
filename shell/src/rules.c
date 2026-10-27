// Window rules: rules.conf, read into shell->rules and matched against a new window. Moved
// verbatim out of carbonian-shell.c.
//
// Owners (architecture.md S1 to S3): the module owns no resource. The rules live in the array
// inside struct shell (a fixed size, nothing allocated); rules_load only fills it. It creates no
// timer, buffer or wl_listener, so there is no teardown and nothing for wlroots to assert.
#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <fnmatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/types/wlr_xdg_shell.h>

#include "dock.h"
#include "rules.h"
#include "shell.h"

// ---- window rules: rules.conf, `rule PATTERN ACTION`, the user's first (~/.config/carbonian), then
// /etc/carbonian; the first rule that matches a new window wins. PATTERN is a glob on the app_id,
// or title:GLOB on the title; ACTION is space (a space of its own), fullscreen, or console (starts
// minimized, in its pane's console) ----

void rules_load(struct shell *shell) {
	shell->nrules = 0;
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	char user[512] = "";
	if (xdg && xdg[0]) snprintf(user, sizeof user, "%s/carbonian/rules.conf", xdg);
	else if (home) snprintf(user, sizeof user, "%s/.config/carbonian/rules.conf", home);
	const char *files[] = {user, "/etc/carbonian/rules.conf"};
	for (int i = 0; i < 2; i++) {
		FILE *f = files[i][0] ? fopen(files[i], "r") : NULL;
		if (f == NULL) continue;
		char line[300];
		while (fgets(line, sizeof line, f) && shell->nrules < MAX_RULES) {
			char key[16], pat[96], act[16];
			if (line[0] == '#' || sscanf(line, "%15s %95s %15s", key, pat, act) != 3 || strcmp(key, "rule") != 0) continue;
			struct window_rule *r = &shell->rules[shell->nrules];
			if (strncmp(pat, "title:", 6) == 0) { r->title = true; snprintf(r->pat, sizeof r->pat, "%s", pat + 6); }
			else { r->title = false; snprintf(r->pat, sizeof r->pat, "%s", pat); }
			if (strcmp(act, "space") == 0) r->action = RULE_SPACE;
			else if (strcmp(act, "fullscreen") == 0) r->action = RULE_FULLSCREEN;
			else if (strcmp(act, "console") == 0) r->action = RULE_CONSOLE;
			else if (strcmp(act, "keys") == 0) r->action = RULE_KEYS;
			else continue;
			shell->nrules++;
		}
		fclose(f);
	}
}

static bool rule_matches(const struct window_rule *r, struct toplevel *toplevel) {
	const char *what = r->title ? toplevel->xdg_toplevel->title : toplevel->xdg_toplevel->app_id;
	if (what == NULL) return false;
	char lw[200], lp[96];   // the match ignores case
	snprintf(lw, sizeof lw, "%s", what);
	snprintf(lp, sizeof lp, "%s", r->pat);
	for (char *c = lw; *c; c++) *c = (char)tolower((unsigned char)*c);
	for (char *c = lp; *c; c++) *c = (char)tolower((unsigned char)*c);
	return fnmatch(lp, lw, 0) == 0;
}

// `rule PATTERN keys`: the app keeps the tmux prefix (Ctrl+B) for itself; Alt+key stays tmux's
bool rules_keep_prefix(struct toplevel *toplevel) {
	struct shell *shell = toplevel->shell;
	for (int i = 0; i < shell->nrules; i++) {
		if (shell->rules[i].action == RULE_KEYS && rule_matches(&shell->rules[i], toplevel)) return true;
	}
	return false;
}

void rules_apply(struct toplevel *toplevel) {
	struct shell *shell = toplevel->shell;
	for (int i = 0; i < shell->nrules; i++) {
		const struct window_rule *r = &shell->rules[i];
		if (r->action == RULE_KEYS || !rule_matches(r, toplevel)) continue;
		switch (r->action) {
		case RULE_SPACE: if (toplevel->docked && toplevel->home_window[0] == 0) dock_toggle_space(toplevel); break;
		case RULE_FULLSCREEN: set_fullscreen(toplevel, true); break;
		case RULE_CONSOLE:   // a docked guest: its pane's console; a popup: hidden
			toplevel->title_ruled = true;   // once per window: a later title that still matches leaves it where the user put it
			set_minimized(toplevel, true);
			break;
		}
		return;
	}
}

// A title often comes after the window is mapped (Chromium's screen-share bar names itself late): a `console` rule on the
// title is looked at again when it changes, once per window, so such a popup starts out of the way too.
void rules_title_changed(struct toplevel *toplevel) {
	struct shell *shell = toplevel->shell;
	if (toplevel->title_ruled || !toplevel->xdg_toplevel->base->surface->mapped) return;
	for (int i = 0; i < shell->nrules; i++) {
		const struct window_rule *r = &shell->rules[i];
		if (!r->title || r->action != RULE_CONSOLE || !rule_matches(r, toplevel)) continue;
		toplevel->title_ruled = true;
		set_minimized(toplevel, true);
		return;
	}
}
