/* Photo frame back end: the photos folder on the SD card, a background loader,
 * and the slideshow interval setting. The UI polls photo_take() from an LVGL timer. */
#pragma once
#include <stdbool.h>
#include "photo_decode.h"

#define PHOTO_FOLDER "photos"            /* on the SD card: /sdcard/photos */

/* ---- setting (kept in NVS) ---- */
int  photo_interval_min(void);           /* 3, 10, 30 or 60; 3 by default */
void photo_set_interval_min(int minutes);

/* ---- folder ---- */
int  photo_scan(void);                   /* rereads the folder (creating it if missing).
                                            Number of photos, or -1 if there is no SD card */
const char *photo_name(int i);

/* ---- loading ---- */
void photo_request(int i);               /* decode photo i in the background; a newer request
                                            replaces one that has not started yet */
typedef enum { PHOTO_NONE, PHOTO_READY, PHOTO_FAILED } photo_result_t;
/* Collects a finished request. READY: *photo is yours, release it with photo_free(). */
photo_result_t photo_take(int *index, photo_t **photo);
