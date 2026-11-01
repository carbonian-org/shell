// The shell in VR (xr.c): carbonian-ctl vr home on|off|recenter|scale; the VR itself is carbonian-vr-home.
#pragma once
#include <stdbool.h>

struct shell;

bool xr_home_set(struct shell *shell, bool on);   // false: it could not start
bool xr_home_active(void);
void xr_home_recenter(void);                       // the panel back in front of the head
void xr_home_scale(float width_m);                 // the panel's width
void xr_palette_changed(void);                     // the floor in the new colours
void xr_finish(void);                              // at exit
