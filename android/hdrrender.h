/* hdrrender.h -- the merged HDR mosaic (hdrmerge.h) developed into a picture,
 * for our JPG: a planar YUV frame as the camera would give one, so that the
 * rest of our JPG's making (noise filters, lens fix, sharpening, filters,
 * compression, Exif) is the same code as for any photo of ours.
 *
 * The steps, for each pixel, in floating point from end to end:
 *   1. black taken away, the lens's shading evened out, the white balance;
 *   2. a full colour at every pixel (demosaic.h);
 *   3. where the sensor clipped, a neutral highlight instead of a pink one;
 *   4. the sensor's colours turned into sRGB's;
 *   5. tone mapping (below): the light parts darkened, the dark ones
 *      lightened, so that both the window and the room behind it are seen;
 *   6. the tone curve, gamma, the camera's darker shadows (below), and the
 *      user's adjustments (adjust.h: haze removal, contrast, vibrance,
 *      saturation), so before anything is rounded to 8 bits, and before the
 *      sharpening and the filters; last, the five tones' own settings
 *      (hdrtones.h).
 *
 * Tone mapping: one curve for the whole picture says how much a light is to be
 * lightened or darkened (hdrr_tones), so two places equally lit are always
 * treated alike, whatever is around them. Until patch 0725 several exposures
 * were blended scale by scale (exposure fusion, T. Mertens, J. Kautz, F. Van
 * Reeth, 2007): what a place got depended on its neighbours, and it showed, a
 * window's frame darkened with its panes, soft bright and dark patches on the
 * walls, as from an airbrush.
 *
 * Applied to each pixel's own light, the curve also flattens every small
 * contrast: curtains and skirting boards fade. So the light it is given is that
 * of the surface the pixel belongs to: the mean around it where the light
 * varies little, the pixel's own at an edge (guided filter, K. He, J. Sun, X.
 * Tang, 2010). The look's relief says up to which contrast; at 0, strictly pixel
 * by pixel. Only two small maps are kept in memory.
 *
 * Plain C, several threads; host test android/tests/hdrrender_test.c. */
#ifndef INDRAW_HDRRENDER_H
#define INDRAW_HDRRENDER_H

#include "adjust.h"
#include "demosaic.h"
#include "hdrmerge.h"            /* hdr_parallel, hdr_now_ms */
#include "hdrtones.h"            /* the five tones                           */

#define HDRR_TILE 128            /* the picture is developed in tiles this wide and high */
#define HDRR_STEP 1.3            /* stops between two of the exposures blended */
#define HDRR_CLIP 0.985f         /* a photosite from this share of its range on has clipped */

/* The look, 0..100 each (rawfish-ir.conf, [hdr]). */
typedef struct {
    int shadows;                 /* how far the shadows open: 0 as an ordinary photo's */
    int highlights;              /* how far the light parts are darkened: 0 as an ordinary photo's, 100 all of the window seen */
    int relief;                  /* 0: each pixel by its own light alone; more: small contrasts kept as they are */
    int contrast;                /* an S curve on the brightness: 0 none      */
    int colour;                  /* the colours' strength: 0 half of it, 30 as the camera's JPEG, 50 as developed, 100 half as much again */
    int open;                    /* the dark tones lifted by one curve, the blacks kept, where dark parts cover a third of the picture: 0 none, up to 200 */
    int local;                   /* contrast inside each surface, its mean kept: 0 none */
    int blacks;                  /* the darkest tones given back what the camera's darker shadows take: 0 none, 100 all */
    int tones[HDRT_TONES][HDRT_VALUES];   /* the blacks', shadows', mids', highlights' and whites' own settings (hdrtones.h): 0 none */
} hdrr_look_t;
#define HDRR_LOOK_DEFAULT { 50, 100, 50, 15, 30, 0, 0, 0, { { 0 } } }

typedef struct {
    const uint16_t *px;          /* the mosaic, w x h, no padding            */
    int w, h;
    double black[4], white;      /* its levels, black per place of the 2x2 square */
    int cfa;                     /* 0 RGGB, 1 GRBG, 2 GBRG, 3 BGGR            */
    double wb_r, wb_b;           /* the white balance: red's and blue's gains, green 1 */
    double m[9];                 /* balanced sensor colours -> linear sRGB, white to white */
    const float *shade;          /* the lens's shading: sr x sc points of 4 gains (R, Ge, Go, B), or NULL */
    int sr, sc;
    double stops;                /* how many stops the mosaic is under the viewfinder */
    int cx, cy, cw, ch;          /* the part to develop (the zoom, 4:3 or 16:9): even */
    hdrr_look_t look;
    adjust_t adj;
    int threads;                 /* 0: one per processor, at most 8           */
} hdrr_in_t;

typedef struct {
    double range_stops;          /* how far the brightest 0.1 % is above the viewfinder's white */
    double lift, cut;            /* the tone mapping's largest lightening and darkening, stops */
    float haze_t;                /* the light the haze let through (1: none)  */
    float dark;                  /* the share of the picture that is dark, before the shadows are lifted */
    double ms_maps, ms_render;
} hdrr_report_t;

/* ---- the tone curve ------------------------------------------------------
 * A light of 0..16 (1: the viewfinder's white) to 0..1, gamma included: a
 * little gain, straight up to the knee, then a shoulder (the DNG preview's
 * curve, set against the camera's own JPEG), then sRGB's gamma. */
#define HDRR_GAIN 1.2
#define HDRR_KNEE 0.45
#define HDRR_TOP 16.0
#define HDRR_N 4096
#define HDRR_CAM 256
typedef struct {
    float t[HDRR_N + 2];         /* hdrr_tone                                 */
    float cam[HDRR_CAM + 2];     /* the camera's shadows, hdrr_camera         */
} hdrr_curve_t;

static inline double hdrr_tone(double v)
{
    double s = v * HDRR_GAIN;
    if (s <= 0) return 0;
    if (s > HDRR_KNEE) s = HDRR_KNEE + (1 - HDRR_KNEE) * (1 - exp(-(s - HDRR_KNEE) / (1 - HDRR_KNEE)));
    return s <= 0.0031308 ? 12.92 * s : 1.055 * pow(s, 1 / 2.4) - 0.055;
}
/* The light that hdrr_tone takes to e. */
static inline double hdrr_untone(double e)
{
    double s;
    if (e <= 0) return 0;
    if (e > 0.995) e = 0.995;
    s = e <= 0.04045 ? e / 12.92 : pow((e + 0.055) / 1.055, 2.4);
    if (s > HDRR_KNEE) s = HDRR_KNEE - (1 - HDRR_KNEE) * log(1 - (s - HDRR_KNEE) / (1 - HDRR_KNEE));
    return s / HDRR_GAIN;
}
/* The camera's own JPEG is darker than hdrr_tone in the shadows (a dark grey
 * of 50 out of 255 comes out near 16): without that the HDR photo looked
 * veiled. Its levels against ours, both 0..1, at 0, 1/16 ... 1: measured on
 * eight scenes shot both ways with the Jolla Phone 2's 26 mm (24 Dec 2026).
 * Between them, a curve through the points that never goes down (F. Fritsch,
 * J. Butland, SIAM J. Sci. Stat. Comput. 1984: the slope at a point is the
 * harmonic mean of the slopes on its two sides). */
static inline double hdrr_camera(double v)
{
    static const double k[17] = { 0, .007, .024, .054, .098, .163, .240, .323, .403, .475, .542, .609, .671, .738, .805, .881, .992 };
    double x = (v <= 0 ? 0 : v >= 1 ? 1 : v) * 16, a, b, s0, s1, d;
    int i = (int)x;
    if (i > 15) i = 15;
    x -= i;
    d = k[i + 1] - k[i];
    a = i > 0 ? k[i] - k[i - 1] : 0; b = i < 15 ? k[i + 2] - k[i + 1] : d;
    s0 = a > 0 ? 2 * a * d / (a + d) : a; s1 = 2 * b * d / (b + d);
    return k[i] + x * (s0 + x * (3 * d - 2 * s0 - s1 + x * (s0 + s1 - 2 * d)));
}
/* A table of HDRR_CAM steps read at v, 0..1. */
static inline float hdrr_cam_read(const float *t, float v)
{
    const float x = adjust_clamp(v, 0.0f, 1.0f) * HDRR_CAM;
    const int i = (int)x;
    return t[i] + (x - i) * (t[i + 1] - t[i]);
}
/* The way back: what the table takes to v. */
static inline float hdrr_uncam(const float *t, float v)
{
    int lo = 0, hi = HDRR_CAM;
    if (v >= t[HDRR_CAM]) return 1;
    if (v <= 0) return 0;
    while (hi - lo > 1) { const int m = (lo + hi) / 2; if (t[m] <= v) lo = m; else hi = m; }
    return (lo + (v - t[lo]) / (t[hi] - t[lo])) / HDRR_CAM;
}
static inline void hdrr_curve_make(hdrr_curve_t *c, int blacks)
{
    int i;
    /* look.blacks: the dark tones (under about 0.15 of the scale, less and less up
     * to 0.6) brought back towards what they were before the camera's darker shadows */
    for (i = 0; i <= HDRR_CAM; ++i) {
        const double v = (double)i / HDRR_CAM, t = v < 0.15 ? 0 : v > 0.6 ? 1 : (v - 0.15) / 0.45, y = hdrr_camera(v);
        c->cam[i] = (float)(y + (v > y ? v - y : 0) * (1 - t * t * (3 - 2 * t)) * blacks / 100.0);
    }
    c->cam[HDRR_CAM + 1] = c->cam[HDRR_CAM];
    for (i = 0; i <= HDRR_N + 1; ++i) { const double r = (double)i / HDRR_N; c->t[i] = (float)hdrr_tone(HDRR_TOP * r * r); }
}
/* hdrr_tone from the table, read in square roots (fine steps in the dark). */
static inline float hdrr_curve(const hdrr_curve_t *c, float v)
{
    float x;
    int i;
    if (v <= 0) return 0;
    x = sqrtf(v * (1.0f / (float)HDRR_TOP)) * HDRR_N;
    if (x >= HDRR_N) return c->t[HDRR_N];
    i = (int)x;
    return c->t[i] + (x - i) * (c->t[i + 1] - c->t[i]);
}

/* ---- colours -------------------------------------------------------------- */

/* Which colour each place of the 2x2 square has (0 red, 1 green, 2 blue). */
static inline void hdrr_cfa(int cfa, int col[4])
{
    static const int k[4][4] = { { 0, 1, 1, 2 }, { 1, 0, 2, 1 }, { 1, 2, 0, 1 }, { 2, 1, 1, 0 } };
    memcpy(col, k[cfa >= 0 && cfa < 4 ? cfa : 0], sizeof k[0]);
}

/* The shading's gain for colour k at (x, y) of the mosaic, between the map's
 * points (the two greens' maps averaged). */
static inline float hdrr_shade(const hdrr_in_t *in, int k, float x, float y)
{
    const float fx = x / (in->w - 1) * (in->sc - 1), fy = y / (in->h - 1) * (in->sr - 1);
    const int ix = (int)fx < in->sc - 1 ? (int)fx : in->sc - 2, iy = (int)fy < in->sr - 1 ? (int)fy : in->sr - 2;
    const float ax = fx - ix, ay = fy - iy;
    const float *p = in->shade + (size_t)(iy * in->sc + ix) * 4, *q = p + (size_t)in->sc * 4;
#define HDRR_G(m) (k == 0 ? (m)[0] : k == 2 ? (m)[3] : 0.5f * ((m)[1] + (m)[2]))
    return (HDRR_G(p) * (1 - ax) + HDRR_G(p + 4) * ax) * (1 - ay) + (HDRR_G(q) * (1 - ax) + HDRR_G(q + 4) * ax) * ay;
#undef HDRR_G
}

/* A balanced colour whose channels flagged in clip (bit 0 red, 1 green, 2
 * blue) reached the sensor's limit, to linear sRGB times k. A clipped value
 * only says "at least this much", and not the same for each colour once
 * balanced: the clipped ones take the highest of these limits, and at least
 * the mean of the others, a neutral guess (as the DNG's preview does). */
static inline void hdrr_colour(const hdrr_in_t *in, float c[3], int clip, float k, float out[3])
{
    int i;
    if (clip) {
        float bound = 0, kept = 0;
        int n = 0;
        for (i = 0; i < 3; ++i) if (clip & (1 << i)) bound = fmaxf(bound, c[i]); else { kept += c[i]; ++n; }
        if (n && kept / n > bound) bound = kept / n;
        for (i = 0; i < 3; ++i) if (clip & (1 << i)) c[i] = bound;
    }
    for (i = 0; i < 3; ++i)
        out[i] = fmaxf(k * (float)(in->m[3 * i] * c[0] + in->m[3 * i + 1] * c[1] + in->m[3 * i + 2] * c[2]), 0.0f);
}
static inline float hdrr_lum(const float c[3]) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }
static const float hdrr_601[3] = { 0.299f, 0.587f, 0.114f };     /* the weights of a JPEG's Y */

/* A developed colour (0..1, gamma included) given the camera's shadows and
 * the look; its new luminance is returned. The curves are applied to each
 * colour, as the camera does: steep in the shadows, they make a dark wooden
 * floor as red as on the camera's own JPEG. Applied to the luminance alone
 * (until patch 0725), they left it grey, like charcoal. */
static inline float hdrr_finish(const hdrr_curve_t *cv, const hdrr_look_t *lk, float o[3])
{
    const float s = 0.5f + lk->colour / 100.0f;
    float Y;
    int i;
    for (i = 0; i < 3; ++i) o[i] = adjust_curve(hdrr_cam_read(cv->cam, o[i]), lk->contrast / 100.0f);
    Y = hdrr_601[0] * o[0] + hdrr_601[1] * o[1] + hdrr_601[2] * o[2];
    for (i = 0; i < 3; ++i) o[i] = adjust_clamp(Y + (o[i] - Y) * s, 0.0f, 1.0f);
    return hdrr_601[0] * o[0] + hdrr_601[1] * o[1] + hdrr_601[2] * o[2];
}

/* ---- the maps, on a small copy ------------------------------------------- */

#define HDRR_LOG_FLOOR 0.004f    /* light added before the logarithm, so that the noise near black does not steer the map */
static inline float hdrr_log(float y) { return log2f(y + HDRR_LOG_FLOOR); }

/* The curve: the stops to add to a light, by its logarithm (hdrr_log). */
#define HDRR_TONES 512
#define HDRR_TONES_LO -8.0f
#define HDRR_TONES_HI 5.0f
static inline float hdrr_tones_read(const float *t, float l)
{
    const float x = adjust_clamp((l - HDRR_TONES_LO) * (HDRR_TONES / (HDRR_TONES_HI - HDRR_TONES_LO)), 0.0f, HDRR_TONES - 0.001f);
    const int i = (int)x;
    return t[i] + (x - i) * (t[i + 1] - t[i]);
}
/* Makes it. The light is given several exposures, from two stops lighter than
 * the viewfinder's down to one dark enough for the brightest light (top: how many
 * stops it is over the viewfinder's white); each counts by how near the middle
 * of the scale it puts the light, the viewfinder's own for more: the photo
 * stays near what it showed. The curve goes to their mean. The lighter exposure
 * counts for more in a scene of strong contrast, whose dark side needs it, than
 * in an even one, which it would only flatten. */
#define HDRR_MAX_EXP 7
static inline void hdrr_tones(const hdrr_curve_t *cv, const hdrr_look_t *lk, double top, float t[HDRR_TONES + 1])
{
    const float sh = lk->shadows / 100.0f, light = 0.6f * sh + 0.9f * sh / (sh + 0.5f) * adjust_clamp((float)top, 0.0f, 2.0f);
    int nexp = 2 + (int)ceil((top > 0 ? top : 0) / HDRR_STEP), i, j;
    float last = 0;
    if (nexp > HDRR_MAX_EXP) nexp = HDRR_MAX_EXP;
    for (i = 0; i <= HDRR_TONES; ++i) {
        const float l = HDRR_TONES_LO + i * ((HDRR_TONES_HI - HDRR_TONES_LO) / HDRR_TONES), y = fmaxf(exp2f(l) - HDRR_LOG_FLOOR, 0.0f);
        /* the darker exposures are for the light parts alone: they would only dim a room */
        const float own = adjust_clamp((hdrr_cam_read(cv->cam, hdrr_curve(cv, y)) - 0.3f) / 0.3f, 0.0f, 1.0f), dark = own * own * (3.0f - 2.0f * own);
        float sum = 0, mean = 0;
        for (j = 0; j < nexp; ++j) {
            const float k = j == 0 ? 4.0f : (float)exp2(-(j - 1) * HDRR_STEP);         /* + 2 stops, 0, - 1.3, - 2.6 ... */
            const float v = hdrr_cam_read(cv->cam, hdrr_curve(cv, y * k));
            const float w = (j == 0 ? light : j == 1 ? 4.0f : dark) * expf(-12.5f * (v - 0.5f) * (v - 0.5f)) + 1e-5f;
            sum += w; mean += w * v;
        }
        last = fmaxf(last, fminf(mean / sum, 0.985f));                                  /* a stronger light never comes out darker */
        t[i] = adjust_clamp(log2f((float)hdrr_untone(hdrr_uncam(cv->cam, last)) + HDRR_LOG_FLOOR) - l, -5.0f, 1.5f);
        if (t[i] < 0) t[i] *= lk->highlights / 100.0f;
    }
}
/* The contrast up to which a surface is taken as one, squared stops. */
static inline float hdrr_relief(int relief) { return 1.2f * (relief / 100.0f) * (relief / 100.0f); }

/* The logarithm of the light of the surface a pixel of light g (its
 * logarithm) belongs to: a x g + b, a and b read between the small copy's
 * pixels (haze_map_t holds just such a pair). */
static inline float hdrr_read(const haze_map_t *m, float u, float v, float g)
{
    const float x = adjust_clamp(u * m->w - 0.5f, 0.0f, (float)(m->w - 1)), y = adjust_clamp(v * m->h - 0.5f, 0.0f, (float)(m->h - 1));
    const int x0 = (int)x, y0 = (int)y, x1 = x0 + 1 < m->w ? x0 + 1 : x0, y1 = y0 + 1 < m->h ? y0 + 1 : y0;
    const float fx = x - x0, fy = y - y0;
    const size_t p = (size_t)y0 * m->w, q = (size_t)y1 * m->w;
#define HDRR_B(t) ((t[p + x0] * (1 - fx) + t[p + x1] * fx) * (1 - fy) + (t[q + x0] * (1 - fx) + t[q + x1] * fx) * fy)
    return HDRR_B(m->a) * g + HDRR_B(m->b);
#undef HDRR_B
}

/* ---- the shadows opened, the surfaces' own contrast ------------------------
 * Both work on the developed picture (0..1, gamma included), as an editor would.
 *
 * look.open: one curve for the whole picture, nothing at black, most at a dark
 * grey (2/7 of the scale), next to nothing from the middle on: the shadows rise
 * and the blacks stay. Its strength follows the share of the picture that is dark:
 * nothing under about a third, all of it from 62 %. 50: up to 30 levels of 255.
 * Over 100 the curve is applied a second time: once, stronger, it would come down again.
 *
 * look.local: each pixel is compared with the mean of the surface it belongs to
 * (guided filter, as the relief's), and the difference made larger. The mean
 * itself is put back, so that two surfaces do not grow apart, and an edge
 * (a large difference) is left as it is. Not in the blacks nor in the whites, where
 * it would show as a rim; next to nothing on differences as small as the noise. */
#define HDRR_OPEN_MOST 0.2353f                     /* at 100: 60 levels */
#define HDRR_DARK 0.3137f                          /* darker than this, 80 levels: a dark part */
#define HDRR_LOCAL_MOST 2.0f                       /* at 100: differences three times as large */
#define HDRR_LOCAL_EPS 0.07f                       /* a surface's contrast, squared logarithms */
typedef struct { haze_map_t base, soft, mean; float k; } hdrr_local_t;

static inline float hdrr_step(float a, float b, float x)
{
    const float t = adjust_clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
static inline float hdrr_open(float y, float s)
{
    float r;
    if (s > HDRR_OPEN_MOST) { y = hdrr_open(y, HDRR_OPEN_MOST); s -= HDRR_OPEN_MOST; }
    r = 1.0f - y;
    return y + s * 65.88f * y * y * r * r * r * r * r;       /* 65.88: the bump's own height brought to 1 */
}
static inline float hdrr_ln(float y) { return logf(fmaxf(y, 1.0f / 255.0f)); }
/* A colour, of luminance Y, through the curve. All of it multiplied by one factor, a
 * dark brown kept the strong colour of a shadow and came out orange; each channel
 * through the curve by itself, a wall got green and pink patches. So the hue is kept,
 * and the colour is weaker as it is lifted more (by the factor's square root). */
static inline float hdrr_open_colour(float o[3], float Y, float s)
{
    const float to = hdrr_open(Y, s), k = to / fmaxf(Y, 1e-4f), c = sqrtf(k);
    int m;
    for (m = 0; m < 3; ++m) o[m] = adjust_clamp(to + (o[m] - Y) * c, 0, 1);
    return hdrr_601[0] * o[0] + hdrr_601[1] * o[1] + hdrr_601[2] * o[2];
}
/* What to add to the logarithm l of a pixel, before the mean is put back. */
static inline float hdrr_local_raw(const hdrr_local_t *c, float u, float v, float l, float *base)
{
    const float b = hdrr_read(&c->base, u, v, l), d = l - b, hi = expf(fmaxf(b, hdrr_read(&c->soft, u, v, l)));
    *base = b;
    return d * c->k * expf(-(d * d) / (0.38f * 0.38f)) * (d * d / (d * d + 0.0004f))
             * hdrr_step(18 / 255.0f, 50 / 255.0f, expf(b)) * (1.0f - hdrr_step(185 / 255.0f, 235 / 255.0f, hi));
}
static inline float hdrr_local(const hdrr_local_t *c, float u, float v, float l)
{
    float b;
    const float d = hdrr_local_raw(c, u, v, l, &b);
    return expf(d - hdrr_read(&c->mean, u, v, b));
}
/* The guided mean of p steered by I (w x h, radius r), as a line per place: m. */
static inline int hdrr_guide(const float *I, const float *p, int w, int h, int r, float eps, haze_map_t *m)
{
    const size_t n = (size_t)w * h;
    float *t = malloc(4 * n * sizeof(float)), *mi = t, *mp = t + n, *ii = t + 2 * n, *ip = t + 3 * n;
    size_t i;
    int rc = -1;
    m->w = w; m->h = h;
    m->a = malloc(n * sizeof(float)); m->b = malloc(n * sizeof(float));
    if (!t || !m->a || !m->b) goto out;
    for (i = 0; i < n; ++i) { mi[i] = I[i]; mp[i] = p[i]; ii[i] = I[i] * I[i]; ip[i] = I[i] * p[i]; }
    if (haze_box(mi, w, h, r) || haze_box(mp, w, h, r) || haze_box(ii, w, h, r) || haze_box(ip, w, h, r)) goto out;
    for (i = 0; i < n; ++i) {
        m->a[i] = (ip[i] - mi[i] * mp[i]) / (fmaxf(ii[i] - mi[i] * mi[i], 0.0f) + eps);
        m->b[i] = mp[i] - m->a[i] * mi[i];
    }
    rc = haze_box(m->a, w, h, r) || haze_box(m->b, w, h, r) ? -1 : 0;
out:
    free(t);
    return rc;
}
static inline void hdrr_local_free(hdrr_local_t *c) { haze_free(&c->base); haze_free(&c->soft); haze_free(&c->mean); }
/* The maps, from the small copy's developed luminance Y. */
static inline int hdrr_local_build(const float *Y, int w, int h, int local, hdrr_local_t *c)
{
    const size_t n = (size_t)w * h;
    const int r = w / 24 > 2 ? w / 24 : 2;
    float *l = malloc(2 * n * sizeof(float)), *d = l + n, b;
    size_t p;
    int rc = -1;
    memset(c, 0, sizeof *c);
    if (!l) return -1;
    c->k = HDRR_LOCAL_MOST * local / 100.0f;
    for (p = 0; p < n; ++p) l[p] = hdrr_ln(Y[p]);
    if (hdrr_guide(l, l, w, h, r, HDRR_LOCAL_EPS, &c->base)) goto out;
    c->soft.w = w; c->soft.h = h;
    c->soft.a = calloc(n, sizeof(float)); c->soft.b = malloc(n * sizeof(float));
    if (!c->soft.a || !c->soft.b) goto out;
    memcpy(c->soft.b, l, n * sizeof(float));
    if (haze_box(c->soft.b, w, h, 2)) goto out;
    for (p = 0; p < n; ++p)
        d[p] = hdrr_local_raw(c, ((int)(p % (size_t)w) + 0.5f) / w, ((int)(p / (size_t)w) + 0.5f) / h, l[p], &b);
    rc = hdrr_guide(l, d, w, h, r, HDRR_LOCAL_EPS, &c->mean);
out:
    free(l);
    return rc;
}
/* The share of the small copy that is dark, its small details aside. */
static inline int hdrr_dark_share(const float *Y, int w, int h, float *share)
{
    const size_t n = (size_t)w * h;
    haze_map_t m;
    size_t p, dark = 0;
    memset(&m, 0, sizeof m);
    if (hdrr_guide(Y, Y, w, h, w / 32 > 2 ? w / 32 : 2, 0.0009f, &m)) { haze_free(&m); return -1; }
    for (p = 0; p < n; ++p) dark += m.a[p] * Y[p] + m.b[p] < HDRR_DARK;
    haze_free(&m);
    *share = (float)((double)dark / (double)n);
    return 0;
}

/* ---- the picture ------------------------------------------------------------ */

typedef struct {
    const hdrr_in_t *in;
    const hdrr_curve_t *cv;
    const haze_map_t *tone, *haze;   /* haze NULL: none */
    const float *tones;              /* hdrr_tones */
    const hdrr_local_t *local;       /* NULL: none */
    float open;                      /* hdrr_open's strength */
    const hdrt_t *five;              /* the five tones; NULL: none */
    uint8_t *y, *u, *v;
    float k;                         /* 2 ^ stops */
    int fail;
} hdrr_ctx_t;

/* The colour o, of luminance Y, brought to the luminance to; the new one returned. */
static inline float hdrr_scale(float o[3], float Y, float to)
{
    const float k = to / fmaxf(Y, 1e-4f);
    int m;
    for (m = 0; m < 3; ++m) o[m] = adjust_clamp(o[m] * k, 0, 1);
    return hdrr_601[0] * o[0] + hdrr_601[1] * o[1] + hdrr_601[2] * o[2];
}
static inline uint8_t hdrr_byte(float v) { return (uint8_t)(v <= 0 ? 0 : v >= 1 ? 255 : (int)(v * 255.0f + 0.5f)); }

/* The picture's rows of tiles [r0, r1). */
static inline void hdrr_rows(void *p, int r0, int r1)
{
    hdrr_ctx_t *c = p;
    const hdrr_in_t *in = c->in;
    const int M = DM_MARGIN, S = HDRR_TILE + 2 * M;
    const float kc = in->adj.contrast / 100.0f, vib = in->adj.vibrance / 100.0f, sat = in->adj.saturation / 100.0f;
    float *buf = malloc((size_t)S * S * (1 + 3 + 5) * sizeof(float));
    uint8_t *clip = malloc((size_t)S * S);
    float *mos = buf, *rgb = buf ? buf + (size_t)S * S : NULL, *work = buf ? rgb + (size_t)S * S * 3 : NULL;
    float inv[4], wb[3] = { (float)in->wb_r, 1.0f, (float)in->wb_b };
    int col[4], r, tx, x, y, i;
    if (!buf || !clip) { free(buf); free(clip); c->fail = 1; return; }
    hdrr_cfa(in->cfa, col);
    for (i = 0; i < 4; ++i) inv[i] = (float)(1.0 / (in->white - in->black[i]));
    for (r = r0; r < r1; ++r) for (tx = 0; tx < in->cw; tx += HDRR_TILE) {
        const int ty = r * HDRR_TILE, tw = in->cw - tx < HDRR_TILE ? in->cw - tx : HDRR_TILE;
        const int th = in->ch - ty < HDRR_TILE ? in->ch - ty : HDRR_TILE, W = tw + 2 * M, H = th + 2 * M;
        /* 1. the mosaic of the tile and its margin, mirrored outside the
         * sensor (on a photosite of the same colour) */
        for (y = 0; y < H; ++y) {
            int sy = in->cy + ty + y - M;
            sy = sy < 0 ? -sy : sy >= in->h ? 2 * (in->h - 1) - sy : sy;
            for (x = 0; x < W; ++x) {
                int sx = in->cx + tx + x - M, ph;
                float v, g = 1;
                sx = sx < 0 ? -sx : sx >= in->w ? 2 * (in->w - 1) - sx : sx;
                ph = ((sy & 1) << 1) | (sx & 1);
                v = (in->px[(size_t)sy * in->w + sx] - (float)in->black[ph]) * inv[ph];
                clip[(size_t)y * W + x] = v >= HDRR_CLIP ? (uint8_t)(1 << col[ph]) : 0;
                if (in->shade) g = hdrr_shade(in, col[ph], (float)sx, (float)sy);
                mos[(size_t)y * W + x] = dm_encode(v * g * wb[col[ph]]);
            }
        }
        /* 2. */
        dm_tile(mos, W, H, col, rgb, work);
        /* 3 to 6. */
        for (y = 0; y < th; y += 2) for (x = 0; x < tw; x += 2) {
            float su = 0, sv = 0, four[4][3], Ys[4], l = 0, k = 1;
            for (i = 0; i < 4; ++i) {
                const int xx = x + (i & 1), yy = y + (i >> 1);
                const size_t q = (size_t)(yy + M) * W + xx + M;
                const float u = (tx + xx + 0.5f) / in->cw, v = (ty + yy + 0.5f) / in->ch;
                float b[3] = { dm_decode(rgb[3 * q]), dm_decode(rgb[3 * q + 1]), dm_decode(rgb[3 * q + 2]) }, *o = four[i], L, g;
                const uint8_t *cl = clip + q;
                const int f = cl[-W - 1] | cl[-W] | cl[-W + 1] | cl[-1] | cl[0] | cl[1] | cl[W - 1] | cl[W] | cl[W + 1];
                int m;
                hdrr_colour(in, b, f, c->k, o);
                L = hdrr_lum(o);
                g = exp2f(hdrr_tones_read(c->tones, hdrr_read(c->tone, u, v, hdrr_log(L))));
                for (m = 0; m < 3; ++m) o[m] = hdrr_curve(c->cv, o[m] * g);
                Ys[i] = hdrr_finish(c->cv, &in->look, o);
                if (c->open > 0) Ys[i] = hdrr_open_colour(o, Ys[i], c->open);
                l += 0.25f * Ys[i];
            }
            /* the surfaces' own contrast: one factor for the four pixels, half as noisy */
            if (c->local) k = hdrr_local(c->local, (tx + x + 1.0f) / in->cw, (ty + y + 1.0f) / in->ch, hdrr_ln(l));
            for (i = 0; i < 4; ++i) {
                const int xx = x + (i & 1), yy = y + (i >> 1);
                const float u = (tx + xx + 0.5f) / in->cw, v = (ty + yy + 0.5f) / in->ch;
                float *o = four[i], Y = Ys[i];
                int m;
                if (c->local) Y = hdrr_scale(o, Y, Y * k);
                if (c->haze) {
                    const float t = 1.0f / haze_t(c->haze, u, v, Y);
                    for (m = 0; m < 3; ++m) o[m] = adjust_clamp((o[m] - c->haze->air[m]) * t + c->haze->air[m], 0, 1);
                    Y = hdrr_601[0] * o[0] + hdrr_601[1] * o[1] + hdrr_601[2] * o[2];
                }
                if (kc != 0) {
                    const float Y2 = adjust_curve(Y, kc);
                    for (m = 0; m < 3; ++m) o[m] = adjust_clamp(o[m] + Y2 - Y, 0, 1);
                    Y = hdrr_601[0] * o[0] + hdrr_601[1] * o[1] + hdrr_601[2] * o[2];
                }
                if (vib != 0 || sat != 0) {
                    const float s = adjust_chroma(o, Y, vib, sat);
                    for (m = 0; m < 3; ++m) o[m] = Y + (o[m] - Y) * s;
                }
                if (c->five) Y = hdrt_apply(c->five, hdrr_601, o, Y);
                c->y[(size_t)(ty + yy) * in->cw + tx + xx] = hdrr_byte(Y);
                su += 0.564334f * (o[2] - Y); sv += 0.713267f * (o[0] - Y);
            }
            i = (ty + y) / 2 * (in->cw / 2) + (tx + x) / 2;
            c->u[i] = hdrr_byte(su * 0.25f + 128.0f / 255.0f);
            c->v[i] = hdrr_byte(sv * 0.25f + 128.0f / 255.0f);
        }
    }
    free(buf); free(clip);
}

static inline int hdrr_cmp(const void *a, const void *b)
{
    const float x = *(const float *)a, y = *(const float *)b;
    return x < y ? -1 : x > y;
}

/* Develops in->cw x in->ch into the planes y (cw x ch), u and v (half the
 * size each way), as a JPEG wants them. 0; -1 bad arguments; -2 memory. */
static inline int hdrr_render(const hdrr_in_t *in, uint8_t *y, uint8_t *u, uint8_t *v, hdrr_report_t *rep)
{
    haze_map_t tone, haze;
    hdrr_local_t local;
    hdrr_curve_t *cv;
    hdrr_ctx_t cx;
    hdrt_t five;
    float *rgb = NULL, *Y, *F, *l, *ll, tones[HDRR_TONES + 1], eps;
    double t0 = hdr_now_ms();
    int nt = in ? in->threads : 0, s, w, h, X, Z, i, j, col[4], rc = -2, rg;
    size_t n, p;
    if (!in || !in->px || !y || !u || !v || !rep || in->cw < 32 || in->ch < 32 || (in->cw & 1) || (in->ch & 1) || (in->cx & 1) || (in->cy & 1) ||
        in->cx < 0 || in->cy < 0 || in->cx + in->cw > in->w || in->cy + in->ch > in->h || (in->w & 1) || (in->h & 1) ||
        (in->shade && (in->sr < 2 || in->sc < 2)) || in->look.shadows < 0 || in->look.shadows > 100 ||
        in->look.highlights < 0 || in->look.highlights > 100 || in->look.relief < 0 || in->look.relief > 100 ||
        in->look.contrast < 0 || in->look.contrast > 100 || in->look.colour < 0 || in->look.colour > 100 ||
        in->look.open < 0 || in->look.open > 200 || in->look.blacks < 0 || in->look.blacks > 100 || in->look.local < 0 || in->look.local > 100)
        return -1;
    for (i = 0; i < 4; ++i) if (!(in->black[i] < in->white)) return -1;
    for (i = 0; i < HDRT_TONES; ++i) for (j = 0; j < HDRT_VALUES; ++j) if (in->look.tones[i][j] < -100 || in->look.tones[i][j] > 100) return -1;
    if (nt <= 0) { const long np = sysconf(_SC_NPROCESSORS_ONLN); nt = np > 0 ? (int)np : 4; }
    memset(rep, 0, sizeof *rep); rep->haze_t = 1;
    memset(&tone, 0, sizeof tone); memset(&haze, 0, sizeof haze); memset(&local, 0, sizeof local); memset(&cx, 0, sizeof cx);
    cx.k = (float)exp2(in->stops);
    if (hdrt_active(in->look.tones)) { hdrt_make(in->look.tones, &five); cx.five = &five; }
    hdrr_cfa(in->cfa, col);

    /* The small copy, about 512 wide: the means of its 2x2 squares. */
    s = (in->cw / 2 + 256) / 512; if (s < 1) s = 1;
    w = in->cw / 2 / s; h = in->ch / 2 / s; n = (size_t)w * h;
    cv = malloc(sizeof *cv);
    rgb = malloc(n * 7 * sizeof(float));
    tone.a = malloc(n * sizeof(float)); tone.b = malloc(n * sizeof(float)); tone.w = w; tone.h = h;
    if (!cv || !rgb || !tone.a || !tone.b) goto done;
    Y = rgb + 3 * n; F = Y + n; l = F + n; ll = l + n;
    hdrr_curve_make(cv, in->look.blacks);
    for (Z = 0; Z < h; ++Z) for (X = 0; X < w; ++X) {
        double q[4] = { 0, 0, 0, 0 };
        float c[3] = { 0, 0, 0 };
        const float fx = in->cx + (X + 0.5f) * 2 * s, fy = in->cy + (Z + 0.5f) * 2 * s;
        int f = 0;
        for (j = 0; j < 2 * s; ++j) for (i = 0; i < 2 * s; ++i)
            q[((j & 1) << 1) | (i & 1)] += in->px[(size_t)(in->cy + Z * 2 * s + j) * in->w + in->cx + X * 2 * s + i];
        for (i = 0; i < 4; ++i) {
            const float a = (float)((q[i] / (s * s) - in->black[i]) / (in->white - in->black[i]));
            if (a >= 0.97f) f |= 1 << col[i];
            c[col[i]] += col[i] == 1 ? 0.5f * a : a;
        }
        c[0] *= (float)in->wb_r; c[2] *= (float)in->wb_b;
        if (in->shade) for (i = 0; i < 3; ++i) c[i] *= hdrr_shade(in, i, fx, fy);
        p = (size_t)Z * w + X;
        hdrr_colour(in, c, f, cx.k, rgb + 3 * p);
        Y[p] = hdrr_lum(rgb + 3 * p);
    }
    /* how bright the brightest light is */
    memcpy(F, Y, n * sizeof(float));
    qsort(F, n, sizeof(float), hdrr_cmp);
    rep->range_stops = log2(fmaxf(F[(size_t)((double)(n - 1) * 0.999)], 0.05f));
    /* the curve, then the light of the surface each place belongs to, as a line
     * of its own (guided filter) */
    hdrr_tones(cv, &in->look, rep->range_stops, tones);
    eps = hdrr_relief(in->look.relief);
    for (p = 0; p < n; ++p) {
        const float t = hdrr_tones_read(tones, hdrr_log(Y[p]));
        l[p] = hdrr_log(Y[p]); ll[p] = l[p] * l[p];
        if (t > rep->lift) rep->lift = t;
        if (t < rep->cut) rep->cut = t;
    }
    rg = w / 24 > 2 ? w / 24 : 2;
    if (eps > 0 && (haze_box(l, w, h, rg) || haze_box(ll, w, h, rg))) goto done;
    for (p = 0; p < n; ++p) {
        const float var = fmaxf(ll[p] - l[p] * l[p], 0.0f);
        tone.a[p] = eps > 0 ? var / (var + eps) : 1.0f;
        tone.b[p] = (1.0f - tone.a[p]) * l[p];
    }
    if (eps > 0 && (haze_box(tone.a, w, h, rg) || haze_box(tone.b, w, h, rg))) goto done;
    /* the other maps, on the small copy as it comes out of the tone mapping */
    {
        for (Z = 0; Z < h; ++Z) for (X = 0; X < w; ++X) {
            float g;
            p = (size_t)Z * w + X;
            g = exp2f(hdrr_tones_read(tones, hdrr_read(&tone, (X + 0.5f) / w, (Z + 0.5f) / h, hdrr_log(Y[p]))));
            for (i = 0; i < 3; ++i) rgb[3 * p + i] = hdrr_curve(cv, rgb[3 * p + i] * g);
            Y[p] = hdrr_finish(cv, &in->look, rgb + 3 * p);
        }
        if (hdrr_dark_share(Y, w, h, &rep->dark)) goto done;
        if (in->look.open) {
            cx.open = HDRR_OPEN_MOST * in->look.open / 100.0f * hdrr_step(0.313f, 0.62f, rep->dark);
            for (p = 0; p < n; ++p) Y[p] = hdrr_open_colour(rgb + 3 * p, Y[p], cx.open);
        }
        if (in->look.local) {
            if (hdrr_local_build(Y, w, h, in->look.local, &local)) goto done;
            cx.local = &local;
            for (p = 0; p < n; ++p)
                Y[p] = hdrr_scale(rgb + 3 * p, Y[p], Y[p] * hdrr_local(&local, ((int)(p % (size_t)w) + 0.5f) / w, ((int)(p / (size_t)w) + 0.5f) / h, hdrr_ln(Y[p])));
        }
        if (in->adj.haze > 0) {
            if (haze_build(rgb, w, h, hdrr_601, in->adj.haze, &haze)) goto done;
            rep->haze_t = haze.mean_t;
        }
    }
    free(rgb); rgb = NULL;
    rep->ms_maps = hdr_now_ms() - t0;
    t0 = hdr_now_ms();
    cx.in = in; cx.cv = cv; cx.tone = &tone; cx.tones = tones; cx.haze = in->adj.haze > 0 ? &haze : NULL;
    cx.y = y; cx.u = u; cx.v = v;
    hdr_parallel(hdrr_rows, &cx, (in->ch + HDRR_TILE - 1) / HDRR_TILE, nt);
    rep->ms_render = hdr_now_ms() - t0;
    rc = cx.fail ? -2 : 0;
done:
    free(cv); free(rgb); haze_free(&tone); haze_free(&haze); hdrr_local_free(&local);
    return rc;
}

#endif /* INDRAW_HDRRENDER_H */
