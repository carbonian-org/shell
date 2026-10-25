// The session lock (lock.c): the ext-session-lock manager's listener main() hooks up. See the top of
// lock.c for the owners.
#pragma once

#include <wayland-server-core.h>

void new_lock(struct wl_listener *listener, void *data);
