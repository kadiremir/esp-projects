/* GIF viewer: plays the .gif files in the "gifs" folder on the SD card.
 * The folder is rescanned every time the viewer opens (and created if missing),
 * so cards can be swapped without rebooting. Tap for controls, swipe to browse.
 * With auto-swipe on (Settings > GIF viewer) it moves on by itself every few minutes. */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "nvs.h"
#include "bsp/esp-bsp.h"
#include "gif_viewer.h"
#include "sys.h"
#include "ui.h"

static const char *TAG = "gif_viewer";

#define GIF_DIR    BSP_SD_MOUNT_POINT "/gifs"
#define MAX_GIFS   128
#define PATH_LEN   128
#define HIDE_MS    3500    /* controls fade out after this long without a touch */

typedef struct {
    char path[PATH_LEN];   /* e.g. "/sdcard/gifs/cat.gif" */
    const char *name;      /* points at the file name inside path */
} gif_entry_t;

static gif_entry_t s_gifs[MAX_GIFS];
static int  s_count;
static int  s_index;
static bool s_card;           /* an SD card was found at the last scan */

static lv_obj_t *s_screen;    /* full-screen viewer; the GIF fills it */
static lv_obj_t *s_overlay;   /* floating controls, fade in/out on tap */
static lv_timer_t *s_hide_timer;
static lv_timer_t *s_auto_timer;   /* auto-swipe; NULL when it is off */
static bool s_controls_shown;
static lv_obj_t *s_gif;
static lv_obj_t *s_caption;
static lv_obj_t *s_counter;
static lv_obj_t *s_empty;

/* ---------- auto-swipe setting ---------- */

static bool s_prefs_loaded;
static bool s_auto;
static int  s_interval = 3;

static bool valid_interval(int m) { return m == 3 || m == 5 || m == 10; }

static void prefs_load(void)
{
    if (s_prefs_loaded) return;
    s_prefs_loaded = true;
    nvs_handle_t h;
    uint8_t v;
    if (nvs_open("gifs", NVS_READONLY, &h) != ESP_OK) return;      /* never saved: defaults */
    if (nvs_get_u8(h, "auto", &v) == ESP_OK) s_auto = v;
    if (nvs_get_u8(h, "interval", &v) == ESP_OK && valid_interval(v)) s_interval = v;
    nvs_close(h);
}

static void prefs_save(void)
{
    nvs_handle_t h;
    if (nvs_open("gifs", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "auto", s_auto);
    nvs_set_u8(h, "interval", (uint8_t)s_interval);
    nvs_commit(h);
    nvs_close(h);
}

bool gif_autoswipe(void)    { prefs_load(); return s_auto; }
int  gif_interval_min(void) { prefs_load(); return s_interval; }

void gif_set_autoswipe(bool on)
{
    prefs_load();
    s_auto = on;
    prefs_save();
}

void gif_set_interval_min(int minutes)
{
    prefs_load();
    if (!valid_interval(minutes)) return;
    s_interval = minutes;
    prefs_save();
}

/* ---------- folder ---------- */

static int cmp_entries(const void *a, const void *b)
{
    return strcasecmp(((const gif_entry_t *)a)->name, ((const gif_entry_t *)b)->name);
}

static void scan_dir(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && s_count < MAX_GIFS) {
        size_t n = strlen(e->d_name);
        if (n <= 4 || e->d_name[0] == '.' || strcasecmp(e->d_name + n - 4, ".gif") != 0) continue;
        gif_entry_t *g = &s_gifs[s_count];
        int len = snprintf(g->path, PATH_LEN, "%s/%s", dir, e->d_name);
        if (len >= PATH_LEN) continue;               /* path too long, skip */
        g->name = g->path + len - n;
        s_count++;
    }
    closedir(d);
}

static void scan_gifs(void)
{
    s_count = 0;
    s_card = sys_sd_refresh();   /* a card inserted after boot is picked up here */
    if (s_card) {
        mkdir(GIF_DIR, 0775);    /* so the folder is there to drop GIFs into */
        scan_dir(GIF_DIR);
    }
    qsort(s_gifs, s_count, sizeof(gif_entry_t), cmp_entries);
    ESP_LOGI(TAG, "%d GIFs found", s_count);
}

/* ---------- floating controls ---------- */

static void overlay_opa_cb(void *obj, int32_t v) { lv_obj_set_style_opa(obj, (lv_opa_t)v, 0); }
static void overlay_hidden_cb(lv_anim_t *a) { lv_obj_set_hidden(a->var, true); }

static void set_controls(bool show)
{
    if (!s_overlay || show == s_controls_shown) {
        if (show && s_hide_timer) lv_timer_reset(s_hide_timer);
        return;
    }
    s_controls_shown = show;
    lv_anim_delete(s_overlay, overlay_opa_cb);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_overlay);
    lv_anim_set_exec_cb(&a, overlay_opa_cb);
    lv_anim_set_duration(&a, 250);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    if (show) {
        lv_obj_set_hidden(s_overlay, false);
        lv_anim_set_values(&a, lv_obj_get_style_opa(s_overlay, 0), LV_OPA_COVER);
        if (s_hide_timer) { lv_timer_reset(s_hide_timer); lv_timer_resume(s_hide_timer); }
    } else {
        lv_anim_set_values(&a, lv_obj_get_style_opa(s_overlay, 0), LV_OPA_TRANSP);
        lv_anim_set_completed_cb(&a, overlay_hidden_cb);   /* hidden = not tappable */
        if (s_hide_timer) lv_timer_pause(s_hide_timer);
    }
    lv_anim_start(&a);
}

static void hide_timer_cb(lv_timer_t *t) { (void)t; if (s_count > 0) set_controls(false); }

/* ---------- playback ---------- */

/* The whole GIF is read into PSRAM and decoded from memory. Streaming it from
 * SPIFFS/SD made every loop restart (seek to 0, re-parse header, decode the full
 * first frame) slow enough that the last frame visibly froze. */
typedef struct {
    lv_image_dsc_t dsc;   /* must stay valid while the lv_gif exists */
    uint8_t data[];
} gif_mem_t;

static void gif_mem_free_cb(lv_event_t *e) { heap_caps_free(lv_event_get_user_data(e)); }

static gif_mem_t *load_gif(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    gif_mem_t *m = size > 0 ? heap_caps_malloc(sizeof(gif_mem_t) + size, MALLOC_CAP_SPIRAM) : NULL;
    if (m && fread(m->data, 1, size, f) != (size_t)size) { heap_caps_free(m); m = NULL; }
    fclose(f);
    if (!m) return NULL;
    memset(&m->dsc, 0, sizeof(m->dsc));
    m->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    m->dsc.data = m->data;
    m->dsc.data_size = size;
    return m;
}

static void show_current(void)
{
    if (s_gif) { lv_obj_delete(s_gif); s_gif = NULL; }
    if (s_count == 0) return;                 /* keep the "No GIFs found" label */
    if (s_empty) { lv_obj_delete(s_empty); s_empty = NULL; }

    /* the whole file is read into PSRAM and played from there: much faster than
     * letting the decoder read the card bit by bit */
    const gif_entry_t *cur = &s_gifs[s_index];
    const char *path = cur->path;

    int64_t t0 = esp_timer_get_time();
    gif_mem_t *mem = load_gif(path);

    s_gif = lv_gif_create(s_screen);
    lv_obj_set_clickable(s_gif, false);       /* taps/swipes go to the screen */
    lv_gif_set_color_format(s_gif, LV_COLOR_FORMAT_RGB565);   /* matches the panel, half the RAM */
    if (mem) {
        lv_obj_add_event_cb(s_gif, gif_mem_free_cb, LV_EVENT_DELETE, mem);  /* freed with the widget */
        lv_gif_set_src(s_gif, &mem->dsc);
    }
    lv_obj_move_background(s_gif);            /* below the floating controls */

    if (!mem || !lv_gif_is_loaded(s_gif)) {
        ESP_LOGE(TAG, "could not load %s", path);
        lv_obj_delete(s_gif);
        s_gif = NULL;
        s_empty = lv_label_create(s_screen);
        lv_label_set_text_fmt(s_empty, LV_SYMBOL_WARNING "\nCan't play %s", cur->name);
        lv_obj_set_style_text_align(s_empty, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(s_empty, &lv_font_montserrat_28, 0);
        lv_obj_set_style_text_color(s_empty, C_DANGER_B, 0);
        lv_obj_center(s_empty);
        lv_obj_move_background(s_empty);
    } else {
        ESP_LOGI(TAG, "playing %s (%u bytes, loaded in %d ms)", path,
                 (unsigned)mem->dsc.data_size, (int)((esp_timer_get_time() - t0) / 1000));
        lv_obj_update_layout(s_gif);
        /* fill the screen, keeping the aspect ratio (letterbox on black) */
        int32_t gw = lv_obj_get_width(s_gif), gh = lv_obj_get_height(s_gif);
        int32_t sw = lv_obj_get_width(s_screen), sh = lv_obj_get_height(s_screen);
        if (gw > 0 && gh > 0) {
            int32_t zx = sw * 256 / gw, zy = sh * 256 / gh;
            lv_image_set_pivot(s_gif, gw / 2, gh / 2);
            lv_image_set_scale(s_gif, zx < zy ? zx : zy);
        }
        lv_obj_center(s_gif);
    }

    lv_label_set_text_fmt(s_caption, LV_SYMBOL_SD_CARD "  %s", cur->name);
    lv_label_set_text_fmt(s_counter, "%d / %d", s_index + 1, s_count);
}

static void step(int delta)
{
    if (s_count == 0) return;
    s_index = (s_index + delta + s_count) % s_count;
    show_current();
    if (s_auto_timer) lv_timer_reset(s_auto_timer);   /* a manual change restarts the interval */
}

static void auto_cb(lv_timer_t *t) { (void)t; if (s_count > 1) step(+1); }

static void next_clicked(lv_event_t *e) { (void)e; step(+1); set_controls(true); }
static void prev_clicked(lv_event_t *e) { (void)e; step(-1); set_controls(true); }

static void exit_clicked(lv_event_t *e)
{
    (void)e;
    launcher_show(LV_SCREEN_LOAD_ANIM_FADE_OUT, true);   /* deletes the viewer screen */
}

/* tap anywhere: toggle controls; swipe left/right: next/previous */
static void screen_event(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_GESTURE) {
        lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_active());
        if (dir == LV_DIR_LEFT)  { step(+1); lv_indev_wait_release(lv_indev_active()); }
        if (dir == LV_DIR_RIGHT) { step(-1); lv_indev_wait_release(lv_indev_active()); }
    } else if (code == LV_EVENT_CLICKED) {
        set_controls(!s_controls_shown);
    } else if (code == LV_EVENT_DELETE) {
        if (s_hide_timer) { lv_timer_delete(s_hide_timer); s_hide_timer = NULL; }
        if (s_auto_timer) { lv_timer_delete(s_auto_timer); s_auto_timer = NULL; }
        lv_anim_delete(s_overlay, overlay_opa_cb);
        s_gif = NULL; s_screen = NULL; s_overlay = NULL;
        s_caption = NULL; s_counter = NULL; s_empty = NULL;
    }
}

void gif_viewer_open(void)
{
    scan_gifs();
    if (s_index >= s_count) s_index = 0;

    lv_obj_t *scr = lv_obj_create(NULL);
    s_screen = scr;
    lv_obj_set_scrollable(scr, false);
    lv_obj_set_style_pad_all(scr, 0, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_add_event_cb(scr, screen_event, LV_EVENT_ALL, NULL);

    /* overlay: full-screen, not clickable itself, so taps fall through to the screen */
    s_overlay = lv_obj_create(scr);
    lv_obj_remove_style_all(s_overlay);
    lv_obj_set_size(s_overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_clickable(s_overlay, false);
    lv_obj_set_scrollable(s_overlay, false);

    /* top scrim: dark fade so the caption reads over any GIF */
    lv_obj_t *scrim = lv_obj_create(s_overlay);
    lv_obj_remove_style_all(scrim);
    lv_obj_set_size(scrim, LV_PCT(100), 110);
    lv_obj_align(scrim, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_opa(scrim, LV_OPA_70, 0);
    lv_obj_set_style_bg_color(scrim, lv_color_black(), 0);
    lv_obj_set_style_bg_grad_color(scrim, lv_color_black(), 0);
    lv_obj_set_style_bg_grad_opa(scrim, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_main_opa(scrim, LV_OPA_70, 0);
    lv_obj_set_style_bg_grad_dir(scrim, LV_GRAD_DIR_VER, 0);
    lv_obj_set_clickable(scrim, false);

    /* top-left: back/close */
    lv_obj_t *close = ui_glass_button(s_overlay, LV_SYMBOL_CLOSE, 64);
    lv_obj_align(close, LV_ALIGN_TOP_LEFT, 20, 18);
    lv_obj_add_event_cb(close, exit_clicked, LV_EVENT_CLICKED, NULL);

    s_caption = lv_label_create(s_overlay);
    lv_label_set_text(s_caption, "");
    lv_label_set_long_mode(s_caption, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(s_caption, 520);
    lv_obj_set_style_text_font(s_caption, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_caption, C_TEXT, 0);
    lv_obj_align(s_caption, LV_ALIGN_TOP_LEFT, 104, 38);

    /* top-right: counter pill */
    lv_obj_t *pill = lv_obj_create(s_overlay);
    lv_obj_remove_style_all(pill);
    lv_obj_set_size(pill, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(pill, 18, 0);
    lv_obj_set_style_pad_ver(pill, 8, 0);
    lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(pill, C_ACCENT_A, 0);
    lv_obj_set_style_bg_grad_color(pill, C_ACCENT_B, 0);
    lv_obj_set_style_bg_grad_dir(pill, LV_GRAD_DIR_HOR, 0);
    lv_obj_align(pill, LV_ALIGN_TOP_RIGHT, -24, 30);
    lv_obj_set_clickable(pill, false);
    s_counter = lv_label_create(pill);
    lv_obj_set_style_text_font(s_counter, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_counter, lv_color_white(), 0);
    lv_label_set_text(s_counter, "0 / 0");

    /* edges: previous / next, vertically centred where thumbs rest */
    lv_obj_t *prev = ui_glass_button(s_overlay, LV_SYMBOL_LEFT, 84);
    lv_obj_align(prev, LV_ALIGN_LEFT_MID, 20, 20);
    lv_obj_add_event_cb(prev, prev_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *next = ui_glass_button(s_overlay, LV_SYMBOL_RIGHT, 84);
    lv_obj_align(next, LV_ALIGN_RIGHT_MID, -20, 20);
    lv_obj_add_event_cb(next, next_clicked, LV_EVENT_CLICKED, NULL);

    /* bottom hint */
    lv_obj_t *hint = lv_label_create(s_overlay);
    if (gif_autoswipe()) {
        lv_label_set_text_fmt(hint, "Changes every %d min  " LV_SYMBOL_BULLET "  swipe to browse", gif_interval_min());
    } else {
        lv_label_set_text(hint, "Swipe to browse  " LV_SYMBOL_BULLET "  tap to hide controls");
    }
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(hint, lv_color_white(), 0);
    lv_obj_set_style_text_opa(hint, LV_OPA_60, 0);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -18);

    if (s_count == 0) {
        s_empty = lv_label_create(scr);
        lv_label_set_text(s_empty, s_card
                          ? LV_SYMBOL_IMAGE "\nNo GIFs yet.\nCopy .gif files into the \"gifs\" folder\non the SD card."
                          : LV_SYMBOL_SD_CARD "\nNo SD card found.\nInsert one with a \"gifs\" folder of GIF files.");
        lv_obj_set_style_text_align(s_empty, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(s_empty, &lv_font_montserrat_28, 0);
        lv_obj_set_style_text_color(s_empty, C_TEXT_DIM, 0);
        lv_obj_center(s_empty);
        lv_obj_move_background(s_empty);
        lv_obj_set_hidden(prev, true);
        lv_obj_set_hidden(next, true);
        lv_obj_set_hidden(hint, true);
    }

    s_controls_shown = true;
    s_hide_timer = lv_timer_create(hide_timer_cb, HIDE_MS, NULL);
    if (gif_autoswipe()) s_auto_timer = lv_timer_create(auto_cb, (uint32_t)gif_interval_min() * 60 * 1000, NULL);

    show_current();
    lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_FADE_IN, 300, 0, false);
}
