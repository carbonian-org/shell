// The curtain at shutdown: see shutdown.h.
#define _DEFAULT_SOURCE
#include "shutdown.h"

#include <fcntl.h>
#include <stdlib.h>
#include <systemd/sd-bus.h>
#include <time.h>
#include <unistd.h>
#include <wlr/util/log.h>

#include "palette.h"

#define CURTAIN_MS 450

struct shutdown_watch {
	struct wl_event_loop *loop;
	struct wlr_scene_tree *scene;
	sd_bus *bus;
	struct wl_event_source *bus_source, *timer;
	int inhibit_fd;          // logind waits for us while we hold it (a "delay" lock)
	struct wlr_scene_rect *curtain;
	long start;
};

static long now_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static void take_inhibitor(struct shutdown_watch *w) {
	sd_bus_message *reply = NULL;
	sd_bus_error error = SD_BUS_ERROR_NULL;
	int fd;
	if (sd_bus_call_method(w->bus, "org.freedesktop.login1", "/org/freedesktop/login1",
			"org.freedesktop.login1.Manager", "Inhibit", &error, &reply, "ssss",
			"shutdown", "carbonian-shell", "the screen fades out", "delay") < 0 ||
			sd_bus_message_read(reply, "h", &fd) < 0) {
		wlr_log(WLR_ERROR, "no shutdown inhibitor: %s", error.message ? error.message : "?");
	} else {
		w->inhibit_fd = fcntl(fd, F_DUPFD_CLOEXEC, 3);   // the message owns fd
	}
	sd_bus_error_free(&error);
	sd_bus_message_unref(reply);
}

static void release_inhibitor(struct shutdown_watch *w) {
	if (w->inhibit_fd >= 0) {
		close(w->inhibit_fd);
		w->inhibit_fd = -1;
	}
}

static int curtain_step(void *data) {
	struct shutdown_watch *w = data;
	float t = (float)(now_ms() - w->start) / CURTAIN_MS;
	if (t > 1) t = 1;
	float bg[4];
	palette_rgba(PAL_BG, bg);
	float a = t * t * (3 - 2 * t);   // premultiplied, as the scene wants it
	wlr_scene_rect_set_color(w->curtain, (float[4]){bg[0] * a, bg[1] * a, bg[2] * a, a});
	if (t < 1) {
		wl_event_source_timer_update(w->timer, 16);
	} else {
		release_inhibitor(w);   // done: the shutdown may go on; we stay on the background
	}
	return 0;
}

static int on_prepare(sd_bus_message *m, void *data, sd_bus_error *error) {
	struct shutdown_watch *w = data;
	int start = 0;
	if (sd_bus_message_read(m, "b", &start) < 0 || !start || w->curtain != NULL) return 0;
	w->curtain = wlr_scene_rect_create(w->scene, 1 << 14, 1 << 14, (float[4]){0, 0, 0, 0});
	wlr_scene_node_raise_to_top(&w->curtain->node);
	w->start = now_ms();
	w->timer = wl_event_loop_add_timer(w->loop, curtain_step, w);
	wl_event_source_timer_update(w->timer, 1);
	return 0;
}

static int on_bus(int fd, uint32_t mask, void *data) {
	struct shutdown_watch *w = data;
	while (sd_bus_process(w->bus, NULL) > 0) {}
	return 0;
}

struct shutdown_watch *shutdown_watch_create(struct wl_event_loop *loop, struct wlr_scene_tree *scene) {
	struct shutdown_watch *w = calloc(1, sizeof(*w));
	w->loop = loop;
	w->scene = scene;
	w->inhibit_fd = -1;
	if (sd_bus_open_system(&w->bus) < 0) {
		wlr_log(WLR_ERROR, "no system bus: no shutdown fade");
		free(w);
		return NULL;
	}
	sd_bus_match_signal(w->bus, NULL, "org.freedesktop.login1", "/org/freedesktop/login1",
		"org.freedesktop.login1.Manager", "PrepareForShutdown", on_prepare, w);
	take_inhibitor(w);
	w->bus_source = wl_event_loop_add_fd(loop, sd_bus_get_fd(w->bus), WL_EVENT_READABLE, on_bus, w);
	while (sd_bus_process(w->bus, NULL) > 0) {}
	return w;
}

void shutdown_watch_destroy(struct shutdown_watch *w) {
	if (w == NULL) return;
	release_inhibitor(w);
	if (w->timer) wl_event_source_remove(w->timer);
	if (w->bus_source) wl_event_source_remove(w->bus_source);
	sd_bus_flush_close_unref(w->bus);
	free(w);
}
