/* Wi-Fi station manager (see net.h).
 *
 * The network name and password are stored by the Wi-Fi driver itself in NVS
 * (its default WIFI_STORAGE_FLASH), so there is nothing to save here.
 * Reconnect policy: three quick attempts, then one every 15 s. */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "net.h"

#define QUICK_RETRIES   3
#define SLOW_RETRY_US   (15 * 1000 * 1000)

static const char *TAG = "net";

static SemaphoreHandle_t s_lock;          /* guards everything below */
static net_state_t s_state;
static char s_ssid[33];
static char s_ip[16];
static int  s_retries;
static bool s_scanning;
static bool s_hold;                       /* a scan paused the reconnect loop */
static net_ap_t s_aps[NET_MAX_APS];
static int  s_ap_count;
static esp_timer_handle_t s_retry_timer;

static void lock(void)   { xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_lock); }

static void retry_cb(void *arg)
{
    (void)arg;
    lock();
    bool go = s_ssid[0] && !s_hold && s_state != NET_CONNECTED;
    unlock();
    if (go) esp_wifi_connect();
}

static void on_scan_done(void)
{
    static wifi_ap_record_t recs[NET_MAX_APS];   /* too big for the event task's stack */
    uint16_t n = NET_MAX_APS;
    if (esp_wifi_scan_get_ap_records(&n, recs) != ESP_OK) n = 0;

    lock();
    s_ap_count = 0;
    for (int i = 0; i < n; i++) {                /* already sorted by signal */
        const char *ssid = (const char *)recs[i].ssid;
        if (!ssid[0]) continue;                  /* hidden network */
        bool seen = false;
        for (int k = 0; k < s_ap_count; k++) seen |= strcmp(s_aps[k].ssid, ssid) == 0;
        if (seen) continue;                      /* same name on another access point */
        net_ap_t *ap = &s_aps[s_ap_count++];
        strlcpy(ap->ssid, ssid, sizeof(ap->ssid));
        ap->rssi = recs[i].rssi;
        ap->secure = recs[i].authmode != WIFI_AUTH_OPEN;
    }
    s_scanning = false;
    bool resume = s_hold && s_ssid[0];
    s_hold = false;
    unlock();

    ESP_LOGI(TAG, "scan done: %d networks", s_ap_count);
    if (resume) esp_wifi_connect();
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (s_ssid[0]) esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *d = data;
        lock();
        s_ip[0] = '\0';
        /* ASSOC_LEAVE is our own esp_wifi_disconnect(): the caller decides what's next */
        bool retry = s_ssid[0] && !s_hold && d->reason != WIFI_REASON_ASSOC_LEAVE;
        bool quick = false;
        if (retry) {
            quick = ++s_retries <= QUICK_RETRIES;
            s_state = quick ? NET_CONNECTING : NET_FAILED;
        }
        unlock();
        if (retry) {
            ESP_LOGW(TAG, "disconnected (reason %d), retry %d", d->reason, s_retries);
            if (quick) {
                esp_wifi_connect();
            } else {
                esp_timer_stop(s_retry_timer);
                esp_timer_start_once(s_retry_timer, SLOW_RETRY_US);
            }
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        on_scan_done();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *ev = data;
        lock();
        esp_ip4addr_ntoa(&ev->ip_info.ip, s_ip, sizeof(s_ip));
        s_state = NET_CONNECTED;
        s_retries = 0;
        unlock();
        ESP_LOGI(TAG, "connected, ip %s", s_ip);
    }
}

void net_init(void)
{
    s_lock = xSemaphoreCreateMutex();

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));

    const esp_timer_create_args_t targs = { .callback = retry_cb, .name = "net_retry" };
    ESP_ERROR_CHECK(esp_timer_create(&targs, &s_retry_timer));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    wifi_config_t saved = { 0 };
    if (esp_wifi_get_config(WIFI_IF_STA, &saved) == ESP_OK && saved.sta.ssid[0]) {
        memcpy(s_ssid, saved.sta.ssid, 32);      /* s_ssid[32] stays '\0' */
        s_state = NET_CONNECTING;
        ESP_LOGI(TAG, "rejoining saved network");
    } else {
        ESP_LOGI(TAG, "no saved network");
    }
    ESP_ERROR_CHECK(esp_wifi_start());           /* -> STA_START -> connect */
}

void net_get_status(net_status_t *out)
{
    lock();
    out->state = s_state;
    strlcpy(out->ssid, s_ssid, sizeof(out->ssid));
    strlcpy(out->ip, s_ip, sizeof(out->ip));
    unlock();
    out->rssi = 0;
    wifi_ap_record_t ap;
    if (out->state == NET_CONNECTED && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) out->rssi = ap.rssi;
}

bool net_connected(void)
{
    lock();
    bool yes = s_state == NET_CONNECTED;
    unlock();
    return yes;
}

void net_scan(void)
{
    lock();
    if (s_scanning) { unlock(); return; }
    s_scanning = true;
    /* The driver cannot scan while it is trying to join, so pause the reconnect loop. */
    bool pause = s_ssid[0] && (s_state == NET_CONNECTING || s_state == NET_FAILED);
    s_hold = pause;
    unlock();

    if (pause) {
        esp_timer_stop(s_retry_timer);
        esp_wifi_disconnect();
    }
    if (esp_wifi_scan_start(NULL, false) != ESP_OK) {
        ESP_LOGW(TAG, "scan could not start");
        lock();
        s_scanning = false;
        s_hold = false;
        unlock();
        if (pause) esp_wifi_connect();
    }
}

bool net_scanning(void)
{
    lock();
    bool yes = s_scanning;
    unlock();
    return yes;
}

int net_scan_results(net_ap_t *out, int max)
{
    lock();
    int n = s_ap_count < max ? s_ap_count : max;
    memcpy(out, s_aps, n * sizeof(net_ap_t));
    unlock();
    return n;
}

void net_connect(const char *ssid, const char *password)
{
    wifi_config_t cfg = { 0 };
    strncpy((char *)cfg.sta.ssid, ssid, sizeof(cfg.sta.ssid));                 /* 32 bytes, no NUL needed */
    strncpy((char *)cfg.sta.password, password ? password : "", sizeof(cfg.sta.password));

    esp_timer_stop(s_retry_timer);
    esp_wifi_disconnect();                       /* its ASSOC_LEAVE event is ignored */
    esp_wifi_set_config(WIFI_IF_STA, &cfg);      /* also persists it */

    lock();
    strlcpy(s_ssid, ssid, sizeof(s_ssid));
    s_state = NET_CONNECTING;
    s_retries = 0;
    s_hold = false;
    unlock();
    ESP_LOGI(TAG, "joining a network chosen in Settings");
    esp_wifi_connect();
}

void net_forget(void)
{
    wifi_config_t cfg = { 0 };
    esp_timer_stop(s_retry_timer);
    lock();
    s_ssid[0] = '\0';
    s_ip[0] = '\0';
    s_state = NET_OFF;
    s_hold = false;
    unlock();
    esp_wifi_disconnect();
    esp_wifi_set_config(WIFI_IF_STA, &cfg);
    ESP_LOGI(TAG, "network forgotten");
}
