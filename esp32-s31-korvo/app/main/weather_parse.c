/* JSON parsing for the weather task. Kept free of ESP-IDF calls so it can be
 * compiled and tested on a PC against real API responses. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "cJSON.h"
#include "weather.h"

/* WMO weather interpretation code -> icon and label (same table as the C6 display). */
static void classify(int code, bool night, wx_kind_t *kind, const char **label)
{
    if (code <= 1)                                   { *kind = WX_SUNNY;  *label = night ? "Clear" : "Sunny"; }
    else if (code == 2)                              { *kind = WX_PARTLY; *label = "Partly cloudy"; }
    else if (code == 3)                              { *kind = WX_CLOUDY; *label = "Cloudy"; }
    else if (code == 45 || code == 48)               { *kind = WX_FOG;    *label = "Foggy"; }
    else if (code >= 51 && code <= 57)               { *kind = WX_RAIN;   *label = "Drizzle"; }
    else if (code >= 61 && code <= 67)               { *kind = WX_RAIN;   *label = "Rain"; }
    else if (code >= 80 && code <= 82)               { *kind = WX_RAIN;   *label = "Showers"; }
    else if ((code >= 71 && code <= 77) || code == 85 || code == 86)
                                                     { *kind = WX_SNOW;   *label = "Snow"; }
    else if (code >= 95)                             { *kind = WX_STORM;  *label = "Storm"; }
    else                                             { *kind = WX_CLOUDY; *label = "Cloudy"; }
}

/* Day of the week for a Gregorian date, 0 = Sunday (Sakamoto's method). */
static int weekday(int y, int m, int d)
{
    static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3) y--;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

/* arr[i] as a number; 0 if the array is missing/short or the entry is null. */
static double num(const cJSON *arr, int i)
{
    const cJSON *v = cJSON_GetArrayItem(arr, i);
    return cJSON_IsNumber(v) ? v->valuedouble : 0;
}

bool wx_parse_forecast(const char *json, wx_day_t *days, int *count, wx_now_t *now)
{
    static const char *NAMES[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
    cJSON *root = cJSON_Parse(json);
    const cJSON *daily = cJSON_GetObjectItem(root, "daily");
    const cJSON *time = cJSON_GetObjectItem(daily, "time");
    const cJSON *code = cJSON_GetObjectItem(daily, "weather_code");
    const cJSON *tmax = cJSON_GetObjectItem(daily, "temperature_2m_max");
    const cJSON *tmin = cJSON_GetObjectItem(daily, "temperature_2m_min");
    const cJSON *hum  = cJSON_GetObjectItem(daily, "relative_humidity_2m_mean");
    const cJSON *wind = cJSON_GetObjectItem(daily, "wind_speed_10m_max");

    int n = 0;
    if (cJSON_IsArray(time) && cJSON_IsArray(code) && cJSON_IsArray(tmax) && cJSON_IsArray(tmin)) {
        n = cJSON_GetArraySize(time);
        if (n > WX_DAYS) n = WX_DAYS;
        if (n > cJSON_GetArraySize(code)) n = cJSON_GetArraySize(code);
        if (n > cJSON_GetArraySize(tmax)) n = cJSON_GetArraySize(tmax);
        if (n > cJSON_GetArraySize(tmin)) n = cJSON_GetArraySize(tmin);
    }
    for (int i = 0; i < n; i++) {
        wx_day_t *d = &days[i];
        int y = 0, m = 0, dd = 0;
        const char *date = cJSON_GetStringValue(cJSON_GetArrayItem(time, i));
        if (!date || sscanf(date, "%d-%d-%d", &y, &m, &dd) != 3 || m < 1 || m > 12) { n = i; break; }
        strlcpy(d->day, NAMES[weekday(y, m, dd)], sizeof(d->day));
        classify((int)num(code, i), false, &d->kind, &d->label);
        d->hi = (int16_t)lround(num(tmax, i));
        d->lo = (int16_t)lround(num(tmin, i));
        d->humidity = (uint8_t)lround(num(hum, i));
        d->wind = (uint16_t)lround(num(wind, i));
    }

    /* "current": optional, the forecast is still usable without it */
    const cJSON *cur = cJSON_GetObjectItem(root, "current");
    const cJSON *ctemp = cJSON_GetObjectItem(cur, "temperature_2m");
    const cJSON *ccode = cJSON_GetObjectItem(cur, "weather_code");
    memset(now, 0, sizeof(*now));
    if (cJSON_IsNumber(ctemp) && cJSON_IsNumber(ccode)) {
        const cJSON *is_day = cJSON_GetObjectItem(cur, "is_day");
        const cJSON *chum = cJSON_GetObjectItem(cur, "relative_humidity_2m");
        const cJSON *cwind = cJSON_GetObjectItem(cur, "wind_speed_10m");
        now->valid = true;
        now->night = cJSON_IsNumber(is_day) && is_day->valueint == 0;
        now->temp = (int16_t)lround(ctemp->valuedouble);
        classify(ccode->valueint, now->night, &now->kind, &now->label);
        now->humidity = cJSON_IsNumber(chum) ? (uint8_t)lround(chum->valuedouble) : 0;
        now->wind = cJSON_IsNumber(cwind) ? (uint16_t)lround(cwind->valuedouble) : 0;
    }

    cJSON_Delete(root);
    *count = n;
    return n > 0;
}

bool wx_parse_ip_location(const char *json, wx_place_t *out)
{
    cJSON *root = cJSON_Parse(json);
    const char *status = cJSON_GetStringValue(cJSON_GetObjectItem(root, "status"));
    const cJSON *lat = cJSON_GetObjectItem(root, "lat"), *lon = cJSON_GetObjectItem(root, "lon");
    bool ok = status && strcmp(status, "success") == 0 && cJSON_IsNumber(lat) && cJSON_IsNumber(lon);
    if (ok) {
        const char *city = cJSON_GetStringValue(cJSON_GetObjectItem(root, "city"));
        strlcpy(out->name, city ? city : "", sizeof(out->name));
        wx_ascii_fold(out->name);
        out->lat = (float)lat->valuedouble;
        out->lon = (float)lon->valuedouble;
    }
    cJSON_Delete(root);
    return ok;
}

int wx_parse_places(const char *json, wx_place_t *out, int max)
{
    cJSON *root = cJSON_Parse(json);
    const cJSON *results = cJSON_GetObjectItem(root, "results");   /* absent when nothing matched */
    int n = 0;
    const cJSON *r;
    cJSON_ArrayForEach(r, results) {
        if (n >= max) break;
        const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(r, "name"));
        const char *region = cJSON_GetStringValue(cJSON_GetObjectItem(r, "admin1"));
        const char *country = cJSON_GetStringValue(cJSON_GetObjectItem(r, "country"));
        const cJSON *lat = cJSON_GetObjectItem(r, "latitude"), *lon = cJSON_GetObjectItem(r, "longitude");
        if (!name || !cJSON_IsNumber(lat) || !cJSON_IsNumber(lon)) continue;

        char full[128];
        int len = snprintf(full, sizeof(full), "%s", name);
        if (region && strcmp(region, name) != 0 && len < (int)sizeof(full)) {
            len += snprintf(full + len, sizeof(full) - len, ", %s", region);
        }
        if (country && len < (int)sizeof(full)) snprintf(full + len, sizeof(full) - len, ", %s", country);
        wx_ascii_fold(full);                       /* fold first: it only ever shrinks the text */
        strlcpy(out[n].name, full, sizeof(out[n].name));
        out[n].lat = (float)lat->valuedouble;
        out[n].lon = (float)lon->valuedouble;
        n++;
    }
    cJSON_Delete(root);
    return n;
}

/* The UI font only has ASCII, so strip accents: Latin-1 and Latin Extended-A
 * letters map to their base letter, anything else outside ASCII becomes '?'. */
void wx_ascii_fold(char *s)
{
    static const char latin1[] =     /* U+00C0..U+00FF */
        "AAAAAAACEEEEIIII" "DNOOOOOxOUUUUYTs" "aaaaaaaceeeeiiii" "dnooooo/ouuuuyty";
    static const char latin_a[] =    /* U+0100..U+017F */
        "AaAaAaCcCcCcCcDd" "DdEeEeEeEeEeGgGg" "GgGgHhHhIiIiIiIi" "IiIiJjKkkLlLlLlL"
        "lLlNnNnNnnNnOoOo" "OoOoRrRrRrSsSsSs" "SsTtTtTtUuUuUuUu" "UuUuWwYyYZzZzZzs";
    const unsigned char *in = (const unsigned char *)s;
    char *out = s;
    while (*in) {
        unsigned c = *in++;
        if (c < 0x80) { *out++ = (char)c; continue; }
        int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        unsigned cp = c & (0x3F >> extra);
        while (extra-- > 0 && (*in & 0xC0) == 0x80) cp = (cp << 6) | (*in++ & 0x3F);
        if (cp >= 0xC0 && cp <= 0xFF)        *out++ = latin1[cp - 0xC0];
        else if (cp >= 0x100 && cp <= 0x17F) *out++ = latin_a[cp - 0x100];
        else if (cp >= 0x300 && cp <= 0x36F) { /* combining accent: drop */ }
        else                                 *out++ = '?';
    }
    *out = '\0';
}
