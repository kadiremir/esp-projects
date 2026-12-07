/* Weather hero tile on the home screen: an animated picture of the weather and
 * the condition for the selected day, and a 7-day strip underneath. Tap a day
 * or swipe the card to change it; the card's glow colour follows the weather.
 *
 * With today selected the main part shows the temperature right now; other days
 * show their forecast range. The day strip always shows the daily forecast.
 *
 * The data comes from the weather task (weather.h), which this card polls.
 * Until there is one it says why (no Wi-Fi / loading / failed), and a tap opens
 * Settings. */
#include <stdlib.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "ui.h"
#include "weather.h"
#include "wx_scene.h"

static const uint32_t GLOW[] = {
    [WX_SUNNY]  = 0xE8862A,
    [WX_PARTLY] = 0xD9623C,
    [WX_CLOUDY] = 0xC0474F,
    [WX_FOG]    = 0x5B6790,
    [WX_RAIN]   = 0x2C6BD0,
    [WX_SNOW]   = 0x3F8FCB,
    [WX_STORM]  = 0x6A45D6,
};
#define GLOW_NIGHT  0x34449A                 /* clear or partly cloudy, after dark */
#define GLOW_IDLE   0x3C4474                 /* no forecast yet */
#define CARD_BASE   0x15172F                 /* dark edge the glow fades into */
#define PAD         20
#define ICON_Y      46                       /* top of the weather picture's 128 px box */
#define CHIP_W      60
#define CHIP_H      76
#define CHIP_GAP    8

static lv_obj_t *s_card, *s_body, *s_icon, *s_day, *s_big, *s_cond, *s_detail;
static lv_obj_t *s_chips[WX_DAYS], *s_chip_day[WX_DAYS], *s_chip_icon[WX_DAYS], *s_chip_hi[WX_DAYS];
static lv_draw_buf_t *s_bg;      /* the card's glow, repainted when the day changes */
static int32_t s_w, s_h;         /* the card's size */
static wx_forecast_t s_fc;       /* copy of the forecast being shown */
static uint32_t s_version;       /* weather_version() of that copy */
static int s_sel;

/* ---------- weather icons, drawn from primitives ----------
 * Every icon is designed in a 100x100 box and scaled to the object's size.
 * These are the 28 px ones in the day strip; the big one is the animated scene
 * further down, and falls back to one of these if there is no memory for it. */

#define U(v) ((int32_t)(v) * s / 100)

static void blob(lv_layer_t *layer, const lv_area_t *box, int32_t s,
                 int x, int y, int w, int h, lv_color_t color)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE;
    d.bg_color = color;
    lv_area_t a = { box->x1 + U(x), box->y1 + U(y), box->x1 + U(x + w) - 1, box->y1 + U(y + h) - 1 };
    lv_draw_rect(layer, &d, &a);
}

/* Cloud at (ox, oy), `k` percent of full size. Drawn twice: a shaded copy
 * slightly lower, then the lit one, which leaves a soft underside. */
static void cloud(lv_layer_t *layer, const lv_area_t *box, int32_t s, int ox, int oy, int k,
                  uint32_t lit, uint32_t shade)
{
    static const int8_t parts[][4] = {
        {  8, 56, 84, 30 },   /* base */
        { 15, 33, 38, 38 },   /* left puff */
        { 32, 19, 50, 50 },   /* top puff */
        { 61, 45, 30, 30 },   /* right puff */
    };
    for (int pass = 0; pass < 2; pass++) {
        int dy = pass == 0 ? 6 : 0;
        lv_color_t c = lv_color_hex(pass == 0 ? shade : lit);
        for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
            const int8_t *p = parts[i];
            blob(layer, box, s, ox + p[0] * k / 100, oy + (p[1] + dy) * k / 100,
                 p[2] * k / 100, p[3] * k / 100, c);
        }
    }
}

static void sun(lv_layer_t *layer, const lv_area_t *box, int32_t s, int cx, int cy, int r)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE;
    d.bg_color = lv_color_hex(0xFFE46B);
    d.bg_grad.dir = LV_GRAD_DIR_VER;
    d.bg_grad.stops_count = 2;
    d.bg_grad.stops[0] = (lv_grad_stop_t){ .color = lv_color_hex(0xFFE46B), .opa = LV_OPA_COVER, .frac = 0 };
    d.bg_grad.stops[1] = (lv_grad_stop_t){ .color = lv_color_hex(0xFF9A1F), .opa = LV_OPA_COVER, .frac = 255 };
    d.shadow_color = lv_color_hex(0xFFA51F);            /* glow */
    d.shadow_width = U(r);
    d.shadow_spread = U(r) / 6;
    d.shadow_opa = LV_OPA_60;
    lv_area_t a = { box->x1 + U(cx - r), box->y1 + U(cy - r), box->x1 + U(cx + r) - 1, box->y1 + U(cy + r) - 1 };
    lv_draw_rect(layer, &d, &a);
}

static void moon(lv_layer_t *layer, const lv_area_t *box, int32_t s, int cx, int cy, int r)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE;
    d.bg_color = lv_color_hex(0xF3F1E4);
    d.shadow_color = lv_color_hex(0xA9B8FF);            /* cool glow */
    d.shadow_width = U(r);
    d.shadow_spread = U(r) / 8;
    d.shadow_opa = LV_OPA_40;
    lv_area_t a = { box->x1 + U(cx - r), box->y1 + U(cy - r), box->x1 + U(cx + r) - 1, box->y1 + U(cy + r) - 1 };
    lv_draw_rect(layer, &d, &a);
    /* craters, relative to the disc */
    static const int8_t spots[][3] = { { -38, -30, 34 }, { 22, -6, 26 }, { -20, 34, 22 } };   /* x%, y%, size% of r */
    for (size_t i = 0; i < sizeof(spots) / sizeof(spots[0]); i++) {
        int w = r * spots[i][2] / 50;
        blob(layer, box, s, cx + r * spots[i][0] / 100 - w / 2, cy + r * spots[i][1] / 100 - w / 2, w, w,
             lv_color_hex(0xCDD0DF));
    }
}

static void bolt(lv_layer_t *layer, const lv_area_t *box, int32_t s)
{
    static const int8_t tris[2][6] = {
        { 57, 62, 41, 82, 53, 82 },
        { 47, 78, 59, 78, 44, 99 },
    };
    lv_draw_triangle_dsc_t t;
    lv_draw_triangle_dsc_init(&t);
    t.color = lv_color_hex(0xFFD23F);
    for (int i = 0; i < 2; i++) {
        for (int k = 0; k < 3; k++) {
            t.p[k].x = box->x1 + U(tris[i][k * 2]);
            t.p[k].y = box->y1 + U(tris[i][k * 2 + 1]);
        }
        lv_draw_triangle(layer, &t);
    }
}

/* The icon object's user data: the kind, plus this bit after dark. */
#define ICON_NIGHT 0x100

static void icon_paint(lv_layer_t *layer, const lv_area_t *box, int32_t s, uintptr_t what)
{
    bool night = what & ICON_NIGHT;
    switch ((wx_kind_t)(what & 0xFF)) {
    case WX_SUNNY:
        if (night) moon(layer, box, s, 50, 50, 27);
        else       sun(layer, box, s, 50, 50, 27);
        break;
    case WX_PARTLY:
        if (night) moon(layer, box, s, 67, 32, 21);
        else       sun(layer, box, s, 67, 32, 21);
        cloud(layer, box, s, 0, 6, 100, 0xF6F9FF, 0xB7C4E6);
        break;
    case WX_CLOUDY:
        cloud(layer, box, s, 38, 0, 62, 0xAAB6D8, 0x8590B6);     /* far cloud */
        cloud(layer, box, s, 0, 6, 100, 0xF6F9FF, 0xB7C4E6);
        break;
    case WX_FOG:
        cloud(layer, box, s, 0, -8, 100, 0xDDE3F2, 0x9AA6C8);
        blob(layer, box, s, 12, 84, 62, 6, lv_color_hex(0xC3CCE4));
        blob(layer, box, s, 28, 93, 60, 6, lv_color_hex(0xC3CCE4));
        break;
    case WX_RAIN:
        cloud(layer, box, s, 0, -8, 100, 0xE9EEFB, 0xA3B0D6);
        for (int i = 0; i < 3; i++) {
            blob(layer, box, s, 27 + i * 20, 84 + (i == 1 ? 3 : 0), 6, 13, lv_color_hex(0x69B7FF));
        }
        break;
    case WX_SNOW:
        cloud(layer, box, s, 0, -8, 100, 0xE9EEFB, 0xA3B0D6);
        for (int i = 0; i < 3; i++) {
            blob(layer, box, s, 26 + i * 20, 85 + (i == 1 ? 5 : 0), 9, 9, lv_color_white());
        }
        break;
    case WX_STORM:
        cloud(layer, box, s, 0, -8, 100, 0xD3D9EC, 0x8A94BA);
        bolt(layer, box, s);
        break;
    }
}

static void icon_event(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target_obj(e);
    int32_t s = lv_obj_get_width(obj);
    int32_t ext = s / 4;                             /* room for the sun's glow */

    if (lv_event_get_code(e) == LV_EVENT_REFR_EXT_DRAW_SIZE) {
        lv_event_set_ext_draw_size(e, ext);
        return;
    }

    lv_layer_t *layer = lv_event_get_layer(e);
    uintptr_t what = (uintptr_t)lv_obj_get_user_data(obj);
    lv_opa_t opa = lv_obj_get_style_opa_recursive(obj, LV_PART_MAIN);
    lv_area_t box;
    lv_obj_get_coords(obj, &box);

    if (opa <= LV_OPA_MIN) return;
    if (opa >= LV_OPA_MAX) {
        icon_paint(layer, &box, s, what);
        return;
    }

    /* Mid-fade. The shapes overlap, so blending them one by one would show every
     * seam: paint the icon opaque on an off-screen layer and blend that once. */
    lv_area_t area = box;
    lv_area_increase(&area, ext, ext);
    const lv_area_t *clip = &layer->_clip_area;      /* only the strip being redrawn */
    if (area.x1 < clip->x1) area.x1 = clip->x1;
    if (area.y1 < clip->y1) area.y1 = clip->y1;
    if (area.x2 > clip->x2) area.x2 = clip->x2;
    if (area.y2 > clip->y2) area.y2 = clip->y2;
    if (area.x1 > area.x2 || area.y1 > area.y2) return;
    lv_layer_t *tmp = lv_draw_layer_create(layer, LV_COLOR_FORMAT_ARGB8888, &area);
    icon_paint(tmp, &box, s, what);
    lv_draw_image_dsc_t img;
    lv_draw_image_dsc_init(&img);
    img.opa = opa;
    img.src = tmp;
    lv_draw_layer(layer, &img, &area);
}

static lv_obj_t *icon_create(lv_obj_t *parent, int32_t size, wx_kind_t kind)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, size, size);
    lv_obj_set_clickable(o, false);
    lv_obj_set_user_data(o, (void *)(uintptr_t)kind);
    lv_obj_add_event_cb(o, icon_event, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(o, icon_event, LV_EVENT_REFR_EXT_DRAW_SIZE, NULL);
    lv_obj_refresh_ext_draw_size(o);
    return o;
}

/* ---------- animated weather picture ----------
 * wx_scene draws it over a copy of the card's glow, 25 times a second, into a
 * plain opaque image. It is larger than the icon box so that glows and rain
 * have room to fade out before its edge. */

#define SCENE_X      (PAD - WX_SCENE_OX)     /* puts the scene's icon box where the flat icon would be */
#define SCENE_Y      (ICON_Y - WX_SCENE_OY)
#define SCENE_BYTES  (WX_SCENE_W * WX_SCENE_H * 3 * sizeof(uint16_t))

static lv_obj_t *s_scene;                    /* NULL: no memory, the flat icon is used instead */
static lv_draw_buf_t *s_scene_img;           /* what is on screen, RGB565 */
static uint16_t *s_scene_bg;                 /* the glow behind the scene, before dithering */
static wx_kind_t s_scene_kind = WX_CLOUDY;
static bool s_scene_night;

/* `fresh`: the glow behind the scene has changed. */
static void scene_draw(bool fresh)
{
    wx_rect_t r = wx_scene_render(lv_draw_buf_goto_xy(s_scene_img, 0, 0), s_scene_img->header.stride / 2,
                                  SCENE_X, SCENE_Y, s_scene_bg, s_scene_kind, s_scene_night, lv_tick_get(), fresh);
    if (r.x2 < r.x1) return;

    /* only the part that changed needs redrawing */
    lv_area_t part = { r.x1, r.y1, r.x2, r.y2 };
    if (fresh) {
        lv_obj_invalidate(s_scene);
    } else {
        lv_area_t at;
        lv_obj_get_coords(s_scene, &at);
        lv_area_move(&part, at.x1, at.y1);
        lv_obj_invalidate_area(s_scene, &part);
    }
}

static void scene_tick(lv_timer_t *t)
{
    (void)t;
    if (lv_obj_get_screen(s_card) != lv_screen_active()) return;      /* an app is open: nothing to see */

    /* how it is doing, logged once: 300 frames, after the start-up animations are over */
    enum { SKIP = 150, COUNT = 300 };
    static int64_t spent, since;
    static int frames;
    int64_t t0 = esp_timer_get_time();
    scene_draw(false);
    if (frames == SKIP) since = t0;
    if (frames >= SKIP && frames < SKIP + COUNT) spent += esp_timer_get_time() - t0;
    if (frames == SKIP + COUNT) {
        ESP_LOGI("weather", "scene: %d us to draw a frame, one every %d ms", (int)(spent / COUNT),
                 (int)((t0 - since) / COUNT / 1000));
    }
    if (frames <= SKIP + COUNT) frames++;
}

static bool scene_create(lv_obj_t *parent)
{
    if (!s_bg) return false;                 /* no glow to draw it on */
    s_scene_img = lv_draw_buf_create(WX_SCENE_W, WX_SCENE_H, LV_COLOR_FORMAT_RGB565, 0);
    s_scene_bg = malloc(SCENE_BYTES);
    if (!s_scene_img || !s_scene_bg) {
        if (s_scene_img) lv_draw_buf_destroy(s_scene_img);
        free(s_scene_bg);
        return false;
    }
    s_scene = lv_image_create(parent);
    lv_image_set_src(s_scene, s_scene_img);
    lv_obj_set_pos(s_scene, SCENE_X, SCENE_Y);
    /* An image only counts as covering what is under it if it has a solid
     * background. With one, a new frame costs LVGL the image and the text on
     * top of it; without, it repaints the screen and the whole card beneath. */
    lv_obj_set_style_bg_opa(s_scene, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_scene, lv_color_hex(CARD_BASE), 0);
    /* In practice a frame every 40 ms: while something is being redrawn the
     * LVGL task gets round to its timers once every two or four 10 ms ticks. */
    lv_timer_create(scene_tick, 33, NULL);
    return true;
}

/* ---------- card ---------- */

static lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, lv_opa_t opa, int32_t x, int32_t y)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
    lv_obj_set_style_text_opa(l, opa, 0);
    lv_obj_set_pos(l, x, y);
    return l;
}

static void set_icon(lv_obj_t *icon, wx_kind_t kind, bool night)
{
    lv_obj_set_user_data(icon, (void *)((uintptr_t)kind | (night ? ICON_NIGHT : 0)));
    lv_obj_invalidate(icon);
}

/* The big picture of the weather. */
static void set_hero(wx_kind_t kind, bool night)
{
    if (s_scene) {
        s_scene_kind = kind;                 /* show() redraws it once the glow is known */
        s_scene_night = night;
    } else {
        set_icon(s_icon, kind, night);
    }
}

static void body_opa_cb(void *obj, int32_t v) { lv_obj_set_style_opa(obj, (lv_opa_t)v, 0); }

static bool ready(void) { return s_fc.state == WX_READY && s_fc.count > 0; }

/* Redraws the card from s_fc and s_sel. */
static void show(bool animate)
{
    uint32_t glow = GLOW_IDLE;

    if (ready()) {
        if (s_sel >= s_fc.count) s_sel = 0;
        const wx_day_t *d = &s_fc.days[s_sel];
        const wx_now_t *now = &s_fc.now;
        const char *unit = s_fc.fahrenheit ? "F" : "C";
        const char *speed = s_fc.fahrenheit ? "mph" : "km/h";

        if (s_fc.place[0]) lv_label_set_text_fmt(s_day, "%s   " LV_SYMBOL_BULLET "   %s", d->day, s_fc.place);
        else               lv_label_set_text(s_day, d->day);
        lv_obj_set_style_text_font(s_cond, &lv_font_montserrat_28, 0);

        if (s_sel == 0 && now->valid) {
            /* today: what it is like right now, with the day's range underneath */
            bool moonlit = now->night && (now->kind == WX_SUNNY || now->kind == WX_PARTLY);
            glow = moonlit ? GLOW_NIGHT : GLOW[now->kind];
            lv_label_set_text_fmt(s_big, "%d°%s", now->temp, unit);
            lv_label_set_text(s_cond, now->label);
            lv_label_set_text_fmt(s_detail,
                                  "Low %d°%s   " LV_SYMBOL_BULLET "   High %d°%s\n"
                                  "Humidity %d%%   " LV_SYMBOL_BULLET "   Wind %d %s",
                                  d->lo, unit, d->hi, unit, now->humidity, now->wind, speed);
            set_hero(now->kind, now->night);
        } else {
            /* another day (or no current reading): the forecast range */
            glow = GLOW[d->kind];
            lv_label_set_text_fmt(s_big, "%d° ~ %d°%s", d->lo, d->hi, unit);
            lv_label_set_text(s_cond, d->label);
            lv_label_set_text_fmt(s_detail, "Humidity %d%%   " LV_SYMBOL_BULLET "   Wind %d %s",
                                  d->humidity, d->wind, speed);
            set_hero(d->kind, false);
        }
    } else {
        /* no forecast: say why, in the same slots */
        static const char *const title[] = {
            [WX_WAIT_WIFI] = "No Wi-Fi", [WX_LOADING] = "Loading", [WX_READY] = "No forecast", [WX_ERROR] = "No forecast",
        };
        static const char *const hint[] = {
            [WX_WAIT_WIFI] = "Tap to connect in Settings",
            [WX_LOADING]   = "Getting the forecast...",
            [WX_READY]     = "Will try again shortly",
            [WX_ERROR]     = "Will try again shortly",
        };
        lv_label_set_text(s_day, "");
        lv_label_set_text(s_big, title[s_fc.state]);
        lv_obj_set_style_text_font(s_cond, &lv_font_montserrat_20, 0);
        lv_label_set_text(s_cond, hint[s_fc.state]);
        lv_label_set_text(s_detail, "");
        set_hero(WX_CLOUDY, false);
    }

    for (int i = 0; i < WX_DAYS; i++) {
        bool used = ready() && i < s_fc.count;
        lv_obj_set_hidden(s_chips[i], !used);
        if (!used) continue;
        lv_label_set_text_fmt(s_chip_day[i], "%.3s", s_fc.days[i].day);
        lv_label_set_text_fmt(s_chip_hi[i], "%d°", s_fc.days[i].hi);
        set_icon(s_chip_icon[i], s_fc.days[i].kind, false);
        lv_obj_set_checked(s_chips[i], i == s_sel);
    }

    ui_gradient_render(s_bg, UI_GRAD_GLOW, glow, CARD_BASE);
    lv_obj_set_style_shadow_color(s_card, lv_color_hex(glow), 0);
    lv_obj_invalidate(s_card);
    if (s_scene) {
        lv_area_t a = { SCENE_X, SCENE_Y, SCENE_X + WX_SCENE_W - 1, SCENE_Y + WX_SCENE_H - 1 };
        ui_gradient_region(s_scene_bg, s_w, s_h, UI_GRAD_GLOW, glow, CARD_BASE, &a);
        scene_draw(true);
    }

    if (animate) {
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, s_body);
        lv_anim_set_exec_cb(&a, body_opa_cb);
        lv_anim_set_values(&a, LV_OPA_TRANSP, LV_OPA_COVER);
        lv_anim_set_duration(&a, 260);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
        lv_anim_start(&a);
    }
}

/* The weather task runs on its own; pick up whatever it has produced. */
static void poll_cb(lv_timer_t *t)
{
    (void)t;
    uint32_t v = weather_version();
    if (v == s_version) return;
    s_version = v;
    wx_state_t before = s_fc.state;
    weather_get(&s_fc);
    show(s_fc.state != before);                   /* routine refreshes update in place */
}

static void chip_clicked(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i != s_sel) { s_sel = i; show(true); }
}

static void card_clicked(lv_event_t *e)
{
    (void)e;
    if (!ready()) settings_open();                /* nothing to show: take them to Wi-Fi setup */
}

static void card_gesture(lv_event_t *e)
{
    (void)e;
    lv_indev_t *indev = lv_indev_active();
    lv_dir_t dir = lv_indev_get_gesture_dir(indev);
    if (!ready() || (dir != LV_DIR_LEFT && dir != LV_DIR_RIGHT)) return;
    s_sel = (s_sel + (dir == LV_DIR_LEFT ? 1 : s_fc.count - 1)) % s_fc.count;
    show(true);
    lv_indev_wait_release(indev);                 /* don't also click the chip under the finger */
}

lv_obj_t *weather_card_create(lv_obj_t *parent, int32_t w, int32_t h)
{
    lv_obj_t *card = lv_obj_create(parent);
    s_card = card;
    s_w = w;
    s_h = h;
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, w, h);
    lv_obj_set_scrollable(card, false);
    lv_obj_set_gesture_bubble(card, false);       /* swipes on the card stay here */
    lv_obj_add_event_cb(card, card_gesture, LV_EVENT_GESTURE, NULL);
    lv_obj_add_event_cb(card, card_clicked, LV_EVENT_CLICKED, NULL);

    /* glow in the upper left fading into a dark edge; show() tints it */
    s_bg = ui_gradient_bg(card, w, h, UI_GRAD_GLOW, GLOW_IDLE, CARD_BASE);
    lv_obj_set_style_radius(card, 26, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_white(), 0);
    lv_obj_set_style_border_opa(card, LV_OPA_20, 0);
    lv_obj_set_style_shadow_width(card, 34, 0);
    lv_obj_set_style_shadow_offset_y(card, 10, 0);
    lv_obj_set_style_shadow_opa(card, LV_OPA_30, 0);

    /* everything that changes with the day lives in `body`, so it can fade as one */
    lv_obj_t *body = lv_obj_create(card);
    s_body = body;
    lv_obj_remove_style_all(body);
    lv_obj_set_size(body, w, h - PAD - CHIP_H);
    lv_obj_set_clickable(body, false);
    lv_obj_set_scrollable(body, false);

    /* the weather picture goes in first: its margin reaches under the text */
    if (!scene_create(body)) {
        s_icon = icon_create(body, 128, WX_CLOUDY);
        lv_obj_set_pos(s_icon, PAD, ICON_Y);
    }

    /* "Friday  -  Berlin", cut with dots if the town's name is long */
    s_day = text(body, &lv_font_montserrat_20, LV_OPA_80, PAD + 4, 16);
    lv_label_set_long_mode(s_day, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(s_day, w - 2 * PAD - 120, lv_font_get_line_height(&lv_font_montserrat_20));

    int32_t tx = PAD + 128 + 22;
    s_big    = text(body, &lv_font_montserrat_40, LV_OPA_COVER, tx, 50);    /* temperature */
    s_cond   = text(body, &lv_font_montserrat_28, LV_OPA_90, tx, 100);
    s_detail = text(body, &lv_font_montserrat_16, LV_OPA_60, tx, 140);      /* one or two lines */
    lv_obj_set_style_text_line_space(s_detail, 5, 0);

    /* tile name, top right */
    lv_obj_t *tag = lv_label_create(card);
    lv_label_set_text(tag, "WEATHER");
    lv_obj_set_style_text_font(tag, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(tag, lv_color_white(), 0);
    lv_obj_set_style_text_opa(tag, LV_OPA_70, 0);
    lv_obj_set_style_text_letter_space(tag, 2, 0);
    lv_obj_set_style_pad_hor(tag, 10, 0);
    lv_obj_set_style_pad_ver(tag, 4, 0);
    lv_obj_set_style_radius(tag, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(tag, 1, 0);
    lv_obj_set_style_border_color(tag, lv_color_white(), 0);
    lv_obj_set_style_border_opa(tag, LV_OPA_40, 0);
    lv_obj_align(tag, LV_ALIGN_TOP_RIGHT, -PAD, 14);

    /* 7-day strip; show() fills it in and hides unused days */
    for (int i = 0; i < WX_DAYS; i++) {
        lv_obj_t *c = lv_obj_create(card);
        s_chips[i] = c;
        lv_obj_remove_style_all(c);
        lv_obj_set_size(c, CHIP_W, CHIP_H);
        lv_obj_set_pos(c, PAD + i * (CHIP_W + CHIP_GAP), h - PAD + 2 - CHIP_H);
        lv_obj_set_scrollable(c, false);
        lv_obj_set_style_radius(c, 16, 0);
        lv_obj_set_style_bg_color(c, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(c, LV_OPA_10, 0);
        lv_obj_set_style_border_color(c, lv_color_white(), 0);
        lv_obj_set_style_border_opa(c, LV_OPA_60, 0);
        lv_obj_set_style_bg_opa(c, 64, LV_STATE_CHECKED);
        lv_obj_set_style_border_width(c, 2, LV_STATE_CHECKED);
        lv_obj_set_style_bg_opa(c, LV_OPA_40, LV_STATE_PRESSED);
        lv_obj_add_event_cb(c, chip_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        s_chip_day[i] = text(c, &lv_font_montserrat_14, LV_OPA_80, 0, 0);
        lv_obj_align(s_chip_day[i], LV_ALIGN_TOP_MID, 0, 6);

        s_chip_icon[i] = icon_create(c, 28, WX_CLOUDY);
        lv_obj_align(s_chip_icon[i], LV_ALIGN_TOP_MID, 0, 24);

        s_chip_hi[i] = text(c, &lv_font_montserrat_14, LV_OPA_COVER, 0, 0);
        lv_obj_align(s_chip_hi[i], LV_ALIGN_BOTTOM_MID, 2, -5);
    }

    s_version = weather_version();
    weather_get(&s_fc);
    show(false);
    lv_timer_create(poll_cb, 500, NULL);
    return card;
}
