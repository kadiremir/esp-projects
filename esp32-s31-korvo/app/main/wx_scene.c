/* Animated weather scenes (see wx_scene.h).
 *
 * A frame is drawn in two steps. The scene is first written down as a list of
 * parts (sprites, lines, dots), with the arithmetic for each done once. The
 * list is then played back a strip of rows at a time: the strip starts as a
 * copy of the background, the parts are drawn into it, and it is rounded to
 * RGB565 into the picture. The strip is small enough to sit in internal RAM;
 * blending in PSRAM, where the picture and the artwork are, is much slower.
 *
 * Everything that keeps its shape (clouds, sun, moon, fog banks) is rendered
 * once into a sprite and then only moved and faded; everything that does not
 * (rain, snow, stars, light shafts, lightning) is drawn fresh for each frame.
 * Positions are in the icon's own units, a 100 x 100 box as in the flat icons. */
#include "wx_scene.h"
#include "dither.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define W     WX_SCENE_W
#define H     WX_SCENE_H
#define PXU   1.28f                 /* pixels per unit: the box is 128 px */
#define TAU   6.2831853f

#define STRIP 16                    /* rows drawn at a time */

static uint16_t s_strip[STRIP * W * 3];     /* those rows: three channels per pixel */
static int s_top, s_rows;           /* which rows of the frame they are */
static wx_rect_t s_drawn;           /* the part of the frame the scene draws on */

/* The frame holds RGB565 levels in 8.8 fixed point: these are full brightness. */
static const uint16_t FULL[3] = { 31 * 256, 63 * 256, 31 * 256 };

static inline void to_levels(const uint8_t c[3], uint16_t out[3])
{
    for (int k = 0; k < 3; k++) out[k] = (uint16_t)(c[k] * FULL[k] / 255);
}

static inline float ux(float u) { return WX_SCENE_OX + u * PXU; }
static inline float uy(float u) { return WX_SCENE_OY + u * PXU; }
static inline float clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

static inline void mix(float c[3], const uint8_t to[3], float a)
{
    for (int k = 0; k < 3; k++) c[k] += (to[k] - c[k]) * a;
}

/* Small repeatable random generator, so the artwork is the same on every boot. */
typedef struct { uint32_t a; } rng_t;

static float rnd(rng_t *r)
{
    r->a += 0x6D2B79F5u;
    uint32_t t = r->a;
    t = (t ^ (t >> 15)) * (t | 1u);
    t ^= t + (t ^ (t >> 7)) * (t | 61u);
    return (float)((t ^ (t >> 14)) >> 8) / 16777216.0f;
}

/* ---------- sprites ---------- */

/* RGBA (red in the low byte) with the colour already multiplied by the alpha.
 * A pixel with colour but no alpha therefore adds light instead of covering
 * what is behind it. There is one transparent pixel all the way round, so the
 * drawing loop can read a pixel's neighbours without checking for the edge. */
typedef struct {
    int w, h;                       /* without the border */
    uint32_t px[];
} sprite_t;

static sprite_t *sprite_new(int w, int h)
{
    sprite_t *s = calloc(1, sizeof(sprite_t) + (size_t)(w + 2) * (h + 2) * 4);
    if (s) { s->w = w; s->h = h; }
    return s;
}

static inline void put(sprite_t *s, int x, int y, const float c[3], float a, bool add)
{
    uint32_t r = (uint32_t)(c[0] * a + 0.5f), g = (uint32_t)(c[1] * a + 0.5f), b = (uint32_t)(c[2] * a + 0.5f);
    uint32_t al = add ? 0 : (uint32_t)(a * 255.0f + 0.5f);
    s->px[(y + 1) * (s->w + 2) + x + 1] = r | g << 8 | b << 16 | al << 24;
}

/* ---------- the parts of a frame ---------- */

enum { PART_SPRITE, PART_LINE, PART_DOT };

typedef struct {
    uint8_t kind;
    bool add;                       /* adds light instead of covering */
    bool steep;                     /* line: nearer vertical than horizontal */
    int16_t y1, y2;                 /* the rows it can touch */
    uint16_t c[3];                  /* line, dot: colour in levels */
    union {
        struct {
            const sprite_t *s;
            int16_t ix, iy;         /* frame pixel under the sprite's top left one */
            int16_t x0, x1;         /* columns to draw, x1 not included */
            uint16_t w00, w10, w01, w11;
        } sprite;
        struct { float x0, y0, len, m, k, hw0, hw1, a0, a1; int16_t ya, yb; } line;
        struct { float cx, cy, a, inv; int16_t xa, xb; } dot;
    };
} part_t;

#define MAX_PARTS 128               /* the storm, the busiest scene, has 75 */

static part_t s_parts[MAX_PARTS];
static int s_part_count;

/* Starts a part that draws somewhere in the given box. NULL if that is off the
 * frame altogether (or the list is full): then there is nothing to draw. */
static part_t *part_new(int kind, int x1, int y1, int x2, int y2)
{
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > W - 1) x2 = W - 1;
    if (y2 > H - 1) y2 = H - 1;
    if (x1 > x2 || y1 > y2 || s_part_count == MAX_PARTS) return NULL;
    if (x1 < s_drawn.x1) s_drawn.x1 = (int16_t)x1;
    if (y1 < s_drawn.y1) s_drawn.y1 = (int16_t)y1;
    if (x2 > s_drawn.x2) s_drawn.x2 = (int16_t)x2;
    if (y2 > s_drawn.y2) s_drawn.y2 = (int16_t)y2;
    part_t *p = &s_parts[s_part_count++];
    p->kind = (uint8_t)kind;
    p->y1 = (int16_t)y1;
    p->y2 = (int16_t)y2;
    return p;
}

/* Soft line from (x0, y0) to (x1, y1), in pixels. `hw` is its width and `a` its
 * opacity at each end; both change evenly along the line. The brightness falls
 * off linearly from the centre line, which is what keeps a thin line steady
 * while it moves by less than a pixel. */
static void seg(float x0, float y0, float x1, float y1, float hw0, float hw1,
                const uint8_t rgb[3], float a0, float a1, bool add)
{
    bool steep = fabsf(y1 - y0) >= fabsf(x1 - x0);
    if ((steep ? fabsf(y1 - y0) : fabsf(x1 - x0)) < 0.01f) return;
    int reach = (int)((hw0 > hw1 ? hw0 : hw1) * 1.5f) + 2;     /* generous: a slanted line is wider across */
    part_t *p = part_new(PART_LINE, (int)(x0 < x1 ? x0 : x1) - reach, (int)(y0 < y1 ? y0 : y1) - reach,
                         (int)(x0 > x1 ? x0 : x1) + reach, (int)(y0 > y1 ? y0 : y1) + reach);
    if (!p) return;

    if (!steep) {                                   /* walk along x instead: swap the axes */
        float t;
        t = x0; x0 = y0; y0 = t;
        t = x1; x1 = y1; y1 = t;
    }
    if (y0 > y1) {
        float t;
        t = x0; x0 = x1; x1 = t;
        t = y0; y0 = y1; y1 = t;
        t = hw0; hw0 = hw1; hw1 = t;
        t = a0; a0 = a1; a1 = t;
    }
    int ya = (int)ceilf(y0 - 0.5f), yb = (int)ceilf(y1 - 0.5f), end = steep ? H : W;
    p->add = add;
    p->steep = steep;
    to_levels(rgb, p->c);
    p->line.x0 = x0;
    p->line.y0 = y0;
    p->line.len = y1 - y0;
    p->line.m = (x1 - x0) / (y1 - y0);
    p->line.k = sqrtf(1.0f + p->line.m * p->line.m);
    p->line.hw0 = hw0;
    p->line.hw1 = hw1;
    p->line.a0 = a0;
    p->line.a1 = a1;
    p->line.ya = (int16_t)(ya < 0 ? 0 : ya);
    p->line.yb = (int16_t)(yb > end ? end : yb);
}

/* Soft round dot: opacity `a` in the middle, fading to nothing at radius `r`. */
static void dot(float cx, float cy, float r, const uint8_t rgb[3], float a, bool add)
{
    if (r < 1.0f) { a *= r * r; r = 1.0f; }
    int xa = (int)floorf(cx - r), xb = (int)ceilf(cx + r);
    part_t *p = part_new(PART_DOT, xa, (int)floorf(cy - r), xb, (int)ceilf(cy + r));
    if (!p) return;
    p->add = add;
    to_levels(rgb, p->c);
    p->dot.cx = cx;
    p->dot.cy = cy;
    p->dot.a = a * 256.0f;
    p->dot.inv = 1.0f / (r * r);
    p->dot.xa = (int16_t)(xa < 0 ? 0 : xa);
    p->dot.xb = (int16_t)(xb > W - 1 ? W - 1 : xb);
}

/* A sprite with its top left corner at (x, y) pixels, at `opa` 0..1.
 * The position may fall between pixels: slow drifts would otherwise move in
 * visible one-pixel steps. */
static void blit(const sprite_t *s, float x, float y, float opa)
{
    if (!s) return;
    uint32_t o = opa >= 1.0f ? 256 : (uint32_t)(opa * 256.0f + 0.5f);
    if (opa <= 0.0f || o == 0) return;

    int ix = (int)floorf(x), iy = (int)floorf(y);
    uint32_t fx = (uint32_t)((x - ix) * 256.0f), fy = (uint32_t)((y - iy) * 256.0f);
    part_t *p = part_new(PART_SPRITE, ix, iy, ix + s->w - (fx ? 0 : 1), iy + s->h - (fy ? 0 : 1));
    if (!p) return;

    /* each frame pixel is a mix of the four sprite pixels it straddles; the
     * weights add up to the opacity */
    uint32_t w11 = fx * fy >> 8, w10 = fx * (256 - fy) >> 8, w01 = (256 - fx) * fy >> 8;
    uint32_t w00 = 256 - w11 - w10 - w01;
    p->sprite.s = s;
    p->sprite.ix = (int16_t)ix;
    p->sprite.iy = (int16_t)iy;
    p->sprite.x0 = (int16_t)(ix < 0 ? 0 : ix);
    p->sprite.x1 = (int16_t)(ix + s->w + (fx ? 1 : 0) > W ? W : ix + s->w + (fx ? 1 : 0));
    p->sprite.w00 = (uint16_t)(w00 * o >> 8);
    p->sprite.w10 = (uint16_t)(w10 * o >> 8);
    p->sprite.w01 = (uint16_t)(w01 * o >> 8);
    p->sprite.w11 = (uint16_t)(w11 * o >> 8);
}

/* ---------- drawing the parts into the strip ---------- */

/* One pixel: `c` in levels, `a` 0..256. Blends towards the colour, or adds light. */
static inline void px(int x, int y, const uint16_t c[3], int a, bool add)
{
    unsigned row = (unsigned)(y - s_top);
    if ((unsigned)x >= W || row >= (unsigned)s_rows || a <= 0) return;
    if (a > 256) a = 256;
    uint16_t *p = s_strip + (row * W + x) * 3;
    for (int k = 0; k < 3; k++) {
        int32_t v = add ? p[k] + (c[k] * a >> 8) : p[k] + (((int32_t)c[k] - p[k]) * a >> 8);
        p[k] = (uint16_t)(v > FULL[k] ? FULL[k] : v);
    }
}

static void run_line(const part_t *p)
{
    int ya = p->line.ya, yb = p->line.yb;           /* along the line: rows if steep, else columns */
    if (p->steep) {
        if (ya < s_top) ya = s_top;
        if (yb > s_top + s_rows) yb = s_top + s_rows;
    }
    for (int y = ya; y < yb; y++) {
        float along = y + 0.5f - p->line.y0, f = along / p->line.len;
        float xc = p->line.x0 + p->line.m * along;
        float hw = (p->line.hw0 + (p->line.hw1 - p->line.hw0) * f) * p->line.k;
        float a = p->line.a0 + (p->line.a1 - p->line.a0) * f;
        if (hw < 1.0f) { a *= hw; hw = 1.0f; }      /* thinner than a pixel: fainter instead */
        if (a <= 0.0f) continue;
        int xa = (int)ceilf(xc - hw - 0.5f), xb = (int)floorf(xc + hw - 0.5f);
        for (int x = xa; x <= xb; x++) {
            int ai = (int)((1.0f - fabsf(x + 0.5f - xc) / hw) * a * 256.0f);
            if (p->steep) px(x, y, p->c, ai, p->add);
            else          px(y, x, p->c, ai, p->add);
        }
    }
}

static void run_dot(const part_t *p)
{
    int ya = p->y1 < s_top ? s_top : p->y1, yb = p->y2 > s_top + s_rows - 1 ? s_top + s_rows - 1 : p->y2;
    for (int y = ya; y <= yb; y++) {
        float dy = y + 0.5f - p->dot.cy;
        for (int x = p->dot.xa; x <= p->dot.xb; x++) {
            float dx = x + 0.5f - p->dot.cx;
            float q = 1.0f - (dx * dx + dy * dy) * p->dot.inv;
            if (q > 0.0f) px(x, y, p->c, (int)(q * p->dot.a), p->add);
        }
    }
}

static void run_sprite(const part_t *p)
{
    const uint32_t LANES = 0x00FF00FF;              /* two channels at a time, 16 bits apart */
    const sprite_t *s = p->sprite.s;
    uint32_t w00 = p->sprite.w00, w10 = p->sprite.w10, w01 = p->sprite.w01, w11 = p->sprite.w11;
    bool aligned = !(w10 | w01 | w11);
    int ix = p->sprite.ix, iy = p->sprite.iy, x0 = p->sprite.x0, x1 = p->sprite.x1, stride = s->w + 2;
    int y0 = p->y1 < s_top ? s_top : p->y1, y1 = p->y2 > s_top + s_rows - 1 ? s_top + s_rows - 1 : p->y2;

    for (int Y = y0; Y <= y1; Y++) {
        const uint32_t *r1 = s->px + (Y - iy + 1) * stride + (x0 - ix + 1);      /* this pixel; r1[-1] is to its left */
        const uint32_t *r0 = r1 - stride;                                          /* the row above */
        uint16_t *d = s_strip + ((Y - s_top) * W + x0) * 3;
        for (int X = x0; X < x1; X++, d += 3, r1++, r0++) {
            uint32_t rb, ga;                        /* red | blue << 16 and green | alpha << 16, each 8.8 */
            if (aligned) {
                uint32_t t = r1[0];
                if (!t) continue;
                rb = (t & LANES) * w00;
                ga = (t >> 8 & LANES) * w00;
            } else {
                uint32_t t00 = r1[0], t10 = r1[-1], t01 = r0[0], t11 = r0[-1];
                if (!(t00 | t10 | t01 | t11)) continue;
                rb = (t00 & LANES) * w00 + (t10 & LANES) * w10 + (t01 & LANES) * w01 + (t11 & LANES) * w11;
                ga = (t00 >> 8 & LANES) * w00 + (t10 >> 8 & LANES) * w10 + (t01 >> 8 & LANES) * w01
                   + (t11 >> 8 & LANES) * w11;
            }
            uint32_t r = (rb & 0xFFFF) * 31, g = (ga & 0xFFFF) * 63, b = (rb >> 16) * 31, al = ga >> 16;
            r = (r + (r >> 8)) >> 8;                /* 0..255 -> levels: x 31/255 */
            g = (g + (g >> 8)) >> 8;
            b = (b + (b >> 8)) >> 8;
            if (al) {                               /* covers some of what is behind it */
                uint32_t keep = 65536 - (al + (al >> 8));
                r += d[0] * keep >> 16;
                g += d[1] * keep >> 16;
                b += d[2] * keep >> 16;
            } else {
                r += d[0];
                g += d[1];
                b += d[2];
            }
            d[0] = (uint16_t)(r > FULL[0] ? FULL[0] : r);
            d[1] = (uint16_t)(g > FULL[1] ? FULL[1] : g);
            d[2] = (uint16_t)(b > FULL[2] ? FULL[2] : b);
        }
    }
}

/* Same, with the sprite's centre at (cx, cy) units. */
static void blit_at(const sprite_t *s, float cx, float cy, float opa)
{
    if (s) blit(s, ux(cx) - s->w * 0.5f, uy(cy) - s->h * 0.5f, opa);
}

/* ---------- artwork ---------- */

static const uint8_t WHITE[3] = { 255, 255, 255 };

/* A cumulus cloud `width` units wide, lit from the upper left. It is a pile of
 * round puffs with a flat base; each puff gets its own highlight and shadow,
 * and the whole cloud darkens towards the bottom. `tone` tints the result:
 * grey for rain, near black for a storm. */
static sprite_t *make_cloud(uint32_t seed, int width, const uint8_t tone[3], float tone_a, const uint8_t shade[3])
{
    static const uint8_t shape[11][3] = {
        { 24, 39, 9 }, { 33, 33, 14 }, { 47, 25, 18 }, { 62, 29, 16 }, { 74, 36, 11 },      /* top */
        { 20, 44, 11 }, { 31, 45, 13 }, { 44, 46, 14 }, { 57, 46, 14 }, { 69, 45, 13 }, { 80, 44, 11 },
    };
    enum { N = 11 };
    float pf[N][3];
    rng_t r = { seed };
    for (int i = 0; i < N; i++) {                   /* no two clouds quite alike */
        pf[i][0] = shape[i][0] + (rnd(&r) - 0.5f) * 5.0f;
        pf[i][1] = shape[i][1] + (rnd(&r) - 0.5f) * 4.0f;
        pf[i][2] = shape[i][2] + (rnd(&r) - 0.5f) * 3.0f;
    }

    float sc = width / 100.0f * PXU;                /* pixels per cloud unit (the cloud is 100 x 64) */
    sprite_t *s = sprite_new((int)ceilf(100.0f * sc), (int)ceilf(64.0f * sc));
    if (!s) return NULL;

    for (int y = 0; y < s->h; y++) {
        for (int x = 0; x < s->w; x++) {
            float u = (x + 0.5f) / sc, v = (y + 0.5f) / sc;

            float gap = 1.0f;                       /* outline: the puffs together, soft at the rim */
            for (int i = 0; i < N; i++) {
                float dx = u - pf[i][0], dy = v - pf[i][1], rr = pf[i][2];
                float d2 = dx * dx + dy * dy;
                if (d2 >= rr * rr) continue;
                float d = sqrtf(d2);
                gap *= d < 0.8f * rr ? 0.0f : 1.0f - (rr - d) / (0.2f * rr);
            }
            float a = 1.0f - gap;
            if (v > 49.0f) a *= 1.0f - clamp01((v - 49.0f) / 9.0f);       /* flat base */
            if (a < 0.004f) continue;

            float c[3] = { 255.0f, 255.0f, 255.0f };
            float t = clamp01((v - 6.0f) / 52.0f);                        /* darker underneath */
            mix(c, shade, t < 0.45f ? 0.08f * t / 0.45f : 0.08f + 0.77f * (t - 0.45f) / 0.55f);
            for (int i = 0; i < N; i++) {
                float rr = pf[i][2];
                float dx = u - (pf[i][0] + 0.35f * rr), dy = v - (pf[i][1] + 0.5f * rr);
                float d = sqrtf(dx * dx + dy * dy), reach = 1.1f * rr;
                if (d < reach) mix(c, shade, 0.30f * (1.0f - d / reach));
                dx = u - (pf[i][0] - 0.3f * rr);
                dy = v - (pf[i][1] - 0.4f * rr);
                d = sqrtf(dx * dx + dy * dy);
                reach = 0.95f * rr;
                if (d < reach) mix(c, WHITE, 0.75f * (1.0f - d / reach));
            }
            if (tone_a > 0.0f) mix(c, tone, tone_a);
            put(s, x, y, c, a, false);
        }
    }
    return s;
}

/* Square sprite big enough for a shape of radius `r` pixels around its centre. */
static sprite_t *make_round(float r)
{
    int n = 2 * (int)ceilf(r) + 2;
    return sprite_new(n, n);
}

#define FOR_ROUND(s)                                                       \
    for (int y = 0; y < (s)->h; y++)                                       \
        for (int x = 0; x < (s)->w; x++)

/* Warm light around the sun. */
static sprite_t *make_sun_bloom(float r)
{
    float rp = r * PXU, r0 = 0.7f * rp, r1 = 2.75f * rp;
    sprite_t *s = make_round(r1);
    if (!s) return NULL;
    FOR_ROUND(s) {
        float dx = x + 0.5f - s->w * 0.5f, dy = y + 0.5f - s->h * 0.5f;
        float d = sqrtf(dx * dx + dy * dy);
        if (d >= r1) continue;
        float f = d <= r0 ? 0.0f : (d - r0) / (r1 - r0);
        float c[3] = { 255.0f, 190.0f - 25.0f * f, 80.0f - 25.0f * f };
        put(s, x, y, c, 0.62f * (1.0f - f), true);
    }
    return s;
}

/* The sun itself: white hot in the middle, yellow towards a soft rim. */
static sprite_t *make_sun_disc(float r)
{
    static const uint8_t mid[3] = { 255, 247, 210 }, rim[3] = { 255, 215, 104 }, out[3] = { 255, 186, 66 };
    float rp = 1.15f * r * PXU;
    sprite_t *s = make_round(rp);
    if (!s) return NULL;
    FOR_ROUND(s) {
        float dx = x + 0.5f - s->w * 0.5f, dy = y + 0.5f - s->h * 0.5f;
        float q = sqrtf(dx * dx + dy * dy) / rp;
        if (q >= 1.0f) continue;
        float c[3] = { 255.0f, 255.0f, 255.0f }, a = 1.0f;
        if (q < 0.5f) {
            mix(c, mid, q / 0.5f);
        } else if (q < 0.84f) {
            mix(c, mid, 1.0f);
            mix(c, rim, (q - 0.5f) / 0.34f);
        } else {
            mix(c, rim, 1.0f);
            mix(c, out, (q - 0.84f) / 0.16f);
            a = 1.0f - (q - 0.84f) / 0.16f;
        }
        put(s, x, y, c, a, false);
    }
    return s;
}

static sprite_t *make_moon_halo(float r)
{
    float rp = r * PXU, r0 = 0.9f * rp, r1 = 2.5f * rp;
    sprite_t *s = make_round(r1);
    if (!s) return NULL;
    FOR_ROUND(s) {
        float dx = x + 0.5f - s->w * 0.5f, dy = y + 0.5f - s->h * 0.5f;
        float d = sqrtf(dx * dx + dy * dy);
        if (d >= r1) continue;
        float c[3] = { 172.0f, 188.0f, 255.0f };
        put(s, x, y, c, 0.36f * (d <= r0 ? 1.0f : (r1 - d) / (r1 - r0)), false);
    }
    return s;
}

/* Moon: lit from the upper left, with grey seas and its lower right in shadow. */
static sprite_t *make_moon_disc(float r)
{
    static const uint8_t far[3] = { 222, 219, 200 }, sea[3] = { 140, 146, 170 }, dark[3] = { 16, 20, 58 };
    static const float seas[5][3] = {               /* x, y, size: all in moon radii */
        { -0.35f, -0.25f, 0.42f }, { 0.2f, -0.05f, 0.34f }, { -0.15f, 0.38f, 0.3f },
        { 0.42f, 0.4f, 0.22f }, { -0.55f, 0.15f, 0.2f },
    };
    float rp = r * PXU;
    sprite_t *s = make_round(rp);
    if (!s) return NULL;
    FOR_ROUND(s) {
        float dx = x + 0.5f - s->w * 0.5f, dy = y + 0.5f - s->h * 0.5f;
        float edge = clamp01(rp - sqrtf(dx * dx + dy * dy) + 0.5f);
        if (edge <= 0.0f) continue;
        float nx = dx / rp, ny = dy / rp;
        float c[3] = { 255.0f, 253.0f, 242.0f };
        mix(c, far, clamp01(sqrtf((nx + 0.3f) * (nx + 0.3f) + (ny + 0.3f) * (ny + 0.3f)) / 1.5f));
        for (int i = 0; i < 5; i++) {
            float d = sqrtf((nx - seas[i][0]) * (nx - seas[i][0]) + (ny - seas[i][1]) * (ny - seas[i][1]));
            if (d < seas[i][2]) mix(c, sea, 0.5f * (1.0f - d / seas[i][2]));
        }
        float t = sqrtf((nx + 0.5f) * (nx + 0.5f) + (ny + 0.4f) * (ny + 0.4f)) / 1.9f;
        if (t > 0.6f) mix(c, dark, 0.8f * clamp01((t - 0.6f) / 0.4f));
        put(s, x, y, c, edge, false);
    }
    return s;
}

/* The sun seen through fog: a pale smudge. */
static sprite_t *make_fog_sun(void)
{
    static const uint8_t mid[3] = { 255, 244, 220 }, out[3] = { 255, 240, 215 };
    float rp = 30.0f * PXU;
    sprite_t *s = make_round(rp);
    if (!s) return NULL;
    FOR_ROUND(s) {
        float dx = x + 0.5f - s->w * 0.5f, dy = y + 0.5f - s->h * 0.5f;
        float q = sqrtf(dx * dx + dy * dy) / rp;
        if (q >= 1.0f) continue;
        float c[3] = { 255.0f, 250.0f, 235.0f }, a;
        if (q < 0.35f) {
            mix(c, mid, q / 0.35f);
            a = 0.75f - 0.35f * q / 0.35f;
        } else {
            mix(c, mid, 1.0f);
            mix(c, out, (q - 0.35f) / 0.65f);
            a = 0.4f * (1.0f - (q - 0.35f) / 0.65f);
        }
        put(s, x, y, c, a, false);
    }
    return s;
}

/* Banks of mist: y, half width, half height (units), drift period (s), phase, opacity. */
static const float FOG[5][6] = {
    { 30, 36, 11, 11, 0.0f, 0.26f }, { 43, 46, 12, 8, 1.3f, 0.34f }, { 57, 42, 13, 13, 2.2f, 0.42f },
    { 71, 48, 13, 9, 4.0f, 0.46f }, { 85, 44, 12, 12, 5.1f, 0.42f },
};

static sprite_t *make_fog_band(int i)
{
    float hw = FOG[i][1] * PXU, hh = FOG[i][2] * PXU;
    sprite_t *s = sprite_new(2 * (int)ceilf(hw) + 2, 2 * (int)ceilf(hh) + 2);
    if (!s) return NULL;
    FOR_ROUND(s) {
        float dx = (x + 0.5f - s->w * 0.5f) / hw, dy = (y + 0.5f - s->h * 0.5f) / hh;
        float q = sqrtf(dx * dx + dy * dy);
        if (q >= 1.0f) continue;
        float c[3] = { 228.0f, 234.0f, 246.0f };
        put(s, x, y, c, q < 0.55f ? 1.0f - 0.3f * q / 0.55f : 0.7f * (1.0f - (q - 0.55f) / 0.45f), false);
    }
    return s;
}

enum {
    SP_SUN_BLOOM, SP_SUN_DISC,              /* alone in the sky */
    SP_SUN_BLOOM_S, SP_SUN_DISC_S,          /* smaller, behind a cloud */
    SP_MOON_HALO, SP_MOON_DISC,
    SP_MOON_HALO_S, SP_MOON_DISC_S,
    SP_CLOUD,                               /* the clouds, in the order of CLOUDS[] */
    SP_CLOUD_NIGHT, SP_CLOUD_BACK, SP_CLOUD_MID, SP_CLOUD_FRONT, SP_CLOUD_FOG,
    SP_CLOUD_RAIN, SP_CLOUD_SNOW, SP_CLOUD_STORM, SP_CLOUD_LIT,
    SP_FOG_SUN,
    SP_FOG_BAND,                            /* five of them */
    SP_COUNT = SP_FOG_BAND + 5,
};

#define R_SUN     19        /* radii in units */
#define R_SUN_S   15
#define R_MOON    24
#define R_MOON_S  17

typedef struct {
    uint8_t seed, width;    /* width in units */
    uint8_t tone[3], tone_pct;
    uint8_t shade[3];
} cloud_def_t;

static const cloud_def_t CLOUDS[] = {
    { 11, 92, { 0 }, 0, { 112, 128, 166 } },                /* fair weather */
    { 11, 92, { 36, 46, 104 }, 52, { 70, 84, 150 } },       /* the same one by moonlight */
    { 73, 66, { 74, 84, 120 }, 50, { 112, 128, 166 } },     /* overcast: far */
    { 47, 74, { 92, 102, 134 }, 30, { 112, 128, 166 } },    /*           middle */
    { 29, 88, { 0 }, 0, { 112, 128, 166 } },                /*           near */
    { 47, 80, { 92, 102, 134 }, 30, { 112, 128, 166 } },    /* behind the fog */
    { 53, 96, { 66, 78, 112 }, 44, { 112, 128, 166 } },     /* rain */
    { 61, 96, { 150, 166, 200 }, 22, { 112, 128, 166 } },   /* snow */
    { 87, 96, { 26, 28, 58 }, 70, { 60, 66, 110 } },        /* storm */
    { 87, 96, { 150, 140, 220 }, 18, { 120, 120, 190 } },   /* storm, lit by lightning */
};

static sprite_t *s_sprites[SP_COUNT];

/* The sprite, built on first use. NULL if there is no memory for it; the scene
 * is then drawn without that part. */
static const sprite_t *sprite(int id)
{
    if (s_sprites[id]) return s_sprites[id];
    sprite_t *s;
    switch (id) {
    case SP_SUN_BLOOM:   s = make_sun_bloom(R_SUN); break;
    case SP_SUN_DISC:    s = make_sun_disc(R_SUN); break;
    case SP_SUN_BLOOM_S: s = make_sun_bloom(R_SUN_S); break;
    case SP_SUN_DISC_S:  s = make_sun_disc(R_SUN_S); break;
    case SP_MOON_HALO:   s = make_moon_halo(R_MOON); break;
    case SP_MOON_DISC:   s = make_moon_disc(R_MOON); break;
    case SP_MOON_HALO_S: s = make_moon_halo(R_MOON_S); break;
    case SP_MOON_DISC_S: s = make_moon_disc(R_MOON_S); break;
    case SP_FOG_SUN:     s = make_fog_sun(); break;
    default:
        if (id >= SP_FOG_BAND) {
            s = make_fog_band(id - SP_FOG_BAND);
        } else {
            const cloud_def_t *c = &CLOUDS[id - SP_CLOUD];
            s = make_cloud(c->seed, c->width, c->tone, c->tone_pct / 100.0f, c->shade);
        }
        break;
    }
    s_sprites[id] = s;
    return s;
}

/* A cloud with its top left corner at (x, y) units. */
static void cloud(int id, float x, float y, float opa)
{
    blit(sprite(id), ux(x), uy(y), opa);
}

/* ---------- the moving parts ---------- */

static void sun(bool small, float cx, float cy, float t, float bright)
{
    static const uint8_t ray[3] = { 255, 228, 150 };
    float r = small ? R_SUN_S : R_SUN;

    /* light shafts: they turn slowly and each one flickers in length */
    for (int i = 0; i < 14; i++) {
        float a = i * TAU / 14.0f + t * 0.12f;
        float len = r * (1.7f + ((i & 1) ? 0.2f : 0.55f) + 0.25f * sinf(t * 1.7f + i * 1.9f));
        float r0 = 0.9f * r, ca = cosf(a), sa = sinf(a);
        float a0 = 0.55f * bright * (1.0f - (r0 - 0.8f * r) / (1.9f * r));
        float a1 = 0.55f * bright * clamp01(1.0f - (len - 0.8f * r) / (1.9f * r));
        seg(ux(cx + ca * r0), uy(cy + sa * r0), ux(cx + ca * len), uy(cy + sa * len),
            0.18f * r * PXU, 0.0f, ray, a0, a1, true);
    }
    float breath = 0.5f + 0.5f * sinf(t * 0.9f);
    blit_at(sprite(small ? SP_SUN_BLOOM_S : SP_SUN_BLOOM), cx, cy, bright * (0.5f + 0.12f * breath) / 0.62f);
    blit_at(sprite(small ? SP_SUN_DISC_S : SP_SUN_DISC), cx, cy, 1.0f);
}

static void moon(bool small, float cx, float cy, float t)
{
    float breath = 0.5f + 0.5f * sinf(t * 0.7f);
    blit_at(sprite(small ? SP_MOON_HALO_S : SP_MOON_HALO), cx, cy, (0.26f + 0.1f * breath) / 0.36f);
    blit_at(sprite(small ? SP_MOON_DISC_S : SP_MOON_DISC), cx, cy, 1.0f);
}

typedef struct { float x, y, size, rate, phase; } star_t;
typedef struct { float x, depth, phase, period; } drop_t;
typedef struct { float x, size, phase, period, sway, sway_phase; } flake_t;

#define RAIN_WIND   0.20f       /* slant of the rain, radians */
#define STORM_WIND  0.36f

static star_t  s_stars[14], s_stars_few[7];
static int     s_star_count, s_star_few_count;
static drop_t  s_rain[30], s_storm_rain[40];
static flake_t s_snow[26];
static bool    s_placed;

/* `n` stars scattered over the box, none within `clear` units of (mx, my). */
static int place_stars(star_t *out, uint32_t seed, int n, float mx, float my, float clear)
{
    rng_t r = { seed };
    int count = 0;
    while (count < n) {
        float x = 4.0f + rnd(&r) * 92.0f, y = 2.0f + rnd(&r) * 90.0f;
        if ((x - mx) * (x - mx) + (y - my) * (y - my) < clear * clear) continue;
        star_t *s = &out[count++];
        s->x = x;
        s->y = y;
        s->size = 0.45f + rnd(&r) * 0.8f;
        s->rate = 1.2f + rnd(&r) * 2.6f;
        s->phase = rnd(&r) * TAU;
    }
    return count;
}

static void place_rain(drop_t *out, uint32_t seed, int n, float wind)
{
    rng_t r = { seed };
    float lean = 60.0f * tanf(wind);                /* how far a drop is blown on its way down */
    for (int i = 0; i < n; i++) {
        out[i].depth = 0.45f + rnd(&r) * 0.55f;     /* 1 = nearest: longer, brighter, faster */
        out[i].x = 12.0f + rnd(&r) * 76.0f + lean * 0.6f;
        out[i].phase = rnd(&r);
        out[i].period = 0.78f - 0.32f * out[i].depth;
    }
}

static void place_all(void)
{
    s_star_count = place_stars(s_stars, 5, 14, 50, 50, 32);

    star_t tmp[7];                                  /* above the cloud only */
    int n = place_stars(tmp, 9, 7, 66, 30, 24);
    for (int i = 0; i < n; i++) {
        if (tmp[i].y < 34.0f) s_stars_few[s_star_few_count++] = tmp[i];
    }

    place_rain(s_rain, 3, 30, RAIN_WIND);
    place_rain(s_storm_rain, 8, 40, STORM_WIND);

    rng_t r = { 21 };
    for (int i = 0; i < 26; i++) {
        flake_t *f = &s_snow[i];
        f->size = 0.8f + rnd(&r) * 1.9f;
        f->x = 10.0f + rnd(&r) * 80.0f;
        f->phase = rnd(&r);
        f->period = 5.2f - f->size * 1.1f;          /* big flakes are near, so they fall faster */
        f->sway = 0.7f + rnd(&r) * 0.9f;
        f->sway_phase = rnd(&r) * TAU;
    }
    s_placed = true;
}

static void stars(const star_t *list, int n, float t)
{
    static const uint8_t flare[3] = { 221, 230, 255 };
    for (int i = 0; i < n; i++) {
        const star_t *s = &list[i];
        float a = 0.3f + 0.7f * (0.5f + 0.5f * sinf(t * s->rate + s->phase));
        float x = ux(s->x), y = uy(s->y);
        dot(x, y, s->size * PXU * 1.4f, WHITE, a, false);
        if (s->size > 0.9f) {                       /* the bright ones get a small cross */
            float l = s->size * 3.2f * a * PXU;
            seg(x - l, y, x + l, y, 0.7f, 0.7f, flare, a * 0.5f, a * 0.5f, false);
            seg(x, y - l, x, y + l, 0.7f, 0.7f, flare, a * 0.5f, a * 0.5f, false);
        }
    }
}

/* A shooting star every 7.5 seconds. */
static void meteor(float t)
{
    static const uint8_t c[3] = { 236, 242, 255 };
    float u = fmodf(t, 7.5f) / 0.8f;
    if (u > 1.0f) return;
    float x = 98.0f - u * 38.0f, y = 4.0f + u * 19.0f;
    seg(ux(x), uy(y), ux(x + 17.0f), uy(y - 8.5f), 1.2f, 0.4f, c, 0.95f * sinf(u * 3.14159f), 0.0f, false);
}

/* `pace` < 1 makes it fall faster. Drawn before the cloud, which hides where
 * the drops start. */
static void rain(const drop_t *list, int n, float wind, float t, float pace)
{
    static const uint8_t c[3] = { 205, 228, 255 };
    float sw = sinf(wind), cw = cosf(wind), tw = tanf(wind);
    for (int i = 0; i < n; i++) {
        const drop_t *d = &list[i];
        float p = t / (d->period * pace) + d->phase;
        p -= floorf(p);
        float x = d->x - p * 62.0f * tw, y = 46.0f + p * 62.0f;
        float len = 5.0f + 8.0f * d->depth, width = (0.55f + 0.7f * d->depth) * PXU;
        float a = (0.18f + 0.5f * d->depth) * (p > 0.74f ? (1.0f - p) / 0.26f : 1.0f);
        seg(ux(x), uy(y), ux(x - len * sw), uy(y + len * cw), width, width, c, a, a, false);
    }
}

static void snow(float t)
{
    for (int i = 0; i < 26; i++) {
        const flake_t *f = &s_snow[i];
        float p = t / f->period + f->phase;
        p -= floorf(p);
        float x = ux(f->x + (2.0f + f->size * 1.6f) * sinf(t * f->sway + f->sway_phase));
        float y = uy(46.0f + p * 60.0f);
        float a = (0.45f + 0.2f * f->size) * (p > 0.76f ? (1.0f - p) / 0.24f : 1.0f);
        if (a > 1.0f) a = 1.0f;
        dot(x, y, f->size * PXU * 2.2f, WHITE, a * 0.35f, false);      /* soft edge */
        dot(x, y, f->size * PXU * 1.25f, WHITE, a, false);
    }
}

/* Lightning strikes about every 3.6 s. Returns how bright it is right now
 * (0..1: a flash, a flicker, then it fades) and which strike it is, so each
 * one can have its own shape. */
static float strike(float t, int *which)
{
    int k = (int)(t / 3.6f);
    rng_t r = { (uint32_t)k + 3 };
    float u = t - k * 3.6f - rnd(&r) * 1.4f;
    *which = k;
    if (u < 0.0f)  return 0.0f;
    if (u < 0.06f) return 1.0f;
    if (u < 0.11f) return 0.12f;
    if (u < 0.24f) return 1.0f;
    if (u < 0.58f) return 1.0f - (u - 0.24f) / 0.34f;
    return 0.0f;
}

static void bolt_line(float (*p)[2], int n, float width, const uint8_t c[3], float a)
{
    for (int i = 0; i + 1 < n; i++) {
        seg(ux(p[i][0]), uy(p[i][1]), ux(p[i + 1][0]), uy(p[i + 1][1]), width * PXU, width * PXU, c, a, a, true);
    }
}

/* A jagged bolt from the cloud down, with one branch. */
static void bolt(int which, float bright)
{
    static const uint8_t glow[3] = { 165, 150, 255 }, mid[3] = { 225, 218, 255 };
    enum { N = 7 };
    rng_t r = { 1000u + (uint32_t)which * 17u };
    float end = 40.0f + rnd(&r) * 16.0f;
    float trunk[N + 1][2] = { { 52.0f, 50.0f } }, branch[4][2];
    for (int i = 1; i <= N; i++) {
        float f = (float)i / N;
        trunk[i][0] = 52.0f + (end - 52.0f) * f + (i < N ? (rnd(&r) - 0.5f) * 13.0f : 0.0f);
        trunk[i][1] = 50.0f + f * 55.0f;
    }
    const float *from = trunk[2 + (int)(rnd(&r) * 2.0f)];
    float dir = rnd(&r) < 0.5f ? -1.0f : 1.0f;
    branch[0][0] = from[0];
    branch[0][1] = from[1];
    for (int i = 1; i <= 3; i++) {
        branch[i][0] = from[0] + dir * (4.0f + rnd(&r) * 4.0f) * i;
        branch[i][1] = from[1] + i * (5.0f + rnd(&r) * 3.0f);
    }

    bolt_line(trunk, N + 1, 5.0f, glow, 0.35f * bright);
    bolt_line(branch, 4, 3.0f, glow, 0.35f * bright);
    bolt_line(trunk, N + 1, 1.9f, mid, 0.85f * bright);
    bolt_line(branch, 4, 1.1f, mid, 0.85f * bright);
    bolt_line(trunk, N + 1, 0.9f, WHITE, bright);
    bolt_line(branch, 4, 0.5f, WHITE, bright);
}

static void fog(float t)
{
    blit_at(sprite(SP_FOG_SUN), 52.0f, 34.0f, 1.0f);
    cloud(SP_CLOUD_FOG, 10.0f + 3.0f * sinf(t * TAU / 14.0f), -2.0f, 0.55f);
    for (int i = 0; i < 5; i++) {                   /* the banks slide past each other, thickening and thinning */
        const float *b = FOG[i];
        float x = 50.0f + 14.0f * sinf(t * TAU / b[3] + b[4]);
        blit_at(sprite(SP_FOG_BAND + i), x, b[0], b[5] * (0.8f + 0.2f * sinf(t * TAU / (b[3] * 0.7f) + b[4])));
    }
}

/* Lists the parts of the scene, back to front. */
static void compose(wx_kind_t kind, bool night, float t)
{
    static const uint8_t flash[3] = { 150, 140, 255 };
    float dx;

    switch (kind) {
    case WX_SUNNY:
        if (night) {
            stars(s_stars, s_star_count, t);
            meteor(t);
            moon(false, 50.0f, 50.0f, t);
        } else {
            sun(false, 50.0f, 50.0f, t, 1.0f);
        }
        break;

    case WX_PARTLY:                                 /* the cloud drifts across; the sun dims as it is covered */
        if (night) {
            dx = 5.0f * sinf(t * TAU / 11.0f);
            stars(s_stars_few, s_star_few_count, t);
            moon(true, 66.0f, 30.0f, t);
            cloud(SP_CLOUD_NIGHT, 3.0f - dx, 31.0f, 1.0f);
        } else {
            dx = 5.0f * sinf(t * TAU / 10.0f);
            sun(true, 66.0f, 30.0f, t, 1.0f - 0.3f * (dx + 5.0f) / 10.0f);
            cloud(SP_CLOUD, 3.0f - dx, 31.0f, 1.0f);
        }
        break;

    case WX_CLOUDY:                                 /* three layers, each at its own speed */
        cloud(SP_CLOUD_BACK, 31.0f + 6.0f * sinf(t * TAU / 16.0f), 0.0f, 0.92f);
        cloud(SP_CLOUD_MID, -5.0f - 5.0f * sinf(t * TAU / 12.0f + 1.0f), 13.0f, 1.0f);
        cloud(SP_CLOUD_FRONT, 9.0f + 4.0f * sinf(t * TAU / 9.0f + 2.0f), 31.0f + 0.8f * sinf(t * TAU / 6.0f), 1.0f);
        break;

    case WX_FOG:
        fog(t);
        break;

    case WX_RAIN:
        rain(s_rain, 30, RAIN_WIND, t, 1.0f);
        cloud(SP_CLOUD_RAIN, 2.0f + 1.5f * sinf(t * TAU / 9.0f), -1.0f, 1.0f);
        break;

    case WX_SNOW:
        snow(t);
        cloud(SP_CLOUD_SNOW, 2.0f + 1.5f * sinf(t * TAU / 11.0f), -1.0f, 1.0f);
        break;

    case WX_STORM: {
        int which;
        float bright = strike(t, &which);
        if (bright > 0.01f) dot(ux(50.0f), uy(42.0f), 62.0f, flash, 0.2f * bright, true);     /* the sky lights up */
        rain(s_storm_rain, 40, STORM_WIND, t, 0.8f);
        if (bright > 0.01f) bolt(which, bright);
        cloud(SP_CLOUD_STORM, 2.0f, -1.0f, 1.0f);
        if (bright > 0.01f) cloud(SP_CLOUD_LIT, 2.0f, -1.0f, bright * 0.9f);
        break;
    }
    }
}

wx_rect_t wx_scene_render(uint16_t *out, int stride, int dither_x, int dither_y, const uint16_t *bg,
                          wx_kind_t kind, bool night, uint32_t ms, bool fresh)
{
    static wx_rect_t last = { 0, 0, -1, -1 };       /* what the previous frame drew on */
    float t = (float)(ms % 3600000u) / 1000.0f;     /* seconds; a float stays precise for an hour */

    if (!s_placed) place_all();
    if (fresh) last = (wx_rect_t){ 0, 0, W - 1, H - 1 };

    s_part_count = 0;
    s_drawn = (wx_rect_t){ W, H, -1, -1 };
    compose(kind, night, t);

    /* the picture changes where this frame draws, and where the previous one
     * drew, which has to go back to the background */
    wx_rect_t now = s_drawn, changed = s_drawn;
    if (last.x2 >= last.x1) {
        if (last.x1 < changed.x1) changed.x1 = last.x1;
        if (last.y1 < changed.y1) changed.y1 = last.y1;
        if (last.x2 > changed.x2) changed.x2 = last.x2;
        if (last.y2 > changed.y2) changed.y2 = last.y2;
    }
    last = now;
    if (changed.x2 < changed.x1) return changed;

    size_t span = (size_t)(changed.x2 - changed.x1 + 1) * 3 * sizeof(uint16_t);
    for (int top = changed.y1; top <= changed.y2; top += STRIP) {
        s_top = top;
        s_rows = changed.y2 - top + 1 < STRIP ? changed.y2 - top + 1 : STRIP;
        for (int r = 0; r < s_rows; r++) {
            memcpy(s_strip + (r * W + changed.x1) * 3, bg + ((size_t)(top + r) * W + changed.x1) * 3, span);
        }
        for (int i = 0; i < s_part_count; i++) {
            const part_t *p = &s_parts[i];
            if (p->y2 < top || p->y1 >= top + s_rows) continue;
            if (p->kind == PART_SPRITE)    run_sprite(p);
            else if (p->kind == PART_LINE) run_line(p);
            else                           run_dot(p);
        }
        for (int r = 0; r < s_rows; r++) {
            const uint16_t *c = s_strip + (r * W + changed.x1) * 3;
            uint16_t *o = out + (size_t)(top + r) * stride + changed.x1;
            for (int x = changed.x1; x <= changed.x2; x++, c += 3) {
                *o++ = dither565(c[0], c[1], c[2], x + dither_x, top + r + dither_y);
            }
        }
    }
    return changed;
}
