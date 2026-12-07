/* JPEG -> screen-sized RGB565 picture. No LVGL or RTOS dependencies. */
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint16_t w, h;
    uint16_t px[];          /* w * h pixels, RGB565, row by row */
} photo_t;

/* Decodes a baseline JPEG, turns it upright (EXIF orientation) and scales it to
 * fit inside max_w x max_h, keeping its proportions. Returns NULL if the file is
 * not a baseline JPEG (progressive ones are not supported) or memory runs out. */
photo_t *photo_decode(const uint8_t *jpeg, size_t size, int max_w, int max_h);
void photo_free(photo_t *p);
