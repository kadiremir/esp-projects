/* Photo Frame: a slideshow of the JPEG photos in the "photos" folder on the SD
 * card. The picture changes by itself every few minutes (Settings > Photo frame),
 * cross-fading to the next one. Tap for controls, swipe to browse.
 *
 * Decoding a phone photo takes a few seconds, so it happens in a background task
 * (photo_store.c); this file only asks for a photo and polls for it to arrive. */
#include "photo_store.h"
#include "ui.h"

#define HIDE_MS     3500    /* controls fade out after this long without a touch */
#define FADE_MS     700

/* An lv_image and the picture it shows live and die together. */
typedef struct {
    lv_image_dsc_t dsc;
    photo_t *photo;
} shown_t;

static lv_obj_t *s_screen;
static lv_obj_t *s_img;         /* photo on screen (the one fading in, during a change) */
static lv_obj_t *s_old;         /* photo fading out underneath, or NULL */
static lv_obj_t *s_overlay;     /* floating controls */
static lv_obj_t *s_caption, *s_counter, *s_message;
static lv_timer_t *s_poll, *s_slide, *s_hide;
static bool s_controls_shown;

static int s_count;
static int s_index;             /* photo on screen; remembered between visits */
static int s_wanted = -1;       /* photo being loaded, -1 if none */
static int s_dir = 1;           /* direction of the last step, to skip unreadable files the same way */
static int s_fails;             /* unreadable files in a row */

/* ---------- messages ---------- */

static void message(const char *text)
{
    if (!s_message) {
        s_message = lv_label_create(s_screen);
        lv_obj_set_style_text_align(s_message, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(s_message, &lv_font_montserrat_28, 0);
        lv_obj_set_style_text_color(s_message, C_TEXT_DIM, 0);
        lv_obj_set_style_text_line_space(s_message, 8, 0);
        lv_obj_center(s_message);
        lv_obj_move_background(s_message);
    }
    lv_label_set_text(s_message, text);
}

static void message_clear(void)
{
    if (s_message) { lv_obj_delete(s_message); s_message = NULL; }
}

/* ---------- floating controls ---------- */

static void opa_cb(void *obj, int32_t v) { lv_obj_set_style_opa(obj, (lv_opa_t)v, 0); }
static void overlay_hidden_cb(lv_anim_t *a) { lv_obj_set_hidden(a->var, true); }

static void set_controls(bool show)
{
    if (show == s_controls_shown) {
        if (show) lv_timer_reset(s_hide);
        return;
    }
    s_controls_shown = show;
    lv_anim_delete(s_overlay, opa_cb);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_overlay);
    lv_anim_set_exec_cb(&a, opa_cb);
    lv_anim_set_duration(&a, 250);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    if (show) {
        lv_obj_set_hidden(s_overlay, false);
        lv_anim_set_values(&a, lv_obj_get_style_opa(s_overlay, 0), LV_OPA_COVER);
        lv_timer_reset(s_hide);
        lv_timer_resume(s_hide);
    } else {
        lv_anim_set_values(&a, lv_obj_get_style_opa(s_overlay, 0), LV_OPA_TRANSP);
        lv_anim_set_completed_cb(&a, overlay_hidden_cb);     /* hidden = not tappable */
        lv_timer_pause(s_hide);
    }
    lv_anim_start(&a);
}

static void hide_cb(lv_timer_t *t) { (void)t; set_controls(false); }

/* ---------- showing photos ---------- */

static void shown_deleted(lv_event_t *e)
{
    shown_t *s = lv_event_get_user_data(e);
    photo_free(s->photo);
    lv_free(s);
}

static void fade_done(lv_anim_t *a)
{
    (void)a;
    if (s_old) { lv_obj_delete(s_old); s_old = NULL; }
}

/* Puts `photo` on screen, cross-fading from the current one. Takes ownership. */
static void show(photo_t *photo, int index)
{
    shown_t *s = lv_malloc_zeroed(sizeof(shown_t));
    if (!s) { photo_free(photo); return; }
    s->photo = photo;
    s->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s->dsc.header.w = photo->w;
    s->dsc.header.h = photo->h;
    s->dsc.header.stride = photo->w * 2;
    s->dsc.data = (const uint8_t *)photo->px;
    s->dsc.data_size = (uint32_t)photo->w * photo->h * 2;

    if (s_old) {                                  /* a change was still fading: finish it now */
        lv_anim_delete(s_img, opa_cb);
        lv_obj_set_style_opa(s_img, LV_OPA_COVER, 0);
        lv_obj_delete(s_old);
    }
    s_old = s_img;

    s_img = lv_image_create(s_screen);
    lv_obj_add_event_cb(s_img, shown_deleted, LV_EVENT_DELETE, s);
    lv_image_set_src(s_img, &s->dsc);
    lv_obj_set_clickable(s_img, false);           /* taps and swipes go to the screen */
    lv_obj_center(s_img);                         /* letterboxed on black if the shape differs */
    lv_obj_move_to_index(s_img, s_old ? lv_obj_get_index(s_old) + 1 : 0);    /* under the controls */

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_img);
    lv_anim_set_exec_cb(&a, opa_cb);
    lv_anim_set_values(&a, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_set_duration(&a, FADE_MS);
    lv_anim_set_completed_cb(&a, fade_done);
    lv_anim_start(&a);

    s_index = index;
    message_clear();
    lv_label_set_text_fmt(s_caption, LV_SYMBOL_SD_CARD "  %s", photo_name(index));
    lv_label_set_text_fmt(s_counter, "%d / %d", index + 1, s_count);
}

static void request(int index)
{
    s_wanted = index;
    photo_request(index);
    if (!s_img) message("Loading...");
}

static void step(int delta)
{
    if (s_count == 0) return;
    s_dir = delta;
    int from = s_wanted >= 0 ? s_wanted : s_index;
    request((from + delta + s_count) % s_count);
    lv_timer_reset(s_slide);                      /* a manual change restarts the interval */
}

/* Has the loader finished the photo we asked for? */
static void poll_cb(lv_timer_t *t)
{
    (void)t;
    int index;
    photo_t *photo;
    photo_result_t r = photo_take(&index, &photo);
    if (r == PHOTO_NONE) return;
    if (index != s_wanted) {                      /* an answer to a request we have moved on from */
        if (r == PHOTO_READY) photo_free(photo);
        return;
    }
    s_wanted = -1;
    if (r == PHOTO_READY) {
        s_fails = 0;
        show(photo, index);
    } else if (++s_fails < s_count) {             /* skip it, in the direction we were going */
        char msg[96];
        lv_snprintf(msg, sizeof(msg), "Can't show %s", photo_name(index));
        ui_toast(msg);
        request((index + s_dir + s_count) % s_count);
    } else {
        message("None of these photos can be shown.\nThey need to be ordinary JPEG files.");
    }
}

static void slide_cb(lv_timer_t *t) { (void)t; step(+1); }

static void next_clicked(lv_event_t *e) { (void)e; step(+1); set_controls(true); }
static void prev_clicked(lv_event_t *e) { (void)e; step(-1); set_controls(true); }

static void exit_clicked(lv_event_t *e)
{
    (void)e;
    launcher_show(LV_SCREEN_LOAD_ANIM_FADE_OUT, true);       /* deletes this screen */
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
        lv_timer_delete(s_poll);
        lv_timer_delete(s_slide);
        lv_timer_delete(s_hide);
        lv_anim_delete(s_overlay, opa_cb);
        if (s_img) lv_anim_delete(s_img, opa_cb);
        s_screen = s_img = s_old = s_overlay = s_caption = s_counter = s_message = NULL;
        s_poll = s_slide = s_hide = NULL;
        s_wanted = -1;
    }
}

void photo_frame_open(void)
{
    if (s_screen) return;
    s_count = photo_scan();                       /* -1: no SD card */
    if (s_index >= s_count) s_index = 0;
    s_fails = 0;
    s_dir = 1;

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

    /* top scrim: dark fade so the caption reads over any photo */
    lv_obj_t *scrim = lv_obj_create(s_overlay);
    lv_obj_remove_style_all(scrim);
    lv_obj_set_size(scrim, LV_PCT(100), 110);
    lv_obj_set_style_bg_opa(scrim, LV_OPA_70, 0);
    lv_obj_set_style_bg_color(scrim, lv_color_black(), 0);
    lv_obj_set_style_bg_grad_color(scrim, lv_color_black(), 0);
    lv_obj_set_style_bg_main_opa(scrim, LV_OPA_70, 0);
    lv_obj_set_style_bg_grad_opa(scrim, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_grad_dir(scrim, LV_GRAD_DIR_VER, 0);
    lv_obj_set_clickable(scrim, false);

    lv_obj_t *close = ui_glass_button(s_overlay, LV_SYMBOL_CLOSE, 64);
    lv_obj_align(close, LV_ALIGN_TOP_LEFT, 20, 18);
    lv_obj_add_event_cb(close, exit_clicked, LV_EVENT_CLICKED, NULL);

    s_caption = lv_label_create(s_overlay);
    lv_label_set_text(s_caption, "Photo Frame");
    lv_label_set_long_mode(s_caption, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(s_caption, 520, lv_font_get_line_height(&lv_font_montserrat_20));
    lv_obj_set_style_text_font(s_caption, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_caption, C_TEXT, 0);
    lv_obj_align(s_caption, LV_ALIGN_TOP_LEFT, 104, 38);

    lv_obj_t *pill = lv_obj_create(s_overlay);
    lv_obj_remove_style_all(pill);
    lv_obj_set_size(pill, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(pill, 18, 0);
    lv_obj_set_style_pad_ver(pill, 8, 0);
    lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(pill, C_ACCENT_B, 0);
    lv_obj_align(pill, LV_ALIGN_TOP_RIGHT, -24, 30);
    lv_obj_set_clickable(pill, false);
    s_counter = lv_label_create(pill);
    lv_obj_set_style_text_font(s_counter, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_counter, lv_color_white(), 0);
    lv_label_set_text(s_counter, "0 / 0");

    lv_obj_t *prev = ui_glass_button(s_overlay, LV_SYMBOL_LEFT, 84);
    lv_obj_align(prev, LV_ALIGN_LEFT_MID, 20, 20);
    lv_obj_add_event_cb(prev, prev_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *next = ui_glass_button(s_overlay, LV_SYMBOL_RIGHT, 84);
    lv_obj_align(next, LV_ALIGN_RIGHT_MID, -20, 20);
    lv_obj_add_event_cb(next, next_clicked, LV_EVENT_CLICKED, NULL);

    lv_obj_t *hint = lv_label_create(s_overlay);
    lv_label_set_text_fmt(hint, "Changes every %d min  " LV_SYMBOL_BULLET "  swipe to browse", photo_interval_min());
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(hint, lv_color_white(), 0);
    lv_obj_set_style_text_opa(hint, LV_OPA_70, 0);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -18);

    s_controls_shown = true;
    s_hide = lv_timer_create(hide_cb, HIDE_MS, NULL);
    s_poll = lv_timer_create(poll_cb, 150, NULL);
    s_slide = lv_timer_create(slide_cb, (uint32_t)photo_interval_min() * 60 * 1000, NULL);

    if (s_count <= 0) {
        message(s_count < 0
                ? LV_SYMBOL_SD_CARD "\nNo SD card found.\nInsert one with a \"" PHOTO_FOLDER "\" folder of JPEG photos."
                : LV_SYMBOL_IMAGE "\nNo photos yet.\nCopy JPEG photos into the \"" PHOTO_FOLDER "\" folder\non the SD card.");
        lv_obj_set_hidden(prev, true);
        lv_obj_set_hidden(next, true);
        lv_obj_set_hidden(hint, true);
        lv_obj_set_hidden(pill, true);
        lv_timer_pause(s_hide);                   /* keep the close button visible */
        lv_timer_pause(s_slide);
        s_count = 0;
    } else {
        request(s_index);
    }

    lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_FADE_IN, 300, 0, false);
}
