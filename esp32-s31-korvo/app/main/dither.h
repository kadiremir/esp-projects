/* Ordered dithering down to the panel's 16 bits, shared by everything that
 * paints soft gradients (ui.c, wx_scene.c): two pictures dithered this way
 * line up exactly, so one can be laid over the other without a visible edge. */
#pragma once
#include <stdint.h>

/* 8x8 Bayer matrix: spreads the 5/6-bit rounding error so the steps blend */
static const uint8_t DITHER_BAYER[8][8] = {
    {  0, 32,  8, 40,  2, 34, 10, 42 }, { 48, 16, 56, 24, 50, 18, 58, 26 },
    { 12, 44,  4, 36, 14, 46,  6, 38 }, { 60, 28, 52, 20, 62, 30, 54, 22 },
    {  3, 35, 11, 43,  1, 33,  9, 41 }, { 51, 19, 59, 27, 49, 17, 57, 25 },
    { 15, 47,  7, 39, 13, 45,  5, 37 }, { 63, 31, 55, 23, 61, 29, 53, 21 },
};

/* RGB565 levels in 8.8 fixed point (red and blue 0..31.0, green 0..63.0) ->
 * one RGB565 pixel. (x, y) picks the threshold each channel is rounded with. */
static inline uint16_t dither565(uint32_t r, uint32_t g, uint32_t b, int32_t x, int32_t y)
{
    uint32_t thr = DITHER_BAYER[y & 7][x & 7] * 4 + 2;      /* 2..254 */
    return (uint16_t)(((r + thr) >> 8 << 11) | ((g + thr) >> 8 << 5) | ((b + thr) >> 8));
}
