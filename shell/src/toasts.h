// Toasts and do-not-disturb (toasts.c). The module owns the toast cards (struct toast and its
// canvas) and shell->toast_timer; see the comment at the top of toasts.c. The functions below are
// all the rest of the shell calls.
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct shell;

void toasts_load(struct shell *shell);    // ~/.config/carbonian/toasts: top|bottom, pile|queue
void toasts_save(struct shell *shell);
void dnd_load(struct shell *shell);       // ~/.config/carbonian/dnd: on|off
void dnd_save(struct shell *shell);
void dnd_tell(struct shell *shell);       // tmux's @carbonian-dnd, for the bell by the date
// a new notification (the control socket's "toast" line, or the shell itself); may drop it (lock,
// drawer open, do not disturb, a full screen guest)
void toast_add(struct shell *shell, uint32_t id, int urgency, const char *app, const char *summary, const char *body);
// a click at (x, y) in layout coordinates: on a card it opens the drawer, clears the toasts, true
bool toast_click(struct shell *shell, double x, double y);
void toasts_fini(struct shell *shell);    // teardown: the timer off, the cards freed
void toasts_dnd_set(struct shell *shell, bool on);   // "dnd on|off": saves, tells tmux, clears the cards
bool toasts_style(struct shell *shell, const char *arg);   // "toasts top|bottom|pile|queue|next"; false if unknown
