// The screen's look (style.c): night light, colour filter, styles/CRT/curve, the user's post
// shaders, and the pointer's place on a curved picture. The module owns shell->night_timer,
// filter_timer and post_timer and the fields night_*, filter_*, crt*, post_*, curve_*; the
// comment at the top of style.c lists the owners. Below is all the rest of the shell calls.
#pragma once

#include <stddef.h>

struct shell;

void night_load(struct shell *shell);     // ~/.config/carbonian/night, at start
void night_kick(struct shell *shell);     // look at the clock now (and keep looking)
void night_reapply(struct shell *shell);  // a screen turned on again: warm again at once
void filter_init(struct shell *shell);    // find the wlroots patch (dlsym), then the saved filter and style

// where the pointer acts: the cursor's place, or on a curved screen what the picture shows there
double ptr_x(struct shell *shell);
double ptr_y(struct shell *shell);

// the verbs of the control socket: the reply (a constant string or `out`)
const char *style_ctl_night(struct shell *shell, const char *arg, const char *arg2, char *out, size_t n);
const char *style_ctl_filter(struct shell *shell, const char *arg, char *out, size_t n);
const char *style_ctl_style(struct shell *shell, const char *arg, char *out, size_t n);
