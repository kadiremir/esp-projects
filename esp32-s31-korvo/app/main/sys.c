/* Device facts for the Settings pages (see sys.h). */
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "bsp/esp-bsp.h"
#include "sys.h"

static const char *TAG = "sys";
static bool s_sd_mounted;

static char s_name[SYS_NAME_MAX + 1];
static bool s_name_loaded;

const char *sys_user_name(void)
{
    if (!s_name_loaded) {
        s_name_loaded = true;
        nvs_handle_t h;
        size_t len = sizeof(s_name);
        if (nvs_open("user", NVS_READONLY, &h) == ESP_OK) {
            if (nvs_get_str(h, "name", s_name, &len) != ESP_OK) s_name[0] = '\0';
            nvs_close(h);
        }
    }
    return s_name;
}

void sys_set_user_name(const char *name)
{
    strlcpy(s_name, name, sizeof(s_name));
    s_name_loaded = true;
    nvs_handle_t h;
    if (nvs_open("user", NVS_READWRITE, &h) != ESP_OK) return;
    if (s_name[0]) nvs_set_str(h, "name", s_name);
    else           nvs_erase_key(h, "name");
    nvs_commit(h);
    nvs_close(h);
}

static int s_brightness;                 /* 0 = not loaded yet */

int sys_brightness(void)
{
    if (!s_brightness) {
        s_brightness = 100;
        nvs_handle_t h;
        uint8_t v;
        if (nvs_open("user", NVS_READONLY, &h) == ESP_OK) {
            if (nvs_get_u8(h, "bright", &v) == ESP_OK && v >= SYS_BRIGHTNESS_MIN && v <= 100) s_brightness = v;
            nvs_close(h);
        }
    }
    return s_brightness;
}

void sys_set_brightness(int percent)
{
    if (percent < SYS_BRIGHTNESS_MIN) percent = SYS_BRIGHTNESS_MIN;
    if (percent > 100) percent = 100;
    s_brightness = percent;
    nvs_handle_t h;
    if (nvs_open("user", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "bright", (uint8_t)percent);
    nvs_commit(h);
    nvs_close(h);
}

bool sys_sd_refresh(void)
{
    if (s_sd_mounted) {
        DIR *d = opendir(BSP_SD_MOUNT_POINT);
        if (d) { closedir(d); return true; }
        bsp_sdcard_unmount();
        s_sd_mounted = false;
    }
    s_sd_mounted = (bsp_sdcard_mount() == ESP_OK);
    ESP_LOGI(TAG, "SD card %s", s_sd_mounted ? "mounted" : "not found");
    return s_sd_mounted;
}

/* Files in `dir` whose name ends in `ext` (".gif"), ignoring case and hidden files. */
static int count_files(const char *dir, const char *ext)
{
    size_t ext_len = strlen(ext);
    DIR *d = opendir(dir);
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        size_t len = strlen(e->d_name);
        if (len > ext_len && e->d_name[0] != '.' && strcasecmp(e->d_name + len - ext_len, ext) == 0) n++;
    }
    closedir(d);
    return n;
}

void sys_storage(sys_storage_t *out)
{
    memset(out, 0, sizeof(*out));
    out->sd_present = sys_sd_refresh();
    if (out->sd_present) {
        esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &out->sd_total, &out->sd_free);
        out->gifs = count_files(BSP_SD_MOUNT_POINT "/gifs", ".gif");
        out->photos = count_files(BSP_SD_MOUNT_POINT "/photos", ".jpg")
                      + count_files(BSP_SD_MOUNT_POINT "/photos", ".jpeg");
    }
}

void sys_about(sys_about_t *out)
{
    memset(out, 0, sizeof(*out));

    esp_chip_info_t chip;
    esp_chip_info(&chip);
    snprintf(out->chip, sizeof(out->chip), "%s, %d cores, rev %d.%d", CONFIG_IDF_TARGET,
             chip.cores, chip.revision / 100, chip.revision % 100);

    const esp_app_desc_t *app = esp_app_get_description();
    snprintf(out->firmware, sizeof(out->firmware), "%.20s (%s)", app->version, app->date);
    out->idf = esp_get_idf_version();

    uint8_t mac[6] = { 0 };
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(out->mac, sizeof(out->mac), "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    out->heap_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    out->psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    out->psram_total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
    out->uptime_s = (uint32_t)(esp_timer_get_time() / 1000000);
}

void sys_restart(void) { esp_restart(); }

void sys_reset_settings(void)
{
    ESP_LOGW(TAG, "erasing saved settings");
    nvs_flash_deinit();
    nvs_flash_erase();
    esp_restart();
}
