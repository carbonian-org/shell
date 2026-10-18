// The curtain at shutdown and reboot. logind takes the display away from every session as
// soon as a shutdown starts, before any signal arrives, so the shell holds a "delay"
// inhibitor and listens for PrepareForShutdown: then a curtain in the background colour
// rises over everything (the login screen, the terminal, guests) and only after it the
// inhibitor is let go. The console that comes back has that colour, and the shutdown
// animation plays on it.
#pragma once
#include <wayland-server-core.h>
#include <wlr/types/wlr_scene.h>

struct shutdown_watch;

// NULL without a system bus (then there is simply no fade)
struct shutdown_watch *shutdown_watch_create(struct wl_event_loop *loop, struct wlr_scene_tree *scene);
void shutdown_watch_destroy(struct shutdown_watch *w);
