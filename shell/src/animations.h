// Animation speed and curve (animations.c). anim_set, anim_save, anim_index, anim_tell_apps, ease_out and
// anim_names are declared in shell.h with the other functions many modules call.
#pragma once

struct shell;

void anim_load(struct shell *shell);   // animations.conf and the saved speed, at start
