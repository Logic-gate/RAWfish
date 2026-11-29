/* grain.c -- see grain.h. */
#define _POSIX_C_SOURCE 200809L
#include "grain.h"

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

static const char *const size_names[GRAIN_SIZES] = { "100", "400", "1600", "3200" };
/* mean grain radius, picture heights: a 35 mm frame is 24 mm high, a
 * visible grain clump some 7 (ISO 100) to 45 um (3200 pushed) */
static const float size_radius[GRAIN_SIZES] = { 0.0003f, 0.0006f, 0.0011f, 0.0018f };

const char *grain_size_name(int kind) { return kind >= 0 && kind < GRAIN_SIZES ? size_names[kind] : ""; }
int grain_size_find(const char *name)
{
    int i;
    for (i = 0; name && i < GRAIN_SIZES; ++i) if (!strcmp(name, size_names[i])) return i;
    return -1;
}
float grain_radius(int kind) { return size_radius[kind >= 0 && kind < GRAIN_SIZES ? kind : 1]; }

/* --- the tile ------------------------------------------------------------- */
static pthread_once_t once = PTHREAD_ONCE_INIT;
static float *levels[GRAIN_LEVELS];
static uint8_t *tile8;

static uint64_t rs = 0x9e3779b97f4a7c15ull;            /* fixed: the same tile everywhere */
static double urand(void)
{
    rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17;
    return (double)(rs >> 11) * (1.0 / 9007199254740992.0);
}
static double gauss(void)
{
    double a = urand(), b = urand();
    if (a < 1e-12) a = 1e-12;
    return sqrt(-2.0 * log(a)) * cos(6.283185307179586 * b);
}

static void build(void)
{
    const int n = GRAIN_TILE;
    const double sigma = 0.5, r0 = GRAIN_DISC_RADIUS;
    const double er2 = r0 * r0 * exp(sigma * sigma);   /* E[r^2], the mean radius r0 */
    const long discs = (long)(-log(0.5) * n * (double)n / (3.141592653589793 * er2));   /* about half covered */
    float *free_ = malloc(sizeof(float) * (size_t)n * n), *tmp;   /* the part not covered */
    long d;
    int x, y, L;
    double sum = 0, sq = 0;
    if (!free_) return;
    for (x = 0; x < n * n; ++x) free_[x] = 1.0f;
    for (d = 0; d < discs; ++d) {
        const double cx = urand() * n, cy = urand() * n;
        const double r = r0 * exp(sigma * gauss() - 0.5 * sigma * sigma);
        const int x0 = (int)floor(cx - r - 1), x1 = (int)ceil(cx + r + 1);
        const int y0 = (int)floor(cy - r - 1), y1 = (int)ceil(cy + r + 1);
        int xx, yy;
        for (yy = y0; yy <= y1; ++yy) for (xx = x0; xx <= x1; ++xx) {
            const double dx = xx + 0.5 - cx, dy = yy + 0.5 - cy;
            double a = r + 0.5 - sqrt(dx * dx + dy * dy);   /* the disc's share of the texel */
            if (a <= 0) continue;
            if (a > 1) a = 1;
            {
                float *p = &free_[(size_t)((yy % n + n) % n) * n + (size_t)((xx % n + n) % n)];
                *p *= (float)(1.0 - a);                      /* the union */
            }
        }
    }
    /* the emulsion's scatter and the print's softness: a Gaussian blur of
     * GRAIN_BLUR texels, separable, wrapping */
    tmp = malloc(sizeof(float) * (size_t)n * n);
    if (!tmp) { free(free_); return; }
    {
        float w[13], ws = 0;
        float *row = malloc(sizeof(float) * (size_t)n);
        int i;
        if (!row) { free(free_); free(tmp); return; }
        for (i = -6; i <= 6; ++i) { w[i + 6] = expf(-0.5f * (float)(i * i) / (GRAIN_BLUR * GRAIN_BLUR)); ws += w[i + 6]; }
        for (i = 0; i < 13; ++i) w[i] /= ws;
        for (y = 0; y < n; ++y) for (x = 0; x < n; ++x) {      /* along the rows, coverage = 1 - free */
            float a = 0;
            for (i = -6; i <= 6; ++i) a += w[i + 6] * (1.0f - free_[(size_t)y * n + (size_t)((x + i + n) % n)]);
            tmp[(size_t)y * n + x] = a;
        }
        for (x = 0; x < n; ++x) {                               /* along the columns */
            for (y = 0; y < n; ++y) {
                float a = 0;
                for (i = -6; i <= 6; ++i) a += w[i + 6] * tmp[(size_t)((y + i + n) % n) * n + x];
                row[y] = a;
            }
            for (y = 0; y < n; ++y) tmp[(size_t)y * n + x] = row[y];
        }
        free(row);
    }
    free(free_);
    for (x = 0; x < n * n; ++x) { sum += tmp[x]; sq += (double)tmp[x] * tmp[x]; }
    {
        const double m = sum / ((double)n * n), sd = sqrt(sq / ((double)n * n) - m * m);
        for (x = 0; x < n * n; ++x) tmp[x] = (float)((tmp[x] - m) / (sd > 1e-9 ? sd : 1.0));
    }
    levels[0] = tmp;
    for (L = 1; L < GRAIN_LEVELS; ++L) {
        const int m = n >> L, pm = m * 2;
        float *lv = malloc(sizeof(float) * (size_t)m * m);
        const float *p = levels[L - 1];
        if (!lv) return;
        for (y = 0; y < m; ++y) for (x = 0; x < m; ++x)
            lv[(size_t)y * m + x] = 0.25f * (p[(size_t)(2 * y) * pm + 2 * x] + p[(size_t)(2 * y) * pm + 2 * x + 1]
                                           + p[(size_t)(2 * y + 1) * pm + 2 * x] + p[(size_t)(2 * y + 1) * pm + 2 * x + 1]);
        levels[L] = lv;
    }
    tile8 = malloc((size_t)n * n);
    if (tile8) for (x = 0; x < n * n; ++x) {
        const float v = 128.0f + 32.0f * levels[0][x];
        tile8[x] = (uint8_t)(v <= 0 ? 0 : v >= 255 ? 255 : v + 0.5f);
    }
}
const uint8_t *grain_tile8(void) { pthread_once(&once, build); return tile8; }
const float *grain_level(int level)
{
    pthread_once(&once, build);
    return level >= 0 && level < GRAIN_LEVELS ? levels[level] : NULL;
}

/* --- reading it ----------------------------------------------------------- */
/* a seed's hash to 0..1, as the GPU's (a few integer steps, then exact in a float) */
static float hash01(unsigned s, unsigned k)
{
    uint32_t h = s * 2654435761u + k * 40503u + 0x6a09e667u;
    h ^= h >> 15; h *= 2246822519u; h ^= h >> 13; h *= 3266489917u; h ^= h >> 16;
    return (float)(h >> 8) / 16777216.0f;
}
void grain_readings(unsigned seed, float angle[4], float shift[4][2])
{
    static const float base[4] = { 0.0f, 1.0471976f, 2.3561945f, 3.6651914f };   /* 0, 60, 135, 210 degrees */
    int i;
    for (i = 0; i < 4; ++i) {
        angle[i] = base[i];
        shift[i][0] = floorf(hash01(seed, 2u * i) * GRAIN_TILE);
        shift[i][1] = floorf(hash01(seed, 2u * i + 1u) * GRAIN_TILE);
    }
}

int grain_view(grain_view_t *gv, int kind, int frame_h, unsigned seed)
{
    const float texel = grain_radius(kind) / GRAIN_TEXEL_RADII;
    float lod = frame_h > 0 ? log2f((1.0f / frame_h) / texel) : 0.0f;   /* a pixel, in level-0 texels (log2) */
    int L, n, x, y;
    float f;
    const float *a, *b;
    memset(gv, 0, sizeof *gv);
    if (!grain_level(0)) return -1;
    if (lod < 0) lod = 0;
    if (lod > GRAIN_LEVELS - 2) lod = GRAIN_LEVELS - 2;
    L = (int)floorf(lod); f = lod - L;
    n = GRAIN_TILE >> L;
    a = levels[L]; b = levels[L + 1];
    gv->img = malloc(sizeof(float) * (size_t)n * n);
    if (!gv->img) return -1;
    for (y = 0; y < n; ++y) for (x = 0; x < n; ++x) {      /* level L, blended towards L + 1 (bilinear) */
        const int m = n / 2;
        const float sx = (x + 0.5f) * 0.5f - 0.5f, sy = (y + 0.5f) * 0.5f - 0.5f;
        const int ix = (int)floorf(sx), iy = (int)floorf(sy);
        const float wx = sx - ix, wy = sy - iy;
        const int x0 = (ix % m + m) % m, x1 = (ix + 1) % m, y0 = (iy % m + m) % m, y1 = (iy + 1) % m;
        const float up = (1 - wy) * ((1 - wx) * b[(size_t)y0 * m + x0] + wx * b[(size_t)y0 * m + x1])
                       + wy * ((1 - wx) * b[(size_t)y1 * m + x0] + wx * b[(size_t)y1 * m + x1]);
        gv->img[(size_t)y * n + x] = a[(size_t)y * n + x] + f * (up - a[(size_t)y * n + x]);
    }
    gv->n = n;
    gv->texel = texel;
    gv->scale = (float)(1 << L);
    grain_readings(seed, gv->angle, gv->shift);
    grain_view_turns(gv);
    return 0;
}
void grain_view_turns(grain_view_t *gv)
{
    int i;
    for (i = 0; i < 4; ++i) { gv->cs[i][0] = cosf(gv->angle[i]); gv->cs[i][1] = sinf(gv->angle[i]); }
}
void grain_view_free(grain_view_t *gv) { free(gv->img); gv->img = NULL; }

static float read1(const grain_view_t *gv, float tx, float ty)   /* level-0 texels, wrapping, bilinear */
{
    const int n = gv->n;
    const float sx = tx / gv->scale - 0.5f, sy = ty / gv->scale - 0.5f;
    const float fx = floorf(sx), fy = floorf(sy), wx = sx - fx, wy = sy - fy;
    const long ix = (long)fx, iy = (long)fy;
    const int x0 = (int)(((ix % n) + n) % n), y0 = (int)(((iy % n) + n) % n);
    const int x1 = (x0 + 1) & (n - 1), y1 = (y0 + 1) & (n - 1);
    const float *p = gv->img;
    return (1 - wy) * ((1 - wx) * p[(size_t)y0 * n + x0] + wx * p[(size_t)y0 * n + x1])
         + wy * ((1 - wx) * p[(size_t)y1 * n + x0] + wx * p[(size_t)y1 * n + x1]);
}
void grain_read(const grain_view_t *gv, float x, float y, float *mono, float *ca, float *cb)
{
    const float px = x / gv->texel, py = y / gv->texel;
    float r[4];
    int i;
    for (i = 0; i < 4; ++i) {
        const float c = gv->cs[i][0], s = gv->cs[i][1];
        r[i] = read1(gv, c * px - s * py + gv->shift[i][0], s * px + c * py + gv->shift[i][1]);
    }
    *mono = 0.8f * r[0] + 0.6f * r[1];
    *ca = r[2]; *cb = r[3];
}

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
float grain_weight(float l)
{
    if (l < 0.55f) {
        const float t = clampf((l - 0.02f) / 0.53f, 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    } else {
        const float t = clampf((l - 0.55f) / 0.45f, 0.0f, 1.0f);
        return 1.0f - 0.7f * t * t;
    }
}
void grain_colour(float s, float mono, float ca, float cb, const float in[3], float out[3])
{
    const float c0 = clampf(in[0], 0, 1), c1 = clampf(in[1], 0, 1), c2 = clampf(in[2], 0, 1);
    const float l = 0.299f * c0 + 0.587f * c1 + 0.114f * c2;
    const float mx = c0 > c1 ? (c0 > c2 ? c0 : c2) : (c1 > c2 ? c1 : c2);
    const float mn = c0 < c1 ? (c0 < c2 ? c0 : c2) : (c1 < c2 ? c1 : c2);
    const float a = GRAIN_AMOUNT * s * grain_weight(l), k = GRAIN_CHROMA * (mx - mn);
    out[0] = c0 + a * (mono + k * ca);
    out[1] = c1 + a * (mono - 0.5f * k * (ca + cb));
    out[2] = c2 + a * (mono + k * cb);
}
/* About the grain's size whatever the strength (patch 0621; it followed
 * the strength until then, and from 0619 reached only 0.3 x the radius,
 * so detail finer than a grain stayed): as on film, nothing much finer
 * than a grain clump is recorded. A Gaussian of 0.6 x the radius keeps
 * about 2/3 of a detail a grain wide, a tenth of one half that. */
float grain_soft_px(int kind, int frame_h) { return 0.6f * grain_radius(kind) * (float)frame_h; }
