// Screen capture (capture.c): the Print key's area picker, the screencopy poll and the
// ext-image-copy-capture listener. See the top of capture.c for the owners.
#pragma once

#include <wayland-server-core.h>
#include <wlr/util/box.h>

struct shell;
struct output;

void shot_begin(struct shell *shell);                        // the Print key: dim the screen and let the pointer drag an area
void shot_end(struct shell *shell, const struct wlr_box *box);   // the pointer let go (NULL: cancelled)
void shot_place(struct shell *shell);                        // the dimmed picture and its frame follow the pointer
void shot_screen_at(struct shell *shell, struct output *o);  // a click: the whole screen it is on
int share_poll(void *data);                                  // the timer that watches who is capturing the screen
void share_kick(struct shell *shell);                        // someone asked for the screen: the timer watches again
void new_capture(struct wl_listener *listener, void *data);  // ext-image-copy-capture: a session was opened
