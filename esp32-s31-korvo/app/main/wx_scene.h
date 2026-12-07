/* Animated weather scene for the hero tile: shaded clouds, a sun with light
 * shafts, a moon and stars, rain, snow, fog and lightning.
 *
 * The scene is drawn in software on top of a copy of the card's background, so
 * the caller can dither the result to the panel's 16 bits in one go; soft glows
 * blended by LVGL would show bands there.
 * No ESP-IDF or LVGL dependencies, so it also builds on a computer. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "weather.h"

#define WX_SCENE_W   168    /* frame size in pixels */
#define WX_SCENE_H   172
#define WX_SCENE_OX  18     /* where the 128 px icon box sits inside the frame; */
#define WX_SCENE_OY  20     /* the margin around it is room for glows and rain */

typedef struct { int16_t x1, y1, x2, y2; } wx_rect_t;      /* inclusive; x2 < x1 when empty */

/* Draws the scene for `kind` at time `ms` into `out`, an RGB565 picture of
 * WX_SCENE_W x WX_SCENE_H pixels with `stride` pixels to a row.
 *
 * `bg` is what lies behind the scene: three channels per pixel, as RGB565
 * levels in 8.8 fixed point (red and blue 0..31.0, green 0..63.0). The result
 * is dithered as in dither.h, with the picture's top left corner counting as
 * (dither_x, dither_y), so that it lines up with a dithered background.
 *
 * To keep a frame cheap, only the part of the picture that differs from the
 * previous call's is written, and that part is returned. Pass `fresh` on the
 * first call and whenever `bg` has changed, to have all of it written.
 *
 * `night` swaps the sun for the moon when it is clear or partly cloudy.
 * The artwork for a kind is built the first time it is drawn. */
wx_rect_t wx_scene_render(uint16_t *out, int stride, int dither_x, int dither_y, const uint16_t *bg,
                          wx_kind_t kind, bool night, uint32_t ms, bool fresh);
