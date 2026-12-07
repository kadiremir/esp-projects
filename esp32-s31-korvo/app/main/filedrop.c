/* File drop web server (see filedrop.h).
 *
 * All handlers run one after another on the web server's own task, so the
 * static buffers below are safe. The UI only reads the status through
 * filedrop_get_status(). The SD card is mounted by the UI (sys_sd_refresh())
 * before this is started; here a missing card just shows up as failed file calls. */
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "esp_wifi.h"
#include "bsp/esp-bsp.h"
#include "filedrop.h"

#define CHUNK        (16 * 1024)             /* upload / download buffer */
#define NAME_MAX_LEN 60                      /* saved names; the photo frame reads up to 63 */
#define TMP_NAME     ".upload.tmp"           /* an upload is written here, then renamed */
#define MAX_STALLS   8                       /* x recv_wait_timeout seconds without data */

typedef struct {
    const char *name;                        /* "photos": URL value and folder on the card */
    const char *ext[2];                      /* accepted endings */
    const char *magic;                       /* first bytes of a valid file */
    size_t magic_len;
    const char *mime;
    size_t max_size;
} folder_t;

static const folder_t FOLDERS[] = {
    { "photos", { ".jpg", ".jpeg" }, "\xFF\xD8\xFF", 3, "image/jpeg", 10 * 1024 * 1024 },  /* photo_store's limit */
    { "gifs",   { ".gif", NULL },    "GIF8",         4, "image/gif",   8 * 1024 * 1024 },  /* played from PSRAM */
};
#define FOLDER_COUNT (sizeof(FOLDERS) / sizeof(FOLDERS[0]))

static const char *TAG = "filedrop";
static const char WRONG_KIND[] = "That is not the right kind of file";

extern const char page_start[] asm("_binary_filedrop_html_start");
extern const char page_end[]   asm("_binary_filedrop_html_end");
extern const char heic_start[] asm("_binary_heic_to_js_gz_start");   /* HEIC decoder, gzipped */
extern const char heic_end[]   asm("_binary_heic_to_js_gz_end");

static httpd_handle_t s_server;
static volatile bool s_stopping;             /* tells a running upload to give up */
static wifi_ps_type_t s_saved_ps;
static SemaphoreHandle_t s_lock;             /* guards s_status */
static filedrop_status_t s_status;
static char *s_buf;                          /* CHUNK bytes, while the server runs */

/* ---------- helpers ---------- */

static esp_err_t fail(httpd_req_t *req, const char *status, const char *msg)
{
    ESP_LOGW(TAG, "%s: %s", status, msg);
    httpd_resp_send_custom_err(req, status, msg);
    return ESP_FAIL;                         /* also closes the connection: the body may be unread */
}

static bool has_ext(const folder_t *f, const char *name)
{
    size_t n = strlen(name);
    for (int i = 0; i < 2 && f->ext[i]; i++) {
        size_t e = strlen(f->ext[i]);
        if (n > e && strcasecmp(name + n - e, f->ext[i]) == 0) return true;
    }
    return false;
}

static int hex(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c |= 0x20;
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* "%20" -> ' ' and so on, in place. */
static void url_decode(char *s)
{
    char *out = s;
    for (; *s; s++) {
        if (*s == '%' && hex(s[1]) >= 0 && hex(s[2]) >= 0) {
            *out++ = (char)(hex(s[1]) * 16 + hex(s[2]));
            s += 2;
        } else {
            *out++ = *s;
        }
    }
    *out = '\0';
}

/* The reverse, for names in the JSON list: only letters, digits and "._-" stay as
 * they are, so the result never needs JSON escaping. `out` holds 3x the name + 1. */
static void url_encode(const char *s, char *out)
{
    static const char HEX[] = "0123456789ABCDEF";
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        bool plain = (c >= '0' && c <= '9') || ((c | 0x20) >= 'a' && (c | 0x20) <= 'z') || c == '.' || c == '_' || c == '-';
        if (plain) { *out++ = (char)c; }
        else       { *out++ = '%'; *out++ = HEX[c >> 4]; *out++ = HEX[c & 15]; }
    }
    *out = '\0';
}

/* Reads ?dir= and one more value (already URL-decoded) from the request. */
static const folder_t *query(httpd_req_t *req, const char *key, char *val, size_t val_size)
{
    static char q[CONFIG_HTTPD_MAX_URI_LEN + 1];
    char dir[12];
    val[0] = '\0';
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) != ESP_OK) return NULL;
    if (httpd_query_key_value(q, "dir", dir, sizeof(dir)) != ESP_OK) return NULL;
    if (httpd_query_key_value(q, key, val, val_size) != ESP_OK) return NULL;
    url_decode(val);
    for (size_t i = 0; i < FOLDER_COUNT; i++) {
        if (strcmp(dir, FOLDERS[i].name) == 0) return &FOLDERS[i];
    }
    return NULL;
}

/* A name that already exists on the card and stays inside its folder. */
static bool safe_existing_name(const folder_t *f, const char *name)
{
    return name[0] && name[0] != '.' && !strchr(name, '/') && !strchr(name, '\\') && has_ext(f, name);
}

/* Name for a new file: letters, digits and "._-" only, not hidden, not too long,
 * with one of the folder's endings. Returns false if it cannot be made valid. */
static bool clean_new_name(const folder_t *f, const char *in, char *out, size_t out_size)
{
    const char *slash = strrchr(in, '/');
    if (slash) in = slash + 1;
    while (*in == '.') in++;
    if (!has_ext(f, in)) return false;

    const char *dot = strrchr(in, '.');
    size_t ext_len = strlen(dot), base_len = (size_t)(dot - in);
    if (base_len + ext_len > NAME_MAX_LEN) base_len = NAME_MAX_LEN - ext_len;
    if (base_len == 0 || base_len + ext_len + 1 > out_size) return false;
    for (size_t i = 0; i < base_len; i++) {
        char c = in[i];
        bool ok = (c >= '0' && c <= '9') || ((c | 0x20) >= 'a' && (c | 0x20) <= 'z') || c == '.' || c == '_' || c == '-';
        out[i] = ok ? c : '_';
    }
    for (size_t i = 0; i <= ext_len; i++) {                 /* ending in lower case, with the NUL */
        char c = dot[i];
        out[base_len + i] = (c >= 'A' && c <= 'Z') ? (char)(c | 0x20) : c;
    }
    return true;
}

static void folder_path(const folder_t *f, const char *name, char *out, size_t out_size)
{
    snprintf(out, out_size, BSP_SD_MOUNT_POINT "/%s/%s", f->name, name);
}

/* ---------- GET / ---------- */

static esp_err_t page_get(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, page_start, page_end - page_start - 1);   /* without the trailing NUL */
}

/* ---------- GET /heic.js ---------- */

/* The browser loads this only for HEIC photos it cannot open by itself (e.g. Chrome),
 * to convert them to JPEG before sending. */
static esp_err_t heic_get(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/javascript");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(req, "Cache-Control", "max-age=86400");
    return httpd_resp_send(req, heic_start, heic_end - heic_start);
}

/* ---------- GET /api/list ---------- */

static esp_err_t list_get(httpd_req_t *req)
{
    static char line[3 * 255 + 64], path[300];
    uint64_t total = 0, free_bytes = 0;
    bool card = esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &total, &free_bytes) == ESP_OK;

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    snprintf(line, sizeof(line), "{\"card\":%s,\"total\":%llu,\"free\":%llu", card ? "true" : "false",
             (unsigned long long)total, (unsigned long long)free_bytes);
    httpd_resp_sendstr_chunk(req, line);

    for (size_t i = 0; i < FOLDER_COUNT; i++) {
        const folder_t *f = &FOLDERS[i];
        snprintf(line, sizeof(line), ",\"%s\":[", f->name);
        httpd_resp_sendstr_chunk(req, line);

        folder_path(f, "", path, sizeof(path));
        path[strlen(path) - 1] = '\0';                      /* no trailing slash */
        DIR *d = card ? opendir(path) : NULL;
        struct dirent *e;
        bool first = true;
        while (d && (e = readdir(d)) != NULL) {
            if (!safe_existing_name(f, e->d_name)) continue;
            struct stat st;
            folder_path(f, e->d_name, path, sizeof(path));
            if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
            int n = snprintf(line, sizeof(line), "%s{\"size\":%ld,\"id\":\"", first ? "" : ",", (long)st.st_size);
            url_encode(e->d_name, line + n);
            strlcat(line, "\"}", sizeof(line));
            if (httpd_resp_sendstr_chunk(req, line) != ESP_OK) { closedir(d); return ESP_FAIL; }
            first = false;
        }
        if (d) closedir(d);
        httpd_resp_sendstr_chunk(req, "]");
    }
    httpd_resp_sendstr_chunk(req, "}");
    return httpd_resp_sendstr_chunk(req, NULL);
}

/* ---------- POST /api/upload ---------- */

static void set_busy(bool busy)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.busy = busy;
    xSemaphoreGive(s_lock);
}

/* Reads the request body into `fd`. Returns NULL when all of it was saved, else what went wrong. */
static const char *receive(httpd_req_t *req, const folder_t *f, int fd)
{
    size_t left = req->content_len, got = 0;
    int stalls = 0;
    while (left > 0) {
        if (s_stopping) return "File drop was switched off";
        size_t want = left < CHUNK ? left : CHUNK;
        int n = httpd_req_recv(req, s_buf, want);
        if (n == HTTPD_SOCK_ERR_TIMEOUT && ++stalls <= MAX_STALLS) continue;
        if (n <= 0) return "The connection was lost";
        stalls = 0;
        if (got == 0) {                                     /* check the file signature */
            while ((size_t)n < f->magic_len && (size_t)n < left) {          /* a tiny first packet */
                int more = httpd_req_recv(req, s_buf + n, want - n);
                if (more <= 0) return "The connection was lost";
                n += more;
            }
            if ((size_t)n < f->magic_len || memcmp(s_buf, f->magic, f->magic_len) != 0) {
                return WRONG_KIND;
            }
        }
        if (write(fd, s_buf, n) != n) return "Could not write to the SD card (is it full?)";
        got += n;
        left -= n;
    }
    return NULL;
}

static esp_err_t upload_post(httpd_req_t *req)
{
    char raw[3 * NAME_MAX_LEN + 32], name[NAME_MAX_LEN + 1], tmp[64], path[128];
    const folder_t *f = query(req, "name", raw, sizeof(raw));
    if (!f || !clean_new_name(f, raw, name, sizeof(name))) return fail(req, "400 Bad Request", "Wrong file name or type");
    if (req->content_len == 0)          return fail(req, "400 Bad Request", "The file is empty");
    if (req->content_len > f->max_size) return fail(req, "413 Content Too Large", "The file is too large");

    uint64_t total = 0, free_bytes = 0;
    if (esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &total, &free_bytes) != ESP_OK) {
        return fail(req, "503 Service Unavailable", "No SD card in the device");
    }
    if (free_bytes < req->content_len + 1024 * 1024) return fail(req, "507 Insufficient Storage", "The SD card is full");

    folder_path(f, "", path, sizeof(path));
    path[strlen(path) - 1] = '\0';
    mkdir(path, 0775);                                      /* fine if it is already there */
    folder_path(f, TMP_NAME, tmp, sizeof(tmp));
    folder_path(f, name, path, sizeof(path));

    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0664);
    if (fd < 0) return fail(req, "500 Internal Server Error", "Could not write to the SD card");

    set_busy(true);
    const char *problem = receive(req, f, fd);
    if (close(fd) != 0 && !problem) problem = "Could not write to the SD card (is it full?)";
    if (!problem) {
        unlink(path);                                       /* same name: the new file replaces it */
        if (rename(tmp, path) != 0) problem = "Could not save the file";
    }
    if (problem) unlink(tmp);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.busy = false;
    if (!problem) {
        s_status.received++;
        strlcpy(s_status.last, name, sizeof(s_status.last));
    }
    xSemaphoreGive(s_lock);

    if (problem == WRONG_KIND) return fail(req, "415 Unsupported Media Type", problem);
    if (problem) return fail(req, "500 Internal Server Error", problem);
    ESP_LOGI(TAG, "saved %s (%u bytes)", path, (unsigned)req->content_len);
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, name);
}

/* ---------- POST /api/delete, GET /file ---------- */

static esp_err_t delete_post(httpd_req_t *req)
{
    char name[256], path[300];
    const folder_t *f = query(req, "id", name, sizeof(name));
    if (!f || !safe_existing_name(f, name)) return fail(req, "400 Bad Request", "Wrong file name");
    folder_path(f, name, path, sizeof(path));
    if (unlink(path) != 0) return fail(req, "404 Not Found", "No such file");
    ESP_LOGI(TAG, "deleted %s", path);
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, "ok");
}

static esp_err_t file_get(httpd_req_t *req)
{
    char name[256], path[300];
    const folder_t *f = query(req, "id", name, sizeof(name));
    if (!f || !safe_existing_name(f, name)) return fail(req, "400 Bad Request", "Wrong file name");
    folder_path(f, name, path, sizeof(path));
    int fd = open(path, O_RDONLY);
    if (fd < 0) return fail(req, "404 Not Found", "No such file");

    httpd_resp_set_type(req, f->mime);
    esp_err_t err = ESP_OK;
    int n;
    while (err == ESP_OK && !s_stopping && (n = read(fd, s_buf, CHUNK)) > 0) {
        err = httpd_resp_send_chunk(req, s_buf, n);
    }
    close(fd);
    if (err != ESP_OK || s_stopping) return ESP_FAIL;
    return httpd_resp_send_chunk(req, NULL, 0);
}

/* ---------- start / stop ---------- */

bool filedrop_start(void)
{
    if (s_server) return true;
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_buf) s_buf = malloc(CHUNK);
    if (!s_lock || !s_buf) return false;

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 8192;                   /* file calls with long names */
    cfg.max_open_sockets = 4;
    cfg.lru_purge_enable = true;             /* browsers keep idle connections open */
    cfg.recv_wait_timeout = 2;               /* short, so switching off never waits long */
    s_stopping = false;
    if (httpd_start(&s_server, &cfg) != ESP_OK) {
        s_server = NULL;
        ESP_LOGE(TAG, "the web server could not start");
        return false;
    }

    static const httpd_uri_t ROUTES[] = {
        { .uri = "/",           .method = HTTP_GET,  .handler = page_get },
        { .uri = "/heic.js",    .method = HTTP_GET,  .handler = heic_get },
        { .uri = "/api/list",   .method = HTTP_GET,  .handler = list_get },
        { .uri = "/api/upload", .method = HTTP_POST, .handler = upload_post },
        { .uri = "/api/delete", .method = HTTP_POST, .handler = delete_post },
        { .uri = "/file",       .method = HTTP_GET,  .handler = file_get },
    };
    for (size_t i = 0; i < sizeof(ROUTES) / sizeof(ROUTES[0]); i++) httpd_register_uri_handler(s_server, &ROUTES[i]);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    memset(&s_status, 0, sizeof(s_status));
    s_status.running = true;
    xSemaphoreGive(s_lock);

    /* Wi-Fi power saving makes uploads several times slower */
    if (esp_wifi_get_ps(&s_saved_ps) != ESP_OK) s_saved_ps = WIFI_PS_MIN_MODEM;
    esp_wifi_set_ps(WIFI_PS_NONE);
    ESP_LOGI(TAG, "on");
    return true;
}

void filedrop_stop(void)
{
    if (!s_server) return;
    s_stopping = true;                       /* a running transfer gives up at its next chunk */
    httpd_stop(s_server);
    s_server = NULL;
    s_stopping = false;
    esp_wifi_set_ps(s_saved_ps);
    free(s_buf);
    s_buf = NULL;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.running = false;
    s_status.busy = false;
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "off");
}

void filedrop_get_status(filedrop_status_t *out)
{
    if (!s_lock) { memset(out, 0, sizeof(*out)); return; }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_status;
    xSemaphoreGive(s_lock);
}
