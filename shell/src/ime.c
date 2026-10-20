// Input methods: the relay between text-input-v3 (the apps: GTK, Qt, Chromium, foot) and
// input-method-v2 (fcitx5, IBus through its Wayland frontend). The app with the keyboard tells
// where its text is and what surrounds the cursor; the input method gets the keys while it is
// active (a keyboard grab), and answers with text being composed (pre-edit) and text to commit.
// Its candidate list is a popup surface: placed under the text cursor of the app, over everything.
// One input method at a time; a second one is told it is unavailable.
#define _POSIX_C_SOURCE 200809L
#include <stdlib.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_input_method_v2.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_text_input_v3.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include "ime.h"

struct ime {
	struct wlr_seat *seat;
	struct wlr_scene_tree *popups;               // where candidate lists go: over everything
	struct wlr_text_input_manager_v3 *text_inputs;
	struct wlr_input_method_manager_v2 *input_methods;
	struct wlr_input_method_v2 *im;               // the one input method, or NULL
	struct wlr_input_method_keyboard_grab_v2 *grab;
	struct wl_list inputs;                        // struct text_input
	struct wl_list popups_list;                   // struct ime_popup
	struct wl_listener new_text_input, new_input_method;
	struct wl_listener im_commit, im_grab, im_destroy, im_new_popup, grab_destroy;
};

struct text_input {
	struct wl_list link;
	struct ime *ime;
	struct wlr_text_input_v3 *ti;
	struct wl_listener enable, commit, disable, destroy;
};

struct ime_popup {
	struct wl_list link;
	struct ime *ime;
	struct wlr_input_popup_surface_v2 *popup;
	struct wlr_scene_tree *tree;
	struct wl_listener commit, destroy;
};

// the text input with the keyboard that asked for input (enabled), if any
static struct text_input *active_input(struct ime *ime) {
	struct text_input *t;
	wl_list_for_each(t, &ime->inputs, link) {
		if (t->ti->focused_surface != NULL && t->ti->current_enabled) return t;
	}
	return NULL;
}

// where a surface is on the screen (layout coordinates): its xdg toplevel's scene tree
static bool surface_origin(struct wlr_surface *surface, int *x, int *y) {
	struct wlr_surface *root = wlr_surface_get_root_surface(surface);
	struct wlr_xdg_surface *xs = root ? wlr_xdg_surface_try_from_wlr_surface(root) : NULL;
	struct wlr_scene_tree *tree = xs ? xs->data : NULL;
	if (tree == NULL) return false;
	if (!wlr_scene_node_coords(&tree->node, x, y)) return false;
	return true;
}

static void popup_place(struct ime_popup *p) {
	struct text_input *t = active_input(p->ime);
	if (t == NULL || p->tree == NULL) {
		if (p->tree) wlr_scene_node_set_enabled(&p->tree->node, false);
		return;
	}
	int x = 0, y = 0;
	if (!surface_origin(t->ti->focused_surface, &x, &y)) return;
	struct wlr_box cur = t->ti->current.cursor_rectangle;
	wlr_scene_node_set_position(&p->tree->node, x + cur.x, y + cur.y + cur.height);
	wlr_scene_node_set_enabled(&p->tree->node, true);
	wlr_scene_node_raise_to_top(&p->tree->node);
	wlr_input_popup_surface_v2_send_text_input_rectangle(p->popup, &cur);
}

static void popups_place(struct ime *ime) {
	struct ime_popup *p;
	wl_list_for_each(p, &ime->popups_list, link) popup_place(p);
}

// the app's state to the input method
static void send_state(struct ime *ime, struct text_input *t) {
	struct wlr_input_method_v2 *im = ime->im;
	if (im == NULL) return;
	struct wlr_text_input_v3_state *st = &t->ti->current;
	if (t->ti->active_features & WLR_TEXT_INPUT_V3_FEATURE_SURROUNDING_TEXT) {
		wlr_input_method_v2_send_surrounding_text(im, st->surrounding.text ? st->surrounding.text : "",
			st->surrounding.cursor, st->surrounding.anchor);
	}
	wlr_input_method_v2_send_text_change_cause(im, st->text_change_cause);
	if (t->ti->active_features & WLR_TEXT_INPUT_V3_FEATURE_CONTENT_TYPE) {
		wlr_input_method_v2_send_content_type(im, st->content_type.hint, st->content_type.purpose);
	}
	wlr_input_method_v2_send_done(im);
	popups_place(ime);
}

static void ti_enable(struct wl_listener *l, void *data) {
	struct text_input *t = wl_container_of(l, t, enable);
	(void)data;
	if (t->ime->im == NULL) return;
	wlr_input_method_v2_send_activate(t->ime->im);
	send_state(t->ime, t);
}

static void ti_commit(struct wl_listener *l, void *data) {
	struct text_input *t = wl_container_of(l, t, commit);
	(void)data;
	if (t->ime->im == NULL || !t->ti->current_enabled) return;
	send_state(t->ime, t);
}

static void ti_disable(struct wl_listener *l, void *data) {
	struct text_input *t = wl_container_of(l, t, disable);
	(void)data;
	if (t->ime->im == NULL) return;
	wlr_input_method_v2_send_deactivate(t->ime->im);
	wlr_input_method_v2_send_done(t->ime->im);
	popups_place(t->ime);
}

static void ti_destroy(struct wl_listener *l, void *data) {
	struct text_input *t = wl_container_of(l, t, destroy);
	(void)data;
	if (t->ti->current_enabled && t->ime->im != NULL) {
		wlr_input_method_v2_send_deactivate(t->ime->im);
		wlr_input_method_v2_send_done(t->ime->im);
	}
	wl_list_remove(&t->enable.link);
	wl_list_remove(&t->commit.link);
	wl_list_remove(&t->disable.link);
	wl_list_remove(&t->destroy.link);
	wl_list_remove(&t->link);
	free(t);
}

static void new_text_input(struct wl_listener *l, void *data) {
	struct ime *ime = wl_container_of(l, ime, new_text_input);
	struct wlr_text_input_v3 *ti = data;
	if (ti->seat != ime->seat) return;
	struct text_input *t = calloc(1, sizeof *t);
	if (t == NULL) return;
	t->ime = ime;
	t->ti = ti;
	t->enable.notify = ti_enable;
	wl_signal_add(&ti->events.enable, &t->enable);
	t->commit.notify = ti_commit;
	wl_signal_add(&ti->events.commit, &t->commit);
	t->disable.notify = ti_disable;
	wl_signal_add(&ti->events.disable, &t->disable);
	t->destroy.notify = ti_destroy;
	wl_signal_add(&ti->events.destroy, &t->destroy);
	wl_list_insert(&ime->inputs, &t->link);
	// it may belong to the window that already has the keyboard
	struct wlr_surface *focus = ime->seat->keyboard_state.focused_surface;
	if (focus != NULL && wl_resource_get_client(ti->resource) == wl_resource_get_client(focus->resource)) {
		wlr_text_input_v3_send_enter(ti, focus);
	}
}

// the input method's answer: text being composed, text to keep, text to delete around the cursor
static void im_commit(struct wl_listener *l, void *data) {
	struct ime *ime = wl_container_of(l, ime, im_commit);
	(void)data;
	struct text_input *t = active_input(ime);
	struct wlr_input_method_v2 *im = ime->im;
	if (t == NULL || im == NULL) return;
	struct wlr_input_method_v2_state *st = &im->current;
	if (st->preedit.text != NULL) {
		wlr_text_input_v3_send_preedit_string(t->ti, st->preedit.text, st->preedit.cursor_begin, st->preedit.cursor_end);
	}
	if (st->commit_text != NULL) wlr_text_input_v3_send_commit_string(t->ti, st->commit_text);
	if (st->delete.before_length || st->delete.after_length) {
		wlr_text_input_v3_send_delete_surrounding_text(t->ti, st->delete.before_length, st->delete.after_length);
	}
	wlr_text_input_v3_send_done(t->ti);
}

static void grab_destroy(struct wl_listener *l, void *data) {
	struct ime *ime = wl_container_of(l, ime, grab_destroy);
	(void)data;
	wl_list_remove(&ime->grab_destroy.link);
	struct wlr_keyboard *kb = ime->grab ? ime->grab->keyboard : NULL;
	ime->grab = NULL;
	// the app gets the keyboard's state back as it is now
	if (kb != NULL) wlr_seat_keyboard_notify_modifiers(ime->seat, &kb->modifiers);
}

static void im_grab(struct wl_listener *l, void *data) {
	struct ime *ime = wl_container_of(l, ime, im_grab);
	struct wlr_input_method_keyboard_grab_v2 *grab = data;
	ime->grab = grab;
	struct wlr_keyboard *kb = wlr_seat_get_keyboard(ime->seat);
	if (kb != NULL) wlr_input_method_keyboard_grab_v2_set_keyboard(grab, kb);
	ime->grab_destroy.notify = grab_destroy;
	wl_signal_add(&grab->events.destroy, &ime->grab_destroy);
}

static void popup_commit(struct wl_listener *l, void *data) {
	struct ime_popup *p = wl_container_of(l, p, commit);
	(void)data;
	popup_place(p);
}

static void popup_destroy(struct wl_listener *l, void *data) {
	struct ime_popup *p = wl_container_of(l, p, destroy);
	(void)data;
	wl_list_remove(&p->commit.link);
	wl_list_remove(&p->destroy.link);
	wl_list_remove(&p->link);
	if (p->tree) wlr_scene_node_destroy(&p->tree->node);
	free(p);
}

static void im_new_popup(struct wl_listener *l, void *data) {
	struct ime *ime = wl_container_of(l, ime, im_new_popup);
	struct wlr_input_popup_surface_v2 *popup = data;
	struct ime_popup *p = calloc(1, sizeof *p);
	if (p == NULL) return;
	p->ime = ime;
	p->popup = popup;
	p->tree = wlr_scene_subsurface_tree_create(ime->popups, popup->surface);
	p->commit.notify = popup_commit;
	wl_signal_add(&popup->surface->events.commit, &p->commit);
	p->destroy.notify = popup_destroy;
	wl_signal_add(&popup->events.destroy, &p->destroy);
	wl_list_insert(&ime->popups_list, &p->link);
	popup_place(p);
}

static void im_destroy(struct wl_listener *l, void *data) {
	struct ime *ime = wl_container_of(l, ime, im_destroy);
	(void)data;
	wl_list_remove(&ime->im_commit.link);
	wl_list_remove(&ime->im_grab.link);
	wl_list_remove(&ime->im_destroy.link);
	wl_list_remove(&ime->im_new_popup.link);
	ime->im = NULL;
	// whatever was being composed goes
	struct text_input *t = active_input(ime);
	if (t != NULL) {
		wlr_text_input_v3_send_preedit_string(t->ti, NULL, 0, 0);
		wlr_text_input_v3_send_done(t->ti);
	}
}

static void new_input_method(struct wl_listener *l, void *data) {
	struct ime *ime = wl_container_of(l, ime, new_input_method);
	struct wlr_input_method_v2 *im = data;
	if (im->seat != ime->seat) return;
	if (ime->im != NULL) {
		wlr_input_method_v2_send_unavailable(im);
		return;
	}
	ime->im = im;
	ime->im_commit.notify = im_commit;
	wl_signal_add(&im->events.commit, &ime->im_commit);
	ime->im_grab.notify = im_grab;
	wl_signal_add(&im->events.grab_keyboard, &ime->im_grab);
	ime->im_destroy.notify = im_destroy;
	wl_signal_add(&im->events.destroy, &ime->im_destroy);
	ime->im_new_popup.notify = im_new_popup;
	wl_signal_add(&im->events.new_popup_surface, &ime->im_new_popup);
	struct text_input *t = active_input(ime);
	if (t != NULL) {
		wlr_input_method_v2_send_activate(im);
		send_state(ime, t);
	}
}

struct ime *ime_create(struct wl_display *display, struct wlr_seat *seat, struct wlr_scene_tree *popups) {
	struct ime *ime = calloc(1, sizeof *ime);
	if (ime == NULL) return NULL;
	ime->seat = seat;
	ime->popups = popups;
	wl_list_init(&ime->inputs);
	wl_list_init(&ime->popups_list);
	ime->text_inputs = wlr_text_input_manager_v3_create(display);
	ime->input_methods = wlr_input_method_manager_v2_create(display);
	ime->new_text_input.notify = new_text_input;
	wl_signal_add(&ime->text_inputs->events.new_text_input, &ime->new_text_input);
	ime->new_input_method.notify = new_input_method;
	wl_signal_add(&ime->input_methods->events.new_input_method, &ime->new_input_method);
	return ime;
}

void ime_focus(struct ime *ime, struct wlr_surface *focus) {
	if (ime == NULL) return;
	struct text_input *t;
	wl_list_for_each(t, &ime->inputs, link) {
		if (t->ti->focused_surface != NULL && t->ti->focused_surface != focus) {
			if (t->ti->current_enabled && ime->im != NULL) {
				wlr_input_method_v2_send_deactivate(ime->im);
				wlr_input_method_v2_send_done(ime->im);
			}
			wlr_text_input_v3_send_leave(t->ti);
		}
		if (focus != NULL && t->ti->focused_surface == NULL &&
				wl_resource_get_client(t->ti->resource) == wl_resource_get_client(focus->resource)) {
			wlr_text_input_v3_send_enter(t->ti, focus);
		}
	}
	popups_place(ime);
}

// a key while the input method holds the keyboard: to it, unless it came from the input
// method's own virtual keyboard (what it types back must reach the app)
static bool grabbed(struct ime *ime, struct wlr_keyboard *kb) {
	if (ime == NULL || ime->grab == NULL) return false;
	struct wlr_virtual_keyboard_v1 *vk = wlr_input_device_get_virtual_keyboard(&kb->base);
	if (vk != NULL && wl_resource_get_client(vk->resource) == wl_resource_get_client(ime->grab->resource)) return false;
	return true;
}

bool ime_key(struct ime *ime, struct wlr_keyboard *kb, uint32_t time_msec, uint32_t keycode, uint32_t state) {
	if (!grabbed(ime, kb)) return false;
	wlr_input_method_keyboard_grab_v2_set_keyboard(ime->grab, kb);
	wlr_input_method_keyboard_grab_v2_send_key(ime->grab, time_msec, keycode, state);
	return true;
}

bool ime_modifiers(struct ime *ime, struct wlr_keyboard *kb) {
	if (!grabbed(ime, kb)) return false;
	wlr_input_method_keyboard_grab_v2_set_keyboard(ime->grab, kb);
	wlr_input_method_keyboard_grab_v2_send_modifiers(ime->grab, &kb->modifiers);
	return true;
}

void ime_finish(struct ime *ime) {
	if (ime == NULL) return;
	wl_list_remove(&ime->new_text_input.link);
	wl_list_init(&ime->new_text_input.link);
	wl_list_remove(&ime->new_input_method.link);
	wl_list_init(&ime->new_input_method.link);
}
