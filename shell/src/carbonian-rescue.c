// carbonian-rescue: a way out when the graphical session hangs (a GPU or driver that stops
// answering takes the compositor with it, and with it Ctrl+Alt+F1..F12).
//
// Runs as root, apart from the compositor, reading every keyboard straight from evdev (without
// grabbing it). Ctrl+Alt+Backspace held for a second, or pressed twice, stops the compositor (carbonian-shell: first
// asked, then killed), never the session's programs (tmux and everything in it carry on), and
// switches to tty2, a text console, with a line there saying what happened. On tty1 the session
// carries on in text (carbonian-session falls back to tmux on the console); logging out and in
// again there brings the graphics back once things are fixed.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/vt.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define MAX_DEVS 32
#define HOLD_MS 1000
#define TWICE_MS 1500
#define RESCUE_VT 2

struct dev {
	int fd;
	char name[64];          // event3...
	bool ctrl, alt;         // held on this keyboard
	long armed;             // Backspace went down with Ctrl+Alt at (ms; 0: not)
	long tapped;            // ...and the last time it did (twice in a row also counts)
};

static bool rescue_now;

static struct dev devs[MAX_DEVS];
static int ndevs;

static long now_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static bool test_bit(const unsigned long *bits, int bit) {
	return bits[bit / (8 * sizeof(long))] & (1UL << (bit % (8 * sizeof(long))));
}

// a keyboard: it has the keys of the combination
static void open_dev(const char *name) {
	if (ndevs == MAX_DEVS || strncmp(name, "event", 5) != 0) return;
	for (int i = 0; i < ndevs; i++) {
		if (strcmp(devs[i].name, name) == 0) return;
	}
	char path[96];
	snprintf(path, sizeof path, "/dev/input/%.60s", name);
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) return;
	unsigned long keys[KEY_MAX / (8 * sizeof(long)) + 1] = {0};
	if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys) < 0 || !test_bit(keys, KEY_BACKSPACE) ||
			!test_bit(keys, KEY_LEFTCTRL) || !test_bit(keys, KEY_LEFTALT)) {
		close(fd);
		return;
	}
	devs[ndevs] = (struct dev){.fd = fd};
	snprintf(devs[ndevs].name, sizeof devs[ndevs].name, "%.60s", name);
	ndevs++;
}

static void close_dev(int i) {
	close(devs[i].fd);
	devs[i] = devs[--ndevs];
}

static void scan(void) {
	DIR *d = opendir("/dev/input");
	if (d == NULL) return;
	struct dirent *e;
	while ((e = readdir(d)) != NULL) open_dev(e->d_name);
	closedir(d);
}

// every carbonian-shell: asked to stop, killed if it does not (one stuck in the GPU)
static int signal_shells(int sig) {
	int n = 0;
	DIR *d = opendir("/proc");
	if (d == NULL) return 0;
	struct dirent *e;
	while ((e = readdir(d)) != NULL) {
		char path[300], comm[32] = "";
		pid_t pid = (pid_t)atoi(e->d_name);
		if (pid <= 1) continue;
		snprintf(path, sizeof path, "/proc/%d/comm", (int)pid);
		FILE *f = fopen(path, "r");
		if (f == NULL) continue;
		if (fgets(comm, sizeof comm, f)) comm[strcspn(comm, "\n")] = 0;
		fclose(f);
		if (strcmp(comm, "carbonian-shell") == 0 && kill(pid, sig) == 0) n++;
	}
	closedir(d);
	return n;
}

static void rescue(void) {
	fprintf(stderr, "carbonian-rescue: Ctrl+Alt+Backspace: stopping the compositor\n");
	// first the when: carbonian-session sees its compositor stopped by a rescue, not a logout, and
	// carries on in text instead of ending the session
	FILE *at = fopen("/run/carbonian-rescue/at", "w");
	if (at != NULL) {
		fprintf(at, "%ld\n", (long)time(NULL));
		fclose(at);
	}
	int n = signal_shells(SIGTERM);
	for (int i = 0; i < 30 && n > 0; i++) {   // up to 1.5 s to go on its own
		usleep(50000);
		n = signal_shells(0);
	}
	if (n > 0) {
		fprintf(stderr, "carbonian-rescue: it did not stop: killed\n");
		signal_shells(SIGKILL);
		usleep(300000);
	}
	// a line on the text console, then that console
	int tty = open("/dev/tty2", O_WRONLY | O_NOCTTY | O_CLOEXEC);
	if (tty >= 0) {
		const char *msg = "\r\n\033[1;35m»\033[0m \033[97mcarbonian-rescue:\033[0m the graphical session was stopped "
			"(Ctrl+Alt+Backspace).\r\n  Your tmux session is still running: log in here and \033[1mtmux attach\033[0m,"
			" or Ctrl+Alt+F1 for it in text.\r\n\r\n";
		if (write(tty, msg, strlen(msg)) < 0) {}
		close(tty);
	}
	int console = open("/dev/tty0", O_RDWR | O_NOCTTY | O_CLOEXEC);
	if (console >= 0) {
		if (ioctl(console, VT_ACTIVATE, RESCUE_VT) < 0) fprintf(stderr, "carbonian-rescue: VT_ACTIVATE: %s\n", strerror(errno));
		close(console);
	}
}

static void handle(struct dev *d, const struct input_event *ev) {
	if (ev->type != EV_KEY) return;
	switch (ev->code) {
	case KEY_LEFTCTRL: case KEY_RIGHTCTRL: d->ctrl = ev->value != 0; break;
	case KEY_LEFTALT: case KEY_RIGHTALT: d->alt = ev->value != 0; break;
	case KEY_BACKSPACE:
		if (ev->value == 1 && d->ctrl && d->alt) {
			long t = now_ms();
			if (d->tapped && t - d->tapped <= TWICE_MS) {   // twice in a row (a VM's host key taps it)
				d->tapped = 0;
				d->armed = 0;
				rescue_now = true;
				return;
			}
			d->tapped = t;
			d->armed = t;
		} else if (ev->value == 0) {
			d->armed = 0;
		}
		return;
	default: return;
	}
	if (!d->ctrl || !d->alt) d->armed = 0;   // let go of a modifier: no rescue
}

int main(void) {
	int ino = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (ino >= 0) inotify_add_watch(ino, "/dev/input", IN_CREATE | IN_ATTRIB);
	scan();
	fprintf(stderr, "carbonian-rescue: watching %d keyboard(s); Ctrl+Alt+Backspace held %d ms stops the graphical session\n",
		ndevs, HOLD_MS);
	for (;;) {
		struct pollfd fds[MAX_DEVS + 1];
		int n = 0;
		for (int i = 0; i < ndevs; i++) fds[n++] = (struct pollfd){devs[i].fd, POLLIN, 0};
		fds[n] = (struct pollfd){ino, POLLIN, 0};
		bool armed = false;
		for (int i = 0; i < ndevs; i++) armed |= devs[i].armed != 0;
		if (poll(fds, (nfds_t)n + (ino >= 0), armed ? 50 : -1) < 0 && errno != EINTR) return 1;
		for (int i = n - 1; i >= 0; i--) {
			if (fds[i].revents & (POLLERR | POLLHUP | POLLNVAL)) {   // unplugged
				close_dev(i);
				continue;
			}
			if (!(fds[i].revents & POLLIN)) continue;
			struct input_event ev[64];
			ssize_t r;
			while ((r = read(devs[i].fd, ev, sizeof ev)) > 0) {
				for (size_t k = 0; k < (size_t)r / sizeof ev[0]; k++) handle(&devs[i], &ev[k]);
			}
		}
		if (ino >= 0 && (fds[n].revents & POLLIN)) {   // plugged in
			char buf[4096];
			while (read(ino, buf, sizeof buf) > 0) {}
			usleep(200000);   // udev sets the permissions first
			scan();
		}
		long t = now_ms();
		for (int i = 0; i < ndevs; i++) {
			if (devs[i].armed && t - devs[i].armed >= HOLD_MS) {
				devs[i].armed = 0;
				rescue_now = true;
			}
		}
		if (rescue_now) {
			rescue_now = false;
			rescue();
		}
	}
}
