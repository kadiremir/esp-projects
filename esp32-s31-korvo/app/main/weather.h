/* Live weather: a background task fetches a 7-day forecast from Open-Meteo once
 * Wi-Fi is up, along with the current conditions, and refreshes both every 5
 * minutes. The UI polls weather_version()
 * from an LVGL timer and copies the forecast with weather_get() when it changes. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { WX_SUNNY, WX_PARTLY, WX_CLOUDY, WX_FOG, WX_RAIN, WX_SNOW, WX_STORM } wx_kind_t;

typedef struct {
    char day[10];          /* "Friday" */
    const char *label;     /* "Showers" */
    wx_kind_t kind;
    int16_t lo, hi;        /* in the unit the forecast was fetched in */
    uint8_t humidity;      /* % */
    uint16_t wind;         /* km/h, or mph with Fahrenheit */
} wx_day_t;

/* Conditions right now (Open-Meteo recomputes them every 15 minutes). */
typedef struct {
    bool valid;
    int16_t temp;
    const char *label;     /* "Clear" */
    wx_kind_t kind;
    bool night;            /* draw the moon instead of the sun */
    uint8_t humidity;      /* % */
    uint16_t wind;
} wx_now_t;

typedef enum {
    WX_WAIT_WIFI,          /* not connected and nothing fetched yet */
    WX_LOADING,
    WX_READY,
    WX_ERROR,              /* the last attempts failed and there is no forecast to show */
} wx_state_t;

#define WX_DAYS 7

typedef struct {
    wx_state_t state;
    int count;
    wx_day_t days[WX_DAYS];        /* days[0] is today */
    wx_now_t now;
    char place[48];        /* town the forecast is for, "" until known */
    bool fahrenheit;
    uint32_t age_s;        /* seconds since the last successful update */
} wx_forecast_t;

typedef struct {
    char name[48];         /* ASCII only: the UI font has no accented letters */
    float lat, lon;
} wx_place_t;

void weather_init(void);
uint32_t weather_version(void);            /* changes whenever weather_get() would differ */
void weather_get(wx_forecast_t *out);
void weather_refresh(void);                /* fetch now */

/* ---- settings (kept in NVS) ---- */
bool weather_fahrenheit(void);
void weather_set_fahrenheit(bool on);
bool weather_place_is_auto(void);          /* located from the public IP address */
void weather_set_place(const wx_place_t *place);   /* NULL: automatic */
void weather_place_name(char *out, size_t size);   /* "" while an automatic location is unknown */

/* ---- city search for the location setting ---- */
typedef enum { WX_SEARCH_IDLE, WX_SEARCH_BUSY, WX_SEARCH_DONE, WX_SEARCH_FAILED } wx_search_t;
#define WX_SEARCH_MAX 5
void weather_search(const char *query);    /* asynchronous */
wx_search_t weather_search_state(void);
int  weather_search_results(wx_place_t *out, int max);   /* also resets the state to IDLE */

/* ---- parsers (weather_parse.c, no ESP-IDF dependencies) ---- */
bool wx_parse_forecast(const char *json, wx_day_t *days, int *count, wx_now_t *now);
bool wx_parse_ip_location(const char *json, wx_place_t *out);
int  wx_parse_places(const char *json, wx_place_t *out, int max);
void wx_ascii_fold(char *utf8);            /* in place: "São Paulo" -> "Sao Paulo" */
