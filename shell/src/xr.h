// The shell in VR (xr.c): carbonian-ctl vr home on|off|recenter|scale; the VR itself is carbonian-vr-home.
#pragma once
#include <stdbool.h>

#include <sys/types.h>

struct shell;
struct toplevel;

bool xr_home_set(struct shell *shell, bool on);   // false: it could not start
bool xr_home_active(void);
void xr_home_recenter(void);                       // the panel back in front of the head
void xr_home_scale(float width_m);                 // the panel's width
void xr_palette_changed(void);                     // the floor in the new colours
void xr_finish(void);                              // at exit
int xr_claim(struct shell *shell, pid_t pid);      // a new window: its VR panel (a VR terminal or what it started), 0: none
void xr_panel_mapped(struct toplevel *toplevel);   // it shows in VR (and has the keyboard)
void xr_panel_gone(struct toplevel *toplevel);     // it went
bool xr_shows(struct toplevel *toplevel);          // the home shows it now (then it is not suspended)
