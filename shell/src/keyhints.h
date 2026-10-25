// The Super key hints (keyhints.c). The module owns shell->hints and shell->hints_timer; see the
// top of keyhints.c.
#pragma once

#include <stdbool.h>
#include <xkbcommon/xkbcommon.h>

struct shell;

void hints_load(struct shell *shell);   // ~/.config/carbonian/key-hints: on (default) or off
void hints_save(struct shell *shell);
void hints_hide(struct shell *shell);   // put the card away (and disarm)
// every key press and release: Super alone arms the hints; any other key, or Super let go, hides them
void keyhints_key(struct shell *shell, const xkb_keysym_t *syms, int nsyms, bool pressed);
