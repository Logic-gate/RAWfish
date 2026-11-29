/* looks.c -- see looks.h. */
#define _POSIX_C_SOURCE 200809L
#include "looks.h"

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int looks_active(const looks_t *lk)
{
    return lk && ((lk->lut && lk->lut->rgb && lk->lut_strength > 0) || lk->bleach > 0 || lk->vignette > 0 ||
                  lk->grain > 0 || lk->soft > 0 || lk->super8 > 0 || lk->super8_on || lk->leaks > 0 ||
                  lk->tone > 0 || lk->split > 0);
}
static int pixel_pass(const looks_t *lk)
{
    return (lk->lut && lk->lut->rgb && lk->lut_strength > 0) || lk->bleach > 0 || lk->vignette > 0 || lk->grain > 0
           || lk->super8 > 0 || lk->super8_on || lk->leaks > 0 || lk->tone > 0 || lk->split > 0;
}

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float smoothstepf(float e0, float e1, float x)
{
    float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

/* The grain of size `kind` at strength s (0..1 of the model's full one)
 * added to c at (u, v), read from gv (NULL: level 0, as a large picture,
 * its readings from seed). */
static void grain_at(const grain_view_t *gv, int kind, unsigned seed, float aspect, float s, float u, float v, float c[3])
{
    float mono, ca, cb;
    grain_view_t g0;
    if (!gv) {
        memset(&g0, 0, sizeof g0);
        g0.texel = grain_radius(kind) / GRAIN_TEXEL_RADII;
        g0.scale = 1.0f; g0.n = GRAIN_TILE;
        g0.img = (float *)grain_level(0);
        grain_readings(seed, g0.angle, g0.shift);
        grain_view_turns(&g0);
        gv = &g0;
    }
    if (!gv->img) return;
    grain_read(gv, u * (aspect > 0.0f ? aspect : 1.0f), v, &mono, &ca, &cb);
    grain_colour(s, mono, ca, cb, c, c);
}

void looks_colour(const looks_t *lk, const float in[3], float u, float v, float out[3])
{
    float c[3] = { clampf(in[0], 0, 1), clampf(in[1], 0, 1), clampf(in[2], 0, 1) };
    int k;
    if (lk->lut && lk->lut->rgb && lk->lut_strength > 0) {     /* the colour table */
        float t[3], s = (lk->lut_strength > 100 ? 100 : lk->lut_strength) / 100.0f;
        lut3d_sample(lk->lut, c[0], c[1], c[2], t);
        for (k = 0; k < 3; ++k) c[k] += s * (t[k] - c[k]);
    }
    if (lk->tone > 0) {                                        /* the toning */
        float mid[3];
        tones_mid(lk->tone_kind, mid);
        tones_duotone(mid, (lk->tone > 100 ? 100 : lk->tone) / 100.0f, c, c);
    }
    if (lk->split > 0) {                                       /* the split toning */
        float sh[3], li[3];
        tones_split_pushes(lk->split_kind, sh, li);
        tones_split(sh, li, (lk->split > 100 ? 100 : lk->split) / 100.0f, c, c);
    }
    if (lk->bleach > 0) {                                      /* the bleach bypass */
        float s = (lk->bleach > 100 ? 100 : lk->bleach) / 100.0f;
        float lum = 0.2125f * c[0] + 0.7154f * c[1] + 0.0721f * c[2];
        float sw = clampf(10.0f * (lum - 0.45f), 0.0f, 1.0f);
        for (k = 0; k < 3; ++k) {
            float mul = 2.0f * c[k] * lum, scr = 1.0f - 2.0f * (1.0f - lum) * (1.0f - c[k]);
            float b = mul + sw * (scr - mul);
            c[k] += s * (b - c[k]);
        }
    }
    if (lk->vignette > 0) {                                    /* the vignette */
        float s = (lk->vignette > 100 ? 100 : lk->vignette) / 100.0f;
        float x = (u - 0.5f) * 2.0f, y = (v - 0.5f) * 2.0f;
        float d = sqrtf(x * x + y * y) * 0.70710678f;
        float f = 1.0f - 0.8f * s * smoothstepf(0.4f, 1.0f, d);
        for (k = 0; k < 3; ++k) c[k] *= f;
    }
    if (lk->leaks > 0)                                         /* the light leaks */
        leaks_colour(&lk->lf, (lk->leaks > 100 ? 100 : lk->leaks) / 100.0f, c, u, v,
                     lk->aspect > 0.0f ? lk->aspect : 4.0f / 3.0f, c);
    if (lk->grain > 0)                                         /* the film grain (grain.h), at most GRAIN_FILTER_MAX */
        grain_at(lk->gv, lk->grain_size, lk->seed, lk->aspect,
                 (lk->grain > 100 ? 100 : lk->grain) / 100.0f * GRAIN_FILTER_MAX, u, v, c);
    if (lk->super8 > 0)                                        /* the Super 8 film's grain, the coarsest (patch 0619) */
        grain_at(lk->gv8, GRAIN_SUPER8_SIZE, lk->seed ^ 0x9e3779b9u, lk->aspect,
                 (lk->super8 > 100 ? 100 : lk->super8) / 100.0f * GRAIN_SUPER8, u, v, c);
    if (lk->super8 > 0 || lk->super8_on)                       /* the Super 8 film, last (its gate even at 0 %) */
        super8_colour(&lk->s8, (lk->super8 > 100 ? 100 : lk->super8) / 100.0f, c, u, v,
                      lk->aspect > 0.0f ? lk->aspect : 4.0f / 3.0f, c);
    for (k = 0; k < 3; ++k) out[k] = c[k];
}

static uint8_t to_byte(float v) { return v <= 0.0f ? 0 : v >= 255.0f ? 255 : (uint8_t)(v + 0.5f); }

/* --- the soft focus ------------------------------------------------------ */
/* One box blur of radius r along the rows (dx 1) or the columns of a plane
 * w x h, from src into dst (edges: the last pixel repeated). */
static void box_pass(const uint8_t *src, uint8_t *dst, int w, int h, int r, int along_rows)
{
    const int n = along_rows ? w : h, lines = along_rows ? h : w;
    const size_t step = along_rows ? 1 : (size_t)w, next = along_rows ? (size_t)w : 1;
    const int win = 2 * r + 1;
    int line, i;
    for (line = 0; line < lines; ++line) {
        const uint8_t *s = src + (size_t)line * next;
        uint8_t *d = dst + (size_t)line * next;
        int sum = 0;
        for (i = -r; i <= r; ++i) sum += s[(size_t)(i < 0 ? 0 : i >= n ? n - 1 : i) * step];
        for (i = 0; i < n; ++i) {
            int in = i + r + 1, out = i - r;
            d[(size_t)i * step] = (uint8_t)((sum + win / 2) / win);
            sum += s[(size_t)(in >= n ? n - 1 : in) * step] - s[(size_t)(out < 0 ? 0 : out) * step];
        }
    }
}
/* A plane blurred twice (about a Gaussian) into blur, then mixed into p at
 * mix 0..1. tmp: a scratch plane of the same size. */
static void soften_plane(uint8_t *p, uint8_t *blur, uint8_t *tmp, int w, int h, int r, float mix)
{
    size_t i, n = (size_t)w * h;
    const int m = (int)(mix * 256.0f + 0.5f);
    if (r < 1) return;
    box_pass(p, tmp, w, h, r, 1);    box_pass(tmp, blur, w, h, r, 0);
    box_pass(blur, tmp, w, h, r, 1); box_pass(tmp, blur, w, h, r, 0);
    for (i = 0; i < n; ++i) p[i] = (uint8_t)(p[i] + (((int)blur[i] - (int)p[i]) * m) / 256);
}
static int soften(ir_yuv_t *f, int soft)
{
    const int cw = f->w / 2, ch = f->h / 2, r = f->w / 250, rc = r / 2 > 0 ? r / 2 : 1;
    const float mix = 0.75f * (soft > 100 ? 100 : soft) / 100.0f;
    uint8_t *blur = malloc((size_t)f->w * f->h), *tmp = malloc((size_t)f->w * f->h);
    if (!blur || !tmp) { free(blur); free(tmp); return -2; }
    soften_plane(f->y, blur, tmp, f->w, f->h, r > 0 ? r : 1, mix);
    soften_plane(f->u, blur, tmp, cw, ch, rc, mix);
    soften_plane(f->v, blur, tmp, cw, ch, rc, mix);
    free(blur); free(tmp);
    return 0;
}

/* The blur under a coarse grain: about a Gaussian of sigma ~ rb pixels (two
 * box blurs), mixed in fully; a fraction of a pixel by a partial mix. */
static int soften_r(ir_yuv_t *f, float rb)
{
    const int r = (int)ceilf(rb), cw = f->w / 2, ch = f->h / 2;
    const float mix = rb / (float)r;
    const int rc = (int)ceilf(rb * 0.5f);
    uint8_t *blur = malloc((size_t)f->w * f->h), *tmp = malloc((size_t)f->w * f->h);
    if (!blur || !tmp) { free(blur); free(tmp); return -2; }
    soften_plane(f->y, blur, tmp, f->w, f->h, r, mix);
    soften_plane(f->u, blur, tmp, cw, ch, rc, (rb * 0.5f) / (float)rc);
    soften_plane(f->v, blur, tmp, cw, ch, rc, (rb * 0.5f) / (float)rc);
    free(blur); free(tmp);
    return 0;
}

typedef struct {
    const looks_t *lk;
    ir_yuv_t *f;
    int by0, by1;
} job_t;

/* One band of 2x2 blocks, as lut3d.c's apply_job: the change at the colour
 * clamped to the cube is added to the colour as it is. */
static void *apply_job(void *arg)
{
    job_t *j = arg;
    ir_yuv_t *f = j->f;
    const int cw = f->w / 2;
    const float iw = 1.0f / (float)f->w, ih = 1.0f / (float)f->h;
    int bx, by, dy, dx, k;
    for (by = j->by0; by < j->by1; ++by) {
        uint8_t *up = f->u + (size_t)by * cw, *vp = f->v + (size_t)by * cw;
        for (bx = 0; bx < cw; ++bx) {
            const float u = up[bx] - 128.0f, v = vp[bx] - 128.0f;
            const float cr = 1.402f * v, cg = -0.344136f * u - 0.714136f * v, cb = 1.772f * u;
            float su = 0.0f, sv = 0.0f;
            for (dy = 0; dy < 2; ++dy) {
                const int y = by * 2 + dy;
                uint8_t *yp = f->y + (size_t)y * f->w + bx * 2;
                for (dx = 0; dx < 2; ++dx) {
                    const int x = bx * 2 + dx;
                    const float yv = yp[dx];
                    float rgb[3] = { yv + cr, yv + cg, yv + cb }, c[3], o[3];
                    for (k = 0; k < 3; ++k) c[k] = clampf(rgb[k] / 255.0f, 0.0f, 1.0f);
                    looks_colour(j->lk, c, ((float)x + 0.5f) * iw, ((float)y + 0.5f) * ih, o);
                    for (k = 0; k < 3; ++k) rgb[k] += (o[k] - c[k]) * 255.0f;
                    yp[dx] = to_byte(0.299f * rgb[0] + 0.587f * rgb[1] + 0.114f * rgb[2]);
                    su += -0.168736f * rgb[0] - 0.331264f * rgb[1] + 0.5f * rgb[2];
                    sv += 0.5f * rgb[0] - 0.418688f * rgb[1] - 0.081312f * rgb[2];
                }
            }
            up[bx] = to_byte(su * 0.25f + 128.0f);
            vp[bx] = to_byte(sv * 0.25f + 128.0f);
        }
    }
    return NULL;
}

int looks_apply_yuv(const looks_t *lk, ir_yuv_t *f)
{
    job_t jobs[8];
    pthread_t th[8];
    int started[8] = { 0 };
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    int n = ncpu < 1 ? 1 : ncpu > 8 ? 8 : (int)ncpu, k, ch;
    looks_t l2;
    grain_view_t gv, gv8;
    memset(&gv, 0, sizeof gv);
    memset(&gv8, 0, sizeof gv8);
    if (!lk || !f || !f->y || !f->u || !f->v || f->w < 2 || f->h < 2 || (f->w & 1) || (f->h & 1)) return -1;
    if (!looks_active(lk)) return 0;
    if (lk->soft > 0 && soften(f, lk->soft)) return -2;      /* first: as the lens would */
    if (lk->grain > 0) {                                      /* the softness under the grain */
        const float rb = grain_soft_px(lk->grain_size, (lk->grain > 100 ? 100 : lk->grain) / 100.0f * GRAIN_FILTER_MAX, f->h);
        if (rb > 0.25f && soften_r(f, rb)) return -2;
    }
    if (!pixel_pass(lk)) return 0;
    l2 = *lk;
    l2.aspect = (float)f->w / (float)f->h;                    /* the grain's place */
    if (lk->grain > 0) {
        if (grain_view(&gv, lk->grain_size, f->h, lk->seed)) return -2;
        l2.gv = &gv;
    }
    if (lk->super8 > 0) {                                     /* the Super 8 film's grain */
        if (grain_view(&gv8, GRAIN_SUPER8_SIZE, f->h, lk->seed ^ 0x9e3779b9u)) { grain_view_free(&gv); return -2; }
        l2.gv8 = &gv8;
    }
    ch = f->h / 2;
    for (k = 0; k < n; ++k) {
        jobs[k].lk = &l2; jobs[k].f = f;
        jobs[k].by0 = (int)((long)ch * k / n);
        jobs[k].by1 = (int)((long)ch * (k + 1) / n);
        if (k > 0) started[k] = pthread_create(&th[k], NULL, apply_job, &jobs[k]) == 0;
    }
    apply_job(&jobs[0]);
    for (k = 1; k < n; ++k) {
        if (started[k]) pthread_join(th[k], NULL);
        else apply_job(&jobs[k]);
    }
    grain_view_free(&gv);
    grain_view_free(&gv8);
    return 0;
}
