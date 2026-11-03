// Virtual screens (screens.c): outputs of a headless backend, made and removed with
// `carbonian-ctl screen`, placed in the layout beside the real ones. A phone or a tablet shows one
// (carbonian-screen, docs/screen.md); nothing here knows about an application.
#pragma once

#include <stdbool.h>
#include <stddef.h>

struct shell;
struct output;
struct wlr_output;

// carbonian-ctl screen add|remove|list ...: `arg` is the first word after the verb, `save` the
// strtok_r state of the rest of the line
const char *vscreen_ctl(struct shell *shell, const char *arg, char **save, char *out, size_t n);
// handle_new_output, before anything else: is this output one of ours (made by vscreen_add)? If so it
// is named, and the scale screens.conf gives it is put in *scale
bool vscreen_claim(struct shell *shell, struct wlr_output *o, float *scale);
// screens_apply: where a virtual screen goes. *x, *y come in as the right edge of what is placed so
// far, and go out as screens.conf's "right-of" (or the command's) says, when that screen is placed
void vscreen_place(struct shell *shell, struct output *out, int *x, int *y);
// main(), on the way out: the virtual screens and their listeners go before the backend does
void vscreen_finish(struct shell *shell);
// screens_apply: a screen the user has placed (positions file); true and *x, *y when it has a place
bool layout_position(struct shell *shell, struct output *out, int *x, int *y);
// carbonian-ctl display layout | place NAME X Y | place NAME auto
const char *layout_ctl(struct shell *shell, const char *verb, char **save, char *out, size_t n);
