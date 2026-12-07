/* Home screen: a 3x3 bento grid on the 800x480 panel.
 *
 *   +---------------------------+-------------+
 *   |                           |   Demo 3    |
 *   |   Weather (2x2)           +-------------+
 *   |                           |   Demo 4    |
 *   +-------------+-------------+-------------+
 *   |  Settings   |             |             |
 *   +-------------+ GIF Viewer  | Photo Frame |
 *   |  your name  |             |             |
 *   +-------------+-------------+-------------+
 *
 * To add or wire up an app, edit TILES[]: give the tile an `open` function.
 * Tiles without one show a "coming soon" toast. The bottom-left cell is split
 * into two half-height tiles: Settings, and the owner's name (Settings > Name). */
#include "gif_viewer.h"
#include "sys.h"
#include "ui.h"

#define MARGIN   16
#define GAP      12
#define TILE_W   248
#define TILE_H   141
#define HALF_H   ((TILE_H - GAP) / 2)        /* two of these and a gap fill one cell */

typedef struct {
    const char *title;
    const char *subtitle;
    const char *symbol;          /* LV_SYMBOL_xxx */
    uint32_t color_a, color_b;   /* gradient, top-left -> bottom-right */
    void (*open)(void);          /* NULL: not built yet */
    uint8_t col, row;
} tile_t;

static const tile_t TILES[] = {
    { "Demo 3",     "Coming soon",          LV_SYMBOL_PLAY,     0x45A4F7, 0x2059C4, NULL,            2, 0 },
    { "Demo 4",     "Coming soon",          LV_SYMBOL_PLAY,     0x2FD3BE, 0x0E8480, NULL,            2, 1 },
    { "GIF Viewer", "Play your animations", LV_SYMBOL_VIDEO,    0xE85CEB, 0x8438DC, gif_viewer_open, 1, 2 },
    { "Photo Frame", "Slideshow from SD",   LV_SYMBOL_IMAGE,    0x6FA9FF, 0x7450EA, photo_frame_open, 2, 2 },
};
#define TILE_COUNT (sizeof(TILES) / sizeof(TILES[0]))

static lv_obj_t *s_launcher;
static lv_obj_t *s_name, *s_hello, *s_initial;   /* the name tile's labels */

static int32_t cell_x(int col) { return MARGIN + col * (TILE_W + GAP); }
static int32_t cell_y(int row) { return MARGIN + row * (TILE_H + GAP); }

/* ---------- tiles ---------- */

static lv_obj_t *plain(lv_obj_t *parent, int32_t w, int32_t h)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, w, h);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
    return o;
}

static lv_obj_t *text(lv_obj_t *parent, const char *txt, const lv_font_t *font, lv_opa_t opa)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
    lv_obj_set_style_text_opa(l, opa, 0);
    return l;
}

/* Frosted square (or round) holder for a tile's icon. */
static lv_obj_t *glass_chip(lv_obj_t *parent, int32_t size, int32_t radius)
{
    lv_obj_t *chip = plain(parent, size, size);
    lv_obj_set_style_radius(chip, radius, 0);
    lv_obj_set_style_bg_color(chip, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(chip, 70, 0);
    lv_obj_set_style_border_width(chip, 1, 0);
    lv_obj_set_style_border_color(chip, lv_color_white(), 0);
    lv_obj_set_style_border_opa(chip, LV_OPA_60, 0);
    return chip;
}

/* The tile itself: gradient, glow underneath, press feedback. Content is added by the caller. */
static lv_obj_t *tile_base(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius,
                           uint32_t color_a, uint32_t color_b)
{
    static const lv_style_prop_t tr_props[] = {
        LV_STYLE_TRANSFORM_WIDTH, LV_STYLE_TRANSFORM_HEIGHT, LV_STYLE_SHADOW_OPA, LV_STYLE_BG_IMAGE_OPA, 0
    };
    static lv_style_transition_dsc_t tr;
    lv_style_transition_dsc_init(&tr, tr_props, lv_anim_path_ease_out, 140, 0, NULL);

    lv_obj_t *tile = lv_obj_create(parent);
    lv_obj_remove_style_all(tile);
    lv_obj_set_size(tile, w, h);
    lv_obj_set_pos(tile, x, y);
    lv_obj_set_scrollable(tile, false);

    ui_gradient_bg(tile, w, h, UI_GRAD_DIAGONAL, color_a, color_b);
    lv_obj_set_style_radius(tile, radius, 0);
    lv_obj_set_style_border_width(tile, 1, 0);
    lv_obj_set_style_border_color(tile, lv_color_white(), 0);
    lv_obj_set_style_border_opa(tile, LV_OPA_30, 0);
    lv_obj_set_style_shadow_width(tile, 28, 0);              /* coloured glow underneath */
    lv_obj_set_style_shadow_offset_y(tile, 8, 0);
    lv_obj_set_style_shadow_color(tile, lv_color_hex(color_b), 0);
    lv_obj_set_style_shadow_opa(tile, LV_OPA_40, 0);
    lv_obj_set_style_transition(tile, &tr, 0);

    /* pressed: sink in a little, dim, lose the glow */
    lv_obj_set_style_transform_width(tile, -5, LV_STATE_PRESSED);
    lv_obj_set_style_transform_height(tile, -5, LV_STATE_PRESSED);
    lv_obj_set_style_bg_image_opa(tile, LV_OPA_60, LV_STATE_PRESSED);
    lv_obj_set_style_shadow_opa(tile, LV_OPA_10, LV_STATE_PRESSED);
    lv_obj_set_style_transition(tile, &tr, LV_STATE_PRESSED);
    return tile;
}

static void tile_clicked(lv_event_t *e)
{
    const tile_t *t = lv_event_get_user_data(e);
    if (t->open) {
        t->open();
    } else {
        char msg[48];
        lv_snprintf(msg, sizeof(msg), "%s is coming soon", t->title);
        ui_toast(msg);
    }
}

/* Full-size app tile: title and subtitle top-left, icon bottom-right. */
static lv_obj_t *tile_create(lv_obj_t *parent, const tile_t *t)
{
    lv_obj_t *tile = tile_base(parent, cell_x(t->col), cell_y(t->row), TILE_W, TILE_H, 24, t->color_a, t->color_b);

    lv_obj_set_pos(text(tile, t->title, &lv_font_montserrat_20, LV_OPA_COVER), 18, 16);
    lv_obj_set_pos(text(tile, t->subtitle, &lv_font_montserrat_14, LV_OPA_70), 18, 44);

    /* soft halo behind the icon, then the glass chip that holds it */
    lv_obj_t *halo = plain(tile, 104, 104);
    lv_obj_set_style_radius(halo, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(halo, 26, 0);
    lv_obj_set_style_bg_color(halo, lv_color_white(), 0);
    lv_obj_align(halo, LV_ALIGN_BOTTOM_RIGHT, 4, 4);

    lv_obj_t *chip = glass_chip(tile, 68, 20);
    lv_obj_align(chip, LV_ALIGN_BOTTOM_RIGHT, -14, -14);
    lv_obj_center(text(chip, t->symbol, &lv_font_montserrat_28, LV_OPA_COVER));

    lv_obj_add_event_cb(tile, tile_clicked, LV_EVENT_CLICKED, (void *)t);
    return tile;
}

/* ---------- the split cell: Settings on top, the owner's name below ---------- */

static void settings_clicked(lv_event_t *e) { (void)e; settings_open(); }
static void name_clicked(lv_event_t *e)     { (void)e; settings_open_name(); }

static lv_obj_t *settings_tile_create(lv_obj_t *parent)
{
    lv_obj_t *tile = tile_base(parent, cell_x(0), cell_y(2), TILE_W, HALF_H, 20, 0xC3C23C, 0x6E8720);

    lv_obj_t *chip = glass_chip(tile, 44, 14);
    lv_obj_align(chip, LV_ALIGN_LEFT_MID, 12, 0);
    lv_obj_center(text(chip, LV_SYMBOL_SETTINGS, &lv_font_montserrat_20, LV_OPA_COVER));

    lv_obj_align(text(tile, "Settings", &lv_font_montserrat_20, LV_OPA_COVER), LV_ALIGN_LEFT_MID, 70, 0);
    lv_obj_align(text(tile, LV_SYMBOL_RIGHT, &lv_font_montserrat_16, LV_OPA_60), LV_ALIGN_RIGHT_MID, -16, 0);

    lv_obj_add_event_cb(tile, settings_clicked, LV_EVENT_CLICKED, NULL);
    return tile;
}

/* Shows the saved name, or an invitation to set one. */
static void name_refresh(void)
{
    const char *name = sys_user_name();
    if (name[0]) {
        char initial[2] = { name[0], '\0' };
        if (initial[0] >= 'a' && initial[0] <= 'z') initial[0] -= 'a' - 'A';
        lv_label_set_text(s_initial, initial);
        lv_label_set_text(s_hello, "Hello,");
        lv_label_set_text(s_name, name);
    } else {
        lv_label_set_text(s_initial, "?");
        lv_label_set_text(s_hello, "Tap to add");
        lv_label_set_text(s_name, "Your name");
    }
}

static lv_obj_t *name_tile_create(lv_obj_t *parent)
{
    int32_t y = cell_y(2) + HALF_H + GAP;
    lv_obj_t *tile = tile_base(parent, cell_x(0), y, TILE_W, TILE_H - HALF_H - GAP, 20, 0xFB8A5A, 0xDB3F72);

    lv_obj_t *chip = glass_chip(tile, 44, LV_RADIUS_CIRCLE);          /* round: an avatar with the initial */
    lv_obj_align(chip, LV_ALIGN_LEFT_MID, 12, 0);
    s_initial = text(chip, "", &lv_font_montserrat_20, LV_OPA_COVER);
    lv_obj_center(s_initial);

    s_hello = text(tile, "", &lv_font_montserrat_14, LV_OPA_70);
    lv_obj_align(s_hello, LV_ALIGN_LEFT_MID, 70, -12);

    s_name = text(tile, "", &lv_font_montserrat_20, LV_OPA_COVER);
    lv_label_set_long_mode(s_name, LV_LABEL_LONG_MODE_DOTS);          /* long names end in "..." */
    lv_obj_set_size(s_name, TILE_W - 70 - 12, lv_font_get_line_height(&lv_font_montserrat_20));
    lv_obj_align(s_name, LV_ALIGN_LEFT_MID, 70, 9);

    name_refresh();
    lv_obj_add_event_cb(tile, name_clicked, LV_EVENT_CLICKED, NULL);
    return tile;
}

/* ---------- screen ---------- */

void launcher_create(void)
{
    ui_init();
    lv_obj_t *scr = lv_obj_create(NULL);
    s_launcher = scr;
    ui_style_screen(scr);

    lv_obj_t *hero = weather_card_create(scr, TILE_W * 2 + GAP, TILE_H * 2 + GAP);
    lv_obj_set_pos(hero, cell_x(0), cell_y(0));
    ui_animate_in(hero, 60);

    uint32_t delay = 140;
    for (size_t i = 0; i < TILE_COUNT; i++, delay += 70) ui_animate_in(tile_create(scr, &TILES[i]), delay);
    ui_animate_in(settings_tile_create(scr), delay);
    ui_animate_in(name_tile_create(scr), delay + 70);

    lv_screen_load(scr);
}

void launcher_show(lv_screen_load_anim_t anim, bool delete_current)
{
    name_refresh();                               /* it may have been changed in Settings */
    lv_screen_load_anim(s_launcher, anim, 300, 0, delete_current);
}
