// Touchpad gestures (gestures.c): the libinput gesture listeners main() hooks up, the timer that
// brings a dragged space back, and the peek card that other code must be able to put away. The
// swipe_* state itself lives in struct shell; see the top of gestures.c for the owners.
#pragma once

#include <wayland-server-core.h>

struct shell;

void swipe_peek_hide(struct shell *shell);
int swipe_back_tick(void *data);
void handle_swipe_begin(struct wl_listener *listener, void *data);
void handle_swipe_update(struct wl_listener *listener, void *data);
void handle_swipe_end(struct wl_listener *listener, void *data);
void handle_pinch_begin(struct wl_listener *listener, void *data);
void handle_pinch_update(struct wl_listener *listener, void *data);
void handle_pinch_end(struct wl_listener *listener, void *data);
void handle_hold_begin(struct wl_listener *listener, void *data);
void handle_hold_end(struct wl_listener *listener, void *data);
