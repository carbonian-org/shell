// Input methods (fcitx5, IBus): text-input-v3 for the apps, input-method-v2 for the input method
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct wl_display;
struct wlr_seat;
struct wlr_scene_tree;
struct wlr_surface;
struct wlr_keyboard;
struct ime;

// popups: the tree candidate lists go into (over everything)
struct ime *ime_create(struct wl_display *display, struct wlr_seat *seat, struct wlr_scene_tree *popups);
// the keyboard went to another surface (NULL: none)
void ime_focus(struct ime *ime, struct wlr_surface *focus);
// a key or the modifiers while the input method holds the keyboard: true when it took them
bool ime_key(struct ime *ime, struct wlr_keyboard *kb, uint32_t time_msec, uint32_t keycode, uint32_t state);
bool ime_modifiers(struct ime *ime, struct wlr_keyboard *kb);
// before the display goes: its listeners on the managers come off (wlroots checks)
void ime_finish(struct ime *ime);
