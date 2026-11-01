// The VR home's keyboard (vkbd.c): its picture for the home, and the keys through a keyboard of the compositor's own.
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct shell;

bool vkbd_start(struct shell *shell);         // made (once) and drawn again; false: it could not be
void vkbd_size(int *w, int *h);               // its picture's size
bool vkbd_dirty(void);                        // its picture changed since vkbd_draw
void vkbd_draw(uint8_t *dst, int w, int h);   // into BGRA pixels (stride w * 4)
void vkbd_hover(double u, double v);          // the pointer on it (0..1 across and down), u < 0: off it
void vkbd_press(void);                        // the trigger on the key pointed at
void vkbd_reset(void);                        // every modifier up
void vkbd_finish(void);
