/* Photo frame back end (see photo_store.h). */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "bsp/esp-bsp.h"
#include "photo_store.h"
#include "sys.h"

#define PHOTO_DIR       BSP_SD_MOUNT_POINT "/" PHOTO_FOLDER
#define MAX_PHOTOS      1000
#define NAME_LEN        64
#define MAX_FILE_SIZE   (10 * 1024 * 1024)
#define SCREEN_W        800
#define SCREEN_H        480

static const char *TAG = "photos";

static char (*s_names)[NAME_LEN];        /* sorted file names, allocated on first scan */
static int s_count;

static SemaphoreHandle_t s_lock;         /* guards the request and the result */
static TaskHandle_t s_task;
static char s_req_path[sizeof(PHOTO_DIR) + 1 + NAME_LEN];
static int s_req_index = -1;             /* -1: nothing waiting */
static int s_res_index = -1;             /* -1: nothing finished */
static photo_t *s_res_photo;

/* ---------- setting ---------- */

static int s_interval;                   /* 0 = not loaded yet */

static bool valid_interval(int m) { return m == 3 || m == 10 || m == 30 || m == 60; }

int photo_interval_min(void)
{
    if (!s_interval) {
        s_interval = 3;
        nvs_handle_t h;
        uint8_t v;
        if (nvs_open("photos", NVS_READONLY, &h) == ESP_OK) {
            if (nvs_get_u8(h, "interval", &v) == ESP_OK && valid_interval(v)) s_interval = v;
            nvs_close(h);
        }
    }
    return s_interval;
}

void photo_set_interval_min(int minutes)
{
    if (!valid_interval(minutes)) return;
    s_interval = minutes;
    nvs_handle_t h;
    if (nvs_open("photos", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "interval", (uint8_t)minutes);
        nvs_commit(h);
        nvs_close(h);
    }
}

/* ---------- folder ---------- */

static bool is_jpeg(const char *name)
{
    size_t n = strlen(name);
    if (name[0] == '.') return false;                /* hidden files, macOS "._" companions */
    return (n > 4 && strcasecmp(name + n - 4, ".jpg") == 0) || (n > 5 && strcasecmp(name + n - 5, ".jpeg") == 0);
}

static int by_name(const void *a, const void *b) { return strcasecmp(a, b); }

int photo_scan(void)
{
    s_count = 0;
    if (!sys_sd_refresh()) return -1;
    if (!s_names && !(s_names = malloc(MAX_PHOTOS * NAME_LEN))) return 0;

    mkdir(PHOTO_DIR, 0775);                          /* so the folder is there to drop photos into */
    DIR *d = opendir(PHOTO_DIR);
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && s_count < MAX_PHOTOS) {
        if (!is_jpeg(e->d_name) || strlen(e->d_name) >= NAME_LEN) continue;
        strcpy(s_names[s_count++], e->d_name);
    }
    closedir(d);
    qsort(s_names, s_count, NAME_LEN, by_name);
    ESP_LOGI(TAG, "%d photos in %s", s_count, PHOTO_DIR);
    return s_count;
}

const char *photo_name(int i) { return i >= 0 && i < s_count ? s_names[i] : ""; }

/* ---------- loader ---------- */

static photo_t *load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *jpeg = size > 0 && size <= MAX_FILE_SIZE ? malloc(size) : NULL;    /* PSRAM */
    bool ok = jpeg && fread(jpeg, 1, size, f) == (size_t)size;
    fclose(f);
    photo_t *p = ok ? photo_decode(jpeg, size, SCREEN_W, SCREEN_H) : NULL;
    free(jpeg);
    return p;
}

static void loader_task(void *arg)
{
    (void)arg;
    char path[sizeof(s_req_path)];
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        for (;;) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            int index = s_req_index;
            s_req_index = -1;
            strcpy(path, s_req_path);
            xSemaphoreGive(s_lock);
            if (index < 0) break;

            int64_t t0 = esp_timer_get_time();
            photo_t *p = load(path);
            int ms = (int)((esp_timer_get_time() - t0) / 1000);
            if (p) ESP_LOGI(TAG, "photo %d ready: %dx%d in %d ms", index, p->w, p->h, ms);
            else   ESP_LOGW(TAG, "photo %d could not be shown (not a baseline JPEG, too big, or unreadable)", index);

            xSemaphoreTake(s_lock, portMAX_DELAY);
            photo_free(s_res_photo);                 /* a result nobody collected */
            s_res_photo = p;
            s_res_index = index;
            xSemaphoreGive(s_lock);
        }
    }
}

void photo_request(int i)
{
    if (i < 0 || i >= s_count) return;
    if (!s_task) {
        s_lock = xSemaphoreCreateMutex();
        /* below the LVGL task (4), so decoding never makes the screen stutter */
        xTaskCreate(loader_task, "photos", 8192, NULL, 3, &s_task);
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(s_req_path, sizeof(s_req_path), "%s/%s", PHOTO_DIR, s_names[i]);
    s_req_index = i;
    xSemaphoreGive(s_lock);
    xTaskNotifyGive(s_task);
}

photo_result_t photo_take(int *index, photo_t **photo)
{
    if (!s_task) return PHOTO_NONE;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int i = s_res_index;
    photo_t *p = s_res_photo;
    s_res_index = -1;
    s_res_photo = NULL;
    xSemaphoreGive(s_lock);
    if (i < 0) return PHOTO_NONE;
    *index = i;
    *photo = p;
    return p ? PHOTO_READY : PHOTO_FAILED;
}
