// The space slide (slide.c): the animation between tmux windows. See the top of slide.c for the owners.
#pragma once

#include <wayland-server-core.h>

struct shell;
struct toplevel;
struct dock_state;

void slide_follow(struct shell *shell, const struct dock_state *st);   // tmux switched windows: follow it
void slide_guest_commit(struct toplevel *top);                          // a guest drew itself at the new size
int slide_tick(void *data);                                             // the slide's timer
void slide_begin(void *data);                                           // deferred start, once the new space is known
