// A canvas: pixels the compositor draws itself (text, the login screen), shown in the scene
// graph as a buffer node, so wlroots composites it like any window and can fade it.
#pragma once
#include <pixman.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_scene.h>

struct canvas {
	struct wlr_buffer base;
	pixman_image_t *image;          // ARGB8888, premultiplied; draw into this
	uint32_t *data;
	int width, height, stride;
	struct wlr_scene_buffer *node;  // where it sits in the scene
};

struct canvas *canvas_create(struct wlr_scene_tree *parent, int width, int height);
void canvas_clear(struct canvas *c);       // fully transparent
void canvas_commit(struct canvas *c);      // show what was drawn (damages the whole canvas)
void canvas_set_opacity(struct canvas *c, float opacity);
void canvas_set_opaque(struct canvas *c, bool opaque);

// a picture (pixman image) as a buffer the scene can show; it keeps a reference to the image.
// Returned with one lock, the caller's: wlr_buffer_unlock() it when done.
struct wlr_buffer *image_buffer(pixman_image_t *image);
void canvas_set_position(struct canvas *c, int x, int y);   // in the parent tree
void canvas_destroy(struct canvas *c);
