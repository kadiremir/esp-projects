/* File drop: a small web page on the local network for sending photos and GIFs
 * to the SD card (and listing or deleting what is there) from a phone or computer.
 *
 * Switched on and off from Settings > File drop; it is never on by itself.
 * While it runs, open http://<the device's address> in a browser on the same Wi-Fi.
 *
 * The page is main/filedrop.html. What it talks to:
 *   GET  /                               the page
 *   GET  /api/list                       free space and the files in both folders (JSON)
 *   POST /api/upload?dir=photos&name=X   request body = the file itself
 *   POST /api/delete?dir=photos&id=X
 *   GET  /file?dir=photos&id=X           one file, to look at or download
 * dir is "photos" or "gifs". */
#pragma once
#include <stdbool.h>

typedef struct {
    bool running;
    bool busy;               /* a file is arriving right now */
    int  received;           /* files saved since it was switched on */
    char last[40];           /* name of the newest one, "" if none */
} filedrop_status_t;

bool filedrop_start(void);   /* false: the web server could not start */
void filedrop_stop(void);    /* fine to call when it is not running */
void filedrop_get_status(filedrop_status_t *out);
