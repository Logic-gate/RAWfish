/* devfinish.h -- the last two steps of Develop, those that look at a pixel's
 * neighbours: the local contrast and the sharpness. On the finished frame's lightness
 * (CIE L*, from its Y plane), after the noise filter and the lens fix, which they
 * would otherwise make the work of harder. The colours are left alone.
 *
 * Local contrast: darktable's module of that name, a local Laplacian filter (S. Paris,
 * S. Hasinoff, J. Kautz, 2011; fast version M. Aubry et al., 2014). The picture is
 * taken apart in details of every size; those that are small in height are made
 * stronger, an edge is left as it is, so nothing shows around it. Its two other
 * settings, the shadows and the highlights, stay neutral: the tones are the zones'
 * business. A large frame is worked on at half its size, only what is to be added
 * being brought back to full size: the finest detail is the sharpness's.
 *
 * Sharpness: darktable's "sharpen", an unsharp mask: what a pixel has more or less than
 * the blur around it (2 pixels), once over a threshold of 0.5 of 100, is
 * added again. Its strength is the whole photo's plus the zone's (devtone.h).
 *
 * Both written again from darktable 4.6's source. */
#ifndef INDRAW_DEVFINISH_H
#define INDRAW_DEVFINISH_H
#include "devtone.h"
#include "hdrmerge.h"            /* hdr_parallel */
#include <stdint.h>
#include <stdlib.h>

#define DEVF_LEVELS 16
#define DEVF_STEPS 6             /* how many brightnesses the filter is run at */
#define DEVF_SIGMA 0.5f          /* up to which height, of 1, a difference is a detail: darktable's default */
#define DEVF_RADIUS 2.0
#define DEVF_THRESHOLD 0.005f

/* ---- a pyramid: each floor half the one under it, blurred 1 4 6 4 1 ---------- */
typedef struct { const float *in; float *out; int w, h; float g, clarity; const float *v; float *add; int fail; } devf_job_t;
static inline int devf_half(int n) { return (n + 1) / 2; }
static inline int devf_in(int i, int n) { return i < 0 ? 0 : i >= n ? n - 1 : i; }

static inline void devf_reduce_rows(void *p, int j0, int j1)
{
    devf_job_t *q = p;
    const int w = q->w, h = q->h, cw = devf_half(w);
    float *t = malloc((size_t)w * sizeof(float));
    int i, j;
    if (!t) { q->fail = 1; return; }
    for (j = j0; j < j1; ++j) {
        const float *a = q->in + (size_t)devf_in(2 * j - 2, h) * w, *b = q->in + (size_t)devf_in(2 * j - 1, h) * w, *c = q->in + (size_t)devf_in(2 * j, h) * w,
                    *d = q->in + (size_t)devf_in(2 * j + 1, h) * w, *e = q->in + (size_t)devf_in(2 * j + 2, h) * w;
        float *o = q->out + (size_t)j * cw;
        for (i = 0; i < w; ++i) t[i] = (a[i] + e[i] + 4 * (b[i] + d[i]) + 6 * c[i]) * (1 / 256.0f);
        for (i = 0; i < cw; ++i) {
            const int x = 2 * i;
            o[i] = x >= 2 && x < w - 2 ? t[x - 2] + t[x + 2] + 4 * (t[x - 1] + t[x + 1]) + 6 * t[x]
                 : t[devf_in(x - 2, w)] + t[devf_in(x + 2, w)] + 4 * (t[devf_in(x - 1, w)] + t[devf_in(x + 1, w)]) + 6 * t[devf_in(x, w)];
        }
    }
    free(t);
}
/* A row of the floor above (cw x ch), brought back to this one's w pixels: r. t: cw floats. */
static inline void devf_expand_row(const float *c, int w, int h, int j, float *t, float *r)
{
    const int cw = devf_half(w), ch = devf_half(h), k = j / 2;
    const float *a, *b = c + (size_t)k * cw, *d = c + (size_t)devf_in(k + 1, ch) * cw;
    int i;
    if (j & 1) for (i = 0; i < cw; ++i) t[i] = 0.5f * (b[i] + d[i]);
    else { a = c + (size_t)devf_in(k - 1, ch) * cw; for (i = 0; i < cw; ++i) t[i] = 0.125f * (a[i] + d[i]) + 0.75f * b[i]; }
    for (i = 0; i < w; ++i) {
        const int m = i / 2, n = devf_in(m + 1, cw);
        r[i] = i & 1 ? 0.5f * (t[m] + t[n]) : 0.125f * (t[devf_in(m - 1, cw)] + t[n]) + 0.75f * t[m];
    }
}
/* The picture as seen from the brightness g: the small differences from it stronger. */
static inline void devf_remap_rows(void *p, int j0, int j1)
{
    devf_job_t *q = p;
    size_t i;
    for (i = (size_t)j0 * q->w; i < (size_t)j1 * q->w; ++i) {
        const float c = q->in[i] - q->g;
        q->out[i] = q->in[i] + q->clarity * c * expf(-c * c * (1.5f / (DEVF_SIGMA * DEVF_SIGMA)));
    }
}
/* One floor's details at that brightness, added where the picture is near it. in: the
 * floor of this brightness, out: the one above it, v: the picture's own floor. */
static inline void devf_gather_rows(void *p, int j0, int j1)
{
    devf_job_t *q = p;
    const int w = q->w;
    float *t = malloc((size_t)2 * w * sizeof(float)), *r = t + w;
    int i, j;
    if (!t) { q->fail = 1; return; }
    for (j = j0; j < j1; ++j) {
        const float *f = q->in + (size_t)j * w, *v = q->v + (size_t)j * w;
        float *a = q->add + (size_t)j * w;
        devf_expand_row(q->out, w, q->h, j, t, r);
        for (i = 0; i < w; ++i) {
            const float lo = 0.5f / DEVF_STEPS, hi = 1 - lo, x = v[i] < lo ? lo : v[i] > hi ? hi : v[i], k = 1 - fabsf(x - q->g) * DEVF_STEPS;
            if (k > 0) a[i] += k * (f[i] - r[i]);
        }
    }
    free(t);
}
static inline void devf_sum_rows(void *p, int j0, int j1)          /* add += the floor above it */
{
    devf_job_t *q = p;
    float *t = malloc((size_t)2 * q->w * sizeof(float)), *r = t + q->w;
    int i, j;
    if (!t) { q->fail = 1; return; }
    for (j = j0; j < j1; ++j) {
        float *a = q->add + (size_t)j * q->w;
        devf_expand_row(q->in, q->w, q->h, j, t, r);
        for (i = 0; i < q->w; ++i) a[i] += r[i];
    }
    free(t);
}
/* l, w x h lightnesses of 0..1, to what the filter adds to each. 0; -1 memory. */
static inline int devf_local(float *l, int w, int h, float clarity, int nt)
{
    float *v[DEVF_LEVELS], *b[DEVF_LEVELS], *o[DEVF_LEVELS], *all;
    int W[DEVF_LEVELS], H[DEVF_LEVELS], n = 1, k, i, rc = -1;
    size_t total = 0, p;
    devf_job_t q;
    memset(&q, 0, sizeof q);
    W[0] = w; H[0] = h;
    while (n < DEVF_LEVELS && W[n - 1] >= 8 && H[n - 1] >= 8) { W[n] = devf_half(W[n - 1]); H[n] = devf_half(H[n - 1]); ++n; }
    for (i = 0; i < n; ++i) total += (size_t)W[i] * H[i];
    all = calloc(3 * total, sizeof(float));
    if (!all) return -1;
    v[0] = all; b[0] = all + total; o[0] = b[0] + total;
    for (i = 1; i < n; ++i) { p = (size_t)W[i - 1] * H[i - 1]; v[i] = v[i - 1] + p; b[i] = b[i - 1] + p; o[i] = o[i - 1] + p; }
    memcpy(v[0], l, (size_t)w * h * sizeof(float));
    for (i = 1; i < n; ++i) { q.in = v[i - 1]; q.out = v[i]; q.w = W[i - 1]; q.h = H[i - 1]; hdr_parallel(devf_reduce_rows, &q, H[i], nt); }
    memcpy(o[n - 1], v[n - 1], (size_t)W[n - 1] * H[n - 1] * sizeof(float));       /* the topmost floor: as it is */
    for (k = 0; k < DEVF_STEPS; ++k) {
        q.g = (k + 0.5f) / DEVF_STEPS; q.clarity = clarity;
        q.in = v[0]; q.out = b[0]; q.w = w; q.h = h;
        hdr_parallel(devf_remap_rows, &q, h, nt);
        for (i = 1; i < n; ++i) { q.in = b[i - 1]; q.out = b[i]; q.w = W[i - 1]; q.h = H[i - 1]; hdr_parallel(devf_reduce_rows, &q, H[i], nt); }
        for (i = 0; i < n - 1; ++i) { q.in = b[i]; q.out = b[i + 1]; q.v = v[i]; q.add = o[i]; q.w = W[i]; q.h = H[i]; hdr_parallel(devf_gather_rows, &q, H[i], nt); }
    }
    for (i = n - 2; i >= 0; --i) { q.in = o[i + 1]; q.add = o[i]; q.w = W[i]; q.h = H[i]; hdr_parallel(devf_sum_rows, &q, H[i], nt); }
    if (!q.fail) { for (p = 0; p < (size_t)w * h; ++p) l[p] = o[0][p] - v[0][p]; rc = 0; }
    free(all);
    return rc;
}

/* ---- the frame ----------------------------------------------------------------- */
#define DEVF_BACK 4096
typedef struct {
    const uint8_t *y; uint8_t *out; int w, h;
    float light[256], amount[256], blur[32]; int r;       /* a level's lightness, its sharpness; the blur's weights, its radius */
    uint8_t back[DEVF_BACK + 1];
    const float *add; int aw, ah, s;                       /* the local contrast's, one for s x s pixels; NULL: none */
    int fail;
} devf_t;
static inline double devf_l(double v) { return v > 216 / 24389.0 ? 1.16 * cbrt(v) - 0.16 : v * 24389 / 2700.0; }
static inline double devf_unl(double l) { const double t = (l + 0.16) / 1.16; return l > 0.08 ? t * t * t : l * 2700 / 24389.0; }

static inline void devf_rows(void *p, int j0, int j1)
{
    devf_t *q = p;
    const int w = q->w, r = q->r;
    float *t = malloc((size_t)(w + 2 * r) * sizeof(float));
    int i, j, k;
    if (!t) { q->fail = 1; return; }
    for (j = j0; j < j1; ++j) {
        const uint8_t *y = q->y + (size_t)j * w;
        uint8_t *o = q->out + (size_t)j * w;
        const float ay = ((j + 0.5f) / q->s) - 0.5f;
        const int y0 = q->add ? devf_in((int)floorf(ay), q->ah) : 0, y1 = q->add ? devf_in((int)floorf(ay) + 1, q->ah) : 0;
        const float fy = ay - floorf(ay);
        if (r) {
            memset(t, 0, (size_t)(w + 2 * r) * sizeof(float));
            for (k = -r; k <= r; ++k) {
                const uint8_t *a = q->y + (size_t)devf_in(j + k, q->h) * w;
                const float g = q->blur[k < 0 ? -k : k];
                for (i = 0; i < w; ++i) t[r + i] += g * q->light[a[i]];
            }
            for (i = 0; i < r; ++i) { t[i] = t[r]; t[r + w + i] = t[r + w - 1]; }
        }
        for (i = 0; i < w; ++i) {
            const float l = q->light[y[i]];
            float n = l;
            if (r && q->amount[y[i]] > 0) {
                float s = q->blur[0] * t[r + i], d;
                for (k = 1; k <= r; ++k) s += q->blur[k] * (t[r + i - k] + t[r + i + k]);
                d = l - s;
                n += q->amount[y[i]] * (d > DEVF_THRESHOLD ? d - DEVF_THRESHOLD : d < -DEVF_THRESHOLD ? d + DEVF_THRESHOLD : 0);
            }
            if (q->add) {
                const float ax = ((i + 0.5f) / q->s) - 0.5f, fl = floorf(ax), fx = ax - fl;
                const int x0 = devf_in((int)fl, q->aw), x1 = devf_in((int)fl + 1, q->aw);
                const float *a = q->add + (size_t)y0 * q->aw, *b = q->add + (size_t)y1 * q->aw;
                n += (a[x0] * (1 - fx) + a[x1] * fx) * (1 - fy) + (b[x0] * (1 - fx) + b[x1] * fx) * fy;
            }
            if (n == l) o[i] = y[i];
            else { n = n * DEVF_BACK + 0.5f; o[i] = q->back[n <= 0 ? 0 : n >= DEVF_BACK ? DEVF_BACK : (int)n]; }
        }
    }
    free(t);
}
static inline void devf_small_rows(void *p, int j0, int j1)        /* the lightness, s x s pixels in one */
{
    devf_t *q = p;
    int i, j, k, m;
    for (j = j0; j < j1; ++j) for (i = 0; i < q->aw; ++i) {
        float s = 0;
        for (k = 0; k < q->s; ++k) for (m = 0; m < q->s; ++m) s += q->light[q->y[(size_t)(j * q->s + k) * q->w + i * q->s + m]];
        ((float *)(uintptr_t)q->add)[(size_t)j * q->aw + i] = s / (float)(q->s * q->s);
    }
}
static inline int devf_needed(const devt_look_t *l)
{
    int i;
    for (i = 0; i < DEVT_ZONES; ++i) if (l->z[i][DEVT_Z_SHARPNESS] > 0) return 1;
    return l->g[DEVT_LOCAL] > 0 || l->g[DEVT_SHARPNESS] > 0;
}
/* The Y plane of a frame, w x h without padding, given its local contrast and its
 * sharpness, in place. scale: how many of its pixels make one of the photo's (a
 * third for the small copy the sliders show: the blur is as much smaller).
 * 0; -1 memory, the frame then left as it was. */
static inline int devf_apply(uint8_t *y, int w, int h, const devt_look_t *look, double scale, int nt)
{
    devf_t *q;
    float *add = NULL, sum = 0;
    const devt_curve_t curve = devt_curve(DEVT_CONTRAST_0 * exp2(look->g[DEVT_CONTRAST] / 100.0));
    double z[DEVT_ZONES], sharp = 0, sg = DEVF_RADIUS * scale;
    int i, k, rc = -1;
    if (!devf_needed(look) || w < 16 || h < 16) return 0;
    if (nt <= 0) { const long np = sysconf(_SC_NPROCESSORS_ONLN); nt = np > 0 ? (int)np : 4; }
    q = calloc(1, sizeof *q);
    if (!q) return -1;
    q->y = y; q->w = w; q->h = h; q->s = w > 1600 && h > 1200 ? 2 : 1;
    for (i = 0; i < 256; ++i) {
        double a = look->g[DEVT_SHARPNESS];
        devt_weights(devt_unexposed(&curve, look->g[DEVT_EXPOSURE] / 10.0, i), z);     /* the zones of before the exposure */
        for (k = 0; k < DEVT_ZONES; ++k) a += z[k] * look->z[k][DEVT_Z_SHARPNESS];
        q->light[i] = (float)devf_l(devt_decode(i / 255.0));
        q->amount[i] = a > 0 ? (float)(a / 50) : 0;       /* 100: 2, the most darktable's slider gives */
        if (a > sharp) sharp = a;
    }
    for (i = 0; i <= DEVF_BACK; ++i) q->back[i] = (uint8_t)(255 * devt_encode(devf_unl((double)i / DEVF_BACK)) + 0.5);
    if (sharp > 0) {
        q->r = (int)ceil(2.5 * sg); if (q->r > 12) q->r = 12;
        for (k = 0; k <= q->r; ++k) { q->blur[k] = (float)exp(-k * k / (2 * sg * sg)); sum += k ? 2 * q->blur[k] : q->blur[k]; }
        for (k = 0; k <= q->r; ++k) q->blur[k] /= sum;
    }
    if (look->g[DEVT_LOCAL] > 0) {
        q->aw = w / q->s; q->ah = h / q->s;
        add = malloc((size_t)q->aw * q->ah * sizeof(float));
        if (!add) goto out;
        q->add = add;
        hdr_parallel(devf_small_rows, q, q->ah, nt);
        if (devf_local(add, q->aw, q->ah, look->g[DEVT_LOCAL] / 100.0f, nt)) goto out;
    }
    q->out = malloc((size_t)w * h);
    if (!q->out) goto out;
    hdr_parallel(devf_rows, q, h, nt);
    if (!q->fail) { memcpy(y, q->out, (size_t)w * h); rc = 0; }
out:
    free(q->out); free(add); free(q);
    return rc;
}
#endif
