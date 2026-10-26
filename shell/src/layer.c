// wlr-layer-shell: a client puts a surface on a layer of one screen (background, bottom, top, overlay), anchored to its
// edges. Written for lan-mouse (capture at the screen's edge); bars and docks would work too, but the shell's own panels
// are windows, so the exclusive zone is not honoured: every surface gets the whole screen to place itself in.
//
// Owners (architecture.md S1 to S3): the module owns the four layer trees (created in layer_init, children of the scene,
// freed with it) and one struct layer per surface (calloc in layer_new, freed by its destroy listener). The one
// listener on the global, new_surface, is added in layer_init and removed in layer_finish (main() calls it before the
// teardown: wlroots asserts that no listener is left on an object it destroys).
#define _POSIX_C_SOURCE 200809L
#include <stdlib.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/util/log.h>
#include "layer.h"
#include "shell.h"
#include "style.h"   // ptr_x, ptr_y

static struct wlr_layer_shell_v1 *layer_shell;
static struct wl_listener new_surface;
static struct wlr_scene_tree *trees[4];   // by enum zwlr_layer_shell_v1_layer: background, bottom, top, overlay

struct layer {
	struct shell *shell;
	struct wlr_layer_surface_v1 *surface;
	struct wlr_scene_layer_surface_v1 *scene;
	struct wl_listener commit, map, unmap, destroy;
	bool has_keys;   // it holds the keyboard (exclusive interactivity)
};

// the keyboard goes back to the window that had it before (the most recent one)
static void keys_give_back(struct layer *l) {
	struct shell *shell = l->shell;
	if (!l->has_keys) return;
	l->has_keys = false;
	if (shell->seat->keyboard_state.focused_surface != l->surface->surface) return;
	wlr_seat_keyboard_clear_focus(shell->seat);
	if (shell->locked || wl_list_empty(&shell->toplevels)) return;
	struct toplevel *top = wl_container_of(shell->toplevels.next, top, link);
	focus_toplevel(top);
}

static void keys_take(struct layer *l) {
	struct shell *shell = l->shell;
	struct wlr_layer_surface_v1 *ls = l->surface;
	bool want = ls->surface->mapped && !shell->locked &&
		ls->current.keyboard_interactive == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE;
	if (!want) {
		keys_give_back(l);
		return;
	}
	struct wlr_keyboard *kb = wlr_seat_get_keyboard(shell->seat);
	l->has_keys = true;
	if (shell->seat->keyboard_state.focused_surface == ls->surface) return;
	if (kb != NULL) wlr_seat_keyboard_notify_enter(shell->seat, ls->surface, kb->keycodes, kb->num_keycodes, &kb->modifiers);
	else wlr_seat_keyboard_notify_enter(shell->seat, ls->surface, NULL, 0, NULL);
}

static void layer_commit(struct wl_listener *listener, void *data) {
	struct layer *l = wl_container_of(listener, l, commit);
	struct wlr_layer_surface_v1 *ls = l->surface;
	if (!ls->initialized) return;
	struct wlr_box area = {0};
	if (ls->output != NULL) wlr_output_layout_get_box(l->shell->output_layout, ls->output, &area);
	wlr_scene_node_set_position(&l->scene->tree->node, area.x, area.y);
	struct wlr_box full = { 0, 0, area.width, area.height }, usable = full;
	wlr_scene_layer_surface_v1_configure(l->scene, &full, &usable);
	if (ls->surface->mapped) keys_take(l);
}

static void layer_map(struct wl_listener *listener, void *data) {
	struct layer *l = wl_container_of(listener, l, map);
	keys_take(l);
}

static void layer_unmap(struct wl_listener *listener, void *data) {
	struct layer *l = wl_container_of(listener, l, unmap);
	keys_give_back(l);
}

static void layer_destroy(struct wl_listener *listener, void *data) {
	struct layer *l = wl_container_of(listener, l, destroy);
	keys_give_back(l);
	wl_list_remove(&l->commit.link);
	wl_list_remove(&l->map.link);
	wl_list_remove(&l->unmap.link);
	wl_list_remove(&l->destroy.link);
	free(l);
}

static struct shell *the_shell;

static void layer_new_surface(struct wl_listener *listener, void *data) {
	struct wlr_layer_surface_v1 *ls = data;
	struct shell *shell = the_shell;
	if (ls->output == NULL) {   // none named: the screen the pointer is on, else the first
		ls->output = wlr_output_layout_output_at(shell->output_layout, ptr_x(shell), ptr_y(shell));
		if (ls->output == NULL) {
			struct wlr_output_layout_output *first;
			wl_list_for_each(first, &shell->output_layout->outputs, link) { ls->output = first->output; break; }
		}
		if (ls->output == NULL) {
			wlr_layer_surface_v1_destroy(ls);
			return;
		}
	}
	unsigned layer = ls->pending.layer < 4 ? ls->pending.layer : ZWLR_LAYER_SHELL_V1_LAYER_TOP;
	struct layer *l = calloc(1, sizeof *l);
	if (l == NULL) {
		wlr_layer_surface_v1_destroy(ls);
		return;
	}
	l->shell = shell;
	l->surface = ls;
	l->scene = wlr_scene_layer_surface_v1_create(trees[layer], ls);
	if (l->scene == NULL) {
		free(l);
		wlr_layer_surface_v1_destroy(ls);
		return;
	}
	l->commit.notify = layer_commit;
	wl_signal_add(&ls->surface->events.commit, &l->commit);
	l->map.notify = layer_map;
	wl_signal_add(&ls->surface->events.map, &l->map);
	l->unmap.notify = layer_unmap;
	wl_signal_add(&ls->surface->events.unmap, &l->unmap);
	l->destroy.notify = layer_destroy;
	wl_signal_add(&ls->events.destroy, &l->destroy);
}

void layer_init(struct shell *shell) {
	the_shell = shell;
	// the background and bottom layers are under the windows, top and overlay over everything the shell shows but the lock
	for (int i = 0; i < 4; i++) trees[i] = wlr_scene_tree_create(&shell->scene->tree);
	wlr_scene_node_place_below(&trees[0]->node, &shell->live->node);
	wlr_scene_node_place_below(&trees[1]->node, &shell->live->node);
	wlr_scene_node_place_above(&trees[0]->node, &shell->background->node);
	wlr_scene_node_place_above(&trees[1]->node, &trees[0]->node);
	layer_shell = wlr_layer_shell_v1_create(shell->display, 4);
	new_surface.notify = layer_new_surface;
	wl_signal_add(&layer_shell->events.new_surface, &new_surface);
}

void layer_finish(struct shell *shell) {
	(void)shell;
	if (new_surface.link.prev != NULL) wl_list_remove(&new_surface.link);
	wl_list_init(&new_surface.link);
}
