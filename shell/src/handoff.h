// The boot handoff: carbonian-splash leaves the lit shards on the Carbonian background, in graphics
// mode, and /run/carbonian-splash.handoff; the login screen starts from that very picture (its
// first frame already has it) and dissolves the shards into its banner.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define HANDOFF_MARK "/run/carbonian-splash.handoff"
#define HANDOFF_SEEN "/run/carbonian-greet/seen"   // a login screen already ran since boot

struct handoff {
	uint32_t *px;     // ARGB8888, opaque: the shards over the background, w x h
	int x, y, w, h;   // where, on a screen of the size given to handoff_load
};

bool handoff_pending(void);
// the picture as carbonian-splash draws it: one shard per CPU, 8 px apart, centred
bool handoff_load(struct handoff *h, int screen_width, int screen_height);
void handoff_free(struct handoff *h);
void handoff_mark_seen(void);
