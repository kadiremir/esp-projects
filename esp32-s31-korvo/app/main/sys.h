/* Device facts for the Settings pages, plus the shared SD-card mount. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool sd_present;
    uint64_t sd_total, sd_free;          /* bytes */
    int gifs;                            /* in the card's "gifs" folder */
    int photos;                          /* in the card's "photos" folder */
} sys_storage_t;

typedef struct {
    char chip[32];                       /* "ESP32-S31, 2 cores, rev 0.1" */
    char firmware[48];                   /* version + build date */
    const char *idf;                     /* ESP-IDF version */
    char mac[18];                        /* Wi-Fi station MAC */
    uint32_t heap_free;                  /* internal RAM, bytes */
    uint32_t psram_free, psram_total;
    uint32_t uptime_s;
} sys_about_t;

/* The card slot has no detect pin: (re)tries the mount, and unmounts a card that
 * was pulled. Returns true if a card is mounted at BSP_SD_MOUNT_POINT. */
bool sys_sd_refresh(void);

/* The owner's name shown on the home screen (kept in NVS). "" if not set. */
#define SYS_NAME_MAX 20
const char *sys_user_name(void);
void sys_set_user_name(const char *name);    /* "" clears it */

/* Screen brightness in percent, 20..100 (kept in NVS; 100 by default). */
#define SYS_BRIGHTNESS_MIN 20
int  sys_brightness(void);
void sys_set_brightness(int percent);

void sys_storage(sys_storage_t *out);    /* calls sys_sd_refresh() */
void sys_about(sys_about_t *out);
void sys_restart(void);
void sys_reset_settings(void);           /* erases saved Wi-Fi + preferences, then restarts */
