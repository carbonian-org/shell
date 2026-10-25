// The system bell (bell.c): the listener main() hooks to xdg-system-bell's ring signal. The module owns
// shell->bell and shell->bell_timer (see the top of bell.c).
#pragma once

#include <wayland-server-core.h>

void bell_ring(struct wl_listener *listener, void *data);
