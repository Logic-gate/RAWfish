/* hdrtones.h -- five tones of a developed picture (blacks, shadows, mids,
 * highlights, whites), each with its own luminosity, contrast, warmth, tint and
 * saturation: the last step of hdrrender.h.
 *
 * A pixel's tone is its own luminance alone, never its place: no zone, no soft patch.
 * Each tone is all of itself at its centre and fades out at its neighbours'
 * centres, the five always adding up to 1, so no border shows between two tones. The
 * luminosity and the contrast reach further, part of them (HDRT_REACH_...) still acting on
 * the neighbours: stopped short there, lighter shadows had no contrast left against
 * the mids, and a curtain's folds were gone.
 *
 * The luminosities and the contrasts make one curve for the whole picture, where
 * black stays black and white stays white. It always rises, whatever the
 * sliders ask: where they would turn it round (shadows lighter than the mids),
 * it goes flat there instead, so no tone is ever inverted.
 *
 * Everything is worked out once for 1024 luminances; each pixel reads it there. */
#ifndef INDRAW_HDRTONES_H
#define INDRAW_HDRTONES_H
#include <math.h>
#include <string.h>

enum { HDRT_BLACKS, HDRT_SHADOWS, HDRT_MIDS, HDRT_HIGHLIGHTS, HDRT_WHITES, HDRT_TONES };
/* what each has: -100..100, but the warmth and the tint, -50..50 */
enum { HDRT_LIGHT, HDRT_CONTRAST, HDRT_WARMTH, HDRT_TINT, HDRT_SATURATION, HDRT_VALUES };

#define HDRT_N 1024
typedef struct { float y, r, g, b, s; } hdrt_at_t;    /* the new luminance, the colours' gains, the colour's strength */
typedef struct { hdrt_at_t t[HDRT_N + 2]; } hdrt_t;

/* The tones' centres, of 0..1 with the gamma: 10, 48, 107, 173 and 235 of 255. */
static const float hdrt_centre[HDRT_TONES] = { 0.04f, 0.19f, 0.42f, 0.68f, 0.92f };
#define HDRT_LIGHT_MOST 1.0      /* at 100, in natural logarithms of y / (1 - y): the mids' 107 become 169 */
#define HDRT_CONTRAST_MOST 0.6   /* at 100, the curve is 1.6 times as steep at the centre */
#define HDRT_REACH_LIGHT 0.3
#define HDRT_REACH_CONTRAST 0.5
#define HDRT_SLOPE_MIN 0.12      /* the curve's least slope */

static inline int hdrt_active(const int v[HDRT_TONES][HDRT_VALUES])
{
    int i, k;
    for (i = 0; i < HDRT_TONES; ++i) for (k = 0; k < HDRT_VALUES; ++k) if (v[i][k]) return 1;
    return 0;
}
static inline void hdrt_weights(double y, double w[HDRT_TONES])
{
    int k = 0;
    double t;
    memset(w, 0, HDRT_TONES * sizeof(double));
    if (y <= hdrt_centre[0]) { w[0] = 1; return; }
    if (y >= hdrt_centre[HDRT_TONES - 1]) { w[HDRT_TONES - 1] = 1; return; }
    while (y > hdrt_centre[k + 1]) ++k;
    t = (y - hdrt_centre[k]) / (hdrt_centre[k + 1] - hdrt_centre[k]);
    w[k + 1] = t * t * (3 - 2 * t); w[k] = 1 - w[k + 1];
}
/* y[0..n], made to rise by at least m at each step, changed as little as can be
 * (pool adjacent violators: M. Ayer et al., Ann. Math. Statist., 1955). */
static inline void hdrt_rising(double *y, int n, double m)
{
    static __thread double v[HDRT_N + 1];
    static __thread int c[HDRT_N + 1];
    int i, k = 0, j;
    for (i = 0; i <= n; ++i) {
        v[k] = y[i] - i * m; c[k] = 1; ++k;
        while (k > 1 && v[k - 2] > v[k - 1]) {
            v[k - 2] = (v[k - 2] * c[k - 2] + v[k - 1] * c[k - 1]) / (c[k - 2] + c[k - 1]);
            c[k - 2] += c[k - 1]; --k;
        }
    }
    for (i = 0, j = 0; j < k; ++j) { int q; for (q = 0; q < c[j]; ++q, ++i) y[i] = v[j] + i * m; }
}
static inline void hdrt_make(const int v[HDRT_TONES][HDRT_VALUES], hdrt_t *h)
{
    double y[HDRT_N + 1], s[HDRT_N + 1];
    int i, k, j, pass;
    for (i = 0; i <= HDRT_N; ++i) {
        const double x = (double)i / HDRT_N;
        double w[HDRT_TONES], l, a = 0, warm = 0, tint = 0, sat = 0, fade;
        hdrt_weights(x, w);
        l = i == 0 || i == HDRT_N ? 0 : log(x / (1 - x));
        for (k = 0; k < HDRT_TONES; ++k) {
            const double next = (k > 0 ? w[k - 1] : 0) + (k < HDRT_TONES - 1 ? w[k + 1] : 0);
            a += (w[k] + HDRT_REACH_LIGHT * next) * v[k][HDRT_LIGHT] / 100.0 * HDRT_LIGHT_MOST
                 + (w[k] + HDRT_REACH_CONTRAST * next) * v[k][HDRT_CONTRAST] / 100.0 * HDRT_CONTRAST_MOST * (l - log(hdrt_centre[k] / (1 - hdrt_centre[k])));
            warm += w[k] * v[k][HDRT_WARMTH]; tint += w[k] * v[k][HDRT_TINT]; sat += w[k] * v[k][HDRT_SATURATION];
        }
        y[i] = i == 0 ? 0 : i == HDRT_N ? 1 : 1 / (1 + exp(-(l + a)));
        /* The same units as the whole photo's warmth and tint (about 1 % each, the
         * red against the blue, both against the green), under the gamma. Pure
         * white stays white. */
        fade = x < 0.95 ? 1 : (1 - x) / 0.05;
        h->t[i].r = (float)exp(fade * (0.0047 * warm + 0.0065 * tint) / 2.2);
        h->t[i].g = (float)exp(fade * (-0.0033 * tint) / 2.2);
        h->t[i].b = (float)exp(fade * (-0.0047 * warm + 0.0065 * tint) / 2.2);
        h->t[i].s = (float)fmax(0, 1 + sat / 100);
    }
    /* near black, five times lighter at most: beyond, only the noise would rise; the
     * same near white; and room left for the least slope at both ends */
    for (i = 1; i < HDRT_N; ++i) {
        const double x = (double)i / HDRT_N;
        y[i] = fmax(fmin(y[i], fmin(5 * x, 1 - HDRT_SLOPE_MIN * (1 - x))), fmax(1 - 5 * (1 - x), HDRT_SLOPE_MIN * x));
    }
    hdrt_rising(y, HDRT_N, HDRT_SLOPE_MIN / HDRT_N);
    y[0] = 0; y[HDRT_N] = 1;                     /* (but for the rounding, they are) */
    /* where it was flattened, the bends rounded (three means of 25 steps; its ends are kept) */
    for (pass = 0; pass < 3; ++pass) {
        for (i = 0; i <= HDRT_N; ++i) {
            const int r = i < 12 ? i : i > HDRT_N - 12 ? HDRT_N - i : 12;
            double sum = 0;
            for (j = -r; j <= r; ++j) sum += y[i + j];
            s[i] = sum / (2 * r + 1);
        }
        memcpy(y, s, sizeof y);
    }
    for (i = 0; i <= HDRT_N; ++i) h->t[i].y = (float)y[i];
    h->t[HDRT_N + 1] = h->t[HDRT_N];
}
/* A colour (0..1, gamma included) of luminance Y, with the tones' settings; the
 * new luminance returned. lum: the luminance's weights. The hue is kept when the
 * light changes; lifted, the colour is weaker (by the factor's square root), as
 * hdrr_open_colour does: a dark brown would come out orange. */
static inline float hdrt_apply(const hdrt_t *h, const float lum[3], float o[3], float Y)
{
    const float x = (Y <= 0 ? 0 : Y >= 1 ? 1 : Y) * HDRT_N;
    const int i = (int)x;
    const hdrt_at_t *a = &h->t[i], *b = a + 1;
    const float f = x - i, to = a->y + f * (b->y - a->y);
    float k = to / (Y > 1e-4f ? Y : 1e-4f), y;
    int m;
#define HDRT_AT(c) (a->c + f * (b->c - a->c))
    o[0] *= HDRT_AT(r); o[1] *= HDRT_AT(g); o[2] *= HDRT_AT(b);
    y = lum[0] * o[0] + lum[1] * o[1] + lum[2] * o[2];
    k = (k > 1 ? sqrtf(k) : k) * HDRT_AT(s);
#undef HDRT_AT
    for (m = 0; m < 3; ++m) { const float c = to + (o[m] - y) * k; o[m] = c < 0 ? 0 : c > 1 ? 1 : c; }
    return lum[0] * o[0] + lum[1] * o[1] + lum[2] * o[2];
}
#endif
