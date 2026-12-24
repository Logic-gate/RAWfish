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
 *   5. local tone mapping (below): the brightness of each area chosen so
 *      that both the window and the room behind it are seen;
 *   6. the tone curve, gamma, the camera's darker shadows (below), and the
 *      user's adjustments (adjust.h: haze removal, contrast, vibrance,
 *      saturation), so before anything is rounded to 8 bits, and before the
 *      sharpening and the filters.
 *
 * Local tone mapping: "exposure fusion" (T. Mertens, J. Kautz, F. Van Reeth,
 * Pacific Graphics 2007), as HDR+ finishes its photos (Hasinoff et al.,
 * 2016). From the one merged picture several exposures are made on the
 * computer, from two stops lighter than the viewfinder down to one dark
 * enough for the brightest light; at each place the well exposed ones count
 * most, the viewfinder's own exposure above all, blended scale by scale
 * (Laplacian pyramid) so that no seam shows.
 * It is worked out on a small copy of the brightness; what comes out is by
 * how much each place is to be lightened or darkened, and that is applied to
 * the full picture following its edges (guided filter). The fine detail is
 * therefore the full picture's own, and only two small maps are kept in
 * memory instead of a stack of full-size pictures.
 *
 * Plain C, several threads; host test android/tests/hdrrender_test.c. */
#ifndef INDRAW_HDRRENDER_H
#define INDRAW_HDRRENDER_H

#include "adjust.h"
#include "demosaic.h"
#include "hdrmerge.h"            /* hdr_parallel, hdr_now_ms */

#define HDRR_TILE 128            /* the picture is developed in tiles this wide and high */
#define HDRR_STEP 1.3            /* stops between two of the exposures blended */
#define HDRR_CLIP 0.985f         /* a photosite from this share of its range on has clipped */

/* The look, 0..100 each (rawfish-ir.conf: hdrShadows, hdrContrast, hdrColour). */
typedef struct {
    int shadows;                 /* how far the shadows open: 0 as an ordinary photo's */
    int contrast;                /* an S curve on the brightness: 0 none      */
    int colour;                  /* the colours' strength: 0 as developed, 100 doubled */
} hdrr_look_t;
#define HDRR_LOOK_DEFAULT { 50, 15, 30 }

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
static inline void hdrr_curve_make(hdrr_curve_t *c)
{
    int i;
    for (i = 0; i <= HDRR_CAM; ++i) c->cam[i] = (float)hdrr_camera((double)i / HDRR_CAM);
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
 * the look; its new luminance is returned. The colour follows its brightness
 * (a darker shadow is not more coloured), times the look's strength. */
static inline float hdrr_finish(const hdrr_curve_t *cv, const hdrr_look_t *lk, float o[3])
{
    const float s = 1.0f + lk->colour / 100.0f, Y = hdrr_601[0] * o[0] + hdrr_601[1] * o[1] + hdrr_601[2] * o[2];
    const float Y2 = adjust_curve(hdrr_cam_read(cv->cam, Y), lk->contrast / 100.0f);
    const float q = fminf(Y2 / fmaxf(Y, 1e-3f), 1.1f) * s;
    int i;
    for (i = 0; i < 3; ++i) o[i] = adjust_clamp(Y2 + (o[i] - Y) * q, 0.0f, 1.0f);
    return hdrr_601[0] * o[0] + hdrr_601[1] * o[1] + hdrr_601[2] * o[2];
}

/* ---- the maps, on a small copy ------------------------------------------- */

/* One step down (half the size, a 1 3 3 1 filter) and up of a pyramid. */
static inline void hdrr_down(const float *s, int w, int h, float *d)
{
    static const float k[4] = { .125f, .375f, .375f, .125f };
    const int w2 = (w + 1) / 2, h2 = (h + 1) / 2;
    int x, y, i, j;
    for (y = 0; y < h2; ++y) for (x = 0; x < w2; ++x) {
        float v = 0;
        for (j = 0; j < 4; ++j) for (i = 0; i < 4; ++i) {
            int yy = 2 * y + j - 1, xx = 2 * x + i - 1;
            yy = yy < 0 ? 0 : yy >= h ? h - 1 : yy; xx = xx < 0 ? 0 : xx >= w ? w - 1 : xx;
            v += k[j] * k[i] * s[(size_t)yy * w + xx];
        }
        d[(size_t)y * w2 + x] = v;
    }
}
static inline float hdrr_up(const float *s, int w2, int h2, int x, int y)
{
    const float fx = (x - 0.5f) * 0.5f, fy = (y - 0.5f) * 0.5f;
    const int ix = (int)floorf(fx), iy = (int)floorf(fy);
    const float ax = fx - ix, ay = fy - iy;
    const int x0 = ix < 0 ? 0 : ix, x1 = ix + 1 < w2 ? ix + 1 : w2 - 1, y0 = iy < 0 ? 0 : iy, y1 = iy + 1 < h2 ? iy + 1 : h2 - 1;
    return (s[(size_t)y0 * w2 + x0] * (1 - ax) + s[(size_t)y0 * w2 + x1] * ax) * (1 - ay)
         + (s[(size_t)y1 * w2 + x0] * (1 - ax) + s[(size_t)y1 * w2 + x1] * ax) * ay;
}

/* The exposures blended: Y (w x h, the light) into F (0..1, gamma and the
 * camera's shadows included). top: how many stops the brightest light is over
 * the viewfinder's white; shadows: the look's. */
#define HDRR_LEVELS 5            /* the pyramid's scales: more and the shadows open less, fewer and halos show */
#define HDRR_MAX_EXP 7
static inline int hdrr_fuse(const float *Y, int w, int h, double top, int shadows, const hdrr_curve_t *cv, float *F)
{
    const size_t n = (size_t)w * h;
    int nexp = 2 + (int)ceil((top > 0 ? top : 0) / HDRR_STEP), lw[HDRR_LEVELS], lh[HDRR_LEVELS], nl = 1, l, j;
    size_t off[HDRR_LEVELS + 1], i;
    float *buf, *e, *wt, *acc, *sum;
    /* How much the lighter exposure counts: more in a scene of strong
     * contrast, whose dark side needs it, than in an even one, which it
     * would only flatten. */
    const float sh = shadows / 100.0f, light = 0.6f * sh + 0.9f * sh / (sh + 0.5f) * adjust_clamp((float)top, 0.0f, 2.0f);
    if (nexp > HDRR_MAX_EXP) nexp = HDRR_MAX_EXP;
    lw[0] = w; lh[0] = h; off[0] = 0; off[1] = n;
    while (nl < HDRR_LEVELS && (lw[nl - 1] > 4 || lh[nl - 1] > 4)) {
        lw[nl] = (lw[nl - 1] + 1) / 2; lh[nl] = (lh[nl - 1] + 1) / 2;
        off[nl + 1] = off[nl] + (size_t)lw[nl] * lh[nl]; ++nl;
    }
    buf = malloc((3 * off[nl] + n) * sizeof(float));
    if (!buf) return -1;
    e = buf; wt = e + off[nl]; acc = wt + off[nl]; sum = acc + off[nl];
    memset(acc, 0, off[nl] * sizeof(float));
    /* the weights' sum first: each exposure counts by how near the middle
     * of the scale it puts the place. The viewfinder's (j = 1) counts for
     * more: the photo stays near what it showed. */
#define HDRR_EXP(j) ((float)((j) == 0 ? 4.0 : exp2(-((j) - 1) * HDRR_STEP)))    /* + 2 stops, 0, - 1.3, - 2.6 ... */
#define HDRR_WT(v, j) (((j) == 0 ? light : (j) == 1 ? 4.0f : 1.0f) * expf(-12.5f * ((v) - 0.5f) * ((v) - 0.5f)) + 1e-5f)
    memset(sum, 0, n * sizeof(float));
    for (j = 0; j < nexp; ++j) {
        const float k = HDRR_EXP(j);
        for (i = 0; i < n; ++i) { const float v = hdrr_cam_read(cv->cam, hdrr_curve(cv, Y[i] * k)); sum[i] += HDRR_WT(v, j); }
    }
    for (j = 0; j < nexp; ++j) {
        const float k = HDRR_EXP(j);
        for (i = 0; i < n; ++i) { e[i] = hdrr_cam_read(cv->cam, hdrr_curve(cv, Y[i] * k)); wt[i] = HDRR_WT(e[i], j) / sum[i]; }
        for (l = 1; l < nl; ++l) {
            hdrr_down(e + off[l - 1], lw[l - 1], lh[l - 1], e + off[l]);
            hdrr_down(wt + off[l - 1], lw[l - 1], lh[l - 1], wt + off[l]);
        }
        for (l = 0; l < nl; ++l) {
            int x, y;
            for (y = 0; y < lh[l]; ++y) for (x = 0; x < lw[l]; ++x) {
                const size_t p = off[l] + (size_t)y * lw[l] + x;
                const float d = l + 1 < nl ? e[p] - hdrr_up(e + off[l + 1], lw[l + 1], lh[l + 1], x, y) : e[p];
                acc[p] += wt[p] * d;
            }
        }
    }
#undef HDRR_WT
#undef HDRR_EXP
    for (l = nl - 2; l >= 0; --l) {
        int x, y;
        for (y = 0; y < lh[l]; ++y) for (x = 0; x < lw[l]; ++x)
            acc[off[l] + (size_t)y * lw[l] + x] += hdrr_up(acc + off[l + 1], lw[l + 1], lh[l + 1], x, y);
    }
    for (i = 0; i < n; ++i) F[i] = adjust_clamp(acc[i], 0.0f, 0.985f);
    free(buf);
    return 0;
}

#define HDRR_LOG_FLOOR 0.004f    /* light added before the logarithm, so that the noise near black does not steer the map */
static inline float hdrr_log(float y) { return log2f(y + HDRR_LOG_FLOOR); }

/* The tone map: stops to add = a x log2(light) + b, a and b read between the
 * small copy's pixels (haze_map_t holds just such a pair). */
static inline float hdrr_read(const haze_map_t *m, float u, float v, float g)
{
    const float x = adjust_clamp(u * m->w - 0.5f, 0.0f, (float)(m->w - 1)), y = adjust_clamp(v * m->h - 0.5f, 0.0f, (float)(m->h - 1));
    const int x0 = (int)x, y0 = (int)y, x1 = x0 + 1 < m->w ? x0 + 1 : x0, y1 = y0 + 1 < m->h ? y0 + 1 : y0;
    const float fx = x - x0, fy = y - y0;
    const size_t p = (size_t)y0 * m->w, q = (size_t)y1 * m->w;
#define HDRR_B(t) ((t[p + x0] * (1 - fx) + t[p + x1] * fx) * (1 - fy) + (t[q + x0] * (1 - fx) + t[q + x1] * fx) * fy)
    return adjust_clamp(HDRR_B(m->a) * g + HDRR_B(m->b), -5.0f, 1.5f);
#undef HDRR_B
}

/* ---- the picture ------------------------------------------------------------ */

typedef struct {
    const hdrr_in_t *in;
    const hdrr_curve_t *cv;
    const haze_map_t *tone, *haze;   /* haze NULL: none */
    uint8_t *y, *u, *v;
    float k;                         /* 2 ^ stops */
    int fail;
} hdrr_ctx_t;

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
            float su = 0, sv = 0;
            for (i = 0; i < 4; ++i) {
                const int xx = x + (i & 1), yy = y + (i >> 1);
                const size_t q = (size_t)(yy + M) * W + xx + M;
                const float u = (tx + xx + 0.5f) / in->cw, v = (ty + yy + 0.5f) / in->ch;
                float b[3] = { dm_decode(rgb[3 * q]), dm_decode(rgb[3 * q + 1]), dm_decode(rgb[3 * q + 2]) }, o[3], L, g, Y;
                const uint8_t *cl = clip + q;
                const int f = cl[-W - 1] | cl[-W] | cl[-W + 1] | cl[-1] | cl[0] | cl[1] | cl[W - 1] | cl[W] | cl[W + 1];
                int m;
                hdrr_colour(in, b, f, c->k, o);
                L = hdrr_lum(o);
                g = exp2f(hdrr_read(c->tone, u, v, hdrr_log(L)));
                for (m = 0; m < 3; ++m) o[m] = hdrr_curve(c->cv, o[m] * g);
                Y = hdrr_finish(c->cv, &in->look, o);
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
    hdrr_curve_t *cv;
    hdrr_ctx_t cx;
    float *rgb = NULL, *Y, *F, *l, *t, *lt, *ll;
    double t0 = hdr_now_ms();
    int nt = in ? in->threads : 0, s, w, h, X, Z, i, j, col[4], rc = -2, rg;
    size_t n, p;
    if (!in || !in->px || !y || !u || !v || !rep || in->cw < 32 || in->ch < 32 || (in->cw & 1) || (in->ch & 1) || (in->cx & 1) || (in->cy & 1) ||
        in->cx < 0 || in->cy < 0 || in->cx + in->cw > in->w || in->cy + in->ch > in->h || (in->w & 1) || (in->h & 1) ||
        (in->shade && (in->sr < 2 || in->sc < 2)) || in->look.shadows < 0 || in->look.shadows > 100 ||
        in->look.contrast < 0 || in->look.contrast > 100 || in->look.colour < 0 || in->look.colour > 100)
        return -1;
    for (i = 0; i < 4; ++i) if (!(in->black[i] < in->white)) return -1;
    if (nt <= 0) { const long np = sysconf(_SC_NPROCESSORS_ONLN); nt = np > 0 ? (int)np : 4; }
    memset(rep, 0, sizeof *rep); rep->haze_t = 1;
    memset(&tone, 0, sizeof tone); memset(&haze, 0, sizeof haze); memset(&cx, 0, sizeof cx);
    cx.k = (float)exp2(in->stops);
    hdrr_cfa(in->cfa, col);

    /* The small copy, about 512 wide: the means of its 2x2 squares. */
    s = (in->cw / 2 + 256) / 512; if (s < 1) s = 1;
    w = in->cw / 2 / s; h = in->ch / 2 / s; n = (size_t)w * h;
    cv = malloc(sizeof *cv);
    rgb = malloc(n * 9 * sizeof(float));
    tone.a = malloc(n * sizeof(float)); tone.b = malloc(n * sizeof(float)); tone.w = w; tone.h = h;
    if (!cv || !rgb || !tone.a || !tone.b) goto done;
    Y = rgb + 3 * n; F = Y + n; l = F + n; t = l + n; lt = t + n; ll = lt + n;
    hdrr_curve_make(cv);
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
    /* the tone map: the exposures blended, what that adds to each place in
     * stops, then as a line of the logarithm of the light (guided filter) */
    if (hdrr_fuse(Y, w, h, rep->range_stops, in->look.shadows, cv, F)) goto done;
    for (p = 0; p < n; ++p) {
        l[p] = hdrr_log(Y[p]);
        t[p] = adjust_clamp(log2f((float)hdrr_untone(hdrr_uncam(cv->cam, F[p])) + HDRR_LOG_FLOOR) - l[p], -5.0f, 1.5f);
        lt[p] = l[p] * t[p]; ll[p] = l[p] * l[p];
        if (t[p] > rep->lift) rep->lift = t[p];
        if (t[p] < rep->cut) rep->cut = t[p];
    }
    rg = w / 24 > 2 ? w / 24 : 2;
    if (haze_box(l, w, h, rg) || haze_box(t, w, h, rg) || haze_box(lt, w, h, rg) || haze_box(ll, w, h, rg)) goto done;
    for (p = 0; p < n; ++p) {
        tone.a[p] = (lt[p] - l[p] * t[p]) / (fmaxf(ll[p] - l[p] * l[p], 0.0f) + 0.10f);
        tone.b[p] = t[p] - tone.a[p] * l[p];
    }
    if (haze_box(tone.a, w, h, rg) || haze_box(tone.b, w, h, rg)) goto done;
    /* the haze's map, on the small copy as it comes out of the tone mapping */
    if (in->adj.haze > 0) {
        for (Z = 0; Z < h; ++Z) for (X = 0; X < w; ++X) {
            float g;
            p = (size_t)Z * w + X;
            g = exp2f(hdrr_read(&tone, (X + 0.5f) / w, (Z + 0.5f) / h, hdrr_log(Y[p])));
            for (i = 0; i < 3; ++i) rgb[3 * p + i] = hdrr_curve(cv, rgb[3 * p + i] * g);
            hdrr_finish(cv, &in->look, rgb + 3 * p);
        }
        if (haze_build(rgb, w, h, hdrr_601, in->adj.haze, &haze)) goto done;
        rep->haze_t = haze.mean_t;
    }
    free(rgb); rgb = NULL;
    rep->ms_maps = hdr_now_ms() - t0;
    t0 = hdr_now_ms();
    cx.in = in; cx.cv = cv; cx.tone = &tone; cx.haze = in->adj.haze > 0 ? &haze : NULL;
    cx.y = y; cx.u = u; cx.v = v;
    hdr_parallel(hdrr_rows, &cx, (in->ch + HDRR_TILE - 1) / HDRR_TILE, nt);
    rep->ms_render = hdr_now_ms() - t0;
    rc = cx.fail ? -2 : 0;
done:
    free(cv); free(rgb); haze_free(&tone); haze_free(&haze);
    return rc;
}

#endif /* INDRAW_HDRRENDER_H */
