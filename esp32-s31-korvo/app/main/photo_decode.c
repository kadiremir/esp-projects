/* JPEG -> screen-sized RGB565 picture (see photo_decode.h).
 *
 * Phone photos are far bigger than the panel (12 MP vs 0.4 MP), so:
 *   1. the JPEG is decoded at 1/2, 1/4 or 1/8 size - the decoder does that almost
 *      for free - picking the smallest that still covers the target size;
 *   2. that is resampled (bilinear) to the exact size, applying the EXIF rotation
 *      on the way, since phones store portrait shots sideways;
 *   3. 24-bit colour is reduced to the panel's 16 bits with ordered dithering,
 *      which keeps skies and skin free of bands. */
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "jpeg_decoder.h"
#include "photo_decode.h"

void photo_free(photo_t *p) { free(p); }

/* EXIF orientation tag (1..8), 1 = upright or not present. */
static int exif_orientation(const uint8_t *d, size_t n)
{
    size_t p = 2;                                    /* after the SOI marker */
    while (p + 4 <= n && d[p] == 0xFF) {
        uint8_t marker = d[p + 1];
        size_t len = ((size_t)d[p + 2] << 8) | d[p + 3];
        if (marker == 0xDA || marker == 0xD9 || len < 2) break;      /* picture data starts */
        if (marker == 0xE1 && len >= 16 && p + 2 + len <= n && memcmp(d + p + 4, "Exif\0\0", 6) == 0) {
            const uint8_t *t = d + p + 10;           /* TIFF header */
            size_t tn = len - 8;
            bool le = t[0] == 'I';                   /* "II" little endian, "MM" big endian */
#define RD16(o) ((uint32_t)(le ? t[o] | (t[(o) + 1] << 8) : (t[o] << 8) | t[(o) + 1]))
#define RD32(o) (le ? RD16(o) | (RD16((o) + 2) << 16) : (RD16(o) << 16) | RD16((o) + 2))
            size_t ifd = RD32(4);
            if (ifd + 2 > tn) return 1;
            unsigned count = RD16(ifd);
            for (unsigned i = 0; i < count; i++) {
                size_t e = ifd + 2 + i * 12;
                if (e + 12 > tn) break;
                if (RD16(e) == 0x0112) {             /* Orientation */
                    unsigned v = RD16(e + 8);
                    return v >= 1 && v <= 8 ? (int)v : 1;
                }
            }
#undef RD16
#undef RD32
            return 1;
        }
        p += 2 + len;
    }
    return 1;
}

photo_t *photo_decode(const uint8_t *jpeg, size_t size, int max_w, int max_h)
{
    static const uint8_t bayer[8][8] = {
        {  0, 32,  8, 40,  2, 34, 10, 42 }, { 48, 16, 56, 24, 50, 18, 58, 26 },
        { 12, 44,  4, 36, 14, 46,  6, 38 }, { 60, 28, 52, 20, 62, 30, 54, 22 },
        {  3, 35, 11, 43,  1, 33,  9, 41 }, { 51, 19, 59, 27, 49, 17, 57, 25 },
        { 15, 47,  7, 39, 13, 45,  5, 37 }, { 63, 31, 55, 23, 61, 29, 53, 21 },
    };

    esp_jpeg_image_cfg_t probe = { .indata = (uint8_t *)jpeg, .indata_size = size, .out_format = JPEG_IMAGE_FORMAT_RGB888 };
    esp_jpeg_image_output_t info;
    if (size < 4 || esp_jpeg_get_image_info(&probe, &info) != ESP_OK || !info.width || !info.height) return NULL;

    int orient = exif_orientation(jpeg, size);
    bool turned = orient >= 5;                       /* shown rotated by a quarter turn */
    int vw = turned ? info.height : info.width;      /* size as viewed, full resolution */
    int vh = turned ? info.width : info.height;

    /* output size: fit inside max_w x max_h */
    int ow, oh;
    if ((int64_t)vw * max_h > (int64_t)vh * max_w) { ow = max_w; oh = (int)((int64_t)vh * max_w / vw); }
    else                                           { oh = max_h; ow = (int)((int64_t)vw * max_h / vh); }
    if (ow < 1) ow = 1;
    if (oh < 1) oh = 1;

    /* decode at the smallest power-of-two reduction that still covers it */
    int k = 0;
    while (k < 3 && (vw >> (k + 1)) >= ow && (vh >> (k + 1)) >= oh) k++;
    int sw = info.width >> k, sh = info.height >> k;
    if (sw < 1 || sh < 1) return NULL;

    size_t rgb_size = (size_t)sw * (sh + 1) * 3;     /* one spare row */
    uint8_t *rgb = malloc(rgb_size);
    photo_t *out = malloc(sizeof(photo_t) + (size_t)ow * oh * 2);
    struct { uint16_t i0, i1; uint8_t f; } *col = malloc((size_t)ow * sizeof(*col));
    esp_jpeg_image_cfg_t cfg = {
        .indata = (uint8_t *)jpeg, .indata_size = size,
        .outbuf = rgb, .outbuf_size = rgb_size,
        .out_format = JPEG_IMAGE_FORMAT_RGB888, .out_scale = (esp_jpeg_image_scale_t)k,
    };
    if (!rgb || !out || !col || esp_jpeg_decode(&cfg, &info) != ESP_OK) {
        free(rgb); free(out); free(col);
        return NULL;
    }
    sw = info.width;
    sh = info.height;

    /* Walking the picture as viewed: where is its top-left pixel in the decoded
     * buffer, and how many bytes is one step right / one step down? */
    const ptrdiff_t SX = 3, SY = (ptrdiff_t)sw * 3;
    const uint8_t *last_col = rgb + (sw - 1) * SX, *last_row = rgb + (sh - 1) * SY;
    const uint8_t *base;
    ptrdiff_t step_x, step_y;
    switch (orient) {
    default: base = rgb;                      step_x =  SX; step_y =  SY; break;   /* 1 upright */
    case 2:  base = last_col;                 step_x = -SX; step_y =  SY; break;   /* mirrored */
    case 3:  base = last_row + (sw - 1) * SX; step_x = -SX; step_y = -SY; break;   /* upside down */
    case 4:  base = last_row;                 step_x =  SX; step_y = -SY; break;
    case 5:  base = rgb;                      step_x =  SY; step_y =  SX; break;
    case 6:  base = last_row;                 step_x = -SY; step_y =  SX; break;   /* quarter turn right */
    case 7:  base = last_row + (sw - 1) * SX; step_x = -SY; step_y = -SX; break;
    case 8:  base = last_col;                 step_x =  SY; step_y = -SX; break;   /* quarter turn left */
    }
    int tw = turned ? sh : sw, th = turned ? sw : sh;        /* decoded size as viewed */

    /* per output column: the two source columns to blend and the weight of the second */
    for (int x = 0; x < ow; x++) {
        int32_t u = (int32_t)(((int64_t)(2 * x + 1) * tw * 128) / ow) - 128;    /* centre of the pixel, x256 */
        if (u < 0) u = 0;
        if (u > (tw - 1) * 256) u = (tw - 1) * 256;
        col[x].i0 = (uint16_t)(u >> 8);
        col[x].i1 = (uint16_t)(col[x].i0 + 1 < tw ? col[x].i0 + 1 : col[x].i0);
        col[x].f = (uint8_t)(u & 255);
    }

    out->w = (uint16_t)ow;
    out->h = (uint16_t)oh;
    uint16_t *dst = out->px;
    for (int y = 0; y < oh; y++) {
        int32_t v = (int32_t)(((int64_t)(2 * y + 1) * th * 128) / oh) - 128;
        if (v < 0) v = 0;
        if (v > (th - 1) * 256) v = (th - 1) * 256;
        int j0 = v >> 8, j1 = j0 + 1 < th ? j0 + 1 : j0;
        uint32_t fy = v & 255;
        const uint8_t *row0 = base + j0 * step_y, *row1 = base + j1 * step_y;
        const uint8_t *thr_row = bayer[y & 7];

        for (int x = 0; x < ow; x++) {
            const uint8_t *a = row0 + col[x].i0 * step_x, *b = row0 + col[x].i1 * step_x;
            const uint8_t *c = row1 + col[x].i0 * step_x, *d = row1 + col[x].i1 * step_x;
            uint32_t fx = col[x].f;
            uint32_t thr = thr_row[x & 7] * 4u + 2;                  /* 2..254 */
            uint32_t ch[3];
            for (int i = 0; i < 3; i++) {
                uint32_t top = a[i] * (256 - fx) + b[i] * fx;
                uint32_t bot = c[i] * (256 - fx) + d[i] * fx;
                ch[i] = (top * (256 - fy) + bot * fy) >> 8;          /* 8.8 fixed point */
            }
            /* x * levels / 255 as a multiply, then round by the dither threshold */
            uint32_t r = (((ch[0] * 31 * 257) >> 16) + thr) >> 8;
            uint32_t g = (((ch[1] * 63 * 257) >> 16) + thr) >> 8;
            uint32_t bl = (((ch[2] * 31 * 257) >> 16) + thr) >> 8;
            *dst++ = (uint16_t)((r << 11) | (g << 5) | bl);
        }
    }

    free(rgb);
    free(col);
    return out;
}
