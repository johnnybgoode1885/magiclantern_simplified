#ifndef CANON_UI_H
#define CANON_UI_H

#include <stdint.h>

/* 5D4 Canon-look text: CUD Gothic from ROM, anti-aliased into the RGBA layer. */

int canon_ui_init(void);
int canon_ui_ready(void);

int canon_ui_char_width(int pixel_height, int ch);
int canon_ui_draw_char(int pixel_height, int x, int y, int ch, int fg, int bg, int shadow);

void canon_ui_clear_pixel(int x, int y);
void canon_ui_clear_rect(int x, int y, int w, int h);
void canon_ui_clear_all(void);

/* Blend stored coverage onto a 960x540 ARGB8888 surface in indexed-buffer
 * order, after it was converted from `indexed` through `lut`. */
void canon_ui_blend_argb(uint32_t *rgb, const uint8_t *indexed, const uint32_t *lut);

#endif
