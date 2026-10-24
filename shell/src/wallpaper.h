// The wallpaper: a grey pattern (a PGM from carbonian-wallpapers) given the palette's colours.
// See wallpaper.c.
#pragma once
#include <wlr/types/wlr_buffer.h>

// The picture to show behind the overview, in the palette's colours; NULL when there is none
// (the package is not installed, or wallpaper.conf says "image none"). It is kept: asking again
// with the same image and palette gives the same buffer. Not locked for the caller.
struct wlr_buffer *wallpaper_get(void);
