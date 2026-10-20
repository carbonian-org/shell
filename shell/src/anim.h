// Animation speed: every timed motion of the shell (slides, fades, panels, the overview) runs at
// anim_factor times its duration: 1 normal, 0.5 fast, 0 off (it ends at once). "reduced" keeps
// the feedback without the motion: what slides fades instead, in place (anim_reduced). Set from
// ~/.config/carbonian/animations (carbonian-ctl animations, the quick settings).
#pragma once

#include <stdbool.h>

extern float anim_factor;
extern bool anim_reduced;

// how far along an animation is: elapsed / (duration x factor); past the end (>= 1) when off
static inline float anim_t(long elapsed, int duration_ms) {
	float d = duration_ms * anim_factor;
	return d <= 0 ? 1e9f : elapsed / d;
}
