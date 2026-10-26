// Continuity (continuity.c): the keyboard and mouse of one Carbonian machine drive another one beside it, over the local network.
// PROOF OF CONCEPT: no encryption and no pairing yet (see the top of continuity.c). Off until `carbonian-ctl continuity on`.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct shell;
struct keyboard;
struct wlr_keyboard_key_event;
struct wlr_pointer_button_event;
struct wlr_pointer_axis_event;

void continuity_finish(struct shell *shell);     // main(): before the teardown (closes the sockets, removes the sources)
const char *continuity_ctl(struct shell *shell, const char *arg, char *out, size_t n);   // on | off | status | reload
// The hooks of the input path; each returns true when the event was taken (sent to the other machine, or the pointer is leaving).
bool continuity_motion(struct shell *shell, double dx, double dy);
bool continuity_button(struct shell *shell, const struct wlr_pointer_button_event *ev);
bool continuity_axis(struct shell *shell, const struct wlr_pointer_axis_event *ev);
bool continuity_key(struct shell *shell, struct keyboard *kb, const struct wlr_keyboard_key_event *ev);
