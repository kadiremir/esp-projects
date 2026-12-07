#pragma once
#include "lvgl.h"

/* Shared palette */
#define C_BG         lv_color_hex(0x0A0E22)
#define C_ACCENT_A   lv_color_hex(0x00D4FF)   /* cyan   */
#define C_ACCENT_B   lv_color_hex(0x8B5CF6)   /* violet */
#define C_DANGER_A   lv_color_hex(0xFF5F6D)
#define C_DANGER_B   lv_color_hex(0xFFC371)
#define C_TEXT       lv_color_hex(0xF2F5FF)
#define C_TEXT_DIM   lv_color_hex(0x8C93B8)

/* ---- shared helpers (ui.c) ---- */

/* Call once after the display is up: dark theme for the stock widgets
 * (keyboard, text field, slider) so they match the rest of the UI, and the
 * saved brightness. */
void ui_init(void);

/* Screen brightness, 20..100 percent. The backlight on this board is not
 * connected to the chip, so this darkens the picture instead: a black veil over
 * everything, on LVGL's topmost layer. */
void ui_set_brightness(int percent);

/* Frosted-glass round button with a symbol (back / close / arrows). */
lv_obj_t *ui_glass_button(lv_obj_t *parent, const char *symbol, int32_t size);

/* Page background: flat dark navy (a gradient this dark bands on the 16-bit panel). */
void ui_style_screen(lv_obj_t *scr);

/* Fade/slide `obj` in after `delay_ms`. */
void ui_animate_in(lv_obj_t *obj, uint32_t delay_ms);

/* Gradient backgrounds. LVGL's own gradients show clear bands on this 16-bit
 * panel, so these are rendered once into an RGB565 image with ordered dithering
 * and used as the object's background image (which is also faster to redraw). */
typedef enum {
    UI_GRAD_DIAGONAL,   /* colour a top-left -> colour b bottom-right */
    UI_GRAD_GLOW,       /* colour a glowing in the upper left, fading into b */
} ui_grad_t;
/* Gives `obj` a w x h gradient background. Returns the image so it can be
 * repainted later with ui_gradient_render(); NULL if out of memory, in which
 * case the object keeps a plain bg colour. */
lv_draw_buf_t *ui_gradient_bg(lv_obj_t *obj, int32_t w, int32_t h, ui_grad_t type, uint32_t rgb_a, uint32_t rgb_b);
void ui_gradient_render(lv_draw_buf_t *buf, ui_grad_t type, uint32_t rgb_a, uint32_t rgb_b);

/* Part of a w x h gradient before it is rounded to 16 bits, for drawing on top
 * of it without losing the dithering: three channels per pixel, as RGB565
 * levels in 8.8 fixed point (see dither.h). */
void ui_gradient_region(uint16_t *out, int32_t w, int32_t h, ui_grad_t type, uint32_t rgb_a, uint32_t rgb_b,
                        const lv_area_t *area);

/* Short message pill at the bottom of the screen; fades out by itself. */
void ui_toast(const char *text);

/* ---- home screen + apps ---- */
void launcher_create(void);
void launcher_show(lv_screen_load_anim_t anim, bool delete_current);

/* Weather hero tile for the home screen (weather_card.c). */
lv_obj_t *weather_card_create(lv_obj_t *parent, int32_t w, int32_t h);

void settings_open(void);
void settings_open_name(void);     /* straight to the Name page */
void photo_frame_open(void);
