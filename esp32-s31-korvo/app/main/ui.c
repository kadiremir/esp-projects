/* Small UI helpers shared by the home screen and the apps. */
#include <math.h>
#include "dither.h"
#include "sys.h"
#include "ui.h"

void ui_init(void)
{
    lv_display_t *disp = lv_display_get_default();
    lv_theme_t *th = lv_theme_default_init(disp, C_ACCENT_B, C_ACCENT_A, true, &lv_font_montserrat_20);
    lv_display_set_theme(disp, th);
    ui_set_brightness(sys_brightness());
}

void ui_set_brightness(int percent)
{
    static lv_obj_t *veil;
    if (percent < SYS_BRIGHTNESS_MIN) percent = SYS_BRIGHTNESS_MIN;    /* never dark enough to get lost */
    if (percent > 100) percent = 100;
    if (!veil) {
        veil = lv_obj_create(lv_layer_sys());         /* above every screen, toast and dialog */
        lv_obj_remove_style_all(veil);
        lv_obj_set_size(veil, LV_PCT(100), LV_PCT(100));
        lv_obj_set_clickable(veil, false);            /* touches pass through */
        lv_obj_set_style_bg_color(veil, lv_color_black(), 0);
    }
    lv_obj_set_style_bg_opa(veil, (lv_opa_t)((100 - percent) * 255 / 100), 0);
}

lv_obj_t *ui_glass_button(lv_obj_t *parent, const char *symbol, int32_t size)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, size, size);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_40, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x10131F), 0);
    lv_obj_set_style_border_width(b, 2, 0);
    lv_obj_set_style_border_color(b, lv_color_white(), 0);
    lv_obj_set_style_border_opa(b, LV_OPA_40, 0);
    lv_obj_set_style_shadow_width(b, 24, 0);
    lv_obj_set_style_shadow_color(b, lv_color_black(), 0);
    lv_obj_set_style_shadow_opa(b, LV_OPA_50, 0);
    /* pressed: accent gradient + slight shrink */
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(b, C_ACCENT_A, LV_STATE_PRESSED);
    lv_obj_set_style_bg_grad_color(b, C_ACCENT_B, LV_STATE_PRESSED);
    lv_obj_set_style_bg_grad_dir(b, LV_GRAD_DIR_HOR, LV_STATE_PRESSED);
    lv_obj_set_style_transform_width(b, -4, LV_STATE_PRESSED);
    lv_obj_set_style_transform_height(b, -4, LV_STATE_PRESSED);

    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, symbol);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
    lv_obj_center(l);
    return b;
}

void ui_style_screen(lv_obj_t *scr)
{
    lv_obj_set_scrollable(scr, false);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(scr, C_BG, 0);
}

static void anim_opa_cb(void *obj, int32_t v) { lv_obj_set_style_opa(obj, (lv_opa_t)v, 0); }
static void anim_y_cb(void *obj, int32_t v)   { lv_obj_set_style_translate_y(obj, v, 0); }

void ui_animate_in(lv_obj_t *obj, uint32_t delay_ms)
{
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_duration(&a, 420);
    lv_anim_set_delay(&a, delay_ms);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);

    lv_anim_set_exec_cb(&a, anim_opa_cb);
    lv_anim_set_values(&a, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_start(&a);

    lv_anim_set_exec_cb(&a, anim_y_cb);
    lv_anim_set_values(&a, 36, 0);
    lv_anim_start(&a);

    lv_obj_set_style_opa(obj, LV_OPA_TRANSP, 0);   /* hidden until the delay ends */
}

/* ---------- dithered gradients ---------- */

/* A w x h gradient from colour a to colour b. */
typedef struct {
    ui_grad_t type;
    int32_t w, h;
    int32_t a[3], d[3];             /* colour a, and the step to colour b */
    float cx, cy, inv_r;            /* glow: its centre, and 1 / the distance to the far corner */
} grad_t;

static void grad_init(grad_t *g, int32_t w, int32_t h, ui_grad_t type, uint32_t rgb_a, uint32_t rgb_b)
{
    g->type = type;
    g->w = w;
    g->h = h;
    for (int k = 0; k < 3; k++) {
        int shift = 16 - 8 * k;
        g->a[k] = (rgb_a >> shift) & 0xFF;
        g->d[k] = (int32_t)((rgb_b >> shift) & 0xFF) - g->a[k];
    }
    /* glow: centred in the upper left, reaching colour b at the far corner */
    g->cx = w * 0.30f;
    g->cy = h * 0.28f;
    g->inv_r = 1.0f / sqrtf((w - g->cx) * (w - g->cx) + (h - g->cy) * (h - g->cy));
}

/* The gradient's colour at (x, y), as RGB565 levels in 8.8 fixed point. */
static inline void grad_at(const grad_t *g, int32_t x, int32_t y, uint32_t out[3])
{
    int32_t t;                                           /* 0..1024 along the gradient */
    if (g->type == UI_GRAD_DIAGONAL) {
        t = (x * g->h + y * g->w) * 512 / (g->w * g->h);
    } else {
        float d = sqrtf((x - g->cx) * (x - g->cx) + (y - g->cy) * (y - g->cy)) * g->inv_r;
        if (d > 1.0f) d = 1.0f;
        t = (int32_t)(d * (1.5f - 0.5f * d) * 1024.0f);  /* fall off a little faster */
    }
    for (int k = 0; k < 3; k++) {
        out[k] = (uint32_t)(g->a[k] * 256 + g->d[k] * t / 4) * (k == 1 ? 63 : 31) / 255;
    }
}

void ui_gradient_render(lv_draw_buf_t *buf, ui_grad_t type, uint32_t rgb_a, uint32_t rgb_b)
{
    if (!buf) return;
    grad_t g;
    grad_init(&g, buf->header.w, buf->header.h, type, rgb_a, rgb_b);
    for (int32_t y = 0; y < g.h; y++) {
        uint16_t *row = lv_draw_buf_goto_xy(buf, 0, y);
        for (int32_t x = 0; x < g.w; x++) {
            uint32_t c[3];
            grad_at(&g, x, y, c);
            row[x] = dither565(c[0], c[1], c[2], x, y);
        }
    }
}

void ui_gradient_region(uint16_t *out, int32_t w, int32_t h, ui_grad_t type, uint32_t rgb_a, uint32_t rgb_b,
                        const lv_area_t *area)
{
    grad_t g;
    grad_init(&g, w, h, type, rgb_a, rgb_b);
    for (int32_t y = area->y1; y <= area->y2; y++) {
        for (int32_t x = area->x1; x <= area->x2; x++, out += 3) {
            uint32_t c[3];
            grad_at(&g, x, y, c);
            out[0] = (uint16_t)c[0];
            out[1] = (uint16_t)c[1];
            out[2] = (uint16_t)c[2];
        }
    }
}

lv_draw_buf_t *ui_gradient_bg(lv_obj_t *obj, int32_t w, int32_t h, ui_grad_t type, uint32_t rgb_a, uint32_t rgb_b)
{
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(rgb_b), 0);       /* fallback / shows when dimmed */
    lv_draw_buf_t *buf = lv_draw_buf_create(w, h, LV_COLOR_FORMAT_RGB565, 0);
    if (!buf) return NULL;
    ui_gradient_render(buf, type, rgb_a, rgb_b);
    lv_obj_set_style_bg_image_src(obj, buf, 0);
    return buf;
}

/* ---------- toast ---------- */

static lv_obj_t *s_toast;

static void toast_deleted(lv_event_t *e)
{
    if (lv_event_get_target_obj(e) == s_toast) s_toast = NULL;
}

void ui_toast(const char *text)
{
    if (s_toast) lv_obj_delete(s_toast);          /* one at a time; also drops its animation */

    lv_obj_t *t = lv_obj_create(lv_layer_top());
    s_toast = t;
    lv_obj_remove_style_all(t);
    lv_obj_set_size(t, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_clickable(t, false);
    lv_obj_set_style_pad_hor(t, 26, 0);
    lv_obj_set_style_pad_ver(t, 13, 0);
    lv_obj_set_style_radius(t, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_90, 0);
    lv_obj_set_style_bg_color(t, lv_color_hex(0x0B0E1C), 0);
    lv_obj_set_style_border_width(t, 1, 0);
    lv_obj_set_style_border_color(t, lv_color_white(), 0);
    lv_obj_set_style_border_opa(t, LV_OPA_30, 0);
    lv_obj_set_style_shadow_width(t, 30, 0);
    lv_obj_set_style_shadow_offset_y(t, 8, 0);
    lv_obj_set_style_shadow_color(t, lv_color_black(), 0);
    lv_obj_set_style_shadow_opa(t, LV_OPA_60, 0);
    lv_obj_align(t, LV_ALIGN_BOTTOM_MID, 0, -26);
    lv_obj_add_event_cb(t, toast_deleted, LV_EVENT_DELETE, NULL);

    lv_obj_t *l = lv_label_create(t);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(l, C_TEXT, 0);

    /* fade in, hold, fade out, then delete itself */
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, t);
    lv_anim_set_exec_cb(&a, anim_opa_cb);
    lv_anim_set_values(&a, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_set_duration(&a, 180);
    lv_anim_set_reverse_delay(&a, 1500);
    lv_anim_set_reverse_duration(&a, 300);
    lv_anim_set_completed_cb(&a, lv_obj_delete_anim_completed_cb);
    lv_anim_start(&a);
}
