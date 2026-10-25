// Pictures for the overview (thumbs.c): a space as it was, small: the GPU downscale (gpu_small, gpu_thumb), a client's texture as an image, and space_picture. Moved verbatim out of carbonian-shell.c.
// 
// Owners (architecture.md S1 to S3): gpu_small returns a buffer with ONE lock, the caller's (the allocation is dropped, it lives while locked); the callers unlock it (the overview takes its own lock in overview_show). gpu_thumb and space_picture follow the same rule. The module keeps no state of its own and adds no timer or listener.
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <math.h>
#include <getopt.h>
#include <signal.h>
#include <stdbool.h>
#include <ctype.h>
#include <dirent.h>
#include <fnmatch.h>
#include <dlfcn.h>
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
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/backend.h>
#include <wlr/render/gles2.h>
#include <wlr/render/pixman.h>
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
#include <wlr/types/wlr_switch.h>
#include <wlr/types/wlr_output_management_v1.h>
#include <wlr/types/wlr_cursor_shape_v1.h>
#include <wlr/types/wlr_foreign_toplevel_management_v1.h>
#include <wlr/types/wlr_xdg_foreign_registry.h>
#include <wlr/types/wlr_xdg_foreign_v1.h>
#include <wlr/types/wlr_xdg_foreign_v2.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_idle_notify_v1.h>
#include <wlr/types/wlr_relative_pointer_v1.h>
#include <wlr/types/wlr_pointer_constraints_v1.h>
#include <wlr/util/region.h>
#include <wlr/types/wlr_session_lock_v1.h>
#include <wlr/render/color.h>
#include <wlr/types/wlr_gamma_control_v1.h>
#include <wlr/types/wlr_keyboard_shortcuts_inhibit_v1.h>
#include <wlr/types/wlr_tearing_control_v1.h>
#include <wlr/types/wlr_security_context_v1.h>
#include <wlr/types/wlr_content_type_v1.h>
#include <wlr/types/wlr_alpha_modifier_v1.h>
#include <wlr/types/wlr_virtual_pointer_v1.h>
#include <wlr/types/wlr_output_power_management_v1.h>
#include <wlr/types/wlr_xdg_dialog_v1.h>
#include <wlr/types/wlr_xdg_system_bell_v1.h>
#include <wlr/types/wlr_xdg_toplevel_icon_v1.h>
#include <wlr/types/wlr_xdg_toplevel_tag_v1.h>
#include <wlr/types/wlr_ext_image_copy_capture_v1.h>
#include <wlr/types/wlr_ext_image_capture_source_v1.h>
#include <wlr/types/wlr_ext_data_control_v1.h>
#include <wlr/types/wlr_linux_drm_syncobj_v1.h>
#include <wlr/backend.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_tablet_v2.h>
#include <wlr/types/wlr_tablet_tool.h>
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
#include "anim.h"
#include "canvas.h"
#include "dock.h"
#include "ime.h"
#include "frame.h"
#include "greeter.h"
#include "handoff.h"
#include "overview.h"
#include "panes.h"
#include "shutdown.h"
#include "palette.h"
#include "controls.h"
#include "shell.h"
#include "keyhints.h"
#include "pens.h"
#include "rules.h"
#include "style.h"
#include "toasts.h"
#include "bell.h"
#include "capture.h"
#include "gestures.h"
#include "sheets.h"
#include "ctl.h"
#include "lock.h"
#include "animations.h"
#include "hotcorner.h"
#include "overview_glue.h"
#include "thumbs.h"

// ---- pictures for the overview: a space as it was, small ----

static void free_pixels(pixman_image_t *image, void *data) {
	free(data);
}

// A small picture of textures drawn on the GPU, kept there: the first part fills a full_w x full_h
// frame, the others go where they are in it. A buffer with one lock (the caller's), or NULL when
// the renderer cannot. It is not read back: a read back waits for the GPU (1.2-1.5 s in the VM
// for the widgets, hundreds of ms on a Pi 2); the scene shows it, scaled, as it is.
struct wlr_buffer *gpu_small(struct shell *shell, int full_w, int full_h,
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
pixman_image_t *gpu_thumb(struct shell *shell, int full_w, int full_h,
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
pixman_image_t *texture_image(struct wlr_texture *tex) {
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

pixman_image_t *scaled_image(pixman_image_t *src, int w) {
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
// the width the pictures of the spaces are kept at: OVERVIEW_THUMB_W on a small machine (a Pi 2's GPU memory
// is short), 960 px where there are 3 GiB or more; the swipe shows the next space with it
static int space_thumb_width(void) {
	static int width;
	if (width) return width;
	width = OVERVIEW_THUMB_W;
	FILE *f = fopen("/proc/meminfo", "r");
	if (f != NULL) {
		char line[128];
		long kb = 0;
		while (fgets(line, sizeof line, f)) {
			if (sscanf(line, "MemTotal: %ld kB", &kb) == 1) break;
		}
		fclose(f);
		if (kb >= 3L * 1024 * 1024) width = 960;
	}
	return width;
}

struct wlr_buffer *space_picture(struct shell *shell) {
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
			space_thumb_width(), space_thumb_width() * (int)base->height / (int)base->width);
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
	pixman_image_t *small = scaled_image(full, space_thumb_width());
	pixman_image_unref(full);
	struct wlr_buffer *buf = image_buffer(small);
	pixman_image_unref(small);
	return buf;
}
