/* devtone.h -- the formulas Develop works with: those of darktable 4.6
 * (www.darktable.org), written again here from what its source says, checked against
 * the program itself (docs/DEVELOP.md says how and how near).
 *
 * All of it on light as it is, linear (1: the viewfinder's white; an HDR photo goes far
 * over it), in Rec. 2020 as darktable does, until the curve:
 *
 *   exposure      x 2^EV                                   ("exposure")
 *   temperature,  a gain for red, green, blue              ("white balance"; made
 *   tint                                                    by the caller, on the RAW)
 *   zones         below                                    ("exposure", "color balance
 *                                                           rgb", with a luminance mask)
 *   saturation    the distance to grey, the luminance kept ("color balance rgb", chroma)
 *   contrast      x^c / (x^c + k), middle grey kept        ("sigmoid", per channel, the
 *                                                           hue preserved)
 *
 * The curve also is what brings a window's sky into the picture: it never reaches
 * white, only comes near. Then hdrrender.h goes to sRGB; the local contrast and the
 * sharpness, which look at a pixel's neighbours, are devfinish.h's.
 *
 * The five zones: a pixel belongs to one by its own luminance alone, as the picture
 * would show it (0..255, after the curve) with the exposure slider at 0, never by its
 * place: no halo, no soft patch. So a white stays the whites' when the exposure brings
 * it down (patch 0781: by what is shown now, the whites had nothing left to act on).
 * Each has all of a slider between its two limits and none past its
 * neighbours', with a straight ramp between (darktable's masks have the same shape);
 * the five always add up to 1, so no light is left out. The ramps are short: 21 to
 * 26 % of a zone's effect is shared with its neighbours.
 *
 * The tones never turn round (patch 0781): a black never ends lighter than a shadow, nor
 * a white darker than a highlight. The sliders see to it, a zone's luminosity pushing
 * its neighbours', and put in order numbers that come from elsewhere (HdrTuner.qml:
 * rawfish-ir.conf, older Saves, the mean of several); without them, for an HDR photo just
 * taken, devt_hold does. */
#ifndef INDRAW_DEVTONE_H
#define INDRAW_DEVTONE_H
#include <math.h>
#include <string.h>

/* The look: 8 numbers for the whole photo, then 6 for each zone. The names, the order
 * and the limits are those of the sliders, of "hdrlook" and of rawfish-ir.conf. */
enum { DEVT_EXPOSURE, DEVT_CONTRAST, DEVT_TEMPERATURE, DEVT_TINT, DEVT_SATURATION, DEVT_LOCAL, DEVT_SHARPNESS, DEVT_HAZE, DEVT_GLOBALS };
enum { DEVT_BLACKS, DEVT_SHADOWS, DEVT_MIDS, DEVT_HIGHLIGHTS, DEVT_WHITES, DEVT_ZONES };
enum { DEVT_Z_LIGHT, DEVT_Z_CONTRAST, DEVT_Z_TEMPERATURE, DEVT_Z_TINT, DEVT_Z_SATURATION, DEVT_Z_SHARPNESS, DEVT_Z_VALUES };
#define DEVT_N (DEVT_GLOBALS + DEVT_ZONES * DEVT_Z_VALUES)      /* 38 */
typedef struct { int g[DEVT_GLOBALS], z[DEVT_ZONES][DEVT_Z_VALUES]; } devt_look_t;

/* -100..100 but: the exposure, tenths of a stop, -30..30; the local contrast, the
 * sharpness and the haze removal of the whole photo, 0..100. */
static inline void devt_limits(int i, int *lo, int *hi)
{
    *lo = i == DEVT_EXPOSURE ? -30 : i == DEVT_LOCAL || i == DEVT_SHARPNESS || i == DEVT_HAZE ? 0 : -100;
    *hi = i == DEVT_EXPOSURE ? 30 : 100;
}
static inline int devt_get(const devt_look_t *l, int i)
{
    return i < DEVT_GLOBALS ? l->g[i] : l->z[(i - DEVT_GLOBALS) / DEVT_Z_VALUES][(i - DEVT_GLOBALS) % DEVT_Z_VALUES];
}
static inline int devt_ok(const devt_look_t *l)
{
    int i, lo, hi;
    for (i = 0; i < DEVT_N; ++i) { devt_limits(i, &lo, &hi); if (devt_get(l, i) < lo || devt_get(l, i) > hi) return 0; }
    return 1;
}

/* What 100 is worth. */
#define DEVT_Z_EV 2.0            /* a zone's luminosity: two stops, as darktable's tone equalizer allows */
#define DEVT_CONTRAST_0 1.5      /* the curve's contrast at 0: darktable's own default; twice it at 100, half at -100 */
/* The temperature: red against blue, 1.2 % a step; the tint: 0.2 % of green a step. */
static inline void devt_white(double temperature, double tint, double k[3])
{
    k[0] = exp(0.006 * temperature); k[1] = exp(-0.002 * tint); k[2] = exp(-0.006 * temperature);
}

/* ---- the curve --------------------------------------------------------------
 * "sigmoid": out = (f + x)^p / (e + (f + x)^p). p is the contrast; e keeps middle grey
 * where it is; f, a trace of light, makes black come out at 0.0152 % and not 0. */
#define DEVT_GREY 0.1845
#define DEVT_BLACK 0.000152
typedef struct { double p, e, f; } devt_curve_t;
static inline devt_curve_t devt_curve(double contrast)
{
    devt_curve_t c;
    const double g = 1 / DEVT_GREY - 1, b = 1 / DEVT_BLACK - 1, gp = pow(g, 1 / contrast), bp = pow(b, 1 / contrast);
    c.p = contrast;
    c.f = DEVT_GREY * gp / (bp - gp);
    c.e = pow(c.f + DEVT_GREY, c.p) * g;
    return c;
}
static inline double devt_sig(const devt_curve_t *c, double x)
{
    const double v = pow(c->f + (x > 0 ? x : 0), c->p);
    return v / (c->e + v);
}
static inline double devt_unsig(const devt_curve_t *c, double y)      /* the light that comes out as y */
{
    return y <= DEVT_BLACK ? 0 : y >= 1 ? 1e9 : pow(c->e * y / (1 - y), 1 / c->p) - c->f;
}
static inline double devt_encode(double v) { return v <= 0 ? 0 : v >= 1 ? 1 : v <= 0.0031308 ? 12.92 * v : 1.055 * pow(v, 1 / 2.4) - 0.055; }
static inline double devt_decode(double v) { return v <= 0 ? 0 : v >= 1 ? 1 : v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4); }

/* ---- the zones --------------------------------------------------------------
 * Where each is whole, of 255. The blacks stop at 30: up to 45 (until patch 0773) they
 * moved tones the eye takes for shadows. */
static const double devt_zone[DEVT_ZONES][2] = { { 0, 10 }, { 30, 60 }, { 96, 146 }, { 182, 211 }, { 239, 255 } };
/* How much of each a light shown as d (0..255) has. */
static inline void devt_weights(double d, double w[DEVT_ZONES])
{
    int i;
    for (i = 0; i < DEVT_ZONES; ++i) {
        const double a = devt_zone[i][0], b = devt_zone[i][1];
        w[i] = 1;
        if (d < a) w[i] = i ? fmax(0, (d - devt_zone[i - 1][1]) / (a - devt_zone[i - 1][1])) : 1;
        else if (d > b) w[i] = i < DEVT_ZONES - 1 ? fmax(0, (devt_zone[i + 1][0] - d) / (devt_zone[i + 1][0] - b)) : 1;
    }
}

/* What is shown as d with an exposure of ev stops: its level without it, the one that
 * says its zone. (The zones' own luminosities are not undone.) */
static inline double devt_unexposed(const devt_curve_t *c, double ev, double d)
{
    return 255 * devt_encode(devt_sig(c, devt_unsig(c, devt_decode(d / 255)) * exp2(-ev)));
}

/* ---- the tones in order ------------------------------------------------------
 * Two zones pulled apart by more than the ramp between them can carry swap their tones:
 * with the blacks two stops up and nothing else moved, a black of 14 was shown at 45
 * and a shadow of 30 still at 31. */

/* The most stops the zone i may have over the next one, its tones still in order. */
static inline double devt_room(const devt_curve_t *c, int i)
{
    enum { N = 48 };
    const double a = devt_zone[i][1], b = devt_zone[i + 1][0];
    double x[N + 1], lo = 0, hi = 2 * DEVT_Z_EV;
    int j, k;
    for (j = 0; j <= N; ++j) x[j] = devt_unsig(c, devt_decode((a + (b - a) * j / N) / 255));
    for (k = 0; k < 16; ++k) {                   /* by halves: is the ramp still going up? */
        const double e = (lo + hi) / 2, g = exp2(e);
        for (j = 1; j <= N; ++j)
            if (x[j] * (g + (1 - g) * j / N) <= x[j - 1] * (g + (1 - g) * (j - 1) / N)) break;
        if (j <= N) hi = e; else lo = e;
    }
    return lo;
}
/* The five luminosities, in stops, brought within those rooms; as they are when they
 * already were. Of two neighbours too far apart, the one moved more gives way more. */
static inline void devt_hold(const devt_curve_t *c, double ev[DEVT_ZONES])
{
    double room[DEVT_ZONES - 1], size[DEVT_ZONES];
    int i, n, moved = 1;
    for (i = 0; i < DEVT_ZONES; ++i) size[i] = fabs(ev[i]) + 1e-6;
    for (i = 0; i < DEVT_ZONES - 1; ++i) room[i] = devt_room(c, i);
    for (n = 0; n < 200 && moved; ++n)           /* one pair put right may undo the next: again, until none is */
        for (moved = 0, i = 0; i < DEVT_ZONES - 1; ++i) {
            const double over = ev[i] - ev[i + 1] - room[i];
            if (over <= 1e-4) continue;
            ev[i] -= over * size[i] / (size[i] + size[i + 1]);
            ev[i + 1] += over * size[i + 1] / (size[i] + size[i + 1]);
            moved = 1;
        }
}

/* ---- the tables -------------------------------------------------------------
 * Read in square roots of the light, for fine steps in the dark. */
#define DEVT_T 4096
#define DEVT_TOP 256.0f
typedef struct {
    float sig[DEVT_T + 2];                       /* the curve                 */
    float z[DEVT_T + 2][4];                      /* the zones' gains, red, green, blue, and what they add to the saturation */
    int zones;                                   /* any of them set           */
    float chroma;                                /* the whole photo's, 1: as it is */
} devt_t;

static inline void devt_make(const devt_look_t *l, devt_t *t)
{
    const devt_curve_t c = devt_curve(DEVT_CONTRAST_0 * exp2(l->g[DEVT_CONTRAST] / 100.0));
    const double back = exp2(-l->g[DEVT_EXPOSURE] / 10.0);       /* the light before the exposure, which the caller has made */
    double k[DEVT_ZONES][3], centre[DEVT_ZONES], w[DEVT_ZONES], ev[DEVT_ZONES];
    int i, j, m;
    t->chroma = (float)(1 + l->g[DEVT_SATURATION] / 100.0);
    t->zones = 0;
    for (i = 0; i < DEVT_ZONES; ++i) ev[i] = DEVT_Z_EV * l->z[i][DEVT_Z_LIGHT] / 100.0;
    devt_hold(&c, ev);                           /* the tones in order */
    for (i = 0; i < DEVT_ZONES; ++i) {
        const int *z = l->z[i];
        devt_white(z[DEVT_Z_TEMPERATURE], z[DEVT_Z_TINT], k[i]);
        for (m = 0; m < 3; ++m) k[i][m] *= exp2(ev[i]);
        centre[i] = devt_unsig(&c, devt_decode((devt_zone[i][0] + devt_zone[i][1]) / 510));
        for (m = 0; m <= DEVT_Z_SATURATION; ++m) if (z[m]) t->zones = 1;
    }
    for (j = 0; j <= DEVT_T + 1; ++j) {
        const double r = (double)j / DEVT_T, x = DEVT_TOP * r * r;
        t->sig[j] = (float)devt_sig(&c, x);
        t->z[j][0] = t->z[j][1] = t->z[j][2] = 1; t->z[j][3] = 0;
        if (!t->zones) continue;
        devt_weights(255 * devt_encode(devt_sig(&c, x * back)), w);
        for (m = 0; m < 4; ++m) {
            double s = 0;
            for (i = 0; i < DEVT_ZONES; ++i) if (w[i] > 0) {
                /* "color balance rgb"'s contrast, turning round the zone's middle; both
                 * it and the exposure mixed in by the mask, as darktable mixes a module */
                const double q = l->z[i][DEVT_Z_CONTRAST] / 100.0, v = x * back > 1e-6 ? x * back : 1e-6;
                s += w[i] * (m < 3 ? k[i][m] * (q != 0 ? pow(v / centre[i], q) : 1) : l->z[i][DEVT_Z_SATURATION] / 100.0);
            }
            t->z[j][m] = (float)s;
        }
    }
}
/* Where a light is in the tables: its place, and how far to the next one. */
static inline int devt_at(float x, float *f)
{
    float r;
    int i;
    if (!(x > 0)) { *f = 0; return 0; }
    r = sqrtf(x * (1.0f / DEVT_TOP)) * DEVT_T;
    if (r >= DEVT_T) { *f = 0; return DEVT_T; }
    i = (int)r; *f = r - (float)i;
    return i;
}

/* ---- a pixel ----------------------------------------------------------------- */

/* sRGB's light to Rec. 2020's and back. */
static const float devt_to2020[9] = { 0.6274039f, 0.3292830f, 0.0433131f, 0.0690973f, 0.9195404f, 0.0113623f, 0.0163914f, 0.0880133f, 0.8955953f };
static const float devt_from2020[9] = { 1.6604910f, -0.5876411f, -0.0728499f, -0.1245505f, 1.1328999f, -0.0083494f, -0.0181508f, -0.1005789f, 1.1187297f };
static inline void devt_matrix(const float m[9], const float a[3], float o[3])
{
    const float r = a[0], g = a[1], b = a[2];
    o[0] = m[0] * r + m[1] * g + m[2] * b; o[1] = m[3] * r + m[4] * g + m[5] * b; o[2] = m[6] * r + m[7] * g + m[8] * b;
}

/* The luminance, and the colour's strength times s with that luminance kept, in the
 * space darktable does it in (Yrg: R. Kirk, "Chromaticity coordinates for graphic arts
 * based on CIE 2006 LMS", 2019). There, moving a colour away from grey is a straight
 * line, so the round trip comes down to these few sums; no colour is taken past where that
 * space ends. */
static const float devt_lum[3] = { 0.2889078f, 0.6861397f, 0.0828152f }, devt_sum[3] = { 0.4685887f, 1.3358599f, 0.7770795f };
#define DEVT_LUM_1 1.0578627f    /* white's luminance: a grey v has the luminance 1.0579 v there */
#define DEVT_SUM_1 2.5815281f
static inline float devt_y(const float o[3]) { return (devt_lum[0] * o[0] + devt_lum[1] * o[1] + devt_lum[2] * o[2]) * (1 / DEVT_LUM_1); }
static inline void devt_chroma(float o[3], float s)
{
    static const float in[9] = { 0.3858460f, 0.1777017f, 0.0018587f, 0.0608049f, 1.1856052f, 0.1570837f, 0.0219378f, -0.0274470f, 0.6181370f };
    static const float white[3] = { 0.2190201f, 0.5436678f, 0.2373121f };
    const float a = devt_sum[0] * o[0] + devt_sum[1] * o[1] + devt_sum[2] * o[2], Y = devt_y(o);
    float g, n;
    int m;
    if (!(a > 1e-9f) || !(Y > 0)) return;
    if (s < 0) s = 0;
    if (s > 1) {
        float c[3];
        devt_matrix(in, o, c);
        for (m = 0; m < 3; ++m) {
            const float d = white[m] - c[m] / a;           /* s of it, and this one is at 0 */
            if (d > 0 && s * d > white[m]) s = white[m] / d;
        }
        if (s < 1) s = 1;                        /* it was out already: left as it was */
    }
    g = (1 - s) * a * (1 / DEVT_SUM_1);
    for (m = 0; m < 3; ++m) o[m] = s * o[m] + g;
    n = devt_y(o);
    if (n > 1e-9f) for (m = 0; m < 3; ++m) o[m] *= Y / n;
}

/* The curve on each of the three, the hue put back: the middle one is where it was
 * between the two others, and the sum of the three (the light) is kept. (darktable's "preserve
 * hue" at 100 %, its default; less came no nearer to our JPG.) */
static inline void devt_tone(const devt_t *t, float o[3])
{
    float c[3], f;
    int m, hi, mid, lo;
    const float mean = (o[0] + o[1] + o[2]) / 3 > 0 ? (o[0] + o[1] + o[2]) / 3 : 0;
    float least = o[0] < o[1] ? o[0] : o[1];
    if (o[2] < least) least = o[2];
    if (least < 0) for (m = 0; m < 3; ++m) o[m] = mean + (o[m] - mean) * mean / (mean - least);     /* no light under 0 */
    for (m = 0; m < 3; ++m) { const int i = devt_at(o[m], &f); c[m] = t->sig[i] + f * (t->sig[i + 1] - t->sig[i]); }
    hi = o[0] >= o[1] ? (o[2] > o[0] ? 2 : 0) : (o[2] > o[1] ? 2 : 1);
    lo = o[0] < o[1] ? (o[2] < o[0] ? 2 : 0) : (o[2] < o[1] ? 2 : 1);
    if (hi == lo) { memcpy(o, c, sizeof c); return; }
    mid = 3 - hi - lo;
    {
        const float d = o[hi] - o[lo], s = d > 0 ? (o[mid] - o[lo]) / d : 0, two = o[lo] + o[mid];
        const float want = c[lo] + (c[hi] - c[lo]) * s, blend = two > 0 ? 2 * o[lo] / two : 0;
        const float light = blend * (c[0] + c[1] + c[2]) + (1 - blend) * (c[lo] + want + c[hi]);
        if (want <= c[mid]) {
            const float q = (s * c[hi] + (1 - s) * (light - c[hi])) / (2 - s);
            o[hi] = c[hi]; o[mid] = q; o[lo] = light - c[hi] - q;
        } else {
            const float q = (c[lo] * (1 - s) + s * (light - c[lo])) / (1 + s);
            o[lo] = c[lo]; o[mid] = q; o[hi] = light - c[lo] - q;
        }
    }
}

/* A pixel, linear Rec. 2020, exposed and balanced, to linear sRGB 0..1. */
static inline void devt_pixel(const devt_t *t, float o[3])
{
    float s = t->chroma, f;
    int m;
    if (t->zones) {
        const int i = devt_at(devt_y(o), &f);
        const float *a = t->z[i], *b = t->z[i + 1];
        for (m = 0; m < 3; ++m) o[m] *= a[m] + f * (b[m] - a[m]);
        s += a[3] + f * (b[3] - a[3]);
    }
    if (s != 1) devt_chroma(o, s);
    devt_tone(t, o);
    devt_matrix(devt_from2020, o, o);
    for (m = 0; m < 3; ++m) o[m] = o[m] <= 0 ? 0 : o[m] >= 1 ? 1 : o[m];
}
#endif
