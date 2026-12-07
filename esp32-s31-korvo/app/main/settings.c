/* Settings app: a menu on the left, the chosen page on the right.
 *
 *   Wi-Fi    - scan, join (on-screen keyboard for the password), forget
 *   Weather  - location (automatic or a searched city), units, refresh
 *   GIFs     - auto-swipe on/off and its interval, GIF count
 *   Photos   - how often the photo frame changes picture, photo count
 *   File drop - web page for sending photos and GIFs to the SD card over Wi-Fi
 *   Name     - the owner's name shown on the home screen
 *   Display  - brightness slider
 *   Storage  - SD card size and what is on it
 *   About    - chip, firmware, memory, restart, reset settings
 *
 * To add a page: write a build function (and an update function if it shows
 * live values) and add a line to PAGES[]. The update function of the open page
 * runs twice a second; the network and weather code is only ever polled. */
#include <stdio.h>
#include <string.h>
#include "filedrop.h"
#include "gif_viewer.h"
#include "net.h"
#include "photo_store.h"
#include "sys.h"
#include "ui.h"
#include "weather.h"

#define SCREEN_W    800
#define SCREEN_H    480
#define M           16                       /* outer margin */
#define TOP_H       76                       /* title bar */
#define NAV_W       212
#define C_PANEL     lv_color_hex(0x151A38)
#define C_BUTTON    lv_color_hex(0x2A3160)

typedef struct {
    const char *title;
    const char *symbol;
    uint32_t color;
    void (*build)(lv_obj_t *panel);
    void (*update)(void);                    /* NULL: nothing live on the page */
} page_t;

static void wifi_build(lv_obj_t *panel);
static void wifi_update(void);
static void weather_build(lv_obj_t *panel);
static void weather_update(void);
static void gifs_build(lv_obj_t *panel);
static void photos_build(lv_obj_t *panel);
static void filedrop_build(lv_obj_t *panel);
static void filedrop_update(void);
static void name_build(lv_obj_t *panel);
static void display_build(lv_obj_t *panel);
static void storage_build(lv_obj_t *panel);
static void about_build(lv_obj_t *panel);
static void about_update(void);

static const page_t PAGES[] = {
    { "Wi-Fi",   LV_SYMBOL_WIFI,    0x3B82F6, wifi_build,    wifi_update },
    { "Weather", LV_SYMBOL_TINT,    0xF59E0B, weather_build, weather_update },
    { "GIF viewer",  LV_SYMBOL_VIDEO, 0xC026D3, gifs_build,   NULL },
    { "Photo frame", LV_SYMBOL_IMAGE, 0xEC4899, photos_build, NULL },
    { "File drop",   LV_SYMBOL_UPLOAD, 0x22C55E, filedrop_build, filedrop_update },
    { "Name",    LV_SYMBOL_EDIT,    0xF43F5E, name_build,    NULL },
    { "Display", LV_SYMBOL_EYE_OPEN, 0x6366F1, display_build, NULL },
    { "Storage", LV_SYMBOL_SD_CARD, 0x14B8A6, storage_build, NULL },
    { "About",   "i",               0x8B5CF6, about_build,   about_update },
};
#define PAGE_COUNT ((int)(sizeof(PAGES) / sizeof(PAGES[0])))
#define PAGE_NAME  5                         /* index of the Name page, for settings_open_name() */

static lv_obj_t *s_screen, *s_panel, *s_nav[sizeof(PAGES) / sizeof(PAGES[0])];
static lv_timer_t *s_poll;
static int s_page;

static void select_page(int i);

/* ---------- small building blocks ---------- */

static lv_obj_t *box(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    return o;
}

static lv_obj_t *label(lv_obj_t *parent, const char *txt, const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    return l;
}

/* lv_label_set_text() redraws even for the same text; the pages poll twice a second. */
static void set_text(lv_obj_t *l, const char *txt)
{
    if (strcmp(lv_label_get_text(l), txt) != 0) lv_label_set_text(l, txt);
}

/* Pill button. LV_STATE_CHECKED paints it in the accent colour (primary action / chosen option). */
static lv_obj_t *button(lv_obj_t *parent, const char *txt, bool accent, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, LV_SIZE_CONTENT, 44);
    lv_obj_set_style_pad_hor(b, 18, 0);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, C_BUTTON, 0);
    lv_obj_set_style_bg_color(b, C_ACCENT_B, LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(b, LV_OPA_70, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(b, LV_OPA_70, LV_STATE_PRESSED | LV_STATE_CHECKED);
    lv_obj_set_checked(b, accent);
    lv_obj_t *l = label(b, txt, &lv_font_montserrat_16, lv_color_white());
    lv_obj_center(l);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    return b;
}

/* Settings row: title with a dimmer value line under it; buttons can be added on the right. */
static lv_obj_t *row(lv_obj_t *parent, const char *title, lv_obj_t **title_out, lv_obj_t **value_out)
{
    lv_obj_t *r = box(parent);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(r, 68, 0);
    lv_obj_set_style_radius(r, 16, 0);
    lv_obj_set_style_bg_color(r, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(r, 16, 0);
    lv_obj_set_style_pad_hor(r, 16, 0);
    lv_obj_set_style_pad_ver(r, 10, 0);
    lv_obj_set_style_pad_column(r, 8, 0);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *col = box(r);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 3, 0);
    lv_obj_t *t = label(col, title, &lv_font_montserrat_20, C_TEXT);
    lv_obj_t *v = label(col, "", &lv_font_montserrat_16, C_TEXT_DIM);
    lv_obj_set_width(v, LV_PCT(100));                 /* wraps if it has to */
    if (title_out) *title_out = t;
    if (value_out) *value_out = v;
    return r;
}

static void caption(lv_obj_t *parent, const char *txt)
{
    lv_obj_t *l = label(parent, txt, &lv_font_montserrat_14, C_TEXT_DIM);
    lv_obj_set_style_text_letter_space(l, 2, 0);
}

/* ---------- full-screen overlays: text entry and pick-from-a-list ---------- */

/* Gets the typed text. Returns NULL to accept it (the dialog closes), or a
 * message to show under the field (the dialog stays open). */
typedef const char *(*dialog_done_t)(const char *text);

static lv_obj_t *s_dialog, *s_dialog_ta, *s_dialog_msg;
static dialog_done_t s_dialog_done;

static void dialog_close(void)
{
    if (!s_dialog) return;
    lv_obj_delete_async(s_dialog);                    /* we may be inside one of its events */
    s_dialog = NULL;
    s_dialog_ta = NULL;
}

static void dialog_cancel_cb(lv_event_t *e) { (void)e; dialog_close(); }

static void dialog_ok_cb(lv_event_t *e)
{
    (void)e;
    if (!s_dialog_ta) return;
    const char *problem = s_dialog_done(lv_textarea_get_text(s_dialog_ta));
    if (problem) lv_label_set_text(s_dialog_msg, problem);
    else         dialog_close();
}

static void dialog_eye_cb(lv_event_t *e)
{
    lv_obj_t *btn = lv_event_get_target_obj(e);
    bool hide = !lv_textarea_get_password_mode(s_dialog_ta);
    lv_textarea_set_password_mode(s_dialog_ta, hide);
    lv_label_set_text(lv_obj_get_child(btn, 0), hide ? LV_SYMBOL_EYE_OPEN : LV_SYMBOL_EYE_CLOSE);
}

static lv_obj_t *overlay_create(const char *title)
{
    dialog_close();
    lv_obj_t *d = lv_obj_create(s_screen);
    s_dialog = d;
    lv_obj_remove_style_all(d);
    lv_obj_set_size(d, SCREEN_W, SCREEN_H);
    lv_obj_set_scrollable(d, false);
    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(d, C_BG, 0);
    lv_obj_t *t = label(d, title, &lv_font_montserrat_20, C_TEXT);
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(t, SCREEN_W - 48, lv_font_get_line_height(&lv_font_montserrat_20));
    lv_obj_set_pos(t, 24, 20);
    return d;
}

/* One-line text entry with the on-screen keyboard, starting from `initial` ("" for empty). */
static void dialog_open(const char *title, const char *placeholder, const char *initial, bool password,
                        const char *ok_text, dialog_done_t done)
{
    lv_obj_t *d = overlay_create(title);
    s_dialog_done = done;

    lv_obj_t *line = box(d);
    lv_obj_set_size(line, SCREEN_W - 48, 52);
    lv_obj_set_pos(line, 24, 60);
    lv_obj_set_flex_flow(line, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(line, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(line, 10, 0);

    lv_obj_t *ta = lv_textarea_create(line);          /* styled by the dark theme */
    s_dialog_ta = ta;
    lv_obj_set_height(ta, 52);
    lv_obj_set_flex_grow(ta, 1);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_max_length(ta, 64);
    lv_textarea_set_placeholder_text(ta, placeholder);
    lv_textarea_set_text(ta, initial);
    lv_textarea_set_password_mode(ta, password);
    lv_obj_set_focused(ta, true);                     /* show the cursor */

    if (password) {
        lv_obj_t *eye = button(line, LV_SYMBOL_EYE_OPEN, false, dialog_eye_cb);
        lv_obj_set_height(eye, 52);
    }
    lv_obj_set_height(button(line, "Cancel", false, dialog_cancel_cb), 52);
    lv_obj_set_height(button(line, ok_text, true, dialog_ok_cb), 52);

    s_dialog_msg = label(d, "", &lv_font_montserrat_16, C_DANGER_B);
    lv_obj_set_pos(s_dialog_msg, 28, 126);

    lv_obj_t *kb = lv_keyboard_create(d);
    lv_obj_set_size(kb, SCREEN_W, 300);               /* tall keys: easier to hit */
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(kb, ta);
    lv_obj_add_event_cb(kb, dialog_ok_cb, LV_EVENT_READY, NULL);       /* its tick key */
    lv_obj_add_event_cb(kb, dialog_cancel_cb, LV_EVENT_CANCEL, NULL);  /* its hide key */
}

/* ---------- Wi-Fi ---------- */

static lv_obj_t *w_state, *w_detail, *w_forget, *w_scan, *w_list;
static net_ap_t w_aps[NET_MAX_APS];
static int w_ap_count;
static bool w_scanning;
static net_state_t w_last_state;
static char w_ssid[33];                               /* network picked from the list */

static void signal_bars(lv_obj_t *parent, int rssi)
{
    int level = rssi >= -55 ? 4 : rssi >= -67 ? 3 : rssi >= -78 ? 2 : 1;
    lv_obj_t *c = box(parent);
    lv_obj_set_size(c, 25, 20);
    for (int i = 0; i < 4; i++) {
        lv_obj_t *bar = box(c);
        lv_obj_set_size(bar, 4, 5 + i * 5);
        lv_obj_align(bar, LV_ALIGN_BOTTOM_LEFT, i * 7, 0);
        lv_obj_set_style_radius(bar, 2, 0);
        lv_obj_set_style_bg_color(bar, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(bar, i < level ? LV_OPA_COVER : LV_OPA_20, 0);
    }
}

static const char *wifi_password_done(const char *text)
{
    if (strlen(text) < 8) return "Wi-Fi passwords have at least 8 characters";
    net_connect(w_ssid, text);
    return NULL;
}

static void ap_clicked(lv_event_t *e)
{
    const net_ap_t *ap = &w_aps[(intptr_t)lv_event_get_user_data(e)];
    strlcpy(w_ssid, ap->ssid, sizeof(w_ssid));
    if (ap->secure) {
        char title[64];
        snprintf(title, sizeof(title), "Password for %s", ap->ssid);
        dialog_open(title, "Password", "", true, "Connect", wifi_password_done);
    } else {
        net_connect(w_ssid, "");
    }
    lv_obj_scroll_to_y(s_panel, 0, LV_ANIM_OFF);      /* the status row is at the top */
}

static void wifi_list_fill(void)
{
    net_status_t st;
    net_get_status(&st);
    lv_obj_clean(w_list);
    w_ap_count = net_scan_results(w_aps, NET_MAX_APS);
    if (w_ap_count == 0) {
        label(w_list, net_scanning() ? "Looking for networks..." : "No networks found",
              &lv_font_montserrat_16, C_TEXT_DIM);
        return;
    }
    for (int i = 0; i < w_ap_count; i++) {
        const net_ap_t *ap = &w_aps[i];
        bool current = strcmp(ap->ssid, st.ssid) == 0;

        lv_obj_t *r = lv_obj_create(w_list);
        lv_obj_remove_style_all(r);
        lv_obj_set_size(r, LV_PCT(100), 52);
        lv_obj_set_scrollable(r, false);
        lv_obj_set_style_radius(r, 14, 0);
        lv_obj_set_style_pad_hor(r, 14, 0);
        lv_obj_set_style_pad_column(r, 12, 0);
        lv_obj_set_style_bg_color(r, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(r, LV_OPA_20, LV_STATE_PRESSED);
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_add_event_cb(r, ap_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t *name = label(r, ap->ssid, &lv_font_montserrat_20, current ? C_ACCENT_A : C_TEXT);
        lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_height(name, lv_font_get_line_height(&lv_font_montserrat_20));
        lv_obj_set_flex_grow(name, 1);
        if (current && st.state == NET_CONNECTED) label(r, LV_SYMBOL_OK, &lv_font_montserrat_16, C_ACCENT_A);
        if (!ap->secure) label(r, "Open", &lv_font_montserrat_14, C_TEXT_DIM);
        signal_bars(r, ap->rssi);
    }
}

static void wifi_update(void)
{
    net_status_t st;
    net_get_status(&st);
    char line[112];
    const char *state;
    switch (st.state) {
    case NET_CONNECTED:
        state = "Connected";
        snprintf(line, sizeof(line), "%s   " LV_SYMBOL_BULLET "   %s   " LV_SYMBOL_BULLET "   %d dBm",
                 st.ssid, st.ip, st.rssi);
        break;
    case NET_CONNECTING:
        state = "Connecting...";
        snprintf(line, sizeof(line), "%s", st.ssid);
        break;
    case NET_FAILED:
        state = "Couldn't connect";
        snprintf(line, sizeof(line), "%s   " LV_SYMBOL_BULLET "   check the password; still trying", st.ssid);
        break;
    default:
        state = "Not connected";
        snprintf(line, sizeof(line), "Choose a network below");
        break;
    }
    set_text(w_state, state);
    set_text(w_detail, line);
    lv_obj_set_hidden(w_forget, st.ssid[0] == '\0');

    bool scanning = net_scanning();
    set_text(lv_obj_get_child(w_scan, 0), scanning ? "Scanning..." : LV_SYMBOL_REFRESH "  Scan");
    if ((w_scanning && !scanning) || st.state != w_last_state) wifi_list_fill();
    w_scanning = scanning;
    w_last_state = st.state;
}

static void forget_clicked(lv_event_t *e) { (void)e; net_forget(); wifi_update(); }
static void scan_clicked(lv_event_t *e)   { (void)e; net_scan(); wifi_update(); }

static void wifi_build(lv_obj_t *panel)
{
    lv_obj_t *r = row(panel, "", &w_state, &w_detail);
    w_forget = button(r, "Forget", false, forget_clicked);

    lv_obj_t *head = box(panel);
    lv_obj_set_size(head, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_left(head, 6, 0);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    caption(head, "NETWORKS");
    w_scan = button(head, LV_SYMBOL_REFRESH "  Scan", false, scan_clicked);

    w_list = box(panel);
    lv_obj_set_size(w_list, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(w_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(w_list, 2, 0);
    lv_obj_set_style_pad_left(w_list, 6, 0);

    net_scan();
    w_scanning = net_scanning();
    net_status_t st;
    net_get_status(&st);
    w_last_state = st.state;
    wifi_list_fill();
    wifi_update();
}

/* ---------- Weather ---------- */

static lv_obj_t *x_place, *x_auto, *x_unit, *x_unit_c, *x_unit_f, *x_status;
static bool x_searching;
static wx_place_t x_found[WX_SEARCH_MAX];

static void place_clicked(lv_event_t *e)
{
    weather_set_place(&x_found[(intptr_t)lv_event_get_user_data(e)]);
    dialog_close();
    ui_toast("Location saved");
}

static void picker_open(int count)
{
    lv_obj_t *d = overlay_create("Which one?");
    lv_obj_t *list = box(d);
    lv_obj_set_size(list, SCREEN_W - 48, LV_SIZE_CONTENT);
    lv_obj_set_pos(list, 24, 62);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list, 8, 0);
    for (int i = 0; i < count; i++) {
        lv_obj_t *r = lv_obj_create(list);
        lv_obj_remove_style_all(r);
        lv_obj_set_size(r, LV_PCT(100), 54);
        lv_obj_set_scrollable(r, false);
        lv_obj_set_style_radius(r, 14, 0);
        lv_obj_set_style_pad_hor(r, 16, 0);
        lv_obj_set_style_bg_color(r, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(r, 16, 0);
        lv_obj_set_style_bg_opa(r, LV_OPA_30, LV_STATE_PRESSED);
        lv_obj_add_event_cb(r, place_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *l = label(r, x_found[i].name, &lv_font_montserrat_20, C_TEXT);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
    }
    lv_obj_t *cancel = button(d, "Cancel", false, dialog_cancel_cb);
    lv_obj_align(cancel, LV_ALIGN_BOTTOM_RIGHT, -24, -20);
}

static const char *search_done(const char *text)
{
    if (strlen(text) < 2) return "Type at least two letters";
    weather_search(text);
    x_searching = true;
    ui_toast("Searching...");
    return NULL;
}

static void search_clicked(lv_event_t *e)
{
    (void)e;
    if (!net_connected()) {
        ui_toast("Connect to Wi-Fi first");
        return;
    }
    dialog_open("Find a town or city", "Name", "", false, "Search", search_done);
}

static void auto_clicked(lv_event_t *e)    { (void)e; weather_set_place(NULL); weather_update(); }
static void refresh_clicked(lv_event_t *e) { (void)e; weather_refresh(); ui_toast("Updating the forecast"); }

static void unit_clicked(lv_event_t *e)
{
    weather_set_fahrenheit(lv_event_get_target_obj(e) == x_unit_f);
    weather_update();
}

static void weather_update(void)
{
    wx_forecast_t fc;
    weather_get(&fc);
    char line[112];

    bool is_auto = weather_place_is_auto();
    char place[48];
    weather_place_name(place, sizeof(place));
    if (is_auto) snprintf(line, sizeof(line), place[0] ? "Automatic   " LV_SYMBOL_BULLET "   %s" : "Automatic%s", place);
    else         snprintf(line, sizeof(line), "%s", place);
    set_text(x_place, line);
    lv_obj_set_hidden(x_auto, is_auto);

    bool fahr = weather_fahrenheit();
    set_text(x_unit, fahr ? "Fahrenheit, wind in mph" : "Celsius, wind in km/h");
    lv_obj_set_checked(x_unit_c, !fahr);
    lv_obj_set_checked(x_unit_f, fahr);

    if (fc.state == WX_READY) {
        if (fc.age_s < 90)        snprintf(line, sizeof(line), "Updated just now");
        else if (fc.age_s < 5400) snprintf(line, sizeof(line), "Updated %u min ago", (unsigned)(fc.age_s / 60));
        else                      snprintf(line, sizeof(line), "Updated %u h ago", (unsigned)(fc.age_s / 3600));
    } else {
        snprintf(line, sizeof(line), "%s",
                 fc.state == WX_WAIT_WIFI ? "Waiting for Wi-Fi" :
                 fc.state == WX_LOADING   ? "Loading..." : "Couldn't get the forecast; still trying");
    }
    set_text(x_status, line);

    if (x_searching) {
        wx_search_t st = weather_search_state();
        if (st == WX_SEARCH_DONE || st == WX_SEARCH_FAILED) {
            x_searching = false;
            int n = weather_search_results(x_found, WX_SEARCH_MAX);
            if (st == WX_SEARCH_FAILED) ui_toast("Search failed. Check the connection.");
            else if (n == 0)            ui_toast("No place found with that name");
            else                        picker_open(n);
        }
    }
}

static void weather_build(lv_obj_t *panel)
{
    lv_obj_t *r = row(panel, "Location", NULL, &x_place);
    x_auto = button(r, "Automatic", false, auto_clicked);
    button(r, "Search", true, search_clicked);

    r = row(panel, "Temperature", NULL, &x_unit);
    x_unit_c = button(r, "°C", false, unit_clicked);
    x_unit_f = button(r, "°F", false, unit_clicked);
    lv_obj_set_width(x_unit_c, 64);
    lv_obj_set_width(x_unit_f, 64);

    r = row(panel, "Forecast", NULL, &x_status);
    button(r, "Update now", false, refresh_clicked);

    lv_obj_t *note = label(panel, "Forecast from Open-Meteo. Automatic location is looked up "
                                  "from this network's public address (ip-api.com).",
                           &lv_font_montserrat_14, C_TEXT_DIM);
    lv_obj_set_width(note, LV_PCT(100));
    lv_obj_set_style_pad_hor(note, 6, 0);
    lv_obj_set_style_pad_top(note, 4, 0);

    weather_update();
}

/* ---------- GIF viewer ---------- */

static const uint8_t G_MINUTES[] = { 3, 5, 10 };
static lv_obj_t *g_off, *g_on, *g_state, *g_every_row, *g_every, *g_opts[sizeof(G_MINUTES)];

static void page_again(lv_event_t *e);

static void gifs_show(void)
{
    bool on = gif_autoswipe();
    int now = gif_interval_min();
    lv_obj_set_checked(g_off, !on);
    lv_obj_set_checked(g_on, on);
    lv_label_set_text(g_state, on ? "Moves to the next GIF by itself" : "Stays on a GIF until you swipe");
    lv_obj_set_hidden(g_every_row, !on);              /* the interval only matters when it is on */
    for (size_t i = 0; i < sizeof(G_MINUTES); i++) lv_obj_set_checked(g_opts[i], G_MINUTES[i] == now);
    lv_label_set_text_fmt(g_every, "Every %d minutes", now);
}

static void gif_auto_clicked(lv_event_t *e)
{
    gif_set_autoswipe(lv_event_get_target_obj(e) == g_on);
    gifs_show();
}

static void gif_interval_clicked(lv_event_t *e)
{
    lv_obj_t *btn = lv_event_get_target_obj(e);
    for (size_t i = 0; i < sizeof(G_MINUTES); i++) {
        if (g_opts[i] == btn) gif_set_interval_min(G_MINUTES[i]);
    }
    gifs_show();
}

static void gifs_build(lv_obj_t *panel)
{
    lv_obj_t *r = row(panel, "Auto-swipe", NULL, &g_state);
    g_off = button(r, "Off", false, gif_auto_clicked);
    g_on  = button(r, "On", false, gif_auto_clicked);
    lv_obj_set_width(g_off, 64);
    lv_obj_set_width(g_on, 64);

    g_every_row = row(panel, "Change GIF", NULL, &g_every);
    for (size_t i = 0; i < sizeof(G_MINUTES); i++) {
        char txt[4];
        snprintf(txt, sizeof(txt), "%d", G_MINUTES[i]);
        g_opts[i] = button(g_every_row, txt, false, gif_interval_clicked);
        lv_obj_set_width(g_opts[i], 54);
    }
    gifs_show();

    sys_storage_t s;
    sys_storage(&s);                                  /* (re)tries the SD mount */
    lv_obj_t *v;
    r = row(panel, "GIFs", NULL, &v);
    if (!s.sd_present)   lv_label_set_text(v, "No SD card found");
    else if (s.gifs == 0) lv_label_set_text(v, "None yet in the \"gifs\" folder on the SD card");
    else                 lv_label_set_text_fmt(v, "%d in the \"gifs\" folder on the SD card", s.gifs);
    button(r, "Check again", false, page_again);

    lv_obj_t *note = label(panel, "Send GIFs with File drop, or copy .gif files into the \"gifs\" folder "
                                  "on the SD card. They are shown in name order.",
                           &lv_font_montserrat_14, C_TEXT_DIM);
    lv_obj_set_width(note, LV_PCT(100));
    lv_obj_set_style_pad_hor(note, 6, 0);
    lv_obj_set_style_pad_top(note, 4, 0);
}

/* ---------- Photo frame ---------- */

static const uint8_t P_MINUTES[] = { 3, 10, 30, 60 };
static lv_obj_t *p_opts[sizeof(P_MINUTES)], *p_every;

static void photos_show_interval(void)
{
    int now = photo_interval_min();
    for (size_t i = 0; i < sizeof(P_MINUTES); i++) lv_obj_set_checked(p_opts[i], P_MINUTES[i] == now);
    lv_label_set_text_fmt(p_every, now == 60 ? "Every hour" : "Every %d minutes", now);
}

static void interval_clicked(lv_event_t *e)
{
    lv_obj_t *btn = lv_event_get_target_obj(e);
    for (size_t i = 0; i < sizeof(P_MINUTES); i++) {
        if (p_opts[i] == btn) photo_set_interval_min(P_MINUTES[i]);
    }
    photos_show_interval();
}

static void photos_build(lv_obj_t *panel)
{
    lv_obj_t *r = row(panel, "Change photo", NULL, &p_every);
    for (size_t i = 0; i < sizeof(P_MINUTES); i++) {
        char txt[4];
        snprintf(txt, sizeof(txt), "%d", P_MINUTES[i]);
        p_opts[i] = button(r, txt, false, interval_clicked);
        lv_obj_set_width(p_opts[i], 54);
    }
    photos_show_interval();

    lv_obj_t *v;
    r = row(panel, "Photos", NULL, &v);
    int count = photo_scan();                         /* (re)tries the SD mount */
    if (count < 0)       lv_label_set_text(v, "No SD card found");
    else if (count == 0) lv_label_set_text(v, "None yet in the \"" PHOTO_FOLDER "\" folder on the SD card");
    else                 lv_label_set_text_fmt(v, "%d in the \"" PHOTO_FOLDER "\" folder on the SD card", count);
    button(r, "Check again", false, page_again);

    lv_obj_t *note = label(panel, "Send photos with File drop, or copy JPEG photos (.jpg) into the \"" PHOTO_FOLDER
                                  "\" folder on the SD card. They are shown in name order.",
                           &lv_font_montserrat_14, C_TEXT_DIM);
    lv_obj_set_width(note, LV_PCT(100));
    lv_obj_set_style_pad_hor(note, 6, 0);
    lv_obj_set_style_pad_top(note, 4, 0);
}

/* ---------- File drop ---------- */

static lv_obj_t *f_off, *f_on, *f_state, *f_card, *f_qr_box, *f_qr, *f_addr, *f_info;
static char f_url[32];                                /* what the QR code shows now */

static void filedrop_update(void)
{
    filedrop_status_t fs;
    filedrop_get_status(&fs);
    lv_obj_set_checked(f_off, !fs.running);
    lv_obj_set_checked(f_on, fs.running);
    set_text(f_state, fs.running ? "On until you leave Settings" : "Off. Turn on to send files over Wi-Fi");
    lv_obj_set_hidden(f_card, !fs.running);
    if (!fs.running) return;

    net_status_t st;
    net_get_status(&st);
    bool online = st.state == NET_CONNECTED && st.ip[0];
    char line[96];
    if (online) {
        snprintf(line, sizeof(line), "http://%s", st.ip);
        if (strcmp(line, f_url) != 0) {               /* first time, or the address changed */
            strlcpy(f_url, line, sizeof(f_url));
            lv_qrcode_update(f_qr, f_url, strlen(f_url));
        }
    }
    lv_obj_set_hidden(f_qr_box, !online);
    set_text(f_addr, online ? st.ip : "Wi-Fi is not connected");

    if (fs.busy)               snprintf(line, sizeof(line), "Receiving a file...");
    else if (fs.received == 0) snprintf(line, sizeof(line), "Waiting for files");
    else                       snprintf(line, sizeof(line), "%d received   " LV_SYMBOL_BULLET "   last: %s",
                                        fs.received, fs.last);
    set_text(f_info, line);
}

static void filedrop_clicked(lv_event_t *e)
{
    if (lv_event_get_target_obj(e) == f_on) {
        if (!net_connected())       ui_toast("Connect to Wi-Fi first");
        else if (!sys_sd_refresh()) ui_toast("Put an SD card in first");
        else if (!filedrop_start()) ui_toast("File drop could not start");
    } else {
        filedrop_stop();
    }
    filedrop_update();
}

static void filedrop_build(lv_obj_t *panel)
{
    lv_obj_t *r = row(panel, "File drop", NULL, &f_state);
    f_off = button(r, "Off", false, filedrop_clicked);
    f_on  = button(r, "On", false, filedrop_clicked);
    lv_obj_set_width(f_off, 64);
    lv_obj_set_width(f_on, 64);

    f_card = box(panel);                              /* shown while it is on */
    lv_obj_set_size(f_card, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_radius(f_card, 16, 0);
    lv_obj_set_style_bg_color(f_card, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(f_card, 16, 0);
    lv_obj_set_style_pad_all(f_card, 14, 0);
    lv_obj_set_style_pad_column(f_card, 18, 0);
    lv_obj_set_flex_flow(f_card, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(f_card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    f_qr_box = box(f_card);                           /* phones need a light margin around the code */
    lv_obj_set_size(f_qr_box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(f_qr_box, 8, 0);
    lv_obj_set_style_radius(f_qr_box, 10, 0);
    lv_obj_set_style_bg_opa(f_qr_box, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(f_qr_box, lv_color_white(), 0);
    f_qr = lv_qrcode_create(f_qr_box);
    lv_qrcode_set_size(f_qr, 132);
    lv_qrcode_set_dark_color(f_qr, lv_color_black());
    lv_qrcode_set_light_color(f_qr, lv_color_white());

    lv_obj_t *col = box(f_card);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 6, 0);
    caption(col, "OPEN IN A BROWSER");
    f_addr = label(col, "", &lv_font_montserrat_28, C_TEXT);
    lv_obj_set_width(f_addr, LV_PCT(100));
    lv_obj_t *how = label(col, "Scan the code, or type the address, on a phone or computer on the same Wi-Fi.",
                          &lv_font_montserrat_14, C_TEXT_DIM);
    lv_obj_set_width(how, LV_PCT(100));
    f_info = label(col, "", &lv_font_montserrat_16, C_ACCENT_A);
    lv_obj_set_width(f_info, LV_PCT(100));
    lv_obj_set_style_pad_top(f_info, 4, 0);

    lv_obj_t *note = label(panel, "Sends photos and GIFs from a browser to the SD card, and lets you delete them. "
                                  "Anyone on your Wi-Fi can open the page while this is on.",
                           &lv_font_montserrat_14, C_TEXT_DIM);
    lv_obj_set_width(note, LV_PCT(100));
    lv_obj_set_style_pad_hor(note, 6, 0);
    lv_obj_set_style_pad_top(note, 4, 0);

    f_url[0] = '\0';
    filedrop_update();
}

/* ---------- Name ---------- */

static const char *name_done(const char *text)
{
    while (*text == ' ') text++;                      /* ignore spaces around it */
    size_t len = strlen(text);
    while (len > 0 && text[len - 1] == ' ') len--;
    if (len == 0) return "Type a name";
    if (len > SYS_NAME_MAX) return "Keep it to 20 characters";
    char name[SYS_NAME_MAX + 1];
    memcpy(name, text, len);
    name[len] = '\0';
    sys_set_user_name(name);
    select_page(s_page);                              /* show the new name */
    return NULL;
}

static void name_change_clicked(lv_event_t *e)
{
    (void)e;
    dialog_open("Your name", "Name", sys_user_name(), false, "Save", name_done);
}

static void name_clear_clicked(lv_event_t *e)
{
    (void)e;
    sys_set_user_name("");
    select_page(s_page);
}

static void name_build(lv_obj_t *panel)
{
    const char *name = sys_user_name();
    lv_obj_t *v;
    lv_obj_t *r = row(panel, "Name", NULL, &v);
    lv_label_set_text(v, name[0] ? name : "Not set");
    if (name[0]) button(r, "Clear", false, name_clear_clicked);
    button(r, name[0] ? "Change" : "Set name", true, name_change_clicked);

    lv_obj_t *note = label(panel, "Shown on the home screen, under the Settings button.",
                           &lv_font_montserrat_14, C_TEXT_DIM);
    lv_obj_set_width(note, LV_PCT(100));
    lv_obj_set_style_pad_hor(note, 6, 0);
    lv_obj_set_style_pad_top(note, 4, 0);
}

/* ---------- Display ---------- */

static lv_obj_t *d_value;

static void brightness_event(lv_event_t *e)
{
    int pct = (int)lv_slider_get_value(lv_event_get_target_obj(e));
    if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) {
        ui_set_brightness(pct);                       /* live, while dragging */
        lv_label_set_text_fmt(d_value, "%d%%", pct);
    } else {
        sys_set_brightness(pct);                      /* finger lifted: remember it */
    }
}

static void display_build(lv_obj_t *panel)
{
    lv_obj_t *card = box(panel);
    lv_obj_set_size(card, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_radius(card, 16, 0);
    lv_obj_set_style_bg_color(card, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(card, 16, 0);
    lv_obj_set_style_pad_hor(card, 16, 0);
    lv_obj_set_style_pad_top(card, 12, 0);
    lv_obj_set_style_pad_bottom(card, 18, 0);
    lv_obj_set_style_pad_row(card, 14, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);

    lv_obj_t *head = box(card);
    lv_obj_set_size(head, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    label(head, "Brightness", &lv_font_montserrat_20, C_TEXT);
    d_value = label(head, "", &lv_font_montserrat_20, C_TEXT_DIM);
    lv_label_set_text_fmt(d_value, "%d%%", sys_brightness());

    /* a thick track with the handle inside it, so nothing sticks out of the slider's box */
    lv_obj_t *slider = lv_slider_create(card);        /* colours from the dark theme */
    lv_obj_set_size(slider, LV_PCT(100), 30);
    lv_slider_set_range(slider, SYS_BRIGHTNESS_MIN, 100);
    lv_slider_set_value(slider, sys_brightness(), LV_ANIM_OFF);
    lv_obj_set_ext_click_area(slider, 14);            /* easier to grab */
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_KNOB);      /* a clear white handle */
    lv_obj_set_style_bg_color(slider, lv_color_white(), LV_PART_KNOB);
    lv_obj_set_style_radius(slider, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_style_pad_all(slider, -4, LV_PART_KNOB);               /* 22 px handle in the 30 px track */
    lv_obj_add_event_cb(slider, brightness_event, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(slider, brightness_event, LV_EVENT_RELEASED, NULL);

    lv_obj_t *note = label(panel, "The backlight on this board is always fully on, so this darkens the picture "
                                  "instead. Black areas stay slightly lit.",
                           &lv_font_montserrat_14, C_TEXT_DIM);
    lv_obj_set_width(note, LV_PCT(100));
    lv_obj_set_style_pad_hor(note, 6, 0);
    lv_obj_set_style_pad_top(note, 4, 0);
}

/* ---------- Storage ---------- */

static void storage_build(lv_obj_t *panel)
{
    sys_storage_t s;
    sys_storage(&s);                                  /* (re)tries the SD mount */
    char line[96];
    lv_obj_t *v;

    lv_obj_t *r = row(panel, "SD card", NULL, &v);
    if (s.sd_present) {
        snprintf(line, sizeof(line), "%.1f GB card   " LV_SYMBOL_BULLET "   %.1f GB free",
                 s.sd_total / 1e9, s.sd_free / 1e9);
    } else {
        snprintf(line, sizeof(line), "No card found. Use a FAT32 microSD card.");
    }
    lv_label_set_text(v, line);
    button(r, "Check again", false, page_again);

    if (!s.sd_present) return;

    row(panel, "GIFs", NULL, &v);
    snprintf(line, sizeof(line), "%d in the \"gifs\" folder", s.gifs);
    lv_label_set_text(v, line);

    row(panel, "Photos", NULL, &v);
    snprintf(line, sizeof(line), "%d in the \"" PHOTO_FOLDER "\" folder", s.photos);
    lv_label_set_text(v, line);
}

/* ---------- About ---------- */

static lv_obj_t *a_memory, *a_uptime, *a_reset;
static uint32_t a_reset_armed;                        /* tick of the first tap, 0 = not armed */

static lv_obj_t *fact(lv_obj_t *parent, const char *key, const char *value)
{
    lv_obj_t *r = box(parent);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(r, 6, 0);
    lv_obj_set_style_pad_ver(r, 5, 0);
    lv_obj_t *k = label(r, key, &lv_font_montserrat_16, C_TEXT_DIM);
    lv_obj_set_width(k, 120);
    lv_obj_t *v = label(r, value, &lv_font_montserrat_16, C_TEXT);
    lv_obj_set_width(v, LV_PCT(100));
    lv_obj_set_style_pad_left(v, 124, 0);             /* wraps under itself, beside the key */
    return v;
}

static void about_update(void)
{
    sys_about_t a;
    sys_about(&a);
    char line[96];
    snprintf(line, sizeof(line), "%.1f of %.0f MB PSRAM free   " LV_SYMBOL_BULLET "   %u KB internal",
             a.psram_free / 1048576.0, a.psram_total / 1048576.0, (unsigned)(a.heap_free / 1024));
    set_text(a_memory, line);
    unsigned min = a.uptime_s / 60;
    if (min < 60) snprintf(line, sizeof(line), "%u min", min);
    else          snprintf(line, sizeof(line), "%u h %u min", min / 60, min % 60);
    set_text(a_uptime, line);

    if (a_reset_armed && lv_tick_elaps(a_reset_armed) > 4000) {    /* second tap never came */
        a_reset_armed = 0;
        lv_label_set_text(lv_obj_get_child(a_reset, 0), "Reset settings");
    }
}

static void restart_clicked(lv_event_t *e) { (void)e; sys_restart(); }

static void reset_clicked(lv_event_t *e)
{
    (void)e;
    if (a_reset_armed) {
        sys_reset_settings();                         /* does not return on the device */
        return;
    }
    a_reset_armed = lv_tick_get() | 1;
    lv_label_set_text(lv_obj_get_child(a_reset, 0), "Tap again to erase Wi-Fi + settings");
}

static void about_build(lv_obj_t *panel)
{
    sys_about_t a;
    sys_about(&a);
    char lvgl[16];
    snprintf(lvgl, sizeof(lvgl), "%d.%d.%d", lv_version_major(), lv_version_minor(), lv_version_patch());

    fact(panel, "Device", "ESP32-S31-Korvo-1");
    fact(panel, "Chip", a.chip);
    fact(panel, "Firmware", a.firmware);
    fact(panel, "ESP-IDF", a.idf);
    fact(panel, "LVGL", lvgl);
    fact(panel, "Wi-Fi MAC", a.mac);
    a_memory = fact(panel, "Memory", "");
    a_uptime = fact(panel, "Uptime", "");

    lv_obj_t *btns = box(panel);
    lv_obj_set_size(btns, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_top(btns, 8, 0);
    lv_obj_set_style_pad_column(btns, 10, 0);
    lv_obj_set_flex_flow(btns, LV_FLEX_FLOW_ROW);
    button(btns, LV_SYMBOL_REFRESH "  Restart", false, restart_clicked);
    a_reset = button(btns, "Reset settings", false, reset_clicked);
    a_reset_armed = 0;

    about_update();
}

/* ---------- screen ---------- */

static void select_page(int i)
{
    dialog_close();
    s_page = i;
    for (int k = 0; k < PAGE_COUNT; k++) lv_obj_set_checked(s_nav[k], k == i);
    lv_obj_clean(s_panel);
    lv_obj_scroll_to_y(s_panel, 0, LV_ANIM_OFF);
    PAGES[i].build(s_panel);
}

/* "Check again" buttons: rebuild the open page */
static void page_again(lv_event_t *e) { (void)e; select_page(s_page); }

static void nav_clicked(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i != s_page) select_page(i);
}

static void poll_cb(lv_timer_t *t)
{
    (void)t;
    if (PAGES[s_page].update) PAGES[s_page].update();
}

static void back_clicked(lv_event_t *e)
{
    (void)e;
    filedrop_stop();                                      /* File drop only runs while Settings is open */
    launcher_show(LV_SCREEN_LOAD_ANIM_FADE_OUT, true);    /* deletes this screen */
}

static void screen_deleted(lv_event_t *e)
{
    (void)e;
    if (s_poll) { lv_timer_delete(s_poll); s_poll = NULL; }
    filedrop_stop();
    s_screen = NULL;
    s_panel = NULL;
    s_dialog = NULL;
    s_dialog_ta = NULL;
}

void settings_open(void)
{
    if (s_screen) return;

    lv_obj_t *scr = lv_obj_create(NULL);
    s_screen = scr;
    ui_style_screen(scr);
    lv_obj_add_event_cb(scr, screen_deleted, LV_EVENT_DELETE, NULL);

    lv_obj_t *back = ui_glass_button(scr, LV_SYMBOL_LEFT, 52);
    lv_obj_set_pos(back, M, 12);
    lv_obj_add_event_cb(back, back_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *title = label(scr, "Settings", &lv_font_montserrat_28, C_TEXT);
    lv_obj_set_pos(title, M + 52 + 16, 22);

    int32_t body_h = SCREEN_H - TOP_H - M;

    lv_obj_t *nav = box(scr);
    lv_obj_set_pos(nav, M, TOP_H);
    lv_obj_set_size(nav, NAV_W, body_h);
    lv_obj_set_flex_flow(nav, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(nav, 3, 0);              /* nine items have to fit */
    for (int i = 0; i < PAGE_COUNT; i++) {
        lv_obj_t *item = lv_obj_create(nav);
        s_nav[i] = item;
        lv_obj_remove_style_all(item);
        lv_obj_set_size(item, LV_PCT(100), 40);
        lv_obj_set_scrollable(item, false);
        lv_obj_set_style_radius(item, 14, 0);
        lv_obj_set_style_pad_hor(item, 12, 0);
        lv_obj_set_style_pad_column(item, 14, 0);
        lv_obj_set_style_bg_color(item, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(item, 34, LV_STATE_CHECKED);
        lv_obj_set_style_bg_opa(item, LV_OPA_20, LV_STATE_PRESSED);
        lv_obj_set_flex_flow(item, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(item, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_add_event_cb(item, nav_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t *chip = box(item);
        lv_obj_set_size(chip, 30, 30);
        lv_obj_set_style_radius(chip, 9, 0);
        lv_obj_set_style_bg_opa(chip, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(chip, lv_color_hex(PAGES[i].color), 0);
        lv_obj_center(label(chip, PAGES[i].symbol, &lv_font_montserrat_16, lv_color_white()));

        label(item, PAGES[i].title, &lv_font_montserrat_20, C_TEXT);
    }

    lv_obj_t *panel = lv_obj_create(scr);
    s_panel = panel;
    lv_obj_remove_style_all(panel);
    lv_obj_set_pos(panel, M + NAV_W + 12, TOP_H);
    lv_obj_set_size(panel, SCREEN_W - M - (M + NAV_W + 12), body_h);
    lv_obj_set_scroll_dir(panel, LV_DIR_VER);
    lv_obj_set_style_radius(panel, 22, 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(panel, C_PANEL, 0);
    lv_obj_set_style_pad_all(panel, 14, 0);
    lv_obj_set_style_pad_row(panel, 10, 0);
    lv_obj_set_flex_flow(panel, LV_FLEX_FLOW_COLUMN);

    x_searching = false;
    select_page(0);
    s_poll = lv_timer_create(poll_cb, 500, NULL);
    lv_screen_load_anim(scr, LV_SCREEN_LOAD_ANIM_FADE_IN, 300, 0, false);
}

void settings_open_name(void)
{
    settings_open();
    if (s_page != PAGE_NAME) select_page(PAGE_NAME);
}
