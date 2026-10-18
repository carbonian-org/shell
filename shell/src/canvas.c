// A canvas: see canvas.h.
#include "canvas.h"

#include <drm_fourcc.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/interfaces/wlr_buffer.h>

static void canvas_buffer_destroy(struct wlr_buffer *buffer) {
	struct canvas *c = wl_container_of(buffer, c, base);
	pixman_image_unref(c->image);
	free(c->data);
	free(c);
}

// wlroots reads the pixels straight from memory (pixman renderer: no copy to a GPU)
static bool canvas_begin_access(struct wlr_buffer *buffer, uint32_t flags,
		void **data, uint32_t *format, size_t *stride) {
	struct canvas *c = wl_container_of(buffer, c, base);
	*data = c->data;
	*format = DRM_FORMAT_ARGB8888;
	*stride = c->stride;
	return true;
}

static void canvas_end_access(struct wlr_buffer *buffer) {}

static const struct wlr_buffer_impl canvas_impl = {
	.destroy = canvas_buffer_destroy,
	.begin_data_ptr_access = canvas_begin_access,
	.end_data_ptr_access = canvas_end_access,
};

struct image_buffer {
	struct wlr_buffer base;
	pixman_image_t *image;
};

static void image_buffer_destroy(struct wlr_buffer *buffer) {
	struct image_buffer *b = wl_container_of(buffer, b, base);
	pixman_image_unref(b->image);
	free(b);
}

static bool image_buffer_access(struct wlr_buffer *buffer, uint32_t flags,
		void **data, uint32_t *format, size_t *stride) {
	struct image_buffer *b = wl_container_of(buffer, b, base);
	*data = pixman_image_get_data(b->image);
	*format = DRM_FORMAT_ARGB8888;
	*stride = (size_t)pixman_image_get_stride(b->image);
	return true;
}

static const struct wlr_buffer_impl image_buffer_impl = {
	.destroy = image_buffer_destroy,
	.begin_data_ptr_access = image_buffer_access,
	.end_data_ptr_access = canvas_end_access,
};

struct wlr_buffer *image_buffer(pixman_image_t *image) {
	struct image_buffer *b = calloc(1, sizeof(*b));
	if (b == NULL) return NULL;
	b->image = pixman_image_ref(image);
	wlr_buffer_init(&b->base, &image_buffer_impl, pixman_image_get_width(image), pixman_image_get_height(image));
	wlr_buffer_lock(&b->base);
	wlr_buffer_drop(&b->base);   // alive while locked
	return &b->base;
}

struct canvas *canvas_create(struct wlr_scene_tree *parent, int width, int height) {
	struct canvas *c = calloc(1, sizeof(*c));
	c->width = width;
	c->height = height;
	c->stride = width * 4;
	c->data = calloc((size_t)c->stride * height, 1);
	c->image = pixman_image_create_bits_no_clear(PIXMAN_a8r8g8b8, width, height, c->data, c->stride);
	wlr_buffer_init(&c->base, &canvas_impl, width, height);
	c->node = wlr_scene_buffer_create(parent, &c->base);
	return c;
}

void canvas_clear(struct canvas *c) {
	memset(c->data, 0, (size_t)c->stride * c->height);
}

void canvas_commit(struct canvas *c) {
	pixman_region32_t damage;
	pixman_region32_init_rect(&damage, 0, 0, c->width, c->height);
	wlr_scene_buffer_set_buffer_with_damage(c->node, &c->base, &damage);
	pixman_region32_fini(&damage);
}

// all of it hides what is under it (the scene then does not draw that): or none
void canvas_set_opaque(struct canvas *c, bool opaque) {
	pixman_region32_t region;
	pixman_region32_init_rect(&region, 0, 0, opaque ? c->width : 0, opaque ? c->height : 0);
	wlr_scene_buffer_set_opaque_region(c->node, &region);
	pixman_region32_fini(&region);
}

void canvas_set_opacity(struct canvas *c, float opacity) {
	wlr_scene_buffer_set_opacity(c->node, opacity);
}

void canvas_set_position(struct canvas *c, int x, int y) {
	wlr_scene_node_set_position(&c->node->node, x, y);
}

void canvas_destroy(struct canvas *c) {
	wlr_scene_node_destroy(&c->node->node);
	wlr_buffer_drop(&c->base);   // freed by canvas_buffer_destroy once nobody holds it
}
