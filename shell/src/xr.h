// The shell in VR (xr.c): carbonian-ctl vr home on|off|recenter|scale; the VR itself is carbonian-vr-home.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include <sys/types.h>

struct shell;
struct toplevel;

bool xr_home_set(struct shell *shell, bool on);   // false: it could not start
bool xr_home_active(void);
void xr_home_recenter(void);                       // the panel back in front of the head
void xr_home_scale(float width_m);
bool xr_home_play(const char *path, int mode);     // a video in the home (mode: 0 auto, flat, panel, 360, 360tb, 180, 180mono)
void xr_home_stop(void);
bool xr_home_view(const char *path, bool real);   // a 3D file in the home (real: at its size, metres)
void xr_home_pin(bool on);
void xr_home_reload(void);
void xr_home_floor(void);
bool xr_home_animate(const char *words);           // the last model touched animated: spin 30deg/s, bob 5cm 4s, pulse 10% 2s, stop                          // the floor measured: where the lower controller lies (on the floor)                         // vr-home.conf read again (it also is when it changes)
// exclusive (the screens say "look in the headset", all input the home's) or hybrid (the screens live, the mouse
// in VR or here, Super+Esc); mode: 0 hybrid, 1 exclusive, 2 auto (exclusive while the headset is worn)
void xr_home_mode(struct shell *shell, int mode);
void xr_home_mouse(struct shell *shell, int on);   // hybrid: the mouse in VR (1), here (0), the other (-1)
void xr_home_escape(struct shell *shell);         // Super+Esc
const char *xr_home_mode_name(void);                         // the last model touched pinned (a decoration) or loose
bool xr_mouse_axis(struct shell *shell, double delta);   // the wheel, while a video fills the headset                 // the panel's width
void xr_palette_changed(void);                     // the floor in the new colours
void xr_finish(void);                              // at exit
int xr_claim(struct shell *shell, pid_t pid, const char *app_id, int parent);
bool xr_home_open(const char *cmd);              // carbonian-ctl vr home open CMD: its window in VR      // a new window: its VR panel (a VR terminal or what it started), 0: none
void xr_panel_mapped(struct toplevel *toplevel);   // it shows in VR (and has the keyboard)
void xr_panel_gone(struct toplevel *toplevel);     // it went
bool xr_shows(struct toplevel *toplevel);          // the home shows it now (then it is not suspended)
bool xr_mouse_in_vr(void);                                 // the mouse is the home's pointer: the desktop's is hidden meanwhile
bool xr_mouse_motion(struct shell *shell, double dx, double dy);   // the mouse in VR: true when taken
bool xr_mouse_button(struct shell *shell, uint32_t time_msec, uint32_t code, bool pressed);
