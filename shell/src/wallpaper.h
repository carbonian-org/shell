// The wallpaper: a grey pattern (a PGM from carbonian-wallpapers) given the palette's colours.
// See wallpaper.c.
#pragma once
#include <stdbool.h>
#include <wlr/types/wlr_buffer.h>

// The picture to show behind the overview, in the palette's colours; NULL when there is none
// (the package is not installed, or wallpaper.conf says "image none"). It is kept: asking again
// with the same image, palette and size gives the same buffer. Not locked for the caller. A picture
// bigger than max_w x max_h (the screen) is shrunk to it.
struct wlr_buffer *wallpaper_get(int max_w, int max_h);

// The overview has closed and no longer shows the buffer: on a machine under 3 GiB the coloured
// picture is let go (only the grey one stays, a quarter of it; the next wallpaper_get colours it
// again) and true is returned: the caller drops its own reference too. Elsewhere it stays, and
// false is returned.
bool wallpaper_release(void);
