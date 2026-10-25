// Pens (pens.c): the listeners main() hooks to the tablet signals of the cursor. The module owns
// nothing of its own (see the top of pens.c).
#pragma once

#include <wayland-server-core.h>

void tool_axis(struct wl_listener *listener, void *data);
void tool_proximity(struct wl_listener *listener, void *data);
void tool_tip(struct wl_listener *listener, void *data);
void tool_button(struct wl_listener *listener, void *data);
