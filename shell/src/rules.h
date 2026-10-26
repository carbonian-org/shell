// Window rules (rules.c): rules.conf into shell->rules, and what a new window gets from them. The
// module owns no resource (see the top of rules.c).
#pragma once

#include <stdbool.h>

struct shell;
struct toplevel;

void rules_load(struct shell *shell);                 // rules.conf again (~/.config/carbonian first, then /etc/carbonian)
bool rules_keep_prefix(struct toplevel *toplevel);    // `rule PATTERN keys`: the app keeps tmux's prefix for itself
void rules_title_changed(struct toplevel *toplevel);   // the title changed after the map: a `console` rule on the title may now match
void rules_apply(struct toplevel *toplevel);          // the first matching rule: space, fullscreen or console
