// The Carbonian login screen drawn by the compositor (carbonian-shell -g, run by greetd).
//
// The fastfetch banner, centred, with the login and password fields under its info column;
// keys come straight from the compositor (no client). greetd does the authentication and
// starts the session; we talk to it over $GREETD_SOCK (greetd-ipc(7)) from the event loop.
// Same look as the console greeter (carbonian-greet): the logo pulses while the password is
// checked, ACCESS DENIED / ACCESS GRANTED is stamped under the fields, and the screen fades
// out before the session takes over.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_scene.h>

struct greeter;

// done(data) is called once the session was started and the screen has faded out:
// the compositor should exit then, handing the display to the session.
// handoff: the boot left the lit shards on screen (handoff.h); start from them and dissolve
// them into the banner
struct greeter *greeter_create(struct wl_event_loop *loop, struct wlr_scene_tree *parent,
	int width, int height, bool handoff, void (*done)(void *data), void *data);
void greeter_destroy(struct greeter *g);

// A key press, as the character xkb makes of it (with Ctrl applied: Ctrl-U is 0x15).
void greeter_key(struct greeter *g, uint32_t utf32);

// Asked to stop (shutdown, reboot): fade out to the background and stay there, without
// calling done(). greetd closes the session next, and the console that comes back shows
// that same background.
void greeter_leave(struct greeter *g);
bool greeter_fading(const struct greeter *g);
// The palette changed: the banner and the fields drawn again in it.
void greeter_repaint(struct greeter *g);   // still fading out after greeter_leave
