// carbonian-ctl: a word to carbonian-shell through its control socket ($XDG_RUNTIME_DIR/carbonian-shell.sock),
// its answer printed. One line out, one line back: "ok ..." or "error: ...".
//   carbonian-ctl widgets|drawer|quick|launcher|hotspot|monitor [open|close]   (alone: open it, or close it if open)
//   carbonian-ctl widgets|drawer|quick|launcher|hotspot|monitor reload          (its programs start again: tmux respawn-pane of its panes)
//   carbonian-ctl overview [open|close]
//   carbonian-ctl palette        read the palette again (carbonian-palette does it)
//   carbonian-ctl state          what is open
//   carbonian-ctl watch          the state line now, then again at each change (until killed or the shell goes)
//   carbonian-ctl describe       every verb as JSON (ctl-verbs.h; no shell needed): what carbonian-mcp is made from
// CARBONIAN_SHELL_SOCK names another socket (the login screen's, for one).
#define _GNU_SOURCE   // realpath, PATH_MAX
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "ctl-verbs.h"

static void json_string(const char *s) {
	putchar('"');
	for (; *s; s++) {
		unsigned char c = (unsigned char)*s;
		if (c == '"' || c == '\\') printf("\\%c", c);
		else if (c == '\t') fputs("\\t", stdout);
		else if (c < 0x20) printf("\\u%04x", c);
		else putchar(c);
	}
	putchar('"');
}

// {"verbs":[{"verb":..,"args":..,"help":..,"tier":..,"bare":..,"internal":false},...]}
static int describe(void) {
	fputs("{\"verbs\":[", stdout);
	for (size_t i = 0; i < sizeof ctl_verbs / sizeof ctl_verbs[0]; i++) {
		const struct ctl_verb *v = &ctl_verbs[i];
		fputs(i ? ",\n{\"verb\":" : "\n{\"verb\":", stdout);
		json_string(v->verb);
		fputs(",\"args\":", stdout);
		json_string(v->args);
		fputs(",\"help\":", stdout);
		json_string(v->help);
		fputs(",\"tier\":", stdout);
		json_string(v->tier);
		fputs(",\"bare\":", stdout);
		json_string(v->bare);
		printf(",\"internal\":%s}", v->internal ? "true" : "false");
	}
	fputs("\n]}\n", stdout);
	return 0;
}

int main(int argc, char **argv) {
	if (argc == 2 && strcmp(argv[1], "describe") == 0) return describe();
	if (argc < 2) {
		fprintf(stderr, "usage: carbonian-ctl widgets|drawer|quick|launcher|hotspot|monitor|overview [open|close] | widgets|drawer|quick|launcher|hotspot|monitor reload | palette | display [extend|mirror|internal|external|next|primary NAME] | hints [on|off] | touchpad [on|off|toggle] | filter [off|grayscale|eink|sepia|invert|next] | style [off|scanlines|soft|crt|aperture|phosphor|next] | rules [reload] | state | watch | describe (carbonian-ctl describe: every verb)\n");
		return 2;
	}
	struct sockaddr_un addr = {.sun_family = AF_UNIX};
	const char *path = getenv("CARBONIAN_SHELL_SOCK"), *rt = getenv("XDG_RUNTIME_DIR");
	if (path != NULL) {
		snprintf(addr.sun_path, sizeof addr.sun_path, "%s", path);
	} else if (rt != NULL) {
		snprintf(addr.sun_path, sizeof addr.sun_path, "%s/carbonian-shell.sock", rt);
	} else {
		fprintf(stderr, "carbonian-ctl: no XDG_RUNTIME_DIR, no CARBONIAN_SHELL_SOCK\n");
		return 2;
	}
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0 || connect(fd, (struct sockaddr *)&addr, sizeof addr) < 0) {
		fprintf(stderr, "carbonian-ctl: no carbonian-shell at %s\n", addr.sun_path);
		return 3;
	}
	char line[2048] = "";
	// vr home play [MODE] FILE, view [--real] FILE: the file as an absolute path (the shell is not in this directory)
	bool play = argc >= 4 && strcmp(argv[1], "vr") == 0 && strcmp(argv[2], "home") == 0 &&
		(strcmp(argv[3], "play") == 0 || strcmp(argv[3], "view") == 0);
	char abs[PATH_MAX];
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (play && i == argc - 1 && realpath(a, abs) != NULL) a = abs;
		if (strlen(line) + strlen(a) + 2 >= sizeof line) break;
		if (i > 1) strcat(line, " ");
		strcat(line, a);
	}
	strcat(line, "\n");
	if (write(fd, line, strlen(line)) < 0) return 3;
	if (strcmp(line, "watch\n") == 0) {   // the state line now and at each change, line by line, until the shell goes
		char chunk[512];
		ssize_t got;
		bool any = false;
		while ((got = read(fd, chunk, sizeof chunk)) > 0) {
			fwrite(chunk, 1, (size_t)got, stdout);
			fflush(stdout);
			any = true;
		}
		close(fd);
		return any ? 0 : 3;
	}
	char reply[4096];
	size_t n = 0;
	ssize_t r;
	while (n < sizeof reply - 1 && (r = read(fd, reply + n, sizeof reply - 1 - n)) > 0) n += (size_t)r;
	reply[n] = 0;
	close(fd);
	fputs(reply, strncmp(reply, "ok", 2) == 0 ? stdout : stderr);
	return strncmp(reply, "ok", 2) == 0 ? 0 : 1;
}
