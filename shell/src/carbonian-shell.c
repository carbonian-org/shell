// carbonian-shell: the Carbonian Wayland compositor ("the house"; foot is who lives in it).
//
// -g: the login screen (greetd's greeter), drawn by the compositor itself (greeter.c).
//
// Phase 0: one terminal, the whole screen. The startup command (-s, normally foot running
// the login shell) is mapped full screen over the Carbonian background, without client-side
// decorations; when it exits, the session ends. Ctrl+Alt+F1..F12 switch virtual terminals.
// Screen capture (wlr-screencopy) is available to clients such as grim, and virtual
// keyboards (wtype) can type into the session: scripted QA and demo recordings.
//
// Built on wlroots 0.18 (lean Carbonian build: pixman rendering, KMS + libinput). Derived from
// tinywl (CC0); see LICENSE for this file's MIT terms.
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <math.h>
#include <getopt.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/backend/session.h>
#include <drm_fourcc.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_linux_dmabuf_v1.h>
#include <xf86drm.h>
#include <wlr/render/pass.h>
#include <wlr/render/swapchain.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <libinput.h>
#include <wlr/backend/libinput.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_pointer_gestures_v1.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_server_decoration.h>
#include <wlr/types/wlr_single_pixel_buffer_v1.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/log.h>
#include <xkbcommon/xkbcommon.h>

#include "canvas.h"
#include "dock.h"
#include "frame.h"
#include "greeter.h"
#include "handoff.h"
#include "overview.h"
#include "panes.h"
#include "shutdown.h"
#include "palette.h"

// A sheet: a terminal on a tmux session of its own (built by a script from its .conf: one pane per
// slot, terminal apps or graphical ones docked in them), sliding in over the spaces and staying
// running when it slides out. The drawer comes in from the right (notifications, calendar); the
// widgets come down from the top, over the whole space.
struct sheet {
	struct shell *shell;
	const char *name;                  // "drawer", "widgets": the session, and its script
	const char *command;               // what starts its terminal
	char edge;                         // 'r': in from the right; 't': down from the top; 'q': a card
	                                   // over the status line's right end, rising as it fades in
	pid_t pid;                         // its terminal, once started
	struct toplevel *top;
	bool open;                         // wanted open (it may still be sliding)
	long start;                        // sliding since (0: still)
	float from;                        // how far out it was when this slide began (0..1)
	float held;                        // following the fingers: how far out (0..1); < 0: not
	struct wl_event_source *timer;
	struct toplevel *back;             // who had the keyboard before it opened
	struct wlr_scene_rect *edges[4];   // its lilac edge (one rect, or four for a card)
	int nedges;
};

struct shell {
	struct wl_display *display;
	struct wlr_backend *backend;
	struct wlr_session *session;
	struct wlr_renderer *renderer;
	struct wlr_allocator *allocator;
	struct wlr_scene *scene;
	struct wlr_scene_output_layout *scene_layout;
	struct wlr_scene_rect *background;

	struct wlr_xdg_shell *xdg_shell;
	struct wl_listener new_toplevel;
	struct wl_listener new_popup;
	struct wl_list toplevels;

	struct wlr_xdg_decoration_manager_v1 *decorations;
	struct wl_listener new_decoration;
	struct wlr_server_decoration_manager *server_decorations;   // the KDE one GTK 3 uses

	struct wlr_cursor *cursor;
	struct wlr_xcursor_manager *cursor_mgr;
	bool cursor_ours;       // our image (or none, on the login screen) is set, not a client's
	struct wl_listener cursor_motion;
	struct wl_listener cursor_motion_absolute;
	struct wl_listener cursor_button;
	struct wl_listener cursor_axis;
	struct wl_listener cursor_frame;
	// touchpad gestures: three fingers are the shell's (spaces); the rest go to the client
	struct wlr_pointer_gestures_v1 *gestures;
	struct wl_listener swipe_begin, swipe_update, swipe_end;
	struct wl_listener pinch_begin, pinch_update, pinch_end;
	struct wl_listener hold_begin, hold_end;
	bool swipe_ours;                   // this swipe is a shell gesture
	bool tap3;                         // a three-finger tap's press went to the drawer: so does its release
	char swipe_axis;                   // 'h' or 'v' once it is clear; 0 before
	double swipe_dx, swipe_dy;         // how far the fingers went, px
	int swipe_to;                      // the space it is heading to: -1, 0 (none: rubber band), +1
	struct wl_event_source *swipe_timer;   // the space springs back when the swipe falls short
	int swipe_back_from;
	long swipe_back_start;

	struct wlr_seat *seat;
	struct wl_listener new_input;
	struct wl_listener request_cursor;
	struct wl_listener request_set_selection;
	struct wl_listener request_set_primary_selection;
	struct wlr_xdg_activation_v1 *activation;
	struct wl_listener request_activate;
	struct wl_list keyboards;
	struct wlr_virtual_keyboard_manager_v1 *virtual_keyboards;
	struct wl_listener new_virtual_keyboard;

	struct wlr_output_layout *output_layout;
	struct wl_list outputs;
	struct wl_listener new_output;

	bool greeter_mode;      // -g
	bool handoff;           // -g at the first start: the boot left its shards on screen
	struct greeter *greeter;
	struct text_font *frame_font;   // window titles
	struct shutdown_watch *shutdown;   // the curtain at shutdown/reboot
	struct dock *dock;                 // the tmux panes guests are docked to
	struct pane_handles *handles;      // split and resize the panes with the mouse (panes.h)
	struct wlr_scene_tree *handles_tree;   // over the terminal
	const char *handles_cursor;        // the cursor the handles show, or NULL (the client's)
	struct toplevel *hover_top;        // the guest whose frame the pointer is over or near
	const char *our_cursor;            // the image we set last (with cursor_ours)
	long dock_hold_until;              // keys on their way to tmux: foot keeps the keyboard

	// spaces: the tmux windows of the session, side by side; switching slides between them
	struct wlr_scene_tree *live;       // the terminal and the docked guests: the space on screen
	struct wlr_scene_tree *leaving;    // what slides out: a picture of the terminal, its guests
	struct wlr_scene_tree *above;      // guests of their own (not docked), the dots
	struct wlr_scene_buffer *snap;     // the picture of the outgoing space (the terminal's buffer, held)
	struct canvas *dots;               // one dot per space, while sliding
	struct wl_event_source *slide_timer;
	bool slide_pending;                // picture taken; which way to go comes with tmux's answer
	long slide_deadline;               // no answer by then: no slide
	long slide_start;                  // sliding since (0: not)
	int slide_dir;                     // +1: the new space comes in from the right
	int slide_from;                    // where the outgoing space was when the slide began (a swipe)
	int window_index;                  // the window on screen as tmux last said (-1: not known)
	long dots_start, dots_until;
	struct canvas *status;             // the status line held still while the spaces slide
	int status_row_y;                  // its row in the terminal's buffer
	unsigned term_commits;             // the terminal's commits, counted...
	unsigned status_seen;              // ...and the one the still status row was copied from
	bool slide_hold;                   // a guest coming in is still taking its new size
	long slide_hold_until;
	int frames;                        // frames shown while sliding, and their spacing (debug)
	long frame_last, frame_sum, frame_worst;

	struct sheet drawer;               // from the right: notifications, calendar (carbonian-drawer)
	struct sheet widgets;              // from the top: the widgets (carbonian-widgets)
	struct sheet quick;                // the quick settings card (carbonian-quick)
	struct sheet launcher;             // the launcher card, in the middle (carbonian-launch)
	struct overview *overview;         // every space at once (three fingers up, Super+Up)
	struct wlr_buffer *widgets_picture;   // the widgets as they last closed, small (for it)
	// the overview live: the spaces not on screen drawn from their panes' text, once a second
	struct wl_event_source *overview_timer;
	struct text_font *preview_font;    // small: a space's whole grid at a fraction of the size
	struct { int space; int waiting; struct text_grid *grid; } previews[16];
	int npreviews;

	pid_t child;            // the startup command; the session ends with it
	int child_status;
};

struct output {
	struct wl_list link;
	struct shell *shell;
	struct wlr_output *wlr_output;
	struct wl_listener frame;
	struct wl_listener request_state;
	struct wl_listener destroy;
};

struct toplevel {
	struct wl_list link;
	struct shell *shell;
	struct wlr_xdg_toplevel *xdg_toplevel;
	struct wlr_scene_tree *frame_tree;   // the frame (guests only) and the window
	struct wlr_scene_tree *scene_tree;   // the window's surfaces, inside frame_tree
	bool floating;          // not the session's own terminal: a guest, centred over it
	struct sheet *sheet;    // a sheet's terminal (neither the session's nor a guest)
	struct frame *frame;
	bool maximized;
	int restore_width, restore_height;
	bool docked;            // lives in a tmux pane: see dock.h
	char pane[16];
	int dock_w, dock_h;     // the content size last asked for
	char home_window[16];   // in a space of its own: the tmux window it came from ("" = home)
	bool leaving;           // sliding out with the picture of its space
	bool console;           // docked, and its pane's console shows instead of it
	bool fullscreen;        // the whole screen, no frame (docked: in a space of its own)
	bool fs_spaced;         // full screen moved its pane to a space of its own: back home after
	struct wlr_scene_tree *fs_from;   // a guest of its own: where it was before (above)
	bool arriving;          // its pane went to the space coming in: waits there for its new size
	uint32_t arrive_serial; // the configure with that size
	struct wl_event_source *fade;   // the session's terminal fades in from the background
	long fade_start;
	struct wl_listener set_title;
	struct wl_listener map;
	struct wl_listener unmap;
	struct wl_listener commit;
	struct wl_listener destroy;
	struct wl_listener request_maximize;
	struct wl_listener request_fullscreen;
	struct wl_listener request_minimize;
};

struct popup {
	struct wlr_xdg_popup *xdg_popup;
	struct wl_listener commit;
	struct wl_listener destroy;
};

struct decoration {
	struct wlr_xdg_toplevel_decoration_v1 *wlr;
	struct wl_listener request_mode;
	struct wl_listener destroy;
};

struct keyboard {
	struct wl_list link;
	struct shell *shell;
	struct wlr_keyboard *wlr_keyboard;
	struct wl_listener modifiers;
	struct wl_listener key;
	struct wl_listener destroy;
};

// ---- layout: everything is full screen ----

static struct wlr_box screen_box(struct shell *shell) {
	struct wlr_box box = {0};
	wlr_output_layout_get_box(shell->output_layout, NULL, &box);
	return box;
}

static void fit_background(struct shell *shell) {
	struct wlr_box box = screen_box(shell);
	wlr_scene_rect_set_size(shell->background, box.width, box.height);
	wlr_scene_node_set_position(&shell->background->node, box.x, box.y);
}

static void focus_toplevel(struct toplevel *toplevel) {
	if (toplevel == NULL) {
		return;
	}
	struct shell *shell = toplevel->shell;
	struct wlr_seat *seat = shell->seat;
	struct wlr_surface *surface = toplevel->xdg_toplevel->base->surface;
	struct wlr_surface *prev = seat->keyboard_state.focused_surface;
	if (prev == surface) {
		return;
	}
	if (prev) {
		struct wlr_xdg_toplevel *prev_toplevel = wlr_xdg_toplevel_try_from_wlr_surface(prev);
		if (prev_toplevel != NULL) {
			wlr_xdg_toplevel_set_activated(prev_toplevel, false);
			struct wlr_scene_tree *prev_tree = prev_toplevel->base->data;
			struct toplevel *prev_top = prev_tree ? prev_tree->node.data : NULL;
			if (prev_top != NULL && prev_top->frame != NULL) {
				frame_set_focused(prev_top->frame, false);
			}
		}
	}
	if (toplevel->frame != NULL) {
		frame_set_focused(toplevel->frame, true);
	}
	if (toplevel->floating) {   // guests come to the front; the terminal stays under them
		wlr_scene_node_raise_to_top(&toplevel->frame_tree->node);
	}
	wl_list_remove(&toplevel->link);
	wl_list_insert(&shell->toplevels, &toplevel->link);
	wlr_xdg_toplevel_set_activated(toplevel->xdg_toplevel, true);
	struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(seat);
	if (keyboard != NULL) {
		wlr_seat_keyboard_notify_enter(seat, surface,
			keyboard->keycodes, keyboard->num_keycodes, &keyboard->modifiers);
	}
}

// ---- the dock: a guest lives in the tmux pane it was started from ----

static long now_ms(void);
static int title_height(struct toplevel *toplevel);

static struct toplevel *terminal_toplevel(struct shell *shell) {
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (!top->floating && !top->sheet) return top;
	}
	return NULL;
}

// the guest's whole frame, in pixels, over its pane (the cell size comes from the client)
static void dock_rect(struct shell *shell, const struct dock_pane *pane, struct wlr_box *rect) {
	const struct dock_state *st = dock_get(shell->dock);
	struct wlr_box screen = screen_box(shell);
	int ox, oy;
	dock_grid_origin(shell->dock, screen.width, screen.height, &ox, &oy);
	int row0 = st->status_top ? st->rows - st->win_rows : 0;
	rect->x = screen.x + ox + pane->left * st->cell_w;
	rect->y = screen.y + oy + (row0 + pane->top) * st->cell_h;
	rect->width = pane->width * st->cell_w;
	rect->height = pane->height * st->cell_h;
}

// Alt+key and the prefix are tmux's: the terminal gets the keyboard for them
static bool tmux_key(struct shell *shell, const xkb_keysym_t *syms, int nsyms, uint32_t mods) {
	if (mods & WLR_MODIFIER_LOGO) return false;
	if ((mods & WLR_MODIFIER_ALT) && !(mods & WLR_MODIFIER_CTRL)) return true;
	char prefix = dock_get(shell->dock)->prefix_key;
	if (prefix && (mods & WLR_MODIFIER_CTRL) && !(mods & WLR_MODIFIER_ALT)) {
		for (int i = 0; i < nsyms; i++) {
			if (xkb_keysym_to_lower(syms[i]) == (xkb_keysym_t)prefix) return true;
		}
	}
	return false;
}

// the keyboard follows tmux: the guest in the active pane gets it, any other pane means foot
static void dock_sync_focus(struct shell *shell, const struct dock_state *st) {
	struct toplevel *cur = wl_list_empty(&shell->toplevels) ? NULL :
		wl_container_of(shell->toplevels.next, cur, link);
	if (cur != NULL && ((cur->floating && !cur->docked) || cur->sheet)) return;   // a guest of its own, the drawer: leave it
	struct toplevel *want = NULL;
	if (st->valid && st->key_table_root && now_ms() >= shell->dock_hold_until) {
		struct toplevel *top;
		wl_list_for_each(top, &shell->toplevels, link) {
			const struct dock_pane *pane = top->docked ? dock_pane_by_id(shell->dock, top->pane) : NULL;
			if (pane != NULL && pane->window_active && pane->active && top->frame_tree->node.enabled) {
				want = top;
				break;
			}
		}
	}
	if (want == NULL) want = terminal_toplevel(shell);
	if (want != NULL && want != cur) focus_toplevel(want);
}

// ---- keyboard ----

static void keyboard_handle_modifiers(struct wl_listener *listener, void *data) {
	struct keyboard *keyboard = wl_container_of(listener, keyboard, modifiers);
	wlr_seat_set_keyboard(keyboard->shell->seat, keyboard->wlr_keyboard);
	wlr_seat_keyboard_notify_modifiers(keyboard->shell->seat, &keyboard->wlr_keyboard->modifiers);
}

static void toggle_maximize(struct toplevel *toplevel);
static void set_fullscreen(struct toplevel *toplevel, bool on);
static void dock_toggle_float(struct toplevel *toplevel);
static void dock_toggle_space(struct toplevel *toplevel);
static void set_console(struct toplevel *toplevel, bool console);
static void sheet_set(struct sheet *sheet, bool open);
static struct sheet *sheet_of_pid(struct shell *shell, pid_t pid);
static void sheet_configure(struct sheet *sheet, struct toplevel *toplevel);
static void sheet_mapped(struct toplevel *toplevel);
static void sheet_gone(struct toplevel *toplevel);
static void sheet_hold(struct sheet *sheet, float out);
static bool overview_up(struct shell *shell);
static void overview_open(struct shell *shell);
static void overview_close(struct shell *shell);
static void overview_go(struct shell *shell, int choice);
static void overview_hidden(void *data);
static pixman_image_t *texture_image(struct wlr_texture *tex);
struct thumb_part {   // see gpu_thumb
	struct wlr_texture *tex;
	int x, y;
};
static pixman_image_t *gpu_thumb(struct shell *shell, int full_w, int full_h,
	const struct thumb_part *parts, int n, int w, int h);
static pixman_image_t *scaled_image(pixman_image_t *src, int w);
static struct wlr_buffer *space_picture(struct shell *shell);
static void sheet_release(struct sheet *sheet, bool open);

static struct toplevel *focused_guest(struct shell *shell) {
	if (wl_list_empty(&shell->toplevels)) return NULL;
	struct toplevel *top = wl_container_of(shell->toplevels.next, top, link);
	return top->floating && !top->console ? top : NULL;
}

// the docked guest behind the active pane's console, if one is there
static struct toplevel *guest_behind_console(struct shell *shell) {
	if (shell->dock == NULL) return NULL;
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (!top->console) continue;
		const struct dock_pane *pane = dock_pane_by_id(shell->dock, top->pane);
		if (pane != NULL && pane->active && pane->window_active) return top;
	}
	return NULL;
}

// Compositor bindings: xkb turns Ctrl+Alt+Fn into XF86Switch_VT_n (virtual terminals);
// Super+Q closes the focused guest window, Super+F maximizes or restores it.
static bool handle_keybinding(struct shell *shell, xkb_keysym_t sym, uint32_t mods) {
	// Ctrl+Alt is Super too: a remote desktop (RDP, VNC) keeps Super for the machine it runs on
	bool ctrl_alt = (mods & WLR_MODIFIER_CTRL) && (mods & WLR_MODIFIER_ALT);
	if ((mods & WLR_MODIFIER_LOGO) || ctrl_alt) {
		struct toplevel *guest = focused_guest(shell);
		if (sym == XKB_KEY_q || sym == XKB_KEY_Q) {
			if (guest) wlr_xdg_toplevel_send_close(guest->xdg_toplevel);
			return true;
		}
		if (sym == XKB_KEY_f || sym == XKB_KEY_F) {
			if (guest) toggle_maximize(guest);
			return true;
		}
		if (sym == XKB_KEY_t || sym == XKB_KEY_T) {   // docked guest: tmux float <-> tile
			if (guest && guest->docked) dock_toggle_float(guest);
			return true;
		}
		if (sym == XKB_KEY_m || sym == XKB_KEY_M) {   // docked guest: a space of its own <-> its pane
			if (guest && guest->docked) dock_toggle_space(guest);
			return true;
		}
		if (sym == XKB_KEY_n || sym == XKB_KEY_N) {   // the drawer: notifications, calendar
			sheet_set(&shell->drawer, !shell->drawer.open);
			return true;
		}
		if (sym == XKB_KEY_w || sym == XKB_KEY_W || sym == XKB_KEY_Down) {   // the widgets
			sheet_set(&shell->widgets, !shell->widgets.open);
			return true;
		}
		if (sym == XKB_KEY_space) {   // the launcher
			sheet_set(&shell->launcher, !shell->launcher.open);
			return true;
		}
		if (sym == XKB_KEY_a || sym == XKB_KEY_A) {   // quick settings
			sheet_set(&shell->quick, !shell->quick.open);
			return true;
		}
		if (sym == XKB_KEY_Up) {   // every space at once
			if (overview_up(shell)) overview_close(shell);
			else overview_open(shell);
			return true;
		}
		if (sym == XKB_KEY_grave || sym == XKB_KEY_dead_grave) {   // the app <-> its pane's console
			if (guest && guest->docked) {
				set_console(guest, true);
			} else {
				struct toplevel *back = guest_behind_console(shell);
				if (back) set_console(back, false);
			}
			return true;
		}
		// spaces are the tmux windows: the previous, the next, a new one
		if (shell->dock != NULL && (sym == XKB_KEY_Left || sym == XKB_KEY_Right || sym == XKB_KEY_Return)) {
			dock_command(shell->dock, sym == XKB_KEY_Left ? "previous-window" :
				sym == XKB_KEY_Right ? "next-window" : "new-window", NULL);
			return true;
		}
	}
	if (sym >= XKB_KEY_XF86Switch_VT_1 && sym <= XKB_KEY_XF86Switch_VT_12) {
		if (shell->session != NULL) {
			wlr_session_change_vt(shell->session, sym - XKB_KEY_XF86Switch_VT_1 + 1);
		}
		return true;
	}
	return false;
}

static void keyboard_handle_key(struct wl_listener *listener, void *data) {
	struct keyboard *keyboard = wl_container_of(listener, keyboard, key);
	struct shell *shell = keyboard->shell;
	struct wlr_keyboard_key_event *event = data;

	uint32_t keycode = event->keycode + 8;  // libinput -> xkb
	const xkb_keysym_t *syms;
	int nsyms = xkb_state_key_get_syms(keyboard->wlr_keyboard->xkb_state, keycode, &syms);

	if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED && shell->dock != NULL && shell->greeter == NULL) {
		struct toplevel *guest = focused_guest(shell);
		if (guest != NULL && guest->docked &&
				tmux_key(shell, syms, nsyms, wlr_keyboard_get_modifiers(keyboard->wlr_keyboard))) {
			shell->dock_hold_until = now_ms() + 700;
			dock_hint(shell->dock, 120);   // the prefix arms a key table: ask again soon
			focus_toplevel(terminal_toplevel(shell));
		}
	}
	if (overview_up(shell)) {   // the overview's keys: arrows, Enter, Escape; nothing for the clients
		if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
			for (int i = 0; i < nsyms; i++) {
				bool searching = overview_searching(shell->overview);
				switch (syms[i]) {
				case XKB_KEY_Left: if (!searching) overview_move(shell->overview, -1, 0); break;
				case XKB_KEY_Right: if (!searching) overview_move(shell->overview, 1, 0); break;
				case XKB_KEY_Up:
					if (searching) overview_pick(shell->overview, -1);
					else overview_move(shell->overview, 0, -1);
					break;
				case XKB_KEY_Down:
					if (searching) overview_pick(shell->overview, 1);
					else overview_move(shell->overview, 0, 1);
					break;
				case XKB_KEY_Return: case XKB_KEY_KP_Enter:
					overview_go(shell, overview_choice(shell->overview));
					break;
				case XKB_KEY_BackSpace: overview_erase(shell->overview); break;
				case XKB_KEY_Escape:   // the search first, then the overview
					if (searching) overview_clear(shell->overview);
					else overview_close(shell);
					break;
				default: {
					// anything printable is typed into the search
					char utf8[8];
					int len = xkb_state_key_get_utf8(keyboard->wlr_keyboard->xkb_state, keycode, utf8, sizeof utf8);
					if (len > 0 && (unsigned char)utf8[0] >= 0x20 && utf8[0] != 0x7f) {
						overview_type(shell->overview, utf8);
					} else if (syms[i] == XKB_KEY_space && !searching) {
						overview_go(shell, overview_choice(shell->overview));
					}
					break;
				}
				}
			}
		}
		return;
	}
	bool handled = false;
	if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
		for (int i = 0; i < nsyms; i++) {
			handled |= handle_keybinding(shell, syms[i], wlr_keyboard_get_modifiers(keyboard->wlr_keyboard));
		}
	}
	if (!handled && shell->greeter != NULL) {
		// the login screen is the compositor's own: keys go to it, never to a client
		if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
			greeter_key(shell->greeter, xkb_state_key_get_utf32(keyboard->wlr_keyboard->xkb_state, keycode));
		}
		handled = true;
	}
	if (!handled) {
		wlr_seat_set_keyboard(shell->seat, keyboard->wlr_keyboard);
		wlr_seat_keyboard_notify_key(shell->seat, event->time_msec, event->keycode, event->state);
	}
}

static void keyboard_handle_destroy(struct wl_listener *listener, void *data) {
	struct keyboard *keyboard = wl_container_of(listener, keyboard, destroy);
	wl_list_remove(&keyboard->modifiers.link);
	wl_list_remove(&keyboard->key.link);
	wl_list_remove(&keyboard->destroy.link);
	wl_list_remove(&keyboard->link);
	free(keyboard);
}

static void new_keyboard(struct shell *shell, struct wlr_input_device *device, bool virtual) {
	struct wlr_keyboard *wlr_keyboard = wlr_keyboard_from_input_device(device);
	struct keyboard *keyboard = calloc(1, sizeof(*keyboard));
	keyboard->shell = shell;
	keyboard->wlr_keyboard = wlr_keyboard;

	if (!virtual) {
		// layout from XKB_DEFAULT_LAYOUT & co. (set by the session from /etc/default/keyboard)
		struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
		struct xkb_keymap *keymap =
			xkb_keymap_new_from_names(context, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
		wlr_keyboard_set_keymap(wlr_keyboard, keymap);
		xkb_keymap_unref(keymap);
		xkb_context_unref(context);
		wlr_keyboard_set_repeat_info(wlr_keyboard, 25, 600);
	}

	keyboard->modifiers.notify = keyboard_handle_modifiers;
	wl_signal_add(&wlr_keyboard->events.modifiers, &keyboard->modifiers);
	keyboard->key.notify = keyboard_handle_key;
	wl_signal_add(&wlr_keyboard->events.key, &keyboard->key);
	keyboard->destroy.notify = keyboard_handle_destroy;
	wl_signal_add(&device->events.destroy, &keyboard->destroy);

	wlr_seat_set_keyboard(shell->seat, keyboard->wlr_keyboard);
	wl_list_insert(&shell->keyboards, &keyboard->link);
}

// A touchpad as people expect one: a tap clicks (two fingers: the right button), content
// follows the fingers (natural scrolling), and it rests while you type. /etc/carbonian/input.conf
// (and ~/.config/carbonian/input.conf after it) can say otherwise: "tap off", "natural-scroll off",
// "disable-while-typing off".
static bool input_setting(const char *name) {
	bool on = true;
	char user[512] = "";
	const char *home = getenv("HOME");
	if (home) snprintf(user, sizeof user, "%s/.config/carbonian/input.conf", home);
	const char *files[] = {"/etc/carbonian/input.conf", user};
	for (int i = 0; i < 2; i++) {
		FILE *f = files[i][0] ? fopen(files[i], "r") : NULL;
		if (f == NULL) continue;
		char line[256], key[64], value[64];
		while (fgets(line, sizeof line, f)) {
			if (line[0] == '#' || sscanf(line, "%63s %63s", key, value) != 2) continue;
			if (strcmp(key, name) == 0) on = strcmp(value, "off") != 0 && strcmp(value, "no") != 0;
		}
		fclose(f);
	}
	return on;
}

static void configure_pointer(struct wlr_input_device *device) {
	if (!wlr_input_device_is_libinput(device)) return;
	struct libinput_device *li = wlr_libinput_get_device_handle(device);
	if (libinput_device_config_tap_get_finger_count(li) > 0) {   // a touchpad
		bool tap = input_setting("tap");
		libinput_device_config_tap_set_enabled(li, tap ? LIBINPUT_CONFIG_TAP_ENABLED : LIBINPUT_CONFIG_TAP_DISABLED);
		libinput_device_config_tap_set_drag_enabled(li, tap ? LIBINPUT_CONFIG_DRAG_ENABLED : LIBINPUT_CONFIG_DRAG_DISABLED);
		if (libinput_device_config_dwt_is_available(li)) {
			libinput_device_config_dwt_set_enabled(li, input_setting("disable-while-typing") ?
				LIBINPUT_CONFIG_DWT_ENABLED : LIBINPUT_CONFIG_DWT_DISABLED);
		}
		if (libinput_device_config_scroll_has_natural_scroll(li)) {
			libinput_device_config_scroll_set_natural_scroll_enabled(li, input_setting("natural-scroll"));
		}
	}
}

static void handle_new_input(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, new_input);
	struct wlr_input_device *device = data;
	switch (device->type) {
	case WLR_INPUT_DEVICE_KEYBOARD:
		new_keyboard(shell, device, false);
		break;
	case WLR_INPUT_DEVICE_POINTER:
		configure_pointer(device);
		wlr_cursor_attach_input_device(shell->cursor, device);
		break;
	default:
		break;
	}
	uint32_t caps = WL_SEAT_CAPABILITY_POINTER;
	if (!wl_list_empty(&shell->keyboards)) {
		caps |= WL_SEAT_CAPABILITY_KEYBOARD;
	}
	wlr_seat_set_capabilities(shell->seat, caps);
}

static void handle_new_virtual_keyboard(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, new_virtual_keyboard);
	struct wlr_virtual_keyboard_v1 *vkbd = data;
	new_keyboard(shell, &vkbd->keyboard.base, true);
	wlr_seat_set_capabilities(shell->seat, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
}

static void seat_request_cursor(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, request_cursor);
	struct wlr_seat_pointer_request_set_cursor_event *event = data;
	if (shell->seat->pointer_state.focused_client == event->seat_client && shell->handles_cursor == NULL) {
		wlr_cursor_set_surface(shell->cursor, event->surface, event->hotspot_x, event->hotspot_y);
		shell->cursor_ours = false;
	}
}

static void seat_request_set_selection(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, request_set_selection);
	struct wlr_seat_request_set_selection_event *event = data;
	wlr_seat_set_selection(shell->seat, event->source, event->serial);
}

// the primary selection: select to copy, middle click to paste (Firefox, GTK, foot)
static void seat_request_set_primary_selection(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, request_set_primary_selection);
	struct wlr_seat_request_set_primary_selection_event *event = data;
	wlr_seat_set_primary_selection(shell->seat, event->source, event->serial);
}

// ---- pointer: plain pass-through to the surface under the cursor ----

// the toplevel a scene node belongs to (frame_tree and scene_tree carry it in node.data)
static struct toplevel *toplevel_at(struct shell *shell, double lx, double ly, struct wlr_scene_node **hit) {
	double sx, sy;
	struct wlr_scene_node *node = wlr_scene_node_at(&shell->scene->tree.node, lx, ly, &sx, &sy);
	*hit = node;
	for (struct wlr_scene_tree *tree = node ? node->parent : NULL; tree != NULL; tree = tree->node.parent) {
		if (tree->node.data != NULL) {
			return tree->node.data;
		}
	}
	return NULL;
}

// the pane handles (panes.h): a pane shows a docked guest, so its own frame instead
static bool pane_covered(void *data, const char *pane) {
	struct shell *shell = data;
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (top->docked && !top->console && !top->leaving && strcmp(top->pane, pane) == 0) return true;
	}
	return false;
}

// tell the handles where the pointer is; true while they show a cursor of their own
static bool handles_follow(struct shell *shell) {
	if (shell->handles == NULL) return false;
	struct wlr_scene_node *hit;
	struct toplevel *term = terminal_toplevel(shell);
	const struct dock_state *st = dock_get(shell->dock);
	bool on = term != NULL && shell->greeter == NULL && !shell->drawer.open && !shell->widgets.open && !shell->quick.open && !shell->launcher.open &&
		!shell->slide_start &&
		!shell->slide_pending && toplevel_at(shell, shell->cursor->x, shell->cursor->y, &hit) == term;
	int gx = 0, gy = 0;
	if (term != NULL && st->valid) {
		struct wlr_box screen = screen_box(shell);
		dock_grid_origin(shell->dock, screen.width, screen.height, &gx, &gy);
		gx += screen.x;
		gy += screen.y + (st->status_top ? st->rows - st->win_rows : 0) * st->cell_h;
	}
	// the floating panes' frames slide with the space (they are in it), so only a new layout
	// moves them; at rest the space is at 0,0, so its coordinates are the screen's
	pane_handles_frames(shell->handles, term != NULL && shell->greeter == NULL, gx, gy,
		term ? &term->frame_tree->node : NULL);
	const char *name = pane_handles_motion(shell->handles, on, shell->cursor->x, shell->cursor->y, gx, gy);
	if (name != NULL) {
		if (shell->handles_cursor == NULL || strcmp(name, shell->handles_cursor) != 0) {
			wlr_cursor_set_xcursor(shell->cursor, shell->cursor_mgr, name);
			shell->handles_cursor = name;
			shell->our_cursor = name;
			shell->cursor_ours = true;
		}
		return true;
	}
	if (shell->handles_cursor != NULL) {   // back to the client's: entered again, it sets its own
		shell->handles_cursor = NULL;
		shell->cursor_ours = false;
		wlr_seat_pointer_clear_focus(shell->seat);
	}
	return false;
}

// the guest under the pointer has its controls float in when the pointer nears its bar's end;
// the one it left lets them go. True when the pointer is over one of them.
static bool frames_follow(struct shell *shell) {
	struct wlr_scene_node *hit;
	struct toplevel *top = shell->greeter == NULL ?
		toplevel_at(shell, shell->cursor->x, shell->cursor->y, &hit) : NULL;
	if (top != NULL && top->frame == NULL) top = NULL;
	if (shell->hover_top != NULL && shell->hover_top != top) frame_hover(shell->hover_top->frame, -1e6, -1e6);
	shell->hover_top = top;
	if (top == NULL) return false;
	int fx, fy;
	wlr_scene_node_coords(&top->frame_tree->node, &fx, &fy);
	return frame_hover(top->frame, shell->cursor->x - fx, shell->cursor->y - fy);
}

static void process_cursor_motion(struct shell *shell, uint32_t time) {
	if (overview_up(shell)) {   // the overview is over everything: no client sees the pointer
		overview_hover(shell->overview, shell->cursor->x, shell->cursor->y);
		if (shell->seat->pointer_state.focused_surface != NULL) wlr_seat_pointer_clear_focus(shell->seat);
		if (!shell->cursor_ours || shell->our_cursor != (const char *)"default") {
			wlr_cursor_set_xcursor(shell->cursor, shell->cursor_mgr, "default");
			shell->cursor_ours = true;
			shell->our_cursor = "default";
		}
		return;
	}
	handles_follow(shell);
	bool on_control = frames_follow(shell);
	double sx, sy;
	struct wlr_surface *surface = NULL;
	struct wlr_scene_node *node = wlr_scene_node_at(
		&shell->scene->tree.node, shell->cursor->x, shell->cursor->y, &sx, &sy);
	if (node != NULL && node->type == WLR_SCENE_NODE_BUFFER) {
		struct wlr_scene_surface *scene_surface =
			wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(node));
		if (scene_surface != NULL) {
			surface = scene_surface->surface;
		}
	}
	if (surface == NULL) {
		// set the image only when it changes: each set is a display commit (costly on some
		// drivers, VMware's among them: the pointer lagged). The login screen is keyboard only:
		// no pointer at all there.
		const char *want = on_control ? "pointer" : "default";
		if (!shell->cursor_ours || (!shell->greeter_mode && want != shell->our_cursor)) {
			if (shell->greeter_mode) {
				wlr_cursor_unset_image(shell->cursor);
			} else {
				wlr_cursor_set_xcursor(shell->cursor, shell->cursor_mgr, want);
			}
			shell->cursor_ours = true;
			shell->our_cursor = want;
		}
		if (shell->seat->pointer_state.focused_surface != NULL) {
			wlr_seat_pointer_clear_focus(shell->seat);
		}
		return;
	}
	wlr_seat_pointer_notify_enter(shell->seat, surface, sx, sy);
	wlr_seat_pointer_notify_motion(shell->seat, time, sx, sy);
}

static void cursor_motion(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, cursor_motion);
	struct wlr_pointer_motion_event *event = data;
	wlr_cursor_move(shell->cursor, &event->pointer->base, event->delta_x, event->delta_y);
	process_cursor_motion(shell, event->time_msec);
}

static void cursor_motion_absolute(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, cursor_motion_absolute);
	struct wlr_pointer_motion_absolute_event *event = data;
	wlr_cursor_warp_absolute(shell->cursor, &event->pointer->base, event->x, event->y);
	process_cursor_motion(shell, event->time_msec);
}

static bool is_touchpad(struct wlr_input_device *device) {
	return wlr_input_device_is_libinput(device) &&
		libinput_device_config_tap_get_finger_count(wlr_libinput_get_device_handle(device)) > 0;
}

static void cursor_button(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, cursor_button);
	struct wlr_pointer_button_event *event = data;
	// three fingers tapped on the touchpad (libinput's middle button): the drawer
	if (event->button == 0x112 /* BTN_MIDDLE */ && shell->greeter == NULL && shell->dock != NULL &&
			is_touchpad(&event->pointer->base)) {
		if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
			shell->tap3 = true;
			sheet_set(&shell->drawer, !shell->drawer.open);
			return;
		}
		if (shell->tap3) {
			shell->tap3 = false;
			return;
		}
	}
	if (overview_up(shell)) {   // a picture: go there; anywhere else: back
		if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
			int at = overview_at(shell->overview, shell->cursor->x, shell->cursor->y);
			if (at == -1) overview_close(shell);
			else overview_go(shell, at);
		}
		return;
	}
	if (event->state == WL_POINTER_BUTTON_STATE_PRESSED && shell->greeter == NULL) {
		struct wlr_scene_node *hit;
		struct toplevel *toplevel = toplevel_at(shell, shell->cursor->x, shell->cursor->y, &hit);
		struct sheet *open = shell->drawer.open ? &shell->drawer : shell->widgets.open ? &shell->widgets :
			shell->quick.open ? &shell->quick : shell->launcher.open ? &shell->launcher : NULL;
		if (open != NULL && (toplevel == NULL || toplevel->sheet != open)) {   // a click outside closes it
			sheet_set(open, false);
			return;
		}
		if (shell->handles != NULL && pane_handles_press(shell->handles)) return;
		if (toplevel != NULL && toplevel->console) {   // only its handle shows: back to the app
			set_console(toplevel, false);
			return;
		}
		if (toplevel != NULL) {
			focus_toplevel(toplevel);
			if (toplevel->docked) dock_command(toplevel->shell->dock, "select-pane", "-t", toplevel->pane, NULL);
			bool on_surface = hit != NULL && hit->type == WLR_SCENE_NODE_BUFFER &&
				wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(hit)) != NULL;
			if (toplevel->frame != NULL && !on_surface) {
				int fx, fy;
				wlr_scene_node_coords(&toplevel->frame_tree->node, &fx, &fy);
				switch (frame_part_at(toplevel->frame, shell->cursor->x - fx, shell->cursor->y - fy)) {
				case FRAME_CLOSE:
					wlr_xdg_toplevel_send_close(toplevel->xdg_toplevel);
					return;
				case FRAME_MAXIMIZE:
					toggle_maximize(toplevel);
					return;
				case FRAME_FLOAT:
					dock_toggle_float(toplevel);
					return;
				case FRAME_SPACE:
					dock_toggle_space(toplevel);
					return;
				case FRAME_CONSOLE:
					set_console(toplevel, true);
					return;
				case FRAME_TITLE:
				case FRAME_NONE:
					return;   // the frame is ours: nothing for the client
				}
			}
		}
	}
	if (event->state == WL_POINTER_BUTTON_STATE_RELEASED && shell->handles != NULL &&
			pane_handles_release(shell->handles)) {
		return;
	}
	wlr_seat_pointer_notify_button(shell->seat, event->time_msec, event->button, event->state);
}

static void cursor_axis(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, cursor_axis);
	struct wlr_pointer_axis_event *event = data;
	wlr_seat_pointer_notify_axis(shell->seat, event->time_msec, event->orientation,
		event->delta, event->delta_discrete, event->source, event->relative_direction);
}

static void cursor_frame(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, cursor_frame);
	wlr_seat_pointer_notify_frame(shell->seat);
}

// ---- the overview ----

// A space not on screen, live: tmux has its panes' text (capture-pane), the compositor draws it
// into a grid the window's size, small, with the docked guests' last frames where their panes are.
static struct text_grid *preview_grid(struct shell *shell, int space, bool fresh) {
	for (int i = 0; i < shell->npreviews; i++) {
		if (shell->previews[i].space != space) continue;
		if (fresh && shell->previews[i].grid) text_grid_clear(shell->previews[i].grid);
		return shell->previews[i].grid;
	}
	return NULL;
}

static void preview_draw(struct shell *shell, int k) {
	const struct dock_state *st = dock_get(shell->dock);
	struct text_grid *g = shell->previews[k].grid;
	if (shell->preview_font == NULL) shell->preview_font = text_font_create("JetBrains Mono", 9);
	int cw = text_font_cell_width(shell->preview_font), ch = text_font_cell_height(shell->preview_font);
	int w = g->cols * cw, h = g->rows * ch;
	pixman_image_t *img = pixman_image_create_bits(PIXMAN_a8r8g8b8, w, h, NULL, 0);
	const uint32_t *palette = pal.ansi;
	pixman_color_t bg = {
		.red = ((palette[0] >> 16) & 0xff) * 257, .green = ((palette[0] >> 8) & 0xff) * 257,
		.blue = (palette[0] & 0xff) * 257, .alpha = 0xffff,
	};
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, img, &bg, 1, &(pixman_rectangle16_t){0, 0, w, h});
	text_render(g, shell->preview_font, palette, img, 0, 0, 0, 0, g->rows - 1, g->cols - 1, 1);
	// the guests docked in its panes: their last frame, over the pane
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (!top->docked || top->console) continue;
		const struct dock_pane *p = dock_pane_by_id(shell->dock, top->pane);
		if (p == NULL || p->window_index != shell->previews[k].space) continue;
		struct wlr_texture *gt = wlr_surface_get_texture(top->xdg_toplevel->base->surface);
		int pw = p->width * cw, ph = p->height * ch;
		pixman_image_t *gs = gt == NULL ? NULL :
			gpu_thumb(shell, (int)gt->width, (int)gt->height, &(struct thumb_part){gt, 0, 0}, 1, pw, ph);
		if (gs != NULL) {
			pixman_image_composite32(PIXMAN_OP_SRC, gs, NULL, img, 0, 0, 0, 0, p->left * cw, p->top * ch, pw, ph);
			pixman_image_unref(gs);
			continue;
		}
		pixman_image_t *gi = texture_image(gt);
		if (gi == NULL) continue;
		pixman_transform_t t;
		pixman_transform_init_scale(&t, pixman_double_to_fixed((double)pixman_image_get_width(gi) / pw),
			pixman_double_to_fixed((double)pixman_image_get_height(gi) / ph));
		pixman_image_set_transform(gi, &t);
		pixman_image_set_filter(gi, PIXMAN_FILTER_GOOD, NULL, 0);
		pixman_image_composite32(PIXMAN_OP_SRC, gi, NULL, img, 0, 0, 0, 0, p->left * cw, p->top * ch, pw, ph);
		pixman_image_unref(gi);
	}
	(void)st;
	pixman_image_t *small = scaled_image(img, OVERVIEW_THUMB_W);
	overview_keep(shell->overview, shell->previews[k].space, image_buffer(small));
	pixman_image_unref(small);
	pixman_image_unref(img);
	overview_refresh(shell->overview);
}

static void preview_captured(void *data, const char *pane_id, const char *text) {
	struct shell *shell = data;
	if (shell->overview == NULL || !overview_is_open(shell->overview)) return;
	const struct dock_pane *p = dock_pane_by_id(shell->dock, pane_id);
	if (p == NULL) return;
	for (int k = 0; k < shell->npreviews; k++) {
		if (shell->previews[k].space != p->window_index) continue;
		struct text_grid *g = shell->previews[k].grid;
		int row = 0;
		for (const char *line = text; *line && row < p->height; row++) {
			const char *end = strchr(line, '\n');
			size_t len = end ? (size_t)(end - line) : strlen(line);
			text_grid_move(g, p->top + row, p->left);
			text_grid_style(g, TEXT_DEFAULT, TEXT_DEFAULT, false);
			text_grid_feed(g, line, len);
			line = end ? end + 1 : line + len;
		}
		if (--shell->previews[k].waiting <= 0) preview_draw(shell, k);
		return;
	}
}

// ask tmux for the text of every pane of every space not on screen; the current one is a
// picture of the screen itself
static void previews_ask(struct shell *shell) {
	const struct dock_state *st = dock_get(shell->dock);
	if (!st->valid) return;
	for (int i = 0; i < st->npanes; i++) {
		const struct dock_pane *p = &st->panes[i];
		if (p->window_active || p->floating) continue;
		int k = -1;
		for (int j = 0; j < shell->npreviews; j++) {
			if (shell->previews[j].space == p->window_index) k = j;
		}
		if (k < 0) {
			if (shell->npreviews == 16) continue;
			k = shell->npreviews++;
			shell->previews[k].space = p->window_index;
			shell->previews[k].grid = NULL;
		}
		struct text_grid *g = shell->previews[k].grid;
		if (g == NULL || g->cols != st->cols || g->rows != st->win_rows) {
			if (g) text_grid_destroy(g);
			shell->previews[k].grid = text_grid_create(st->cols, st->win_rows);
		}
		shell->previews[k].waiting = 0;
	}
	for (int k = 0; k < shell->npreviews; k++) {
		if (shell->previews[k].grid) text_grid_clear(shell->previews[k].grid);
	}
	for (int i = 0; i < st->npanes; i++) {
		const struct dock_pane *p = &st->panes[i];
		if (p->window_active || p->floating) continue;
		for (int k = 0; k < shell->npreviews; k++) {
			if (shell->previews[k].space == p->window_index) {
				shell->previews[k].waiting++;
				dock_capture(shell->dock, p->id);
			}
		}
	}
	(void)preview_grid;
}

static int overview_tick(void *data) {
	struct shell *shell = data;
	if (shell->overview == NULL || !overview_is_open(shell->overview)) return 0;
	const struct dock_state *st = dock_get(shell->dock);
	int active = -1;
	for (int i = 0; i < st->npanes; i++) {
		if (st->panes[i].window_active) active = st->panes[i].window_index;
	}
	if (active >= 0) overview_keep(shell->overview, active, space_picture(shell));
	previews_ask(shell);
	overview_refresh(shell->overview);
	wl_event_source_timer_update(shell->overview_timer, 1000);
	return 0;
}

static void overview_open(struct shell *shell) {
	if (shell->dock == NULL || shell->greeter != NULL || shell->slide_pending || shell->slide_start) return;
	if (shell->overview == NULL) {
		shell->overview = overview_create(wl_display_get_event_loop(shell->display), shell->above, shell->frame_font);
	}
	overview_on_hidden(shell->overview, overview_hidden, shell);
	if (shell->drawer.open) sheet_set(&shell->drawer, false);
	if (shell->widgets.open) sheet_set(&shell->widgets, false);
	if (shell->quick.open) sheet_set(&shell->quick, false);
	if (shell->launcher.open) sheet_set(&shell->launcher, false);
	const struct dock_state *st = dock_get(shell->dock);
	int spaces[DOCK_MAX_PANES], n = 0, active = -1;
	for (int i = 0; i < st->npanes; i++) {
		int w = st->panes[i].window_index;
		bool seen = false;
		for (int j = 0; j < n; j++) seen |= spaces[j] == w;
		if (!seen) spaces[n++] = w;
		if (st->panes[i].window_active) active = w;
	}
	for (int i = 1; i < n; i++) {   // in order, as the dots show them
		for (int j = i; j > 0 && spaces[j - 1] > spaces[j]; j--) {
			int t = spaces[j];
			spaces[j] = spaces[j - 1];
			spaces[j - 1] = t;
		}
	}
	if (active >= 0) overview_keep(shell->overview, active, space_picture(shell));
	struct wlr_buffer *widgets = shell->widgets_picture;
	wlr_seat_pointer_clear_focus(shell->seat);
	overview_show(shell->overview, screen_box(shell), spaces, n, active, widgets);
	struct overview_item items[DOCK_MAX_PANES];
	int ni = 0;
	for (int i = 0; i < st->npanes && ni < DOCK_MAX_PANES; i++) {
		const struct dock_pane *p = &st->panes[i];
		struct overview_item *it = &items[ni++];
		it->space = p->window_index;
		snprintf(it->pane, sizeof it->pane, "%s", p->id);
		snprintf(it->command, sizeof it->command, "%s", p->command);
		snprintf(it->title, sizeof it->title, "%s", p->title);
		snprintf(it->window_name, sizeof it->window_name, "%s", p->window_name);
	}
	overview_items(shell->overview, items, ni);
	if (shell->overview_timer == NULL) {
		shell->overview_timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), overview_tick, shell);
		dock_on_capture(shell->dock, preview_captured);
	}
	previews_ask(shell);
	wl_event_source_timer_update(shell->overview_timer, 1000);
}

static void overview_close(struct shell *shell) {
	if (shell->overview == NULL || !overview_is_open(shell->overview)) return;
	overview_hide(shell->overview);
	struct toplevel *term = terminal_toplevel(shell);
	if (term != NULL) focus_toplevel(term);
	if (shell->dock) dock_refresh(shell->dock);   // the keyboard follows tmux again
}

// the overview has faded out: the pointer is over the space again (a click there, unmoved, is
// the client's; while it faded it was over the overview)
static void overview_hidden(void *data) {
	struct shell *shell = data;
	process_cursor_motion(shell, (uint32_t)now_ms());
}

// go where the overview says: a space, or the widgets
static void overview_go(struct shell *shell, int choice) {
	const struct overview_item *found = overview_searching(shell->overview) ? overview_found(shell->overview) : NULL;
	if (found != NULL && choice == found->space) {   // a program found by name: its space, its pane
		char target[16], pane[16];
		snprintf(target, sizeof target, ":%d", found->space);
		snprintf(pane, sizeof pane, "%s", found->pane);
		overview_close(shell);
		dock_command(shell->dock, "select-window", "-t", target, ";", "select-pane", "-t", pane, NULL);
		return;
	}
	overview_close(shell);
	if (choice == OVERVIEW_WIDGETS) {
		sheet_set(&shell->widgets, true);
	} else if (choice >= 0) {
		char target[16];
		snprintf(target, sizeof target, ":%d", choice);
		dock_command(shell->dock, "select-window", "-t", target, NULL);
	}
}

static bool overview_up(struct shell *shell) {
	return shell->overview != NULL && overview_is_open(shell->overview);
}

// ---- touchpad gestures ----
//
// Three fingers sideways move between spaces, the way the trackpad does it on a Mac: the space
// follows the fingers, and past an eighth of the screen (or flicked) the next one slides in;
// short of that, it springs back. Where there is no space that way it only gives a little. Every
// other gesture (two fingers, a pinch, four fingers, a hold) is the client's, through
// pointer-gestures. The space switch itself is tmux's: select-window, then the usual slide.

#define SWIPE_SCALE 1.6            // px of travel per px of finger movement
#define SWIPE_COMMIT 0.12          // of the screen's width
#define SWIPE_BACK_MS 220

static int space_neighbour(struct shell *shell, int dir) {
	// the window index next to the one on screen, that way, or -1 (no wrap: an edge is an edge)
	if (shell->dock == NULL) return -1;
	const struct dock_state *st = dock_get(shell->dock);
	int active = -1, best = -1;
	for (int i = 0; i < st->npanes; i++) {
		if (st->panes[i].window_active) active = st->panes[i].window_index;
	}
	if (active < 0) return -1;
	for (int i = 0; i < st->npanes; i++) {
		int w = st->panes[i].window_index;
		if (dir > 0 && w > active && (best < 0 || w < best)) best = w;
		if (dir < 0 && w < active && (best < 0 || w > best)) best = w;
	}
	return best;
}

static bool shell_gestures_ready(struct shell *shell) {
	return shell->greeter == NULL && shell->dock != NULL && !shell->drawer.open && !shell->quick.open &&
		!shell->launcher.open &&
		!shell->slide_pending && !shell->slide_start && terminal_toplevel(shell) != NULL;
}

static int swipe_back_tick(void *data) {
	struct shell *shell = data;
	float t = (now_ms() - shell->swipe_back_start) / (float)SWIPE_BACK_MS;
	if (t > 1) t = 1;
	float e = 1 - (1 - t) * (1 - t) * (1 - t);   // ease out
	if (!shell->slide_pending && !shell->slide_start) {
		wlr_scene_node_set_position(&shell->live->node, (int)lroundf(shell->swipe_back_from * (1 - e)), 0);
	}
	if (t < 1) wl_event_source_timer_update(shell->swipe_timer, 16);
	return 0;
}

static void swipe_spring_back(struct shell *shell) {
	shell->swipe_back_from = shell->live->node.x;
	shell->swipe_back_start = now_ms();
	if (shell->swipe_back_from != 0) wl_event_source_timer_update(shell->swipe_timer, 1);
}

static void handle_swipe_begin(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, swipe_begin);
	struct wlr_pointer_swipe_begin_event *event = data;
	shell->swipe_ours = event->fingers == 3 && (shell_gestures_ready(shell) || overview_up(shell));
	if (shell->swipe_ours) {
		shell->swipe_axis = 0;
		shell->swipe_dx = shell->swipe_dy = 0;
		shell->swipe_to = 0;
		wl_event_source_timer_update(shell->swipe_timer, 0);
		return;
	}
	wlr_pointer_gestures_v1_send_swipe_begin(shell->gestures, shell->seat, event->time_msec, event->fingers);
}

static void handle_swipe_update(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, swipe_update);
	struct wlr_pointer_swipe_update_event *event = data;
	if (!shell->swipe_ours) {
		wlr_pointer_gestures_v1_send_swipe_update(shell->gestures, shell->seat, event->time_msec, event->dx, event->dy);
		return;
	}
	shell->swipe_dx += event->dx * SWIPE_SCALE;
	shell->swipe_dy += event->dy * SWIPE_SCALE;
	if (shell->swipe_axis == 0 && hypot(shell->swipe_dx, shell->swipe_dy) > 24) {
		shell->swipe_axis = fabs(shell->swipe_dx) >= fabs(shell->swipe_dy) ? 'h' : 'v';
	}
	if (shell->swipe_axis == 'v') {
		if (overview_up(shell)) return;   // its swipe ends where it is decided
		// down pulls the widgets down from the top, up pushes them back (following the fingers)
		int H = screen_box(shell).height;
		struct sheet *w = &shell->widgets;
		if (w->open && shell->swipe_dy < 0) sheet_hold(w, -shell->swipe_dy / H);
		else if (!w->open && shell->swipe_dy > 0) sheet_hold(w, 1 - shell->swipe_dy / H);
		return;
	}
	if (shell->swipe_axis != 'h' || shell->widgets.open || overview_up(shell) || shell->slide_pending || shell->slide_start) return;
	// the space follows the fingers; towards an edge with nothing past it, it only gives a little
	int W = screen_box(shell).width, dir = shell->swipe_dx < 0 ? 1 : -1;   // fingers left: the next one
	double x = shell->swipe_dx;
	if (space_neighbour(shell, dir) < 0) x = (x < 0 ? -1 : 1) * 60 * (1 - exp(-fabs(x) / 120));
	if (x > W) x = W;
	if (x < -W) x = -W;
	wlr_scene_node_set_position(&shell->live->node, (int)lround(x), 0);
}

static void handle_swipe_end(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, swipe_end);
	struct wlr_pointer_swipe_end_event *event = data;
	if (!shell->swipe_ours) {
		wlr_pointer_gestures_v1_send_swipe_end(shell->gestures, shell->seat, event->time_msec, event->cancelled);
		return;
	}
	shell->swipe_ours = false;
	struct sheet *w = &shell->widgets;
	if (shell->swipe_axis == 'v' && !event->cancelled && w->held < 0) {
		// up (the widgets closed): every space at once; down, from there: back
		if (overview_up(shell)) {
			if (shell->swipe_dy > 60) overview_close(shell);
			return;
		}
		if (!w->open && shell->swipe_dy < -60) {
			overview_open(shell);
			return;
		}
	}
	if (shell->swipe_axis == 'v' && w->held >= 0) {
		// past a quarter of the way it goes on; short of that, back
		bool open = event->cancelled ? w->open : w->open ? w->held < 0.25f : w->held < 0.75f;
		sheet_release(w, open);
		return;
	}
	if (shell->swipe_axis == 'h' && !event->cancelled && !overview_up(shell) && !shell->slide_pending && !shell->slide_start) {
		int W = screen_box(shell).width, dir = shell->swipe_dx < 0 ? 1 : -1;
		int to = space_neighbour(shell, dir);
		if (to >= 0 && fabs(shell->swipe_dx) > W * SWIPE_COMMIT) {
			char target[16];
			snprintf(target, sizeof target, ":%d", to);
			dock_command(shell->dock, "select-window", "-t", target, NULL);   // the slide takes it from here
			return;
		}
	}
	swipe_spring_back(shell);
}

static void handle_pinch_begin(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, pinch_begin);
	struct wlr_pointer_pinch_begin_event *event = data;
	wlr_pointer_gestures_v1_send_pinch_begin(shell->gestures, shell->seat, event->time_msec, event->fingers);
}

static void handle_pinch_update(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, pinch_update);
	struct wlr_pointer_pinch_update_event *event = data;
	wlr_pointer_gestures_v1_send_pinch_update(shell->gestures, shell->seat, event->time_msec,
		event->dx, event->dy, event->scale, event->rotation);
}

static void handle_pinch_end(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, pinch_end);
	struct wlr_pointer_pinch_end_event *event = data;
	wlr_pointer_gestures_v1_send_pinch_end(shell->gestures, shell->seat, event->time_msec, event->cancelled);
}

static void handle_hold_begin(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, hold_begin);
	struct wlr_pointer_hold_begin_event *event = data;
	wlr_pointer_gestures_v1_send_hold_begin(shell->gestures, shell->seat, event->time_msec, event->fingers);
}

static void handle_hold_end(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, hold_end);
	struct wlr_pointer_hold_end_event *event = data;
	wlr_pointer_gestures_v1_send_hold_end(shell->gestures, shell->seat, event->time_msec, event->cancelled);
}

// ---- outputs ----

// Commit probe (debug): with /tmp/carbonian-debug-commits present, the commits of each client
// (by pid) are logged every 2 s: who keeps the screen busy.
struct commit_watch {
	struct wl_listener commit, destroy;
	pid_t pid;
};
static struct {
	pid_t pid[32];
	int n[32], used;
	long since;
} commits;

static void commit_counted(struct wl_listener *listener, void *data) {
	struct commit_watch *w = wl_container_of(listener, w, commit);
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	long now = ts.tv_sec * 1000L + ts.tv_nsec / 1000000;
	if (now - commits.since >= 2000) {
		if (commits.used > 0 && access("/tmp/carbonian-debug-commits", F_OK) == 0) {
			fprintf(stderr, "commits in %ld ms:", now - commits.since);
			for (int i = 0; i < commits.used; i++) fprintf(stderr, " pid %d: %d", commits.pid[i], commits.n[i]);
			fprintf(stderr, "\n");
		}
		commits.used = 0;
		commits.since = now;
	}
	int i = 0;
	while (i < commits.used && commits.pid[i] != w->pid) i++;
	if (i == commits.used) {
		if (i == 32) return;
		commits.pid[i] = w->pid;
		commits.n[i] = 0;
		commits.used++;
	}
	commits.n[i]++;
}

static void commit_watch_gone(struct wl_listener *listener, void *data) {
	struct commit_watch *w = wl_container_of(listener, w, destroy);
	wl_list_remove(&w->commit.link);
	wl_list_remove(&w->destroy.link);
	free(w);
}

static void commit_watch_new(struct wl_listener *listener, void *data) {
	struct wlr_surface *surface = data;
	struct commit_watch *w = calloc(1, sizeof(*w));
	if (w == NULL) return;
	wl_client_get_credentials(wl_resource_get_client(surface->resource), &w->pid, NULL, NULL);
	w->commit.notify = commit_counted;
	wl_signal_add(&surface->events.commit, &w->commit);
	w->destroy.notify = commit_watch_gone;
	wl_signal_add(&surface->events.destroy, &w->destroy);
}
static struct wl_listener commit_watch_listener = {.notify = commit_watch_new};

// Frame probe (debug): with /tmp/carbonian-debug-frames present, each burst of frames (an
// animation, a drag) is logged when it ends: how many, their spacing, the time the commit took.
static struct {
	bool on;
	long first, last, worst;
	int n;
	double commit_sum, commit_max;
	struct timespec wall;               // when the burst began, on the wall clock
} probe;

static void probe_frame(long t, double commit_ms) {
	if (probe.n > 0 && t - probe.last > 250) {   // the previous burst is over
		if (probe.on && probe.n > 2) {
			struct tm tm;
			localtime_r(&probe.wall.tv_sec, &tm);
			fprintf(stderr, "frames from %02d:%02d:%02d.%03ld: %d in %ld ms, every %.1f ms (worst %ld), "
				"commit %.1f ms (worst %.1f)\n", tm.tm_hour, tm.tm_min, tm.tm_sec, probe.wall.tv_nsec / 1000000,
				probe.n, probe.last - probe.first, (double)(probe.last - probe.first) / (probe.n - 1),
				probe.worst, probe.commit_sum / probe.n, probe.commit_max);
		}
		probe.n = 0;
	}
	if (probe.n == 0) {
		probe.on = access("/tmp/carbonian-debug-frames", F_OK) == 0;
		clock_gettime(CLOCK_REALTIME, &probe.wall);
		probe.first = t;
		probe.worst = 0;
		probe.commit_sum = probe.commit_max = 0;
	} else if (t - probe.last > probe.worst) {
		probe.worst = t - probe.last;
	}
	probe.last = t;
	probe.n++;
	probe.commit_sum += commit_ms;
	if (commit_ms > probe.commit_max) probe.commit_max = commit_ms;
}

static void output_frame(struct wl_listener *listener, void *data) {
	struct output *output = wl_container_of(listener, output, frame);
	struct wlr_scene_output *scene_output =
		wlr_scene_get_scene_output(output->shell->scene, output->wlr_output);
	struct timespec c0, c1;
	clock_gettime(CLOCK_MONOTONIC, &c0);
	bool shown = wlr_scene_output_commit(scene_output, NULL);
	clock_gettime(CLOCK_MONOTONIC, &c1);
	if (shown) {
		probe_frame(c1.tv_sec * 1000L + c1.tv_nsec / 1000000,
			(c1.tv_sec - c0.tv_sec) * 1e3 + (c1.tv_nsec - c0.tv_nsec) / 1e6);
	}
	struct shell *shell = output->shell;
	if (shell->slide_start) {   // how evenly the slide reaches the screen (logged at its end)
		long t = now_ms();
		if (shell->frame_last) {
			long d = t - shell->frame_last;
			shell->frame_sum += d;
			if (d > shell->frame_worst) shell->frame_worst = d;
			shell->frames++;
		}
		shell->frame_last = t;
	}
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(scene_output, &now);
}

static void output_request_state(struct wl_listener *listener, void *data) {
	struct output *output = wl_container_of(listener, output, request_state);
	const struct wlr_output_event_request_state *event = data;
	wlr_output_commit_state(output->wlr_output, event->state);
}

static void output_destroy(struct wl_listener *listener, void *data) {
	struct output *output = wl_container_of(listener, output, destroy);
	wl_list_remove(&output->frame.link);
	wl_list_remove(&output->request_state.link);
	wl_list_remove(&output->destroy.link);
	wl_list_remove(&output->link);
	free(output);
}

// the greeter started the session and faded out: hand the display over to it
static void greeter_done(void *data) {
	struct shell *shell = data;
	wl_display_terminate(shell->display);
}

static void handle_new_output(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, new_output);
	struct wlr_output *wlr_output = data;

	wlr_output_init_render(wlr_output, shell->allocator, shell->renderer);

	// Keep the mode the console already uses when it is available: no modeset, no flicker
	// between the boot animation, the login screen and the session.
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, true);
	// the mode the console is in (the kernel's video= choice, or what fbcon picked) when there
	// is one; the monitor's preferred mode otherwise
	struct wlr_output_mode *mode = wlr_output->current_mode;
	if (mode == NULL) {
		mode = wlr_output_preferred_mode(wlr_output);
	}
	if (mode != NULL) {
		wlr_output_state_set_mode(&state, mode);
	}
	// the modeset carries a first frame in the background colour: without a buffer, wlroots
	// presents an empty (black) one, a black flash between the console and us
	struct wlr_buffer *first = NULL;
	if (mode != NULL && wlr_output_configure_primary_swapchain(wlr_output, &state, &wlr_output->swapchain)) {
		first = wlr_swapchain_acquire(wlr_output->swapchain, NULL);
	}
	if (first != NULL) {
		struct wlr_render_pass *pass = wlr_renderer_begin_buffer_pass(shell->renderer, first, NULL);
		if (pass != NULL) {
			float bg[4];
			palette_rgba(PAL_BG, bg);
			wlr_render_pass_add_rect(pass, &(struct wlr_render_rect_options){
				.box = {.width = mode->width, .height = mode->height},
				.color = {.r = bg[0], .g = bg[1], .b = bg[2], .a = 1},
			});
			// the boot's shards, exactly where carbonian-splash left them: no frame without them
			struct handoff h;
			struct wlr_texture *shards = NULL;
			if (shell->handoff && handoff_load(&h, mode->width, mode->height)) {
				shards = wlr_texture_from_pixels(shell->renderer, DRM_FORMAT_ARGB8888,
					h.w * 4, h.w, h.h, h.px);
				if (shards != NULL) {
					wlr_render_pass_add_texture(pass, &(struct wlr_render_texture_options){
						.texture = shards,
						.dst_box = {.x = h.x, .y = h.y, .width = h.w, .height = h.h},
					});
				}
				handoff_free(&h);
			}
			if (wlr_render_pass_submit(pass)) {
				wlr_output_state_set_buffer(&state, first);
			}
			if (shards != NULL) wlr_texture_destroy(shards);
		}
		wlr_buffer_unlock(first);
	}
	if (!wlr_output_commit_state(wlr_output, &state) && first != NULL) {
		// should the backend refuse it, the plain modeset
		wlr_output_state_finish(&state);
		wlr_output_state_init(&state);
		wlr_output_state_set_enabled(&state, true);
		wlr_output_state_set_mode(&state, mode);
		wlr_output_commit_state(wlr_output, &state);
	}
	wlr_output_state_finish(&state);

	struct output *output = calloc(1, sizeof(*output));
	output->wlr_output = wlr_output;
	output->shell = shell;
	output->frame.notify = output_frame;
	wl_signal_add(&wlr_output->events.frame, &output->frame);
	output->request_state.notify = output_request_state;
	wl_signal_add(&wlr_output->events.request_state, &output->request_state);
	output->destroy.notify = output_destroy;
	wl_signal_add(&wlr_output->events.destroy, &output->destroy);
	wl_list_insert(&shell->outputs, &output->link);

	struct wlr_output_layout_output *l_output =
		wlr_output_layout_add_auto(shell->output_layout, wlr_output);
	struct wlr_scene_output *scene_output = wlr_scene_output_create(shell->scene, wlr_output);
	wlr_scene_output_layout_add_output(shell->scene_layout, l_output, scene_output);
	fit_background(shell);

	if (shell->frame_font == NULL && !shell->greeter_mode) {
		struct wlr_box box = screen_box(shell);
		shell->frame_font = text_font_create("JetBrains Mono", box.height / 60 > 12 ? box.height / 60 : 12);
	}
	if (shell->greeter_mode && shell->greeter == NULL) {
		struct wlr_box box = screen_box(shell);
		shell->greeter = greeter_create(wl_display_get_event_loop(shell->display),
			&shell->scene->tree, box.width, box.height, shell->handoff, greeter_done, shell);
	}
}

// ---- toplevels ----
//
// The session's terminal (the startup command's process) fills the screen. Any other window
// is a guest: it floats over it, centred, with half the screen's area (~71% of each side).

#define GUEST_SIDE 0.7071f

// The window's geometry inside its surface, as the client declared it (xdg_surface
// set_window_geometry). The protocol wants it inside the surface; a client that declares it
// past its own surface gets its whole surface instead, rather than being clipped and shifted.
static void window_geometry(struct toplevel *toplevel, struct wlr_box *geo) {
	struct wlr_xdg_surface *xs = toplevel->xdg_toplevel->base;
	struct wlr_box extents;
	wlr_surface_get_extends(xs->surface, &extents);   // (sic: the 0.18 name)
	const struct wlr_box *want = &xs->current.geometry;
	bool declared = want->width > 0 && want->height > 0;
	if (declared && want->x >= extents.x && want->y >= extents.y &&
			want->x + want->width <= extents.x + extents.width &&
			want->y + want->height <= extents.y + extents.height) {
		*geo = *want;
	} else if (declared) {
		*geo = extents;
	} else {
		wlr_xdg_surface_get_geometry(xs, geo);
	}
}

static int title_height(struct toplevel *toplevel) {
	return toplevel->frame ? frame_title_height(toplevel->frame) : 0;
}

// full screen: the window's geometry over the whole screen, no frame; a docked one only while
// its space is the one on screen (it slides with it)
static bool fullscreen_place(struct toplevel *toplevel, const struct dock_pane *pane) {
	if (!toplevel->fullscreen) return false;
	struct wlr_box box = screen_box(toplevel->shell), geo;
	window_geometry(toplevel, &geo);
	wlr_scene_node_set_enabled(&toplevel->frame_tree->node, pane == NULL || pane->window_active);
	wlr_scene_node_set_position(&toplevel->frame_tree->node, box.x, box.y);
	wlr_scene_node_set_position(&toplevel->scene_tree->node, -geo.x, -geo.y);
	return true;
}

// frame around the window's geometry; the frame centred, or at the corner when maximized
static void center_toplevel(struct toplevel *toplevel) {
	if (fullscreen_place(toplevel, NULL)) return;
	struct wlr_box box = screen_box(toplevel->shell);
	struct wlr_box geo;
	window_geometry(toplevel, &geo);
	int B = toplevel->frame ? FRAME_BORDER : 0, T = title_height(toplevel);
	if (toplevel->frame) frame_layout(toplevel->frame, geo.width, geo.height);
	int W = geo.width + 2 * B, H = geo.height + 2 * B + T;
	int x = toplevel->maximized ? box.x : box.x + (box.width - W) / 2;
	int y = toplevel->maximized ? box.y : box.y + (box.height - H) / 2;
	wlr_scene_node_set_position(&toplevel->frame_tree->node, x, y);
	wlr_scene_node_set_position(&toplevel->scene_tree->node, B - geo.x, B + T - geo.y);
}

// asks a docked guest for the size of its pane; the configure's serial, or 0 when it has it
static uint32_t dock_resize(struct toplevel *toplevel, const struct dock_pane *pane) {
	struct wlr_box r;
	dock_rect(toplevel->shell, pane, &r);
	int B = FRAME_BORDER, T = title_height(toplevel);
	int cw = r.width - 2 * B, ch = r.height - 2 * B - T;
	if (cw < 1 || ch < 1 || !toplevel->xdg_toplevel->base->initialized ||
			(cw == toplevel->dock_w && ch == toplevel->dock_h)) return 0;
	toplevel->dock_w = cw;
	toplevel->dock_h = ch;
	return wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, cw, ch);
}

// a docked guest sits over its pane (and shows only when its pane does); any other guest is centred
static void dock_place(struct toplevel *toplevel, const struct dock_pane *pane) {
	struct shell *shell = toplevel->shell;
	if (fullscreen_place(toplevel, pane)) return;   // its pane waits for it
	struct wlr_box r;
	dock_rect(shell, pane, &r);
	bool shown = pane->window_active && !(pane->zoomed && !pane->active) && r.width >= 160 && r.height >= 100;
	wlr_scene_node_set_enabled(&toplevel->frame_tree->node, shown);
	wlr_scene_node_set_enabled(&toplevel->scene_tree->node, !toplevel->console);
	if (toplevel->frame) {
		frame_set_console(toplevel->frame, toplevel->console);
		frame_set_maximized(toplevel->frame, pane->zoomed);
		frame_set_docked(toplevel->frame, true, pane->floating);
		frame_set_space(toplevel->frame, toplevel->home_window[0] != 0);
	}
	int B = FRAME_BORDER, T = title_height(toplevel);
	if (r.width - 2 * B < 1 || r.height - 2 * B - T < 1) return;
	dock_resize(toplevel, pane);
	struct wlr_box geo;
	window_geometry(toplevel, &geo);
	if (toplevel->frame) frame_layout(toplevel->frame, geo.width, geo.height);
	wlr_scene_node_set_position(&toplevel->frame_tree->node, r.x, r.y);
	wlr_scene_node_set_position(&toplevel->scene_tree->node, B - geo.x, B + T - geo.y);
}

static void place_toplevel(struct toplevel *toplevel) {
	if (toplevel->docked && toplevel->shell->dock != NULL) {
		const struct dock_pane *pane = dock_pane_by_id(toplevel->shell->dock, toplevel->pane);
		if (pane != NULL) {
			dock_place(toplevel, pane);
			return;
		}
	}
	center_toplevel(toplevel);
}

static struct toplevel *session_terminal(struct shell *shell) {
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (!top->floating && !top->sheet) return top;
	}
	return NULL;
}

// Every docked app has a console: its tmux pane. Showing it hides the app (only a handle is
// left over the pane's corner) and gives the keyboard to the terminal on that pane; going back
// shows the app and gives the keyboard to it.
static void set_console(struct toplevel *toplevel, bool console) {
	if (!toplevel->docked || toplevel->console == console) return;
	struct shell *shell = toplevel->shell;
	toplevel->console = console;
	place_toplevel(toplevel);
	if (console) {
		struct toplevel *term = session_terminal(shell);
		if (term != NULL) focus_toplevel(term);
		if (toplevel->frame) frame_set_focused(toplevel->frame, false);
	} else {
		focus_toplevel(toplevel);
	}
	dock_command(shell->dock, "select-pane", "-t", toplevel->pane, NULL);
}

// its pane is gone (or tmux is): an ordinary guest again, centred
static void undock(struct toplevel *toplevel) {
	toplevel->docked = false;
	toplevel->maximized = false;
	toplevel->console = false;
	wlr_scene_node_set_enabled(&toplevel->frame_tree->node, true);
	wlr_scene_node_set_enabled(&toplevel->scene_tree->node, true);
	if (toplevel->frame) frame_set_console(toplevel->frame, false);
	if (toplevel->frame) {
		frame_set_docked(toplevel->frame, false, false);
		frame_set_maximized(toplevel->frame, false);
	}
	wlr_xdg_toplevel_set_tiled(toplevel->xdg_toplevel, 0);
	wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, toplevel->restore_width, toplevel->restore_height);
	center_toplevel(toplevel);
}

static void dock_toggle_float(struct toplevel *toplevel) {
	if (toplevel->shell->dock != NULL) dock_float_pane(toplevel->shell->dock, toplevel->pane);
}

// A space of its own: tmux break-pane moves the guest's pane to a window of its own (the window
// keeps a new shell when the pane was its only one); back home, join-pane puts it next to the
// window it came from. Each switch of window slides (see the spaces below).
static void dock_toggle_space(struct toplevel *toplevel) {
	struct shell *shell = toplevel->shell;
	const struct dock_pane *pane = shell->dock ? dock_pane_by_id(shell->dock, toplevel->pane) : NULL;
	if (pane == NULL) return;
	const struct dock_state *st = dock_get(shell->dock);
	if (toplevel->home_window[0]) {
		bool home_exists = false;
		for (int i = 0; i < st->npanes; i++) {
			if (strcmp(st->panes[i].window, toplevel->home_window) == 0) home_exists = true;
		}
		if (home_exists) {
			dock_command(shell->dock, "join-pane", "-h", "-s", toplevel->pane, "-t", toplevel->home_window,
				";", "select-window", "-t", toplevel->home_window, NULL);
		}
		toplevel->home_window[0] = 0;    // its home is gone: this window is its home now
	} else {
		int in_window = 0;
		for (int i = 0; i < st->npanes; i++) {
			if (strcmp(st->panes[i].window, pane->window) == 0) in_window++;
		}
		snprintf(toplevel->home_window, sizeof toplevel->home_window, "%s", pane->window);
		if (in_window > 1) {
			dock_command(shell->dock, "break-pane", "-s", toplevel->pane, NULL);
		} else {
			dock_command(shell->dock, "split-window", "-d", "-t", toplevel->pane, ";", "break-pane", "-s", toplevel->pane, NULL);
		}
	}
	dock_refresh(shell->dock);
}

// every docked guest goes where its pane is (the ones sliding out stay with the picture), and
// the keyboard follows
static void dock_apply(struct shell *shell, const struct dock_state *st) {
	bool any = false;
	struct toplevel *top, *tmp;
	wl_list_for_each_safe(top, tmp, &shell->toplevels, link) {
		if (!top->docked) continue;
		if (top->leaving) {
			any = true;
			continue;
		}
		const struct dock_pane *pane = st->valid ? dock_pane_by_id(shell->dock, top->pane) : NULL;
		if (pane == NULL) {
			if (st->valid) undock(top);   // no answer at all (tmux gone) leaves things where they are
			continue;
		}
		any = true;
		dock_place(top, pane);
	}
	dock_sync_focus(shell, st);
	dock_poll(shell->dock, any);
}

// ---- spaces: the tmux windows of the session, side by side. When tmux switches windows the
// compositor takes a picture of the terminal at once (before foot draws the new window), and the
// picture slides out while the space on screen slides in, ease-in-out, like the Mac. ----

#define SLIDE_MS 560
#define DOTS_AFTER_MS 700

static float ease_in_out(float t) {
	return t < 0.5f ? 4 * t * t * t : 1 - powf(-2 * t + 2, 3) / 2;
}

// the terminal as it is now, without a copy: its current buffer, held by the picture (the
// terminal draws into new ones meanwhile; a copy of 1920x1080 costs a Pi 2 tens of ms)
static struct wlr_scene_buffer *picture_of(struct toplevel *term, struct wlr_scene_tree *parent) {
	struct wlr_surface *surface = term->xdg_toplevel->base->surface;
	if (surface->buffer == NULL) return NULL;
	struct wlr_scene_buffer *pic = wlr_scene_buffer_create(parent, &surface->buffer->base);
	if (pic == NULL) return NULL;
	wlr_scene_buffer_set_dest_size(pic, surface->current.width, surface->current.height);
	wlr_scene_buffer_set_opaque_region(pic, &surface->opaque_region);
	int x, y;
	wlr_scene_node_coords(&term->scene_tree->node, &x, &y);
	wlr_scene_node_set_position(&pic->node, x, y);
	return pic;
}

static void put_pixel(struct canvas *c, int x, int y, uint32_t rgb, float alpha) {
	if (x < 0 || y < 0 || x >= c->width || y >= c->height || alpha <= 0) return;
	if (alpha > 1) alpha = 1;
	uint32_t *p = &c->data[y * c->width + x];
	float da = ((*p >> 24) & 0xff) / 255.0f;
	float out_a = alpha + da * (1 - alpha);
	uint32_t res = 0;
	for (int sh = 0; sh < 24; sh += 8) {      // premultiplied "over"
		float sc = ((rgb >> sh) & 0xff) / 255.0f * alpha;
		float dc = ((*p >> sh) & 0xff) / 255.0f;
		res |= (uint32_t)lroundf((sc + dc * (1 - alpha)) * 255) << sh;
	}
	*p = res | (uint32_t)lroundf(out_a * 255) << 24;
}

// a filled circle with a soft edge
static void disc(struct canvas *c, float cx, float cy, float r, uint32_t rgb, float alpha) {
	for (int y = (int)(cy - r - 1); y <= (int)(cy + r + 1); y++) {
		for (int x = (int)(cx - r - 1); x <= (int)(cx + r + 1); x++) {
			float d = hypotf(x + 0.5f - cx, y + 0.5f - cy);
			float cover = r + 0.5f - d;
			if (cover > 0) put_pixel(c, x, y, rgb, alpha * (cover > 1 ? 1 : cover));
		}
	}
}

// where tmux's status line is on screen (y of its row), when tmux has said
static bool status_row(struct shell *shell, const struct dock_state *st, int *y) {
	if (!st->valid || st->cell_h <= 0) return false;
	struct wlr_box screen = screen_box(shell);
	int ox, oy;
	dock_grid_origin(shell->dock, screen.width, screen.height, &ox, &oy);
	*y = screen.y + oy + (st->status_top ? 0 : st->rows - 1) * st->cell_h;
	return true;
}

// a band of a texture into a canvas the band's size (opaque), as a new picture of it
static bool band_copy(struct canvas *c, struct wlr_texture *tex, int y) {
	if (tex == NULL || y < 0 || y + c->height > (int)tex->height) return false;
	int w = c->width < (int)tex->width ? c->width : (int)tex->width;
	if (!wlr_texture_read_pixels(tex, &(struct wlr_texture_read_pixels_options){
			.data = c->data, .format = DRM_FORMAT_ARGB8888, .stride = (uint32_t)c->stride,
			.src_box = {0, y, w, c->height}})) return false;
	for (size_t i = 0; i < (size_t)c->width * c->height; i++) c->data[i] |= 0xff000000u;
	canvas_commit(c);
	return true;
}

// the terminal drew again: the still status row copies its latest pixels (a band: holding the
// terminal's buffer instead would make each of its frames a new texture, a full upload)
static void status_update(struct shell *shell) {
	struct toplevel *term = terminal_toplevel(shell);
	if (shell->status == NULL || term == NULL || shell->status_seen == shell->term_commits) return;
	shell->status_seen = shell->term_commits;
	band_copy(shell->status, wlr_surface_get_texture(term->xdg_toplevel->base->surface), shell->status_row_y);
}

// The status line stays still while the spaces slide, like the Mac's menu bar: the picture of
// the outgoing space is cut above it, and the terminal's own status row is shown on top, fixed,
// copied from its live buffer (so it shows the space coming in as soon as tmux draws it).
static void status_hold(struct shell *shell, const struct dock_state *st) {
	int y;
	struct toplevel *term = terminal_toplevel(shell);
	if (shell->status != NULL || shell->snap == NULL || term == NULL || !status_row(shell, st, &y)) return;
	int tx, ty;
	wlr_scene_node_coords(&term->scene_tree->node, &tx, &ty);
	tx -= shell->live->node.x;   // the space coming in waits off screen: the band stays put
	ty -= shell->live->node.y;
	// the band: the status row out to the screen's edge (an underline can reach past the cell)
	int w = shell->snap->buffer->width, h = shell->snap->buffer->height, row = y - ty;
	int b0 = st->status_top ? 0 : row, b1 = st->status_top ? row + st->cell_h : h;
	if (b0 < 0 || b1 > h || b1 <= b0) return;
	struct wlr_client_buffer *held = wlr_client_buffer_get(shell->snap->buffer);
	shell->status = canvas_create(shell->above, w, b1 - b0);
	shell->status_row_y = b0;
	shell->status_seen = shell->term_commits;   // the picture's band until the terminal draws again
	canvas_set_position(shell->status, tx, ty + b0);
	if (held == NULL || !band_copy(shell->status, held->texture, b0)) {
		canvas_destroy(shell->status);
		shell->status = NULL;
		return;
	}
	// the picture without the band
	struct wlr_scene_buffer *pic = shell->snap;
	int k0 = st->status_top ? b1 : 0, k1 = st->status_top ? h : b0;
	wlr_scene_buffer_set_source_box(pic, &(struct wlr_fbox){0, k0, w, k1 - k0});
	wlr_scene_buffer_set_dest_size(pic, w, k1 - k0);
	wlr_scene_node_set_position(&pic->node, pic->node.x, pic->node.y + k0);
}

// ---- pictures for the overview: a space as it was, small ----

static void free_pixels(pixman_image_t *image, void *data) {
	free(data);
}

// A small picture of textures drawn on the GPU, kept there: the first part fills a full_w x full_h
// frame, the others go where they are in it. A buffer with one lock (the caller's), or NULL when
// the renderer cannot. It is not read back: a read back waits for the GPU (1.2-1.5 s in the VM
// for the widgets, hundreds of ms on a Pi 2); the scene shows it, scaled, as it is.
static struct wlr_buffer *gpu_small(struct shell *shell, int full_w, int full_h,
		const struct thumb_part *parts, int n, int w, int h) {
	if (w <= 0 || h <= 0 || full_w <= 0 || full_h <= 0 || n < 1 || parts[0].tex == NULL) return NULL;
	if (wl_list_empty(&shell->outputs)) return NULL;
	struct output *out = wl_container_of(shell->outputs.next, out, link);
	if (out->wlr_output->swapchain == NULL) return NULL;
	struct wlr_buffer *buf = wlr_allocator_create_buffer(shell->allocator, w, h, &out->wlr_output->swapchain->format);
	if (buf == NULL) return NULL;
	wlr_buffer_lock(buf);
	wlr_buffer_drop(buf);   // alive while locked
	struct wlr_render_pass *pass = wlr_renderer_begin_buffer_pass(shell->renderer, buf, NULL);
	if (pass == NULL) {
		wlr_buffer_unlock(buf);
		return NULL;
	}
	double sx = (double)w / full_w, sy = (double)h / full_h;
	for (int i = 0; i < n; i++) {
		struct wlr_texture *t = parts[i].tex;
		if (t == NULL) continue;
		int x0 = (int)lround(parts[i].x * sx), y0 = (int)lround(parts[i].y * sy);
		int x1 = (int)lround((parts[i].x + (int)t->width) * sx), y1 = (int)lround((parts[i].y + (int)t->height) * sy);
		if (x1 <= x0 || y1 <= y0) continue;
		wlr_render_pass_add_texture(pass, &(struct wlr_render_texture_options){
			.texture = t, .dst_box = {x0, y0, x1 - x0, y1 - y0},
			.filter_mode = WLR_SCALE_FILTER_BILINEAR,
			.blend_mode = i == 0 ? WLR_RENDER_BLEND_MODE_NONE : WLR_RENDER_BLEND_MODE_PREMULTIPLIED,
		});
	}
	if (!wlr_render_pass_submit(pass)) {
		wlr_buffer_unlock(buf);
		return NULL;
	}
	return buf;
}

// the same, read back as an image: only where pixels are needed on the CPU (a guest's frame inside
// a text preview); the read back waits for the GPU
static pixman_image_t *gpu_thumb(struct shell *shell, int full_w, int full_h,
		const struct thumb_part *parts, int n, int w, int h) {
	struct wlr_buffer *buf = gpu_small(shell, full_w, full_h, parts, n, w, h);
	if (buf == NULL) return NULL;
	pixman_image_t *img = NULL;
	struct wlr_texture *tex = wlr_texture_from_buffer(shell->renderer, buf);
	if (tex != NULL) {
		img = pixman_image_create_bits(PIXMAN_a8r8g8b8, w, h, NULL, 0);
		uint32_t *data = pixman_image_get_data(img);
		if (wlr_texture_read_pixels(tex, &(struct wlr_texture_read_pixels_options){
				.data = data, .format = DRM_FORMAT_ARGB8888,
				.stride = (uint32_t)pixman_image_get_stride(img), .src_box = {0, 0, w, h}})) {
			for (size_t i = 0; i < (size_t)w * h; i++) data[i] |= 0xff000000u;
		} else {
			pixman_image_unref(img);
			img = NULL;
		}
		wlr_texture_destroy(tex);
	}
	wlr_buffer_unlock(buf);
	return img;
}

// a client's buffer as an opaque image (ours), or NULL
static pixman_image_t *texture_image(struct wlr_texture *tex) {
	if (tex == NULL || tex->width == 0 || tex->height == 0) return NULL;
	int w = (int)tex->width, h = (int)tex->height;
	uint32_t *data = malloc((size_t)w * h * 4);
	if (data == NULL) return NULL;
	if (!wlr_texture_read_pixels(tex, &(struct wlr_texture_read_pixels_options){
			.data = data, .format = DRM_FORMAT_ARGB8888, .stride = (uint32_t)w * 4,
			.src_box = {0, 0, w, h}})) {
		free(data);
		return NULL;
	}
	for (size_t i = 0; i < (size_t)w * h; i++) data[i] |= 0xff000000u;
	pixman_image_t *img = pixman_image_create_bits(PIXMAN_a8r8g8b8, w, h, data, w * 4);
	pixman_image_set_destroy_function(img, free_pixels, data);
	return img;
}

static pixman_image_t *scaled_image(pixman_image_t *src, int w) {
	int sw = pixman_image_get_width(src), shh = pixman_image_get_height(src), h = w * shh / sw;
	pixman_image_t *dst = pixman_image_create_bits(PIXMAN_a8r8g8b8, w, h, NULL, 0);
	pixman_transform_t t;
	pixman_transform_init_scale(&t, pixman_double_to_fixed((double)sw / w), pixman_double_to_fixed((double)shh / h));
	pixman_image_set_transform(src, &t);
	pixman_image_set_filter(src, PIXMAN_FILTER_GOOD, NULL, 0);
	pixman_image_composite32(PIXMAN_OP_SRC, src, NULL, dst, 0, 0, 0, 0, 0, 0, w, h);
	pixman_image_set_transform(src, NULL);
	return dst;
}

// the space on screen, small: the terminal, and the docked guests where they are over it
static struct wlr_buffer *space_picture(struct shell *shell) {
	struct toplevel *term = terminal_toplevel(shell);
	if (term == NULL) return NULL;
	struct wlr_texture *base = wlr_surface_get_texture(term->xdg_toplevel->base->surface);
	if (base == NULL || base->width == 0) return NULL;
	{   // on the GPU, small: the terminal, and the docked guests over it
		struct thumb_part parts[1 + DOCK_MAX_PANES] = {{base, 0, 0}};
		int n = 1, tx, ty;
		wlr_scene_node_coords(&term->scene_tree->node, &tx, &ty);
		struct toplevel *top;
		wl_list_for_each_reverse(top, &shell->toplevels, link) {
			if (n == 1 + DOCK_MAX_PANES) break;
			if (!top->docked || top->console || !top->frame_tree->node.enabled ||
					top->frame_tree->node.parent != shell->live) continue;
			int gx, gy;
			wlr_scene_node_coords(&top->scene_tree->node, &gx, &gy);
			parts[n++] = (struct thumb_part){wlr_surface_get_texture(top->xdg_toplevel->base->surface), gx - tx, gy - ty};
		}
		struct wlr_buffer *small = gpu_small(shell, (int)base->width, (int)base->height, parts, n,
			OVERVIEW_THUMB_W, OVERVIEW_THUMB_W * (int)base->height / (int)base->width);
		if (small != NULL) return small;
	}
	pixman_image_t *full = texture_image(wlr_surface_get_texture(term->xdg_toplevel->base->surface));
	if (full == NULL) return NULL;
	int tx, ty;
	wlr_scene_node_coords(&term->scene_tree->node, &tx, &ty);
	struct toplevel *top;
	wl_list_for_each_reverse(top, &shell->toplevels, link) {   // bottom up, as they are stacked
		if (!top->docked || top->console || !top->frame_tree->node.enabled ||
				top->frame_tree->node.parent != shell->live) continue;
		pixman_image_t *g = texture_image(wlr_surface_get_texture(top->xdg_toplevel->base->surface));
		if (g == NULL) continue;
		int gx, gy;
		wlr_scene_node_coords(&top->scene_tree->node, &gx, &gy);
		pixman_image_composite32(PIXMAN_OP_SRC, g, NULL, full, 0, 0, 0, 0, gx - tx, gy - ty,
			pixman_image_get_width(g), pixman_image_get_height(g));
		pixman_image_unref(g);
	}
	pixman_image_t *small = scaled_image(full, OVERVIEW_THUMB_W);
	pixman_image_unref(full);
	struct wlr_buffer *buf = image_buffer(small);
	pixman_image_unref(small);
	return buf;
}

// the dots: a pill in the middle of the status line, one dot per space, the one on screen
// lilac and larger
static void draw_dots(struct shell *shell, const struct dock_state *st, int count, int active) {
	if (shell->dots) {
		canvas_destroy(shell->dots);
		shell->dots = NULL;
	}
	if (count < 2) return;
	const int d = 8, gap = 10, pad = 6;
	int w = 2 * pad + count * d + (count - 1) * gap, h = 2 * pad + d;
	struct canvas *c = canvas_create(shell->above, w, h);
	canvas_clear(c);
	for (int x = 0; x < w; x++) {               // the pill: two half discs and a band
		for (int y = 0; y < h; y++) {
			float r = h / 2.0f, cx = x < r ? r : x > w - r ? w - r : x + 0.5f;
			float dist = hypotf(x + 0.5f - cx, y + 0.5f - r);
			float cover = r - dist;
			if (cover > 0) put_pixel(c, x, y, pal.surface, 0.86f * (cover > 1 ? 1 : cover));
		}
	}
	for (int i = 0; i < count; i++) {
		float cx = pad + i * (d + gap) + d / 2.0f, cy = h / 2.0f;
		if (i == active) disc(c, cx, cy, d * 0.62f, PAL_HIGHLIGHT, 1);
		else disc(c, cx, cy, d * 0.5f, PAL_MUTED, 1);
	}
	canvas_commit(c);
	struct wlr_box screen = screen_box(shell);
	int y;
	if (status_row(shell, st, &y)) y += (st->cell_h - h) / 2;
	else y = screen.y + screen.height - h - 28;
	canvas_set_position(c, screen.x + (screen.width - w) / 2, y);
	canvas_set_opacity(c, 0);
	shell->dots = c;
}

// A guest whose pane went to the space coming in moves there once it has drawn itself at the
// new size, so it never slides in stretched or cut; until then it stays with the picture.
static void slide_arrive(struct toplevel *top) {
	struct shell *shell = top->shell;
	top->arriving = false;
	top->leaving = false;
	wlr_scene_node_reparent(&top->frame_tree->node, shell->live);
	const struct dock_pane *pane = dock_pane_by_id(shell->dock, top->pane);
	if (pane != NULL) dock_place(top, pane);
}

static void slide_go(struct shell *shell) {
	shell->slide_hold = false;
	shell->slide_start = now_ms();
	wl_event_source_timer_update(shell->slide_timer, 1);
}

static void slide_arrive_all(struct shell *shell) {
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (top->arriving) slide_arrive(top);
	}
	if (shell->slide_hold) slide_go(shell);
}

// a guest committed: if it was waiting for its new size, it may come in now
static void slide_guest_commit(struct toplevel *top) {
	if (!top->arriving || top->xdg_toplevel->base->current.configure_serial < top->arrive_serial) return;
	struct shell *shell = top->shell;
	slide_arrive(top);
	struct toplevel *other;
	wl_list_for_each(other, &shell->toplevels, link) {
		if (other->arriving) return;
	}
	if (shell->slide_hold) slide_go(shell);
}

static void slide_finish(struct shell *shell) {
	if (shell->slide_start && shell->frames > 0 && access("/tmp/carbonian-debug-slide", F_OK) == 0) {
		fprintf(stderr, "slide: %d frames, %.1f ms apart on average, worst %ld ms\n", shell->frames,
			(double)shell->frame_sum / shell->frames, shell->frame_worst);
	}
	shell->frames = 0;
	shell->frame_last = shell->frame_sum = shell->frame_worst = 0;
	shell->slide_pending = false;
	shell->slide_hold = false;
	shell->slide_start = 0;
	if (shell->snap) {
		wlr_scene_node_destroy(&shell->snap->node);
		shell->snap = NULL;
	}
	if (shell->status) {
		canvas_destroy(shell->status);
		shell->status = NULL;
	}
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (top->leaving) {
			wlr_scene_node_reparent(&top->frame_tree->node, shell->live);
			top->leaving = false;
		}
		top->arriving = false;
	}
	wlr_scene_node_set_position(&shell->leaving->node, 0, 0);
	wlr_scene_node_set_position(&shell->live->node, 0, 0);
	wlr_scene_node_set_enabled(&shell->live->node, true);
	shell->slide_from = 0;
	if (shell->dock) dock_apply(shell, dock_get(shell->dock));   // the ones that left hide now
}

static int slide_tick(void *data) {
	struct shell *shell = data;
	long now = now_ms();
	bool more = false;
	if (shell->slide_pending) {
		if (now > shell->slide_deadline) slide_finish(shell);
		else more = true;
	}
	if (shell->slide_hold) {   // a guest coming in is late with its new size: it comes as it is
		if (now > shell->slide_hold_until) slide_arrive_all(shell);
		more = true;
	}
	status_update(shell);
	if (shell->slide_start) {
		float t = (now - shell->slide_start) / (float)SLIDE_MS;
		if (t > 1) t = 1;
		float e = ease_in_out(t);
		int W = screen_box(shell).width, from = shell->slide_from;
		int out = (int)lroundf(from + (-shell->slide_dir * W - from) * e);   // a swipe left it at `from`
		wlr_scene_node_set_position(&shell->leaving->node, out, 0);
		wlr_scene_node_set_position(&shell->live->node, out + shell->slide_dir * W, 0);
		if (t >= 1) slide_finish(shell);
		else more = true;
	}
	if (shell->dots) {
		long in = now - shell->dots_start, out = shell->dots_until - now;
		float a = in < 180 ? in / 180.0f : out < 350 ? out / 350.0f : 1;
		if (out <= 0) {
			canvas_destroy(shell->dots);
			shell->dots = NULL;
		} else {
			canvas_set_opacity(shell->dots, a < 0 ? 0 : a);
			more = true;
		}
	}
	if (more) wl_event_source_timer_update(shell->slide_timer, 16);
	return 0;
}

// tmux said the session switched windows: the picture now, the direction with the answer
static void slide_begin(void *data) {
	struct shell *shell = data;
	if (access("/tmp/carbonian-debug-slide", F_OK) == 0) {
		fprintf(stderr, "slide_begin: window %d, pending %d, start %ld\n", shell->window_index,
			shell->slide_pending, shell->slide_start);
	}
	if (shell->greeter != NULL) return;
	if (shell->slide_pending || shell->slide_hold || shell->slide_start) slide_finish(shell);   // a switch on a switch
	struct toplevel *term = terminal_toplevel(shell);
	if (term == NULL) return;
	// a swipe may have the space part way out: the picture is taken where it would be at rest,
	// and the outgoing side starts where the space was
	shell->slide_from = shell->live->node.x;
	wlr_scene_node_set_position(&shell->live->node, 0, 0);
	if (shell->overview == NULL && shell->frame_font != NULL) {
		shell->overview = overview_create(wl_display_get_event_loop(shell->display), shell->above, shell->frame_font);
	}
	if (shell->overview != NULL && shell->window_index >= 0) {   // for the overview: as it was left
		overview_keep(shell->overview, shell->window_index, space_picture(shell));
	}
	if (shell->swipe_timer) wl_event_source_timer_update(shell->swipe_timer, 0);
	wlr_scene_node_set_position(&shell->live->node, 0, 0);
	wlr_scene_node_set_position(&shell->leaving->node, shell->slide_from, 0);
	shell->snap = picture_of(term, shell->leaving);
	if (shell->snap == NULL) {
		wlr_scene_node_set_position(&shell->leaving->node, 0, 0);
		shell->slide_from = 0;
		return;
	}
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {   // the guests on screen go with the picture
		if (top->docked && top->frame_tree->node.enabled && top->frame_tree->node.parent == shell->live) {
			wlr_scene_node_reparent(&top->frame_tree->node, shell->leaving);
			top->leaving = true;
		}
	}
	wlr_scene_node_set_enabled(&shell->live->node, false);   // the picture covers until we know the way
	shell->slide_pending = true;
	shell->slide_deadline = now_ms() + 300;
	wl_event_source_timer_update(shell->slide_timer, 16);
}

// with tmux's answer: which window is on screen now, so which way to slide
static void slide_follow(struct shell *shell, const struct dock_state *st) {
	if (!st->valid) return;
	int active = -1, count = 0, pos = 0;
	int seen[DOCK_MAX_PANES];
	for (int i = 0; i < st->npanes; i++) {
		if (st->panes[i].window_active) active = st->panes[i].window_index;
		bool dup = false;
		for (int j = 0; j < count; j++) dup |= seen[j] == st->panes[i].window_index;
		if (!dup) seen[count++] = st->panes[i].window_index;
	}
	for (int j = 0; j < count; j++) pos += seen[j] < active;
	int before = shell->window_index;
	shell->window_index = active;
	if (access("/tmp/carbonian-debug-slide", F_OK) == 0 && shell->slide_pending) {
		fprintf(stderr, "slide_follow: %d -> %d\n", before, active);
	}
	if (!shell->slide_pending) return;
	if (before < 0 || active < 0 || active == before) {
		slide_finish(shell);
		return;
	}
	shell->slide_pending = false;
	shell->slide_dir = active > before ? 1 : -1;
	// a guest whose pane went to the new window (a space of its own, or home) comes in with it,
	// once it has its new size: the slide waits for it (a little)
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (!top->leaving) continue;
		const struct dock_pane *pane = dock_pane_by_id(shell->dock, top->pane);
		if (pane == NULL || !pane->window_active) continue;
		uint32_t serial = dock_resize(top, pane);
		if (serial == 0) {
			slide_arrive(top);
		} else {
			top->arriving = true;
			top->arrive_serial = serial;
			shell->slide_hold = true;
		}
	}
	int W = screen_box(shell).width;
	wlr_scene_node_set_position(&shell->live->node, shell->slide_dir * W, 0);   // off screen yet
	wlr_scene_node_set_enabled(&shell->live->node, true);
	status_hold(shell, st);
	draw_dots(shell, st, count, pos);
	shell->dots_start = now_ms();
	shell->dots_until = shell->dots_start + SLIDE_MS + DOTS_AFTER_MS + 250;
	if (shell->slide_hold) {
		shell->slide_hold_until = now_ms() + 250;
		wl_event_source_timer_update(shell->slide_timer, 1);
	} else {
		slide_go(shell);
	}
}

// tmux answered: the guests go where their panes are, and a switch of window slides
static void shell_dock_update(void *data, const struct dock_state *st) {
	struct shell *shell = data;
	dock_apply(shell, st);
	slide_follow(shell, st);
	if (shell->handles != NULL) pane_handles_new_layout(shell->handles);
	handles_follow(shell);
	if (shell->seat->pointer_state.focused_surface == NULL) process_cursor_motion(shell, (uint32_t)now_ms());
}

static void toggle_maximize(struct toplevel *toplevel) {
	if (toplevel->docked) {   // the tmux zoom
		dock_command(toplevel->shell->dock, "resize-pane", "-Z", "-t", toplevel->pane, NULL);
		dock_refresh(toplevel->shell->dock);
		return;
	}
	if (!toplevel->floating) return;
	struct wlr_box box = screen_box(toplevel->shell);
	int B = toplevel->frame ? FRAME_BORDER : 0, T = title_height(toplevel);
	toplevel->maximized = !toplevel->maximized;
	wlr_xdg_toplevel_set_maximized(toplevel->xdg_toplevel, toplevel->maximized);
	if (toplevel->maximized) {
		wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, box.width - 2 * B, box.height - 2 * B - T);
	} else {
		wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, toplevel->restore_width, toplevel->restore_height);
	}
	if (toplevel->frame) frame_set_maximized(toplevel->frame, toplevel->maximized);
}

// ---- the terminal fades in: the login screen faded out to the same background, and the
// console in between shows that colour too (cleared, palette entry 0), so nothing flashes ----

#define FADE_IN_MS 350

static long now_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static void set_buffer_opacity(struct wlr_scene_buffer *buffer, int sx, int sy, void *data) {
	wlr_scene_buffer_set_opacity(buffer, *(float *)data);
}

static int fade_step(void *data) {
	struct toplevel *toplevel = data;
	float t = (float)(now_ms() - toplevel->fade_start) / FADE_IN_MS;
	if (t > 1) t = 1;
	float o = t * t * (3 - 2 * t);   // smoothstep
	wlr_scene_node_for_each_buffer(&toplevel->scene_tree->node, set_buffer_opacity, &o);
	if (t < 1) {
		wl_event_source_timer_update(toplevel->fade, 16);
	} else {
		wl_event_source_remove(toplevel->fade);
		toplevel->fade = NULL;
	}
	return 0;
}

static void start_fade_in(struct toplevel *toplevel) {
	float zero = 0;
	wlr_scene_node_for_each_buffer(&toplevel->scene_tree->node, set_buffer_opacity, &zero);
	toplevel->fade_start = now_ms();
	toplevel->fade = wl_event_loop_add_timer(wl_display_get_event_loop(toplevel->shell->display), fade_step, toplevel);
	wl_event_source_timer_update(toplevel->fade, 16);
}

static void toplevel_map(struct wl_listener *listener, void *data) {
	struct toplevel *toplevel = wl_container_of(listener, toplevel, map);
	static bool first_terminal = true;
	if (!toplevel->floating && !toplevel->sheet && first_terminal) {
		first_terminal = false;
		start_fade_in(toplevel);
	}
	if (toplevel->floating) {
		place_toplevel(toplevel);
	}
	wl_list_insert(&toplevel->shell->toplevels, &toplevel->link);
	if (toplevel->sheet) {
		sheet_mapped(toplevel);
		return;
	}
	focus_toplevel(toplevel);
	if (toplevel->docked) dock_refresh(toplevel->shell->dock);
}

static void toplevel_unmap(struct wl_listener *listener, void *data) {
	struct toplevel *toplevel = wl_container_of(listener, toplevel, unmap);
	wl_list_remove(&toplevel->link);
	if (toplevel->sheet) sheet_gone(toplevel);
	// give the keyboard to the next one down that shows (not an app behind its console)
	struct toplevel *next;
	wl_list_for_each(next, &toplevel->shell->toplevels, link) {
		if (!next->console) {
			focus_toplevel(next);
			break;
		}
	}
}

// Does the client draw its own title bar? The protocols say: it chose client-side in the KDE
// server-decoration protocol, or its window geometry starts inside its buffer (a shadow).
// Never which app it is (docs/vision.md, principle 8).
static bool client_draws_bar(struct toplevel *toplevel) {
	struct wlr_surface *surface = toplevel->xdg_toplevel->base->surface;
	struct wlr_server_decoration *deco;
	wl_list_for_each(deco, &toplevel->shell->server_decorations->decorations, link) {
		if (deco->surface == surface) {
			if (deco->mode == WLR_SERVER_DECORATION_MANAGER_MODE_CLIENT) return true;
			break;
		}
	}
	struct wlr_box geo;
	window_geometry(toplevel, &geo);
	return geo.x > 0 || geo.y > 0;
}

// the app's own minimize: back to its pane's console
static void toplevel_request_minimize(struct wl_listener *listener, void *data) {
	struct toplevel *toplevel = wl_container_of(listener, toplevel, request_minimize);
	set_console(toplevel, true);
}

static void toplevel_commit(struct wl_listener *listener, void *data) {
	struct toplevel *toplevel = wl_container_of(listener, toplevel, commit);
	if (!toplevel->floating && !toplevel->sheet) toplevel->shell->term_commits++;
	if (toplevel->xdg_toplevel->base->initial_commit) {
		struct wlr_box box = screen_box(toplevel->shell);
		pid_t pid = 0;
		wl_client_get_credentials(wl_resource_get_client(toplevel->xdg_toplevel->resource), &pid, NULL, NULL);
		toplevel->floating = toplevel->shell->child != 0 && pid != toplevel->shell->child;
		struct sheet *sheet = sheet_of_pid(toplevel->shell, pid);
		if (sheet != NULL) {
			sheet_configure(sheet, toplevel);
		} else if (toplevel->floating) {
			if (toplevel->shell->frame_font != NULL) {
				toplevel->frame = frame_create(toplevel->frame_tree, toplevel->shell->frame_font,
					wl_display_get_event_loop(toplevel->shell->display));
				frame_set_title(toplevel->frame, toplevel->xdg_toplevel->title);
			}
			// the whole frame takes half the screen's area
			int B = toplevel->frame ? FRAME_BORDER : 0, T = title_height(toplevel);
			toplevel->restore_width = (int)(box.width * GUEST_SIDE) - 2 * B;
			toplevel->restore_height = (int)(box.height * GUEST_SIDE) - 2 * B - T;
			int init_w = toplevel->restore_width, init_h = toplevel->restore_height;
			// a dialog (it has a parent, or its size is fixed: a message box, a question) keeps the
			// size it asks for, centred, and is not docked: it is a moment, not a pane's app
			struct wlr_xdg_toplevel_state *cur = &toplevel->xdg_toplevel->current;
			bool dialog = toplevel->xdg_toplevel->parent != NULL || (cur->min_width > 0 &&
				cur->min_width == cur->max_width && cur->min_height == cur->max_height);
			if (dialog) {
				init_w = init_h = 0;      // the client's own size
				toplevel->restore_width = toplevel->restore_height = 0;
				if (toplevel->frame != NULL) frame_set_dialog(toplevel->frame, true);
			}
			if (!dialog && toplevel->frame != NULL && toplevel->shell->dock != NULL &&
					dock_refresh_sync(toplevel->shell->dock)) {
				// started from a tmux pane? then it lives there
				const struct dock_pane *pane = dock_find_pane(toplevel->shell->dock, pid);
				if (pane != NULL) {
					struct wlr_box r;
					dock_rect(toplevel->shell, pane, &r);
					toplevel->docked = true;
					snprintf(toplevel->pane, sizeof toplevel->pane, "%s", pane->id);
					wlr_xdg_toplevel_set_tiled(toplevel->xdg_toplevel, WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT);
					if (r.width - 2 * B > 0 && r.height - 2 * B - T > 0) {
						init_w = r.width - 2 * B;
						init_h = r.height - 2 * B - T;
					}
					toplevel->dock_w = init_w;
					toplevel->dock_h = init_h;
				}
			}
			wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, init_w, init_h);
			if (!toplevel->docked) {   // a guest of its own does not belong to a space
				wlr_scene_node_reparent(&toplevel->frame_tree->node, toplevel->shell->above);
			}
			if (toplevel->xdg_toplevel->requested.fullscreen) set_fullscreen(toplevel, true);
		} else {
			wlr_xdg_toplevel_set_maximized(toplevel->xdg_toplevel, true);
			wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, box.width, box.height);
			wlr_scene_node_set_position(&toplevel->frame_tree->node, box.x, box.y);
		}
	} else if (toplevel->floating && toplevel->xdg_toplevel->base->surface->mapped) {
		slide_guest_commit(toplevel);
		if (toplevel->arriving) return;   // stays as it was, with the picture, until it has its size
		if (toplevel->frame != NULL && client_draws_bar(toplevel) != frame_minimal(toplevel->frame)) {
			frame_set_minimal(toplevel->frame, !frame_minimal(toplevel->frame));
		}
		place_toplevel(toplevel);   // it may have picked another size
	}
}

static void toplevel_request_state(struct wl_listener *listener, void *data) {
	// the terminal is always full screen: it gets the same configure again
	struct toplevel *toplevel = wl_container_of(listener, toplevel, request_maximize);
	if (toplevel->docked) {   // the pane decides the size; the app's own maximize is the tmux zoom
		const struct dock_pane *pane = dock_pane_by_id(toplevel->shell->dock, toplevel->pane);
		if (pane != NULL && toplevel->xdg_toplevel->requested.maximized != pane->zoomed) {
			toggle_maximize(toplevel);
		}
		if (toplevel->xdg_toplevel->base->initialized) wlr_xdg_surface_schedule_configure(toplevel->xdg_toplevel->base);
		return;
	}
	if (toplevel->floating && toplevel->xdg_toplevel->base->initialized &&
			toplevel->xdg_toplevel->requested.maximized != toplevel->maximized) {
		toggle_maximize(toplevel);
		return;
	}
	if (toplevel->xdg_toplevel->base->initialized) {
		wlr_xdg_surface_schedule_configure(toplevel->xdg_toplevel->base);
	}
}

// Full screen, as the app asks (a game, a video), the way a Mac does it: a docked app goes to a
// space of its own, to the right, and takes the whole screen there, status line included; the
// other spaces are still there (Super+Left/Right, Alt+1..9) and it slides with its own. Back, it
// goes home next to the panes it left, its pane's size again. A guest of its own has no space:
// it covers the screen, over everything, until it comes back. The session's terminal is always
// full screen already.
static void set_fullscreen(struct toplevel *toplevel, bool on) {
	struct shell *shell = toplevel->shell;
	if (!toplevel->floating || toplevel->sheet || toplevel->fullscreen == on) {
		if (toplevel->xdg_toplevel->base->initialized) wlr_xdg_surface_schedule_configure(toplevel->xdg_toplevel->base);
		return;
	}
	toplevel->fullscreen = on;
	wlr_xdg_toplevel_set_fullscreen(toplevel->xdg_toplevel, on);
	if (toplevel->frame) frame_set_hidden(toplevel->frame, on);
	const struct dock_pane *pane = toplevel->docked && shell->dock ? dock_pane_by_id(shell->dock, toplevel->pane) : NULL;
	if (on) {
		struct wlr_box box = screen_box(shell);
		if (pane != NULL) {
			if (pane->home[0] == 0 && toplevel->home_window[0] == 0) {   // not in a space of its own yet
				dock_space_pane(shell->dock, toplevel->pane);
				toplevel->fs_spaced = true;
			}
		} else {
			toplevel->fs_from = toplevel->frame_tree->node.parent;
			wlr_scene_node_reparent(&toplevel->frame_tree->node, shell->above);
			wlr_scene_node_raise_to_top(&toplevel->frame_tree->node);
		}
		wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, box.width, box.height);
	} else {
		if (toplevel->fs_from) wlr_scene_node_reparent(&toplevel->frame_tree->node, toplevel->fs_from);
		toplevel->fs_from = NULL;
		if (toplevel->docked) {
			if (toplevel->fs_spaced && pane != NULL && pane->home[0]) dock_space_pane(shell->dock, toplevel->pane);
			toplevel->fs_spaced = false;
			toplevel->dock_w = toplevel->dock_h = 0;   // its pane's size again (dock_place asks)
		} else if (toplevel->maximized) {
			struct wlr_box box = screen_box(shell);
			int B = toplevel->frame ? FRAME_BORDER : 0, T = title_height(toplevel);
			wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, box.width - 2 * B, box.height - 2 * B - T);
		} else {
			wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, toplevel->restore_width, toplevel->restore_height);
		}
	}
	place_toplevel(toplevel);
	if (toplevel->xdg_toplevel->base->surface->mapped) focus_toplevel(toplevel);
}

static void toplevel_request_fullscreen(struct wl_listener *listener, void *data) {
	struct toplevel *toplevel = wl_container_of(listener, toplevel, request_fullscreen);
	if (!toplevel->xdg_toplevel->base->initialized) return;   // the initial commit sees to it
	set_fullscreen(toplevel, toplevel->xdg_toplevel->requested.fullscreen);
}

static void toplevel_set_title(struct wl_listener *listener, void *data) {
	struct toplevel *toplevel = wl_container_of(listener, toplevel, set_title);
	if (toplevel->frame) frame_set_title(toplevel->frame, toplevel->xdg_toplevel->title);
}

static void toplevel_destroy(struct wl_listener *listener, void *data) {
	struct toplevel *toplevel = wl_container_of(listener, toplevel, destroy);
	wl_list_remove(&toplevel->set_title.link);
	if (toplevel->fade) wl_event_source_remove(toplevel->fade);
	struct sheet *sheets[] = {&toplevel->shell->drawer, &toplevel->shell->widgets, &toplevel->shell->quick,
		&toplevel->shell->launcher};
	for (int i = 0; i < 4; i++) {
		if (sheets[i]->top == toplevel) sheets[i]->top = NULL;   // gone before it mapped
		if (sheets[i]->back == toplevel) sheets[i]->back = NULL;
	}
	if (toplevel->shell->hover_top == toplevel) toplevel->shell->hover_top = NULL;
	frame_destroy(toplevel->frame);
	wlr_scene_node_destroy(&toplevel->frame_tree->node);
	wl_list_remove(&toplevel->map.link);
	wl_list_remove(&toplevel->unmap.link);
	wl_list_remove(&toplevel->commit.link);
	wl_list_remove(&toplevel->destroy.link);
	wl_list_remove(&toplevel->request_maximize.link);
	wl_list_remove(&toplevel->request_fullscreen.link);
	wl_list_remove(&toplevel->request_minimize.link);
	free(toplevel);
}

static void handle_new_toplevel(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, new_toplevel);
	struct wlr_xdg_toplevel *xdg_toplevel = data;

	struct toplevel *toplevel = calloc(1, sizeof(*toplevel));
	toplevel->shell = shell;
	toplevel->xdg_toplevel = xdg_toplevel;
	toplevel->frame_tree = wlr_scene_tree_create(shell->live);
	toplevel->frame_tree->node.data = toplevel;
	toplevel->scene_tree = wlr_scene_xdg_surface_create(toplevel->frame_tree, xdg_toplevel->base);
	toplevel->scene_tree->node.data = toplevel;
	xdg_toplevel->base->data = toplevel->scene_tree;

	toplevel->map.notify = toplevel_map;
	wl_signal_add(&xdg_toplevel->base->surface->events.map, &toplevel->map);
	toplevel->unmap.notify = toplevel_unmap;
	wl_signal_add(&xdg_toplevel->base->surface->events.unmap, &toplevel->unmap);
	toplevel->commit.notify = toplevel_commit;
	wl_signal_add(&xdg_toplevel->base->surface->events.commit, &toplevel->commit);
	toplevel->destroy.notify = toplevel_destroy;
	wl_signal_add(&xdg_toplevel->events.destroy, &toplevel->destroy);
	toplevel->set_title.notify = toplevel_set_title;
	wl_signal_add(&xdg_toplevel->events.set_title, &toplevel->set_title);
	toplevel->request_maximize.notify = toplevel_request_state;
	wl_signal_add(&xdg_toplevel->events.request_maximize, &toplevel->request_maximize);
	toplevel->request_fullscreen.notify = toplevel_request_fullscreen;
	wl_signal_add(&xdg_toplevel->events.request_fullscreen, &toplevel->request_fullscreen);
	toplevel->request_minimize.notify = toplevel_request_minimize;
	wl_signal_add(&xdg_toplevel->events.request_minimize, &toplevel->request_minimize);
}

// the toplevel a popup (or a popup of a popup) belongs to
static struct toplevel *popup_toplevel(struct wlr_xdg_popup *popup) {
	struct wlr_xdg_surface *xs = wlr_xdg_surface_try_from_wlr_surface(popup->parent);
	while (xs != NULL && xs->role == WLR_XDG_SURFACE_ROLE_POPUP && xs->popup != NULL) {
		xs = wlr_xdg_surface_try_from_wlr_surface(xs->popup->parent);
	}
	if (xs == NULL || xs->role != WLR_XDG_SURFACE_ROLE_TOPLEVEL || xs->data == NULL) return NULL;
	return ((struct wlr_scene_tree *)xs->data)->node.data;
}

static void popup_commit(struct wl_listener *listener, void *data) {
	struct popup *popup = wl_container_of(listener, popup, commit);
	if (popup->xdg_popup->base->initial_commit) {
		// menus and pickers stay on screen: flipped or slid back inside it (the box is in the
		// toplevel's window coordinates)
		struct toplevel *top = popup_toplevel(popup->xdg_popup);
		if (top != NULL) {
			struct wlr_box box = screen_box(top->shell), geo;
			int x, y;
			wlr_scene_node_coords(&top->scene_tree->node, &x, &y);
			window_geometry(top, &geo);
			box.x -= x + geo.x;
			box.y -= y + geo.y;
			wlr_xdg_popup_unconstrain_from_box(popup->xdg_popup, &box);
		}
		wlr_xdg_surface_schedule_configure(popup->xdg_popup->base);
	}
}

// a client asks for another of its windows to get the keyboard (xdg-activation: a link opened
// from the terminal raises the browser): the shell brings it, and its tmux pane
static void request_activate(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, request_activate);
	struct wlr_xdg_activation_v1_request_activate_event *event = data;
	struct wlr_xdg_toplevel *xt = wlr_xdg_toplevel_try_from_wlr_surface(event->surface);
	if (xt == NULL || xt->base->data == NULL || !xt->base->surface->mapped) return;
	struct toplevel *top = ((struct wlr_scene_tree *)xt->base->data)->node.data;
	if (top == NULL) return;
	if (top->console) set_console(top, false);
	focus_toplevel(top);
	if (top->docked && shell->dock != NULL) {
		dock_command(shell->dock, "select-window", "-t", top->pane, ";", "select-pane", "-t", top->pane, NULL);
	}
}

static void popup_destroy(struct wl_listener *listener, void *data) {
	struct popup *popup = wl_container_of(listener, popup, destroy);
	wl_list_remove(&popup->commit.link);
	wl_list_remove(&popup->destroy.link);
	free(popup);
}

static void handle_new_popup(struct wl_listener *listener, void *data) {
	struct wlr_xdg_popup *xdg_popup = data;
	struct popup *popup = calloc(1, sizeof(*popup));
	popup->xdg_popup = xdg_popup;
	struct wlr_xdg_surface *parent = wlr_xdg_surface_try_from_wlr_surface(xdg_popup->parent);
	assert(parent != NULL);
	struct wlr_scene_tree *parent_tree = parent->data;
	xdg_popup->base->data = wlr_scene_xdg_surface_create(parent_tree, xdg_popup->base);
	popup->commit.notify = popup_commit;
	wl_signal_add(&xdg_popup->base->surface->events.commit, &popup->commit);
	popup->destroy.notify = popup_destroy;
	wl_signal_add(&xdg_popup->events.destroy, &popup->destroy);
}

// ---- decorations: none. The shell draws no frames and asks clients not to either ----

static void decoration_set_mode(struct decoration *deco) {
	if (deco->wlr->toplevel->base->initialized) {
		wlr_xdg_toplevel_decoration_v1_set_mode(deco->wlr,
			WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
	}
}

static void decoration_request_mode(struct wl_listener *listener, void *data) {
	struct decoration *deco = wl_container_of(listener, deco, request_mode);
	decoration_set_mode(deco);
}

static void decoration_destroy(struct wl_listener *listener, void *data) {
	struct decoration *deco = wl_container_of(listener, deco, destroy);
	wl_list_remove(&deco->request_mode.link);
	wl_list_remove(&deco->destroy.link);
	free(deco);
}

static void handle_new_decoration(struct wl_listener *listener, void *data) {
	struct decoration *deco = calloc(1, sizeof(*deco));
	deco->wlr = data;
	deco->request_mode.notify = decoration_request_mode;
	wl_signal_add(&deco->wlr->events.request_mode, &deco->request_mode);
	deco->destroy.notify = decoration_destroy;
	wl_signal_add(&deco->wlr->events.destroy, &deco->destroy);
	decoration_set_mode(deco);
}

// ---- the session's lifetime is the startup command's ----

static int handle_sigchld(int signal, void *data) {
	struct shell *shell = data;
	int status;
	pid_t pid;
	while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
		if (pid == shell->drawer.pid) shell->drawer.pid = 0;
		if (pid == shell->widgets.pid) shell->widgets.pid = 0;
		if (pid == shell->quick.pid) shell->quick.pid = 0;
		if (pid == shell->launcher.pid) shell->launcher.pid = 0;
		if (pid == shell->child) {
			shell->child_status = status;
			shell->child = 0;
			wl_display_terminate(shell->display);
		}
	}
	return 0;
}

// Stop: the login screen fades out first (at shutdown it is the last thing on screen
// before the shutdown animation). SIGTERM often comes twice (systemd signals the whole
// group, carbonian-greeter passes its own on): more of them wait for the fade; SIGINT, or
// SIGTERM without a login screen, stops at once.
static int terminate_now(void *data) {
	struct shell *shell = data;
	wl_display_terminate(shell->display);
	return 0;
}

static int handle_terminate(int signal, void *data) {
	struct shell *shell = data;
	static bool asked;
	if (shell->greeter != NULL && signal == SIGTERM) {
		if (!asked) {
			asked = true;
			greeter_leave(shell->greeter);
			// whatever happens, never hold a shutdown up: gone 2 s from now
			struct wl_event_source *t = wl_event_loop_add_timer(
				wl_display_get_event_loop(shell->display), terminate_now, shell);
			wl_event_source_timer_update(t, 2000);
			return 0;
		}
		if (greeter_fading(shell->greeter)) return 0;   // the fade first
	}
	wl_display_terminate(shell->display);
	return 0;
}

static pid_t spawn(const char *cmd) {
	pid_t pid = fork();
	if (pid == 0) {
		// wl_event_loop_add_signal() blocked these for the compositor; not for the child
		sigset_t none;
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		setsid();
		execl("/bin/sh", "/bin/sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	return pid;
}

// ---- the sheets: the drawer (from the right) and the widgets (from the top) ----
//
// Each is a terminal on tmux's session of its name, built by its script from its .conf (one pane
// per slot). The drawer: Super+N, a click on the clock, a three-finger tap (tmux runs
// "carbonian-drawer toggle", a SIGUSR2); it covers the right edge down to the status line. The
// widgets: Super+W, three fingers down (following them), "carbonian-widgets toggle" (SIGUSR1);
// they cover the space down to the status line. A click outside closes a sheet; three fingers
// up close the widgets. One sheet at a time. They stay running when closed.

#define SHEET_MS 280

static int drawer_width_percent(void) {
	char path[512];
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && *xdg) snprintf(path, sizeof path, "%s/carbonian/drawer.conf", xdg);
	else snprintf(path, sizeof path, "%s/.config/carbonian/drawer.conf", home ? home : "");
	FILE *f = fopen(path, "r");
	if (f == NULL) f = fopen("/etc/carbonian/drawer.conf", "r");
	int pct = 31;
	if (f != NULL) {
		char line[256];
		while (fgets(line, sizeof line, f)) {
			int v;
			if (sscanf(line, " width %d", &v) == 1 && v >= 10 && v <= 90) pct = v;
		}
		fclose(f);
	}
	return pct;
}

// where it sits when open: down to tmux's status line (or from under it, when it is on top);
// the drawer at the right edge, the widgets across
static struct wlr_box sheet_box(struct sheet *sheet) {
	struct shell *shell = sheet->shell;
	struct wlr_box screen = screen_box(shell), b = screen;
	if (sheet->edge == 'c') {   // 72 x 18 cells, in the middle, a little above it
		const struct dock_state *st = shell->dock ? dock_get(shell->dock) : NULL;
		int cw = st && st->cell_w > 0 ? st->cell_w : 10, ch = st && st->cell_h > 0 ? st->cell_h : 22;
		b.width = 72 * cw;
		b.height = 18 * ch;
		b.x = screen.x + (screen.width - b.width) / 2;
		b.y = screen.y + (screen.height - b.height) * 2 / 5;
		return b;
	}
	if (sheet->edge == 'q') {   // 64 x 22 cells (the panel's size), over the status line's right end
		const struct dock_state *st = shell->dock ? dock_get(shell->dock) : NULL;
		int cw = st && st->cell_w > 0 ? st->cell_w : 10, ch = st && st->cell_h > 0 ? st->cell_h : 22;
		b.width = 64 * cw;
		b.height = 22 * ch;
		int y = screen.y + screen.height - ch;
		if (st != NULL) status_row(shell, st, &y);
		b.x = screen.x + screen.width - b.width - 2 * cw;
		b.y = y - b.height - ch / 2;
		if (st != NULL && st->status_top) b.y = y + ch + ch / 2;
		return b;
	}
	if (sheet->edge == 'r') {
		b.width = screen.width * drawer_width_percent() / 100;
		b.x = screen.x + screen.width - b.width;
	}
	int y;
	const struct dock_state *st = shell->dock ? dock_get(shell->dock) : NULL;
	if (st != NULL && status_row(shell, st, &y)) {
		if (st->status_top) {
			b.y = y + st->cell_h;
			b.height = screen.y + screen.height - b.y;
		} else {
			b.height = y - screen.y;
		}
	}
	return b;
}

static void sheet_place(struct sheet *sheet, float out) {   // out: 0 open, 1 off screen
	if (sheet->top == NULL) return;
	struct wlr_box b = sheet_box(sheet);
	int x = b.x, y = b.y;
	if (sheet->edge == 'q' || sheet->edge == 'c') {   // it rises a little as it fades in
		float o = 1 - out;
		wlr_scene_node_for_each_buffer(&sheet->top->frame_tree->node, set_buffer_opacity, &o);
		wlr_scene_node_set_position(&sheet->top->frame_tree->node, x, y + (int)lroundf(out * 24));
		return;
	}
	if (sheet->edge == 'r') x += (int)lroundf(out * (b.width + 2));
	else y -= (int)lroundf(out * (b.y - screen_box(sheet->shell).y + b.height + 2));
	wlr_scene_node_set_position(&sheet->top->frame_tree->node, x, y);
}

static float sheet_out(struct sheet *sheet) {   // how far out it is now (0..1)
	if (sheet->held >= 0) return sheet->held;
	if (!sheet->start) return sheet->open ? 0 : 1;
	float t = (now_ms() - sheet->start) / (float)SHEET_MS;
	if (t > 1) t = 1;
	float to = sheet->open ? 0 : 1;
	return sheet->from + (to - sheet->from) * ease_in_out(t);
}

static int sheet_tick(void *data) {
	struct sheet *sheet = data;
	if (sheet->top == NULL || !sheet->start) return 0;
	sheet_place(sheet, sheet_out(sheet));
	if (now_ms() - sheet->start < SHEET_MS) {
		wl_event_source_timer_update(sheet->timer, 16);
	} else {
		sheet->start = 0;
		if (!sheet->open) {
			wlr_scene_node_set_enabled(&sheet->top->frame_tree->node, false);
			process_cursor_motion(sheet->shell, (uint32_t)now_ms());   // over what it uncovered
		}
	}
	return 0;
}

static bool toplevel_alive(struct shell *shell, struct toplevel *want) {
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (top == want) return true;
	}
	return false;
}

// the sheets, all of them (one shows at a time)
static struct sheet *sheet_n(struct shell *shell, int i) {
	return i == 0 ? &shell->drawer : i == 1 ? &shell->widgets : i == 2 ? &shell->quick :
		i == 3 ? &shell->launcher : NULL;
}

static void sheets_close_others(struct sheet *sheet) {
	for (int i = 0; sheet_n(sheet->shell, i); i++) {
		struct sheet *o = sheet_n(sheet->shell, i);
		if (o != sheet && o->open) sheet_set(o, false);
	}
}

// slide from where it is now (the fingers may have it part way)
static void sheet_slide(struct sheet *sheet, float from) {
	if (sheet->top == NULL) return;
	sheet->from = from;
	sheet->start = now_ms();
	wl_event_source_timer_update(sheet->timer, 1);
}

static void sheet_set(struct sheet *sheet, bool open) {
	struct shell *shell = sheet->shell;
	if (shell->greeter != NULL || shell->dock == NULL) return;
	if (open == sheet->open && sheet->held < 0) return;
	float from = sheet_out(sheet);
	sheet->held = -1;
	sheet->open = open;
	if (open) {
		sheets_close_others(sheet);   // one at a time
		struct toplevel *cur = wl_list_empty(&shell->toplevels) ? NULL :
			wl_container_of(shell->toplevels.next, cur, link);
		sheet->back = cur != NULL && !cur->sheet ? cur : NULL;
		if (sheet->top == NULL) {   // the first time: start it; it slides in once it maps
			if (sheet->pid == 0) sheet->pid = spawn(sheet->command);
			return;
		}
		wlr_scene_node_set_enabled(&sheet->top->frame_tree->node, true);
		wlr_scene_node_raise_to_top(&sheet->top->frame_tree->node);
		focus_toplevel(sheet->top);
	} else if (sheet->top != NULL) {
		if (sheet == &shell->widgets) {   // the overview shows them as they were
			struct wlr_texture *tex = wlr_surface_get_texture(sheet->top->xdg_toplevel->base->surface);
			struct wlr_buffer *small = tex == NULL || tex->width == 0 ? NULL :
				gpu_small(shell, (int)tex->width, (int)tex->height, &(struct thumb_part){tex, 0, 0}, 1,
					OVERVIEW_THUMB_W, OVERVIEW_THUMB_W * (int)tex->height / (int)tex->width);
			if (small == NULL) {   // no GPU picture: copied (slow)
				pixman_image_t *full = texture_image(tex), *scaled = full ? scaled_image(full, OVERVIEW_THUMB_W) : NULL;
				if (scaled) small = image_buffer(scaled);
				if (full) pixman_image_unref(full);
				if (scaled) pixman_image_unref(scaled);
			}
			if (small != NULL) {
				if (shell->widgets_picture) wlr_buffer_unlock(shell->widgets_picture);
				shell->widgets_picture = small;
			}
		}
		struct toplevel *back = sheet->back;
		if (back == NULL || !toplevel_alive(shell, back) || back->console) back = terminal_toplevel(shell);
		focus_toplevel(back);
		if (shell->dock) dock_refresh(shell->dock);   // the keyboard follows tmux again
	}
	sheet_slide(sheet, from);
}

// the fingers have it: as far out as they say (0 open .. 1 off screen), no animation
static void sheet_hold(struct sheet *sheet, float out) {
	struct shell *shell = sheet->shell;
	if (out < 0) out = 0;
	if (out > 1) out = 1;
	if (sheet->top == NULL) {
		if (sheet->pid == 0) sheet->pid = spawn(sheet->command);   // ready for the next time
		return;
	}
	if (sheet->held < 0 && !sheet->open) sheets_close_others(sheet);
	sheet->held = out;
	sheet->start = 0;
	wlr_scene_node_set_enabled(&sheet->top->frame_tree->node, true);
	wlr_scene_node_raise_to_top(&sheet->top->frame_tree->node);
	sheet_place(sheet, out);
	(void)shell;
}

// the fingers let go: it goes the rest of the way, open or closed
static void sheet_release(struct sheet *sheet, bool open) {
	if (sheet->held >= 0 && open == sheet->open) {
		float from = sheet->held;
		sheet->held = -1;
		sheet_slide(sheet, from);
		return;
	}
	sheet_set(sheet, open);   // from where the fingers left it (sheet_out reads it)
}

static struct sheet *sheet_of_pid(struct shell *shell, pid_t pid) {
	if (shell->drawer.pid != 0 && pid == shell->drawer.pid) return &shell->drawer;
	if (shell->widgets.pid != 0 && pid == shell->widgets.pid) return &shell->widgets;
	if (shell->quick.pid != 0 && pid == shell->quick.pid) return &shell->quick;
	if (shell->launcher.pid != 0 && pid == shell->launcher.pid) return &shell->launcher;
	return NULL;
}

// its terminal's first commit: the sheet's size, off screen; a lilac line on its inner edge
static void sheet_configure(struct sheet *sheet, struct toplevel *toplevel) {
	struct shell *shell = sheet->shell;
	toplevel->sheet = sheet;
	toplevel->floating = false;
	sheet->top = toplevel;
	wlr_scene_node_reparent(&toplevel->frame_tree->node, shell->above);
	struct wlr_box b = sheet_box(sheet);
	wlr_xdg_toplevel_set_tiled(toplevel->xdg_toplevel, WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT);
	wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, b.width, b.height);
	float lilac[4];
	palette_rgba(PAL_ACCENT, lilac);
	if (sheet->edge == 'q' || sheet->edge == 'c') {
		struct wlr_scene_rect *e[4] = {
			wlr_scene_rect_create(toplevel->frame_tree, b.width + 4, 2, lilac),
			wlr_scene_rect_create(toplevel->frame_tree, b.width + 4, 2, lilac),
			wlr_scene_rect_create(toplevel->frame_tree, 2, b.height, lilac),
			wlr_scene_rect_create(toplevel->frame_tree, 2, b.height, lilac),
		};
		for (int i = 0; i < 4; i++) sheet->edges[i] = e[i];
		sheet->nedges = 4;
		wlr_scene_node_set_position(&e[0]->node, -2, -2);
		wlr_scene_node_set_position(&e[1]->node, -2, b.height);
		wlr_scene_node_set_position(&e[2]->node, -2, 0);
		wlr_scene_node_set_position(&e[3]->node, b.width, 0);
		sheet_place(sheet, 1);
		return;
	}
	struct wlr_scene_rect *edge = sheet->edge == 'r' ?
		wlr_scene_rect_create(toplevel->frame_tree, 2, b.height, lilac) :
		wlr_scene_rect_create(toplevel->frame_tree, b.width, 2, lilac);
	sheet->edges[0] = edge;
	sheet->nedges = 1;
	if (sheet->edge == 'r') wlr_scene_node_set_position(&edge->node, -2, 0);
	else wlr_scene_node_set_position(&edge->node, 0, b.height);
	sheet_place(sheet, 1);
}

static void sheet_mapped(struct toplevel *toplevel) {
	struct sheet *sheet = toplevel->sheet;
	struct shell *shell = sheet->shell;
	wlr_scene_node_raise_to_top(&toplevel->frame_tree->node);
	if (!sheet->open) {   // started ahead, or closed again while it started: it waits, hidden
		wlr_scene_node_set_enabled(&toplevel->frame_tree->node, false);
		wl_list_remove(&toplevel->link);   // at the bottom of the list: the keyboard stays where it is
		wl_list_insert(shell->toplevels.prev, &toplevel->link);
		return;
	}
	focus_toplevel(toplevel);
	sheet_slide(sheet, 1);
}

// its terminal went away (tmux or foot quit): it starts again at the next opening
static void sheet_gone(struct toplevel *toplevel) {
	struct sheet *sheet = toplevel->sheet;
	struct shell *shell = sheet->shell;
	if (sheet->top != toplevel) return;
	sheet->top = NULL;
	sheet->open = false;
	sheet->start = 0;
	sheet->held = -1;
	sheet->pid = 0;
	struct toplevel *term = terminal_toplevel(shell);
	if (term != NULL) focus_toplevel(term);
}

// a few seconds into the session the sheets start, hidden, so they open at once the first time
static int sheets_warm(void *data) {
	struct shell *shell = data;
	struct sheet *sheets[] = {&shell->drawer, &shell->widgets, &shell->quick, &shell->launcher};
	for (int i = 0; i < 4; i++) {
		if (shell->greeter == NULL && shell->child != 0 && shell->dock != NULL &&
				sheets[i]->top == NULL && sheets[i]->pid == 0) {
			sheets[i]->pid = spawn(sheets[i]->command);
		}
	}
	return 0;
}

static int handle_drawer_signal(int signal, void *data) {
	struct shell *shell = data;
	sheet_set(&shell->drawer, !shell->drawer.open);
	return 0;
}

// carbonian-palette changed the palette (SIGRTMIN+3): what the compositor draws takes it now; the
// terminals are recoloured by carbonian-palette itself
static int handle_palette_signal(int signal, void *data) {
	struct shell *shell = data;
	if (!palette_load()) return 0;
	float c[4];
	palette_rgba(PAL_BG, c);
	wlr_scene_rect_set_color(shell->background, c);
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (top->frame) frame_repaint(top->frame);
	}
	palette_rgba(PAL_ACCENT, c);
	for (int i = 0; sheet_n(shell, i); i++) {
		struct sheet *s = sheet_n(shell, i);
		for (int k = 0; k < s->nedges; k++) wlr_scene_rect_set_color(s->edges[k], c);
	}
	if (shell->handles) pane_handles_repaint(shell->handles);
	if (shell->greeter) greeter_repaint(shell->greeter);
	if (shell->dock) dock_refresh(shell->dock);   // the floating panes' frames are drawn again with it
	return 0;
}

// ---- the control socket: $XDG_RUNTIME_DIR/carbonian-shell.sock ----
// One line in, one line out ("ok ..." or "error: ..."), and the connection closes: what
// carbonian-ctl says. The panels (drawer, widgets, quick, launcher) and the overview open or close
// (alone: the other way; or "open", "close"), "palette" reads the palette again, "state" tells
// what is open. The login screen has one too (its palette).
struct ctl_client {
	struct shell *shell;
	int fd;
	struct wl_event_source *source;
	char buf[256];
	size_t len;
};

static void ctl_close(struct ctl_client *c) {
	wl_event_source_remove(c->source);
	close(c->fd);
	free(c);
}

static bool ctl_want(const char *arg, bool now, bool *want) {   // "open", "close", or the other way
	if (arg == NULL) *want = !now;
	else if (strcmp(arg, "open") == 0) *want = true;
	else if (strcmp(arg, "close") == 0) *want = false;
	else return false;
	return true;
}

static int handle_palette_signal(int signal, void *data);
static void overview_open(struct shell *shell);
static void overview_close(struct shell *shell);

static const char *ctl_run(struct shell *shell, char *line, char *out, size_t n) {
	char *save = NULL, *verb = strtok_r(line, " \t\r", &save), *arg = strtok_r(NULL, " \t\r", &save);
	if (verb == NULL) return "error: nothing asked";
	struct sheet *sheet = strcmp(verb, "drawer") == 0 ? &shell->drawer : strcmp(verb, "widgets") == 0 ? &shell->widgets :
		strcmp(verb, "quick") == 0 ? &shell->quick : strcmp(verb, "launcher") == 0 ? &shell->launcher : NULL;
	bool want;
	if (sheet != NULL || strcmp(verb, "overview") == 0) {
		if (shell->greeter != NULL || shell->dock == NULL) return "error: no session here";
		bool now = sheet != NULL ? sheet->open : overview_up(shell);
		if (!ctl_want(arg, now, &want)) return "error: open or close";
		if (sheet != NULL) sheet_set(sheet, want);
		else if (want != now) want ? overview_open(shell) : overview_close(shell);
		return want ? "ok open" : "ok closed";
	}
	if (strcmp(verb, "palette") == 0) {
		handle_palette_signal(0, shell);
		return "ok";
	}
	if (strcmp(verb, "state") == 0) {
		snprintf(out, n, "ok %s drawer=%d widgets=%d quick=%d launcher=%d overview=%d",
			shell->greeter != NULL ? "login" : "session", shell->drawer.open, shell->widgets.open,
			shell->quick.open, shell->launcher.open, overview_up(shell));
		return out;
	}
	return "error: unknown (widgets, drawer, quick, launcher, overview, palette, state)";
}

static int ctl_readable(int fd, uint32_t mask, void *data) {
	struct ctl_client *c = data;
	ssize_t r = (mask & WL_EVENT_READABLE) ? read(fd, c->buf + c->len, sizeof c->buf - 1 - c->len) : 0;
	if (r <= 0) {
		ctl_close(c);
		return 0;
	}
	c->len += (size_t)r;
	c->buf[c->len] = 0;
	char *nl = strchr(c->buf, '\n');
	if (nl == NULL && c->len < sizeof c->buf - 1) return 0;   // the rest of the line is coming
	if (nl != NULL) *nl = 0;
	char out[160];
	const char *reply = ctl_run(c->shell, c->buf, out, sizeof out);
	char line[200];
	int len = snprintf(line, sizeof line, "%s\n", reply);
	if (write(fd, line, (size_t)len) < 0) { /* it went away: nothing to tell */ }
	ctl_close(c);
	return 0;
}

static int ctl_accept(int fd, uint32_t mask, void *data) {
	struct shell *shell = data;
	int cfd = accept(fd, NULL, NULL);
	if (cfd < 0) return 0;
	fcntl(cfd, F_SETFD, FD_CLOEXEC);
	fcntl(cfd, F_SETFL, O_NONBLOCK);
	struct ctl_client *c = calloc(1, sizeof(*c));
	if (c == NULL) {
		close(cfd);
		return 0;
	}
	c->shell = shell;
	c->fd = cfd;
	c->source = wl_event_loop_add_fd(wl_display_get_event_loop(shell->display), cfd, WL_EVENT_READABLE,
		ctl_readable, c);
	return 0;
}

// the socket, owner only; path gets where it is (empty when there is none)
static void ctl_listen(struct shell *shell, char *path, size_t n) {
	const char *rt = getenv("XDG_RUNTIME_DIR");
	struct sockaddr_un addr = {.sun_family = AF_UNIX};
	path[0] = 0;
	if (rt == NULL || snprintf(addr.sun_path, sizeof addr.sun_path, "%s/carbonian-shell.sock", rt) >= (int)sizeof addr.sun_path)
		return;
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0) return;
	unlink(addr.sun_path);
	mode_t old = umask(0177);
	bool ok = bind(fd, (struct sockaddr *)&addr, sizeof addr) == 0 && listen(fd, 8) == 0;
	umask(old);
	if (!ok) {
		wlr_log(WLR_ERROR, "control socket %s: %s", addr.sun_path, strerror(errno));
		close(fd);
		return;
	}
	wl_event_loop_add_fd(wl_display_get_event_loop(shell->display), fd, WL_EVENT_READABLE, ctl_accept, shell);
	snprintf(path, n, "%s", addr.sun_path);
}

static int handle_overview_signal(int signal, void *data) {
	struct shell *shell = data;
	if (overview_up(shell)) overview_close(shell);
	else overview_open(shell);
	return 0;
}

static int handle_launcher_signal(int signal, void *data) {
	struct shell *shell = data;
	sheet_set(&shell->launcher, !shell->launcher.open);
	return 0;
}

static int handle_quick_signal(int signal, void *data) {
	struct shell *shell = data;
	sheet_set(&shell->quick, !shell->quick.open);
	return 0;
}

static int handle_widgets_signal(int signal, void *data) {
	struct shell *shell = data;
	sheet_set(&shell->widgets, !shell->widgets.open);
	return 0;
}

static void sheet_init(struct shell *shell, struct sheet *sheet, const char *name, const char *command,
		char edge, struct wl_event_loop *loop) {
	sheet->shell = shell;
	sheet->name = name;
	sheet->command = command;
	sheet->edge = edge;
	sheet->held = -1;
	sheet->timer = wl_event_loop_add_timer(loop, sheet_tick, sheet);
}

// Clients' buffers: shared memory, and with a GPU renderer dmabufs. wlroots tests each dmabuf
// by importing it into the DRM device; VMware's vmwgfx (VirtualBox, VMware) fails that test
// while the buffer works, so there the test is skipped and the renderer is the judge.
static bool accept_dmabuf(struct wlr_dmabuf_attributes *attribs, void *data) {
	return true;
}

static void init_buffer_protocols(struct shell *shell) {
	int fd = wlr_renderer_get_drm_fd(shell->renderer);
	drmVersion *v = fd >= 0 ? drmGetVersion(fd) : NULL;
	bool vmwgfx = v != NULL && strcmp(v->name, "vmwgfx") == 0;
	if (v != NULL) drmFreeVersion(v);
	if (!vmwgfx) {
		wlr_renderer_init_wl_display(shell->renderer, shell->display);
		return;
	}
	wlr_renderer_init_wl_shm(shell->renderer, shell->display);
	struct wlr_linux_dmabuf_v1 *dmabuf = wlr_linux_dmabuf_v1_create_with_renderer(shell->display, 4, shell->renderer);
	if (dmabuf != NULL) {
		wlr_linux_dmabuf_v1_set_check_dmabuf_callback(dmabuf, accept_dmabuf, NULL);
	}
}

int main(int argc, char *argv[]) {
	const char *startup_cmd = NULL;
	const char *tmux_session = NULL;   // -t: the tmux session the compositor owns
	enum wlr_log_importance log = WLR_ERROR;
	int c;
	bool greeter_mode = false;
	while ((c = getopt(argc, argv, "s:t:gdh")) != -1) {
		switch (c) {
		case 's':
			startup_cmd = optarg;
			break;
		case 't':
			tmux_session = optarg;
			break;
		case 'g':
			greeter_mode = true;
			break;
		case 'd':
			log = WLR_DEBUG;
			break;
		default:
			printf("Usage: %s [-d] [-g] [-t tmux session] [-s startup command]\n", argv[0]);
			return c == 'h' ? 0 : 1;
		}
	}
	wlr_log_init(log, NULL);

	struct shell shell = {0};
	shell.greeter_mode = greeter_mode;
	shell.handoff = greeter_mode && handoff_pending();
	shell.display = wl_display_create();
	struct wl_event_loop *loop = wl_display_get_event_loop(shell.display);
	shell.backend = wlr_backend_autocreate(loop, &shell.session);
	if (shell.backend == NULL) {
		wlr_log(WLR_ERROR, "failed to create the backend");
		return 1;
	}
	// GLES2 on the GPU (the lean Carbonian Mesa), pixman on the CPU when that fails. With GLES2,
	// init_wl_display also offers linux-dmabuf: GL clients hand over GPU buffers directly.
	shell.renderer = wlr_renderer_autocreate(shell.backend);
	if (shell.renderer == NULL && getenv("WLR_RENDERER") == NULL) {
		wlr_log(WLR_ERROR, "no GPU renderer, falling back to pixman");
		setenv("WLR_RENDERER", "pixman", 1);
		shell.renderer = wlr_renderer_autocreate(shell.backend);
	}
	if (shell.renderer == NULL) {
		wlr_log(WLR_ERROR, "failed to create the renderer");
		return 1;
	}
	init_buffer_protocols(&shell);
	shell.allocator = wlr_allocator_autocreate(shell.backend, shell.renderer);
	if (shell.allocator == NULL) {
		wlr_log(WLR_ERROR, "failed to create the allocator");
		return 1;
	}

	struct wlr_compositor *compositor = wlr_compositor_create(shell.display, 5, shell.renderer);
	wl_signal_add(&compositor->events.new_surface, &commit_watch_listener);
	wlr_subcompositor_create(shell.display);
	wlr_data_device_manager_create(shell.display);

	shell.output_layout = wlr_output_layout_create(shell.display);
	wl_list_init(&shell.outputs);
	shell.new_output.notify = handle_new_output;
	wl_signal_add(&shell.backend->events.new_output, &shell.new_output);

	shell.scene = wlr_scene_create();
	shell.scene_layout = wlr_scene_attach_output_layout(shell.scene, shell.output_layout);
	palette_load();   // before anything is drawn: the login screen too
	float bg[4];
	palette_rgba(PAL_BG, bg);
	shell.background = wlr_scene_rect_create(&shell.scene->tree, 0, 0, bg);
	shell.live = wlr_scene_tree_create(&shell.scene->tree);
	shell.handles_tree = wlr_scene_tree_create(&shell.scene->tree);
	shell.leaving = wlr_scene_tree_create(&shell.scene->tree);
	shell.above = wlr_scene_tree_create(&shell.scene->tree);
	shell.window_index = -1;
	shell.slide_timer = wl_event_loop_add_timer(loop, slide_tick, &shell);

	wl_list_init(&shell.toplevels);
	shell.xdg_shell = wlr_xdg_shell_create(shell.display, 3);
	shell.new_toplevel.notify = handle_new_toplevel;
	wl_signal_add(&shell.xdg_shell->events.new_toplevel, &shell.new_toplevel);
	shell.new_popup.notify = handle_new_popup;
	wl_signal_add(&shell.xdg_shell->events.new_popup, &shell.new_popup);

	shell.decorations = wlr_xdg_decoration_manager_v1_create(shell.display);
	shell.new_decoration.notify = handle_new_decoration;
	wl_signal_add(&shell.decorations->events.new_toplevel_decoration, &shell.new_decoration);
	// the older protocol GTK 3 (Firefox) asks: server side, so it draws no shadow and no title bar
	shell.server_decorations = wlr_server_decoration_manager_create(shell.display);
	wlr_server_decoration_manager_set_default_mode(shell.server_decorations,
		WLR_SERVER_DECORATION_MANAGER_MODE_SERVER);

	// screen capture for clients like grim (screenshots, recordings, QA of the animations)
	wlr_screencopy_manager_v1_create(shell.display);
	wlr_xdg_output_manager_v1_create(shell.display, shell.output_layout);  // output geometry for clients

	// what browsers and toolkits expect: cropped/scaled surfaces (video), one-colour buffers,
	// frame timing (smooth scrolling and video), the primary selection, and activation
	wlr_viewporter_create(shell.display);
	wlr_single_pixel_buffer_manager_v1_create(shell.display);
	wlr_presentation_create(shell.display, shell.backend);   // the scene sends the feedback
	wlr_primary_selection_v1_device_manager_create(shell.display);
	shell.activation = wlr_xdg_activation_v1_create(shell.display);
	shell.request_activate.notify = request_activate;
	wl_signal_add(&shell.activation->events.request_activate, &shell.request_activate);

	shell.cursor = wlr_cursor_create();
	wlr_cursor_attach_output_layout(shell.cursor, shell.output_layout);
	shell.cursor_mgr = wlr_xcursor_manager_create(NULL, 24);
	shell.cursor_motion.notify = cursor_motion;
	wl_signal_add(&shell.cursor->events.motion, &shell.cursor_motion);
	shell.cursor_motion_absolute.notify = cursor_motion_absolute;
	wl_signal_add(&shell.cursor->events.motion_absolute, &shell.cursor_motion_absolute);
	shell.cursor_button.notify = cursor_button;
	wl_signal_add(&shell.cursor->events.button, &shell.cursor_button);
	shell.cursor_axis.notify = cursor_axis;
	wl_signal_add(&shell.cursor->events.axis, &shell.cursor_axis);
	shell.cursor_frame.notify = cursor_frame;
	shell.gestures = wlr_pointer_gestures_v1_create(shell.display);
	shell.swipe_timer = wl_event_loop_add_timer(loop, swipe_back_tick, &shell);
	shell.swipe_begin.notify = handle_swipe_begin;
	wl_signal_add(&shell.cursor->events.swipe_begin, &shell.swipe_begin);
	shell.swipe_update.notify = handle_swipe_update;
	wl_signal_add(&shell.cursor->events.swipe_update, &shell.swipe_update);
	shell.swipe_end.notify = handle_swipe_end;
	wl_signal_add(&shell.cursor->events.swipe_end, &shell.swipe_end);
	shell.pinch_begin.notify = handle_pinch_begin;
	wl_signal_add(&shell.cursor->events.pinch_begin, &shell.pinch_begin);
	shell.pinch_update.notify = handle_pinch_update;
	wl_signal_add(&shell.cursor->events.pinch_update, &shell.pinch_update);
	shell.pinch_end.notify = handle_pinch_end;
	wl_signal_add(&shell.cursor->events.pinch_end, &shell.pinch_end);
	shell.hold_begin.notify = handle_hold_begin;
	wl_signal_add(&shell.cursor->events.hold_begin, &shell.hold_begin);
	shell.hold_end.notify = handle_hold_end;
	wl_signal_add(&shell.cursor->events.hold_end, &shell.hold_end);
	wl_signal_add(&shell.cursor->events.frame, &shell.cursor_frame);

	wl_list_init(&shell.keyboards);
	shell.new_input.notify = handle_new_input;
	wl_signal_add(&shell.backend->events.new_input, &shell.new_input);
	shell.seat = wlr_seat_create(shell.display, "seat0");
	shell.request_cursor.notify = seat_request_cursor;
	wl_signal_add(&shell.seat->events.request_set_cursor, &shell.request_cursor);
	shell.request_set_selection.notify = seat_request_set_selection;
	wl_signal_add(&shell.seat->events.request_set_selection, &shell.request_set_selection);
	shell.request_set_primary_selection.notify = seat_request_set_primary_selection;
	wl_signal_add(&shell.seat->events.request_set_primary_selection, &shell.request_set_primary_selection);

	// the clipboard for programs without a window (wl-copy from a script, the launcher's sums)
	wlr_data_control_manager_v1_create(shell.display);
	shell.virtual_keyboards = wlr_virtual_keyboard_manager_v1_create(shell.display);
	shell.new_virtual_keyboard.notify = handle_new_virtual_keyboard;
	wl_signal_add(&shell.virtual_keyboards->events.new_virtual_keyboard, &shell.new_virtual_keyboard);

	wl_event_loop_add_signal(loop, SIGCHLD, handle_sigchld, &shell);
	sheet_init(&shell, &shell.drawer, "drawer", "exec carbonian-drawer terminal", 'r', loop);
	sheet_init(&shell, &shell.widgets, "widgets", "exec carbonian-widgets terminal", 't', loop);
	wl_event_loop_add_signal(loop, SIGUSR2, handle_drawer_signal, &shell);    // carbonian-drawer toggle
	wl_event_loop_add_signal(loop, SIGUSR1, handle_widgets_signal, &shell);   // carbonian-widgets toggle
	sheet_init(&shell, &shell.quick, "quick", "exec carbonian-quick terminal", 'q', loop);
	wl_event_loop_add_signal(loop, SIGRTMIN, handle_quick_signal, &shell);    // carbonian-quick toggle
	sheet_init(&shell, &shell.launcher, "launcher", "exec carbonian-launch terminal", 'c', loop);
	wl_event_loop_add_signal(loop, SIGRTMIN + 1, handle_launcher_signal, &shell);   // carbonian-launch toggle
	wl_event_loop_add_signal(loop, SIGRTMIN + 2, handle_overview_signal, &shell);   // carbonian-launch overview
	wl_event_loop_add_signal(loop, SIGRTMIN + 3, handle_palette_signal, &shell);    // carbonian-palette
	wl_event_source_timer_update(wl_event_loop_add_timer(loop, sheets_warm, &shell), 4000);
	wl_event_loop_add_signal(loop, SIGTERM, handle_terminate, &shell);
	wl_event_loop_add_signal(loop, SIGINT, handle_terminate, &shell);

	const char *socket = wl_display_add_socket_auto(shell.display);
	if (!socket) {
		wlr_backend_destroy(shell.backend);
		return 1;
	}
	if (!wlr_backend_start(shell.backend)) {
		wlr_backend_destroy(shell.backend);
		wl_display_destroy(shell.display);
		return 1;
	}

	shell.shutdown = shutdown_watch_create(loop, &shell.scene->tree);
	if (!greeter_mode) {
		shell.dock = dock_create(loop, shell_dock_update, &shell);
		dock_on_window_change(shell.dock, slide_begin);
		shell.handles = pane_handles_create(loop, shell.handles_tree, shell.live, shell.dock, pane_covered, &shell);
	}

	setenv("WAYLAND_DISPLAY", socket, true);
	setenv("XDG_SESSION_TYPE", "wayland", true);
	if (shell.dock != NULL && tmux_session != NULL) {
		// the panes get this environment (the Wayland display above): create the session now,
		// the terminal only attaches to it
		if (!dock_ensure_session(shell.dock, tmux_session)) {
			wlr_log(WLR_ERROR, "could not create the tmux session %s: guests will not be docked", tmux_session);
		}
	}
	// the control socket (carbonian-ctl): the panels, the overview, the palette
	char ctl_path[256];
	ctl_listen(&shell, ctl_path, sizeof ctl_path);
	if (startup_cmd) {
		shell.child = spawn(startup_cmd);
	}
	wl_display_run(shell.display);
	if (ctl_path[0]) unlink(ctl_path);

	wl_display_destroy_clients(shell.display);
	dock_destroy(shell.dock);
	greeter_destroy(shell.greeter);
	shutdown_watch_destroy(shell.shutdown);
	text_font_destroy(shell.frame_font);
	wlr_scene_node_destroy(&shell.scene->tree.node);
	wlr_xcursor_manager_destroy(shell.cursor_mgr);
	wlr_cursor_destroy(shell.cursor);
	wlr_allocator_destroy(shell.allocator);
	wlr_renderer_destroy(shell.renderer);
	wlr_backend_destroy(shell.backend);
	wl_display_destroy(shell.display);
	// the terminal's own exit status is the user's business (foot leaves with 143 on SIGTERM);
	// only 126/127, "could not run", make carbonian-session fall back to the plain login shell
	if (WIFEXITED(shell.child_status) &&
			(WEXITSTATUS(shell.child_status) == 126 || WEXITSTATUS(shell.child_status) == 127)) {
		return 1;
	}
	return 0;
}
