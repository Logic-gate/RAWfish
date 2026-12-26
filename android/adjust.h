/* adjust.h -- the picture's four adjustments: haze removal, contrast,
 * vibrance and saturation. The formulas, in one place: our JPG applies them
 * with sailfish/adjust.c, the interface's viewfinder repeats the per-pixel
 * ones in its shader (app/rawfish-ir-preview.cpp, adjustApply).
 *
 * They are not a layer over the finished picture, as the filters are: they
 * come as early as the picture allows, on the merged and denoised frame,
 * before the sharpening and the effects. After the noise
 * filters on purpose (haze removal and contrast amplify what noise is left),
 * and after the white and the colour shading fix (more saturation before
 * them would amplify the cast they remove).
 *
 * Haze removal (0..100): K. He, J. Sun, X. Tang, "Single Image Haze Removal
 *   Using Dark Channel Prior", CVPR 2009. Haze adds its own light A to the
 *   scene J: I = J t + A (1 - t), t the share of the scene's light that gets
 *   through. In a clear picture nearly every neighbourhood holds something
 *   dark in one colour; where none does, the lightest dark there tells how
 *   much haze lies over it. So: the "dark channel" (the least of the three
 *   colours over a small square) gives t, its brightest 0.1 % gives A, and
 *   J = (I - A) / t + A. t is worked out on a small copy of the picture, then
 *   follows the edges of the full one (guided filter, He et al. 2010 and 2015).
 *   A clear picture hardly changes.
 * Contrast (-100..100): an S curve on the luminance alone, black, middle and
 *   white held; the colours keep their strength.
 * Vibrance (-100..100): the colour's strength changed where it is weak, not
 *   at all where it is strong already, half as much on skin.
 * Saturation (-100..100): every colour's strength; -100 = black and white,
 *   +100 = doubled.
 * For these last two, the change stops where a channel would leave the
 * picture's range: no hue shift, no flat patch.
 */
#ifndef INDRAW_ADJUST_H
#define INDRAW_ADJUST_H

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int haze;                   /* 0..100, 0: off    */
    int contrast;               /* -100..100, 0: off */
    int vibrance;               /* -100..100, 0: off */
    int saturation;             /* -100..100, 0: off */
} adjust_t;

static inline int adjust_active(const adjust_t *a)
{
    return a && (a->haze > 0 || a->contrast || a->vibrance || a->saturation);
}

static inline float adjust_clamp(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

/* The contrast curve on a luminance y in 0..1 (gamma-encoded), k -1..1:
 * towards the S curve 3y^2 - 2y^3, or away from it. Always rising: its slope
 * stays between 0.5 and 1.5 in the middle, and never reaches 0 inside. */
static inline float adjust_curve(float y, float k)
{
    y = adjust_clamp(y, 0.0f, 1.0f);
    return y + k * (y * y * (3.0f - 2.0f * y) - y);
}

/* How weak a colour is, for the vibrance: 1 for a grey, 0 from ADJUST_STRONG
 * on, smooth between (strength: 0 grey, 1 pure). It went down in a straight
 * line to the purest colours until patch 0733: a red of 0.7 was still made a third
 * stronger at +100, and blues, violets and greens looked pushed even more. */
#define ADJUST_STRONG 0.7f
static inline float adjust_weak(float strength)
{
    const float t = adjust_clamp(strength / ADJUST_STRONG, 0.0f, 1.0f);
    return 1.0f - t * t * (3.0f - 2.0f * t);
}

/* How much the colour's distance from its grey is multiplied, for the
 * colour rgb of luminance y (all 0..1), vibrance v and saturation s in
 * -1..1. Limited so that no channel that was inside 0..1 leaves it. */
static inline float adjust_chroma(const float rgb[3], float y, float v, float s)
{
    const float mx = fmaxf(rgb[0], fmaxf(rgb[1], rgb[2])), mn = fminf(rgb[0], fminf(rgb[1], rgb[2]));
    const float weak = adjust_weak((mx - mn) / (mx + 0.05f));
    float f, lim = 1e6f, skin = 0.0f;
    /* skin: red the strongest, blue the weakest, green about half way */
    if (rgb[0] > rgb[1] && rgb[1] > rgb[2])
        skin = adjust_clamp(1.0f - fabsf((rgb[1] - rgb[2]) / (rgb[0] - rgb[2]) - 0.45f) / 0.35f, 0.0f, 1.0f);
    f = (1.0f + v * weak * (1.0f - 0.5f * skin)) * (1.0f + s);
    if (f > 1.0f) {
        if (mx > y + 1e-4f) lim = fminf(lim, (1.0f - y) / (mx - y));
        if (mn < y - 1e-4f) lim = fminf(lim, y / (y - mn));
        f = fminf(f, fmaxf(lim, 1.0f));
    }
    return f > 0.0f ? f : 0.0f;
}

/* ---- haze: the map, on a small copy ------------------------------------ */

typedef struct {
    int w, h;                   /* the small copy's size                     */
    float *a, *b;               /* t = a x luminance + b (w x h each)        */
    float air[3];               /* A, the haze's own light, red green blue   */
    float mean_t;               /* the mean share let through (1: no haze)   */
} haze_map_t;

#define HAZE_T_MIN 0.25f        /* never less light let through than this: beyond, it is noise that is amplified */

static inline void haze_free(haze_map_t *m) { free(m->a); free(m->b); m->a = m->b = NULL; }

/* The mean over a (2r + 1)-wide square, cut at the borders, in place. */
static inline int haze_box(float *p, int w, int h, int r)
{
    int n = w > h ? w : h, pass, i, k;
    double *sum = malloc(((size_t)n + 1) * sizeof(double));
    if (!sum) return -1;
    for (pass = 0; pass < 2; ++pass) {
        const int len = pass ? h : w, lines = pass ? w : h;
        const size_t step = pass ? (size_t)w : 1, next = pass ? 1 : (size_t)w;
        for (k = 0; k < lines; ++k) {
            float *l = p + (size_t)k * next;
            sum[0] = 0;
            for (i = 0; i < len; ++i) sum[i + 1] = sum[i] + l[(size_t)i * step];
            for (i = 0; i < len; ++i) {
                const int lo = i - r < 0 ? 0 : i - r, hi = i + r + 1 > len ? len : i + r + 1;
                l[(size_t)i * step] = (float)((sum[hi] - sum[lo]) / (hi - lo));
            }
        }
    }
    free(sum);
    return 0;
}

/* The least value over a (2r + 1)-wide square, from s into d (tmp: scratch). */
static inline void haze_min(const float *s, float *d, float *tmp, int w, int h, int r)
{
    int x, y, i;
    for (y = 0; y < h; ++y) for (x = 0; x < w; ++x) {
        float m = s[(size_t)y * w + x];
        for (i = -r; i <= r; ++i) if (x + i >= 0 && x + i < w) m = fminf(m, s[(size_t)y * w + x + i]);
        tmp[(size_t)y * w + x] = m;
    }
    for (y = 0; y < h; ++y) for (x = 0; x < w; ++x) {
        float m = tmp[(size_t)y * w + x];
        for (i = -r; i <= r; ++i) if (y + i >= 0 && y + i < h) m = fminf(m, tmp[(size_t)(y + i) * w + x]);
        d[(size_t)y * w + x] = m;
    }
}

/* The haze map of a small copy of the picture: rgb, w x h, 3 floats a pixel
 * in 0..1; lum[3]: the weights of the luminance the map will be read with;
 * haze 1..100. 0, or -1 (memory, size): no map, *m empty. */
static inline int haze_build(const float *rgb, int w, int h, const float lum[3], int haze, haze_map_t *m)
{
    const size_t n = (size_t)w * h;
    const int r = w / 80 > 1 ? w / 80 : 1, rg = w / 16 > 2 ? w / 16 : 2;
    const float omega = 0.95f * (float)(haze > 100 ? 100 : haze) / 100.0f, eps = 1e-3f;
    float *buf, *d, *dk, *t, *g, *gt, *gg;
    int hist[1024] = { 0 }, c, cut, rc = -1;
    size_t i, want, seen = 0;
    double air[3] = { 0, 0, 0 }, st = 0;
    memset(m, 0, sizeof *m);
    if (w < 4 || h < 4) return -1;
    m->w = w; m->h = h;
    m->a = malloc(n * sizeof(float)); m->b = malloc(n * sizeof(float));
    buf = calloc(6 * n, sizeof(float));
    if (!m->a || !m->b || !buf) goto done;
    d = buf; dk = buf + n; t = buf + 2 * n; g = buf + 3 * n; gt = buf + 4 * n; gg = buf + 5 * n;
    /* A: the mean colour where the dark channel is at its brightest 0.1 % */
    for (i = 0; i < n; ++i) d[i] = fminf(rgb[3 * i], fminf(rgb[3 * i + 1], rgb[3 * i + 2]));
    haze_min(d, dk, t, w, h, r);
    for (i = 0; i < n; ++i) hist[(int)(adjust_clamp(dk[i], 0, 1) * 1023.0f)]++;
    want = n / 1000 + 1;
    for (cut = 1023; cut > 0; --cut) { seen += (size_t)hist[cut]; if (seen >= want) break; }
    for (seen = 0, i = 0; i < n; ++i)
        if ((int)(adjust_clamp(dk[i], 0, 1) * 1023.0f) >= cut) { for (c = 0; c < 3; ++c) air[c] += rgb[3 * i + c]; ++seen; }
    /* a dark picture has no haze to speak of: A no darker than 0.3, so that
     * a night's lamps or shadows are not taken for a veil */
    for (c = 0; c < 3; ++c) m->air[c] = fmaxf((float)(air[c] / (double)(seen ? seen : 1)), 0.3f);
    /* t from the dark channel of the picture divided by A */
    for (i = 0; i < n; ++i)
        d[i] = fminf(rgb[3 * i] / m->air[0], fminf(rgb[3 * i + 1] / m->air[1], rgb[3 * i + 2] / m->air[2]));
    haze_min(d, dk, t, w, h, r);
    /* the guided filter: over each square, the line t = a g + b that fits
     * best, g the luminance; then a and b averaged. Read with the full
     * picture's luminance, t has its edges. */
    for (i = 0; i < n; ++i) {
        t[i] = 1.0f - omega * adjust_clamp(dk[i], 0, 1);
        g[i] = lum[0] * rgb[3 * i] + lum[1] * rgb[3 * i + 1] + lum[2] * rgb[3 * i + 2];
        gt[i] = g[i] * t[i]; gg[i] = g[i] * g[i];
    }
    if (haze_box(t, w, h, rg) || haze_box(g, w, h, rg) || haze_box(gt, w, h, rg) || haze_box(gg, w, h, rg)) goto done;
    for (i = 0; i < n; ++i) {
        m->a[i] = (gt[i] - g[i] * t[i]) / (gg[i] - g[i] * g[i] + eps);
        m->b[i] = t[i] - m->a[i] * g[i];
        st += t[i];
    }
    if (haze_box(m->a, w, h, rg) || haze_box(m->b, w, h, rg)) goto done;
    m->mean_t = (float)(st / (double)n);
    rc = 0;
done:
    free(buf);
    if (rc) haze_free(m);
    return rc;
}

/* t at (u, v) of the picture (0..1 across and down) for a pixel of
 * luminance g: a and b read between the small copy's pixels. */
static inline float haze_t(const haze_map_t *m, float u, float v, float g)
{
    const float x = adjust_clamp(u * m->w - 0.5f, 0.0f, (float)(m->w - 1)), y = adjust_clamp(v * m->h - 0.5f, 0.0f, (float)(m->h - 1));
    const int x0 = (int)x, y0 = (int)y, x1 = x0 + 1 < m->w ? x0 + 1 : x0, y1 = y0 + 1 < m->h ? y0 + 1 : y0;
    const float fx = x - x0, fy = y - y0;
    const float w00 = (1 - fx) * (1 - fy), w01 = fx * (1 - fy), w10 = (1 - fx) * fy, w11 = fx * fy;
    const size_t i00 = (size_t)y0 * m->w + x0, i01 = (size_t)y0 * m->w + x1, i10 = (size_t)y1 * m->w + x0, i11 = (size_t)y1 * m->w + x1;
    const float a = w00 * m->a[i00] + w01 * m->a[i01] + w10 * m->a[i10] + w11 * m->a[i11];
    const float b = w00 * m->b[i00] + w01 * m->b[i01] + w10 * m->b[i10] + w11 * m->b[i11];
    return adjust_clamp(a * g + b, HAZE_T_MIN, 1.0f);
}

#endif /* INDRAW_ADJUST_H */
