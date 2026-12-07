/* Weather task (see weather.h).
 *
 * Sources, the same ones the ESP32-C6 weather display uses:
 *   - location: http://ip-api.com (from the public IP), unless a city was picked in Settings
 *   - forecast: https://api.open-meteo.com (no API key)
 *   - city search for Settings: https://geocoding-api.open-meteo.com */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "net.h"
#include "weather.h"

#define REFRESH_S      (5 * 60)      /* normal refresh interval */
#define RETRY_S        60            /* after a failed attempt */
#define BODY_MAX       8192          /* the responses are 1-3 KB */
#define NVS_NS         "weather"

static const char *TAG = "weather";

static SemaphoreHandle_t s_lock;     /* guards everything below */
static TaskHandle_t s_task;
static wx_forecast_t s_fc;
static uint32_t s_version = 1;
static int64_t s_updated_us;         /* last successful fetch, 0 = never */
static int64_t s_attempt_us;         /* last attempt */
static bool s_refresh;               /* fetch as soon as possible */
static bool s_fahrenheit;
static bool s_auto = true;
static wx_place_t s_place;           /* manual place, or the last automatic one */
static bool s_located;               /* s_place is valid */

static char s_query[64];
static wx_search_t s_search;
static wx_place_t s_found[WX_SEARCH_MAX];
static int s_found_count;

static void lock(void)   { xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_lock); }

/* ---------- settings ---------- */

static void load_settings(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return;    /* first boot: defaults */
    uint8_t u8;
    int32_t lat, lon;
    size_t len = sizeof(s_place.name);
    if (nvs_get_u8(h, "fahr", &u8) == ESP_OK) s_fahrenheit = u8;
    if (nvs_get_u8(h, "auto", &u8) == ESP_OK && u8 == 0 &&
        nvs_get_str(h, "name", s_place.name, &len) == ESP_OK &&
        nvs_get_i32(h, "lat", &lat) == ESP_OK && nvs_get_i32(h, "lon", &lon) == ESP_OK) {
        s_place.lat = lat / 10000.0f;
        s_place.lon = lon / 10000.0f;
        s_auto = false;
        s_located = true;
    }
    nvs_close(h);
}

static void save_settings(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "fahr", s_fahrenheit);
    nvs_set_u8(h, "auto", s_auto);
    if (!s_auto) {
        nvs_set_str(h, "name", s_place.name);
        nvs_set_i32(h, "lat", (int32_t)(s_place.lat * 10000));
        nvs_set_i32(h, "lon", (int32_t)(s_place.lon * 10000));
    }
    nvs_commit(h);
    nvs_close(h);
}

bool weather_fahrenheit(void)    { lock(); bool v = s_fahrenheit; unlock(); return v; }
bool weather_place_is_auto(void) { lock(); bool v = s_auto; unlock(); return v; }

void weather_place_name(char *out, size_t size)
{
    lock();
    strlcpy(out, (s_auto && !s_located) ? "" : s_place.name, size);
    unlock();
}

void weather_set_fahrenheit(bool on)
{
    lock();
    bool changed = s_fahrenheit != on;
    s_fahrenheit = on;
    if (changed) { save_settings(); s_refresh = true; }
    unlock();
    if (changed) xTaskNotifyGive(s_task);
}

void weather_set_place(const wx_place_t *place)
{
    lock();
    s_auto = place == NULL;
    s_located = !s_auto;                 /* automatic: locate again on the next fetch */
    if (place) s_place = *place;
    save_settings();
    s_refresh = true;
    unlock();
    xTaskNotifyGive(s_task);
}

/* ---------- public state ---------- */

uint32_t weather_version(void) { lock(); uint32_t v = s_version; unlock(); return v; }

void weather_get(wx_forecast_t *out)
{
    lock();
    *out = s_fc;
    out->age_s = s_updated_us ? (uint32_t)((esp_timer_get_time() - s_updated_us) / 1000000) : 0;
    unlock();
}

void weather_refresh(void)
{
    lock();
    s_refresh = true;
    unlock();
    xTaskNotifyGive(s_task);
}

void weather_search(const char *query)
{
    lock();
    strlcpy(s_query, query, sizeof(s_query));
    s_search = WX_SEARCH_BUSY;
    unlock();
    xTaskNotifyGive(s_task);
}

wx_search_t weather_search_state(void) { lock(); wx_search_t v = s_search; unlock(); return v; }

int weather_search_results(wx_place_t *out, int max)
{
    lock();
    int n = s_found_count < max ? s_found_count : max;
    memcpy(out, s_found, n * sizeof(wx_place_t));
    s_search = WX_SEARCH_IDLE;
    unlock();
    return n;
}

/* ---------- HTTP ---------- */

/* GET `url`; returns the body as a malloc'd string, or NULL on any failure. */
static char *http_get(const char *url)
{
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 10000,
        .crt_bundle_attach = esp_crt_bundle_attach,   /* only used for https:// */
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return NULL;

    char *body = NULL;
    int len = 0;
    if (esp_http_client_open(client, 0) == ESP_OK) {
        esp_http_client_fetch_headers(client);
        int status = esp_http_client_get_status_code(client);
        if (status == 200 && (body = malloc(BODY_MAX + 1)) != NULL) {
            int got;
            while (len < BODY_MAX && (got = esp_http_client_read(client, body + len, BODY_MAX - len)) > 0) {
                len += got;
            }
            body[len] = '\0';
        } else {
            ESP_LOGW(TAG, "HTTP status %d", status);
        }
    } else {
        ESP_LOGW(TAG, "could not reach the server");
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (body && len == 0) { free(body); body = NULL; }
    return body;
}

/* Percent-encode `in` for use in a URL query. */
static void url_encode(const char *in, char *out, size_t size)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (; *in && o + 4 < size; in++) {
        unsigned char c = (unsigned char)*in;
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '.') {
            out[o++] = (char)c;
        } else {
            out[o++] = '%';
            out[o++] = hex[c >> 4];
            out[o++] = hex[c & 15];
        }
    }
    out[o] = '\0';
}

/* ---------- work ---------- */

static void set_state(wx_state_t st)
{
    lock();
    if (s_fc.state != st) { s_fc.state = st; s_version++; }
    unlock();
}

static bool fetch_forecast(void)
{
    lock();
    bool need_location = s_auto && !s_located;
    unlock();

    if (need_location) {
        char *body = http_get("http://ip-api.com/json/?fields=status,lat,lon,city");
        wx_place_t here;
        bool ok = body && wx_parse_ip_location(body, &here);
        free(body);
        if (!ok) { ESP_LOGW(TAG, "could not determine the location"); return false; }
        lock();
        if (s_auto) { s_place = here; s_located = true; }   /* unless the user picked a city meanwhile */
        unlock();
    }

    lock();
    wx_place_t place = s_place;
    bool fahrenheit = s_fahrenheit;
    unlock();

    char url[448];
    snprintf(url, sizeof(url),
             "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
             "&current=temperature_2m,relative_humidity_2m,weather_code,wind_speed_10m,is_day"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min,relative_humidity_2m_mean,wind_speed_10m_max"
             "&timezone=auto&forecast_days=%d%s",
             place.lat, place.lon, WX_DAYS,
             fahrenheit ? "&temperature_unit=fahrenheit&wind_speed_unit=mph" : "");
    char *body = http_get(url);
    wx_day_t days[WX_DAYS];
    wx_now_t current;
    int count = 0;
    bool ok = body && wx_parse_forecast(body, days, &count, &current);
    free(body);
    if (!ok) { ESP_LOGW(TAG, "forecast request failed"); return false; }

    lock();
    memcpy(s_fc.days, days, sizeof(days));
    s_fc.count = count;
    s_fc.now = current;
    s_fc.fahrenheit = fahrenheit;
    s_fc.state = WX_READY;
    strlcpy(s_fc.place, place.name, sizeof(s_fc.place));
    char *comma = strchr(s_fc.place, ',');          /* "Berlin, Germany" -> "Berlin" */
    if (comma) *comma = '\0';
    s_updated_us = esp_timer_get_time();
    s_version++;
    unlock();
    ESP_LOGI(TAG, "forecast updated: %d days", count);
    return true;
}

static void run_search(void)
{
    char query[64], enc[200], url[320];
    lock();
    strlcpy(query, s_query, sizeof(query));
    unlock();
    url_encode(query, enc, sizeof(enc));
    snprintf(url, sizeof(url),
             "https://geocoding-api.open-meteo.com/v1/search?name=%s&count=%d&language=en&format=json",
             enc, WX_SEARCH_MAX);
    char *body = net_connected() ? http_get(url) : NULL;
    wx_place_t found[WX_SEARCH_MAX];
    int n = body ? wx_parse_places(body, found, WX_SEARCH_MAX) : 0;

    lock();
    memcpy(s_found, found, n * sizeof(wx_place_t));
    s_found_count = n;
    s_search = body ? WX_SEARCH_DONE : WX_SEARCH_FAILED;
    unlock();
    free(body);
}

static void weather_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2000));   /* woken early by the setters */

        if (weather_search_state() == WX_SEARCH_BUSY) run_search();

        lock();
        int64_t now = esp_timer_get_time();
        bool have = s_updated_us != 0;
        bool due = s_refresh
                   || (!have && (s_attempt_us == 0 || now - s_attempt_us > RETRY_S * 1000000LL))
                   || (have && now - s_updated_us > REFRESH_S * 1000000LL
                            && now - s_attempt_us > RETRY_S * 1000000LL);
        unlock();

        if (!net_connected()) {
            if (!have) set_state(WX_WAIT_WIFI);
            continue;                                   /* a pending refresh waits for Wi-Fi */
        }
        if (!due) continue;

        lock();
        s_refresh = false;
        s_attempt_us = now;
        unlock();
        if (!have) set_state(WX_LOADING);
        if (!fetch_forecast() && !have) set_state(WX_ERROR);
    }
}

void weather_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_fc.state = WX_WAIT_WIFI;
    load_settings();
    /* TLS handshakes need a generous stack */
    xTaskCreate(weather_task, "weather", 10240, NULL, 4, &s_task);
}
