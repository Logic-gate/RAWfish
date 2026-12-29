/* hdrmerge.h -- the HDR photo's merge: several RAW16 frames of one scene,
 * aligned and merged into one Bayer mosaic with more range and less noise.
 *
 * The method is Google's "HDR+ with Bracketing" (Pixel 4a 5G / 5, 2021;
 * Google Research blog, 23 April 2021), on the base of HDR+ (Hasinoff et
 * al., SIGGRAPH Asia 2016):
 *   - a few SHORT frames, all at the same exposure, short enough that the
 *     highlights do not clip, and one LONG frame for the shadows;
 *   - the reference is a short frame (no clipped highlights, the least
 *     motion blur): the sharpest of the first three, as HDR+ chose it;
 *   - alignment as HDR+'s: on a grey image where each 2x2 Bayer quad is
 *     averaged, a four-level pyramid searched tile by tile, coarse to fine;
 *     the shifts are whole quads (two pixels), so that the colours of the
 *     mosaic stay where they are;
 *   - then, not in HDR+: a tile with nothing but noise to go by takes the
 *     hand's movement, told by the tiles that have detail (hdr_settle);
 *   - a merge decided PIXEL BY PIXEL, as the 2021 version does (its own
 *     words: "similar to the one used for Super Res Zoom", whose method
 *     Wronski et al. published in 2019): around each pixel, the mean of
 *     its colour's 3x3 neighbours in the reference and in the frame are
 *     compared with the difference their noise alone would make. A frame
 *     that agrees is merged; one that does not (something moved, a blur, a
 *     tile badly aligned) is left out there. Google gives no formula; ours
 *     is (1 - d^2 / (4 s)^2)^2, 0 beyond: a frame within 4 standard
 *     deviations of the noise is taken, fully when it agrees, less as it
 *     strays; beyond 4 (one chance in 15 000 from the noise alone) it is a
 *     real difference and left out. A hard limit, because the long frame
 *     counts up to tens of times more than a short one (next point): a
 *     softer weight, such as HDR+'s Wiener c s^2 / (d^2 + c s^2), let it
 *     carry a moved or blurred detail into the photo (host test).
 *     The four colours of a quad are taken or left together, by the mean of
 *     their four d^2 / s^2 (patch 0789): each for itself, an edge out by a
 *     pixel took the red of the long frame without its blue;
 *   - each frame merged is weighted by the inverse of its noise: the long
 *     frame, brought to the short frames' scale, is much cleaner in the
 *     shadows, so it carries them; where it clips (90 % of its white) it
 *     is left out, and the highlights come from the short frames alone.
 * The output stays a mosaic (the RAW of a DNG), at the short frames'
 * scale: the caller writes it with BaselineExposure so that a developer
 * opens it at the brightness the viewfinder showed.
 *
 * Noise: each frame's model is Camera2's SENSOR_NOISE_PROFILE, variance =
 * S x + O with x the signal in [0, 1] (white = 1), per colour. A camera that
 * gives none: the model is measured on the difference between the reference
 * and the best-aligned short frame (hdr_fit_noise), and scaled to each
 * frame's ISO (S with the gain, O with its square). A camera that gives an O
 * no sensor can have (0 on the Jolla Phone 2): its S is kept and O alone is
 * measured (hdr_read_noise). With O = 0 the noise of the dark parts was taken
 * for movement: there every other frame was left out, the long one first, and
 * the deep shadows came from a single short frame, noisy and too dark (28 Dec
 * 2026, two scenes with their frames kept; until patch 0783).
 *
 * Plain C, no camera needed: host test android/tests/hdrmerge_test.c.
 * Threads: the alignment and the merge run on up to 8 threads (pthreads).
 */
#ifndef INDRAW_HDRMERGE_H
#define INDRAW_HDRMERGE_H

#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define HDR_MAX_FRAMES 8        /* frames merged at most                     */
#define HDR_LEVELS 4            /* the alignment pyramid's levels            */
#define HDR_ROBUST_SIGMAS 4.0   /* a frame further than this from the reference (in noise sigmas) is left out */
#define HDR_LONG_CLIP 0.90      /* the long frame is left out from 90 % of its white */

/* One frame. Its pixels are the RAW16 mosaic, w x h, no row padding. */
typedef struct {
    const uint16_t *px;
    double black[4];            /* its black level per CFA phase: ((y & 1) << 1) | (x & 1) */
    double gain;                /* its exposure (time x ISO) over the short frames' (1 for them) */
    int iso;                    /* its ISO, to scale a measured noise model  */
    int have_noise;             /* 1: noise_s / noise_o below are its own (Camera2) */
    double noise_s[4], noise_o[4];   /* variance = s x + o, x in [0, 1] of its own range */
    int is_long;                /* 1: the long frame (left out where it clips) */
} hdr_frame_t;

typedef struct {
    int w, h;                   /* even, at least 64 x 64                    */
    double white;               /* the sensor's white level (same for all)   */
    int n;                      /* frames, 2..HDR_MAX_FRAMES                 */
    hdr_frame_t f[HDR_MAX_FRAMES];
    /* The output: out[y * w + x] = scale x (out_black[ph] + v x (white - out_black[ph])),
     * v the merged signal at the short frames' scale, clipped to [0, 1]. */
    double out_black[4];
    double out_scale;
    int threads;                /* 0: one per processor, at most 8           */
} hdr_in_t;

typedef struct {
    int ref;                    /* the reference frame (0-based)             */
    int dx[HDR_MAX_FRAMES], dy[HDR_MAX_FRAMES];   /* each frame's median shift, in pixels */
    float used_pct[HDR_MAX_FRAMES];  /* each frame's mean weight where it could be compared, % */
    float sharp[HDR_MAX_FRAMES];     /* the candidates' sharpness (0 for the others) */
    int noise_measured;         /* 1: no frame had a noise model; it was measured */
    double read_noise;          /* the read noise measured, in the sensor's steps; 0: the camera's own was taken */
    double noise_s, noise_o;    /* the model used for the reference (green)  */
    double ms_align, ms_merge;
} hdr_report_t;

/* ---- small helpers ---------------------------------------------------- */

static inline double hdr_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

/* Runs fn(ctx, y0, y1) over [0, rows) cut in bands, on nt threads. */
typedef void (*hdr_rows_fn)(void *ctx, int y0, int y1);
typedef struct { hdr_rows_fn fn; void *ctx; int y0, y1; } hdr_band_t;
static inline void *hdr_band_run(void *p) { hdr_band_t *b = p; b->fn(b->ctx, b->y0, b->y1); return NULL; }
static inline void hdr_parallel(hdr_rows_fn fn, void *ctx, int rows, int nt)
{
    pthread_t th[8];
    hdr_band_t band[8];
    int i, started[8] = { 0 };
    if (nt < 1) nt = 1;
    if (nt > 8) nt = 8;
    if (nt > rows) nt = rows > 0 ? rows : 1;
    for (i = 0; i < nt; ++i) {
        band[i].fn = fn; band[i].ctx = ctx;
        band[i].y0 = (int)((long)rows * i / nt); band[i].y1 = (int)((long)rows * (i + 1) / nt);
    }
    for (i = 1; i < nt; ++i) started[i] = pthread_create(&th[i], NULL, hdr_band_run, &band[i]) == 0;
    hdr_band_run(&band[0]);
    for (i = 1; i < nt; ++i) {
        if (started[i]) pthread_join(th[i], NULL);
        else hdr_band_run(&band[i]);            /* no thread: done here     */
    }
}

/* ---- the grey pyramid (alignment) ------------------------------------- */

/* One level: a float image. */
typedef struct { float *p; int w, h; } hdr_img_t;
typedef struct { hdr_img_t l[HDR_LEVELS]; } hdr_pyr_t;

/* The scale from each level to the next coarser one (HDR+: 2, 4, 4). */
static const int hdr_level_factor[HDR_LEVELS] = { 1, 2, 4, 4 };
/* The tile size and the search radius at each level (HDR+'s, figure 5 and
 * section 4: small tiles at the finest level, a wide search on the coarse). */
static const int hdr_tile[HDR_LEVELS] = { 16, 16, 8, 8 };
static const int hdr_radius[HDR_LEVELS] = { 1, 4, 4, 4 };

static inline void hdr_pyr_free(hdr_pyr_t *p)
{
    int i;
    for (i = 0; i < HDR_LEVELS; ++i) { free(p->l[i].p); p->l[i].p = NULL; }
}

typedef struct { const hdr_in_t *in; const hdr_frame_t *f; float *g; int gw; double clip; } hdr_grey_ctx_t;
static inline void hdr_grey_rows(void *p, int y0, int y1)
{
    const hdr_grey_ctx_t *c = p;
    const int w = c->in->w;
    const double W = c->in->white, inv = 1.0 / c->f->gain;
    const double s0 = 1.0 / (W - c->f->black[0]), s1 = 1.0 / (W - c->f->black[1]);
    const double s2 = 1.0 / (W - c->f->black[2]), s3 = 1.0 / (W - c->f->black[3]);
    int Y, X;
    for (Y = y0; Y < y1; ++Y) {
        const uint16_t *r0 = c->f->px + (size_t)(2 * Y) * w, *r1 = r0 + w;
        float *o = c->g + (size_t)Y * c->gw;
        for (X = 0; X < c->gw; ++X) {
            double v = ((r0[2 * X] - c->f->black[0]) * s0 + (r0[2 * X + 1] - c->f->black[1]) * s1 +
                        (r1[2 * X] - c->f->black[2]) * s2 + (r1[2 * X + 1] - c->f->black[3]) * s3) * 0.25 * inv;
            if (c->clip > 0 && v > c->clip) v = c->clip;
            o[X] = (float)v;
        }
    }
}

/* The grey image of frame f (each quad averaged, at the short frames'
 * scale), clipped at `clip` when > 0, and its coarser levels. 0 / -1. */
static inline int hdr_pyr_build(const hdr_in_t *in, const hdr_frame_t *f, double clip, int nt, hdr_pyr_t *p)
{
    int l, x, y;
    memset(p, 0, sizeof *p);
    p->l[0].w = in->w / 2; p->l[0].h = in->h / 2;
    for (l = 0; l < HDR_LEVELS; ++l) {
        if (l > 0) {
            p->l[l].w = p->l[l - 1].w / hdr_level_factor[l];
            p->l[l].h = p->l[l - 1].h / hdr_level_factor[l];
            if (p->l[l].w < 1) p->l[l].w = 1;
            if (p->l[l].h < 1) p->l[l].h = 1;
        }
        p->l[l].p = malloc((size_t)p->l[l].w * p->l[l].h * sizeof(float));
        if (!p->l[l].p) { hdr_pyr_free(p); return -1; }
    }
    {
        hdr_grey_ctx_t c = { in, f, p->l[0].p, p->l[0].w, clip };
        hdr_parallel(hdr_grey_rows, &c, p->l[0].h, nt);
    }
    for (l = 1; l < HDR_LEVELS; ++l) {           /* box average by the level's factor */
        const int k = hdr_level_factor[l];
        const hdr_img_t *a = &p->l[l - 1];
        hdr_img_t *b = &p->l[l];
        for (y = 0; y < b->h; ++y)
            for (x = 0; x < b->w; ++x) {
                double s = 0;
                int i, j, n = 0;
                for (j = 0; j < k; ++j) {
                    int yy = y * k + j;
                    if (yy >= a->h) break;
                    for (i = 0; i < k; ++i) {
                        int xx = x * k + i;
                        if (xx >= a->w) break;
                        s += a->p[(size_t)yy * a->w + xx]; ++n;
                    }
                }
                b->p[(size_t)y * b->w + x] = n ? (float)(s / n) : 0.0f;
            }
    }
    return 0;
}

/* The mean absolute difference between the tile at (x0, y0), T x T, of the
 * reference and the frame shifted by (dx, dy); HUGE_VAL when less than half
 * of it can be compared (the shift takes it outside the frame). */
static inline double hdr_tile_cost(const hdr_img_t *r, const hdr_img_t *f, int x0, int y0, int T, int dx, int dy)
{
    double s = 0;
    int x, y, n = 0;
    int xa = x0, xb = x0 + T, ya = y0, yb = y0 + T;
    if (xb > r->w) xb = r->w;
    if (yb > r->h) yb = r->h;
    if (xa + dx < 0) xa = -dx;
    if (ya + dy < 0) ya = -dy;
    if (xb + dx > f->w) xb = f->w - dx;
    if (yb + dy > f->h) yb = f->h - dy;
    for (y = ya; y < yb; ++y) {
        const float *a = r->p + (size_t)y * r->w, *b = f->p + (size_t)(y + dy) * f->w + dx;
        for (x = xa; x < xb; ++x) s += fabsf(a[x] - b[x]);
        n += xb > xa ? xb - xa : 0;
    }
    if (n * 2 < T * T) return HUGE_VAL;
    return s / n;
}

/* The tiles' shifts at every level; the finest is what the merge uses. */
typedef struct { int *dx, *dy; int tw, th; } hdr_field_t;

typedef struct {
    const hdr_pyr_t *r, *f;
    int l;
    hdr_field_t *cur;
    const hdr_field_t *coarse;  /* NULL at the coarsest level */
} hdr_align_ctx_t;
static inline void hdr_align_rows(void *p, int ty0, int ty1)
{
    const hdr_align_ctx_t *c = p;
    const int l = c->l, T = hdr_tile[l], R = hdr_radius[l];
    const hdr_img_t *ri = &c->r->l[l], *fi = &c->f->l[l];
    int tx, ty;
    for (ty = ty0; ty < ty1; ++ty)
        for (tx = 0; tx < c->cur->tw; ++tx) {
            int gx[3] = { 0, 0, 0 }, gy[3] = { 0, 0, 0 }, ng = 1, gi, bx = 0, by = 0, sx, sy;
            double best = HUGE_VAL;
            if (c->coarse) {
                /* HDR+: the guess from the coarse tile under this tile's
                 * centre, and from its two nearest neighbours (x, then y):
                 * at a moving edge one of them is the right one. */
                const int k = hdr_level_factor[l + 1], Tc = hdr_tile[l + 1];
                const double cx = (tx * T + T * 0.5) / k / Tc, cy = (ty * T + T * 0.5) / k / Tc;
                int ctx = (int)cx, cty = (int)cy, nx, ny;
                if (ctx >= c->coarse->tw) ctx = c->coarse->tw - 1;
                if (cty >= c->coarse->th) cty = c->coarse->th - 1;
                nx = cx - ctx < 0.5 ? ctx - 1 : ctx + 1;
                ny = cy - cty < 0.5 ? cty - 1 : cty + 1;
                gx[0] = c->coarse->dx[cty * c->coarse->tw + ctx] * k;
                gy[0] = c->coarse->dy[cty * c->coarse->tw + ctx] * k;
                if (nx >= 0 && nx < c->coarse->tw) {
                    gx[ng] = c->coarse->dx[cty * c->coarse->tw + nx] * k;
                    gy[ng] = c->coarse->dy[cty * c->coarse->tw + nx] * k; ++ng;
                }
                if (ny >= 0 && ny < c->coarse->th) {
                    gx[ng] = c->coarse->dx[ny * c->coarse->tw + ctx] * k;
                    gy[ng] = c->coarse->dy[ny * c->coarse->tw + ctx] * k; ++ng;
                }
            }
            for (gi = 0; gi < ng; ++gi) {
                if (gi > 0 && gx[gi] == gx[0] && gy[gi] == gy[0]) continue;   /* the same guess */
                for (sy = -R; sy <= R; ++sy)
                    for (sx = -R; sx <= R; ++sx) {
                        const int dx = gx[gi] + sx, dy = gy[gi] + sy;
                        /* a shift ties with a smaller one: the smaller wins */
                        double cst = hdr_tile_cost(ri, fi, tx * T, ty * T, T, dx, dy) * (1.0 + 1e-4 * (abs(dx) + abs(dy)));
                        if (cst < best) { best = cst; bx = dx; by = dy; }
                    }
            }
            c->cur->dx[ty * c->cur->tw + tx] = bx;
            c->cur->dy[ty * c->cur->tw + tx] = by;
        }
}

/* Aligns pyramid f on r: the finest level's field into *out (tw x th
 * tiles of hdr_tile[0] grey pixels; the caller frees dx, dy). 0 / -1. */
static inline int hdr_align(const hdr_pyr_t *r, const hdr_pyr_t *f, int nt, hdr_field_t *out)
{
    hdr_field_t fl[HDR_LEVELS];
    int l, rc = 0;
    memset(fl, 0, sizeof fl);
    for (l = HDR_LEVELS - 1; l >= 0; --l) {
        hdr_align_ctx_t c;
        const int T = hdr_tile[l];
        fl[l].tw = (r->l[l].w + T - 1) / T;
        fl[l].th = (r->l[l].h + T - 1) / T;
        fl[l].dx = calloc((size_t)fl[l].tw * fl[l].th, sizeof(int));
        fl[l].dy = calloc((size_t)fl[l].tw * fl[l].th, sizeof(int));
        if (!fl[l].dx || !fl[l].dy) { rc = -1; break; }
        c.r = r; c.f = f; c.l = l; c.cur = &fl[l]; c.coarse = l + 1 < HDR_LEVELS ? &fl[l + 1] : NULL;
        hdr_parallel(hdr_align_rows, &c, fl[l].th, nt);
    }
    for (l = 1; l < HDR_LEVELS; ++l) { free(fl[l].dx); free(fl[l].dy); }
    if (rc) { free(fl[0].dx); free(fl[0].dy); return -1; }
    *out = fl[0];
    return 0;
}

/* ---- the tiles that cannot tell --------------------------------------------
 * In a dark or even place a tile holds only noise, and the shift found for it is a
 * draw. The merge then puts there, noise for noise, what was elsewhere: squares of
 * another tone on a wall, edges cut in the dark. So the hand's movement is taken from the tiles that
 * can tell, and a tile keeps a shift of its own
 * only where that explains it better than the noise could: something that moves, or
 * is nearer. (Patch 0789. Before 0783 this hardly showed: in the dark, nearly nothing
 * but the reference was merged.) */

/* By how many of its own standard errors the shift (dx, dy) of a tile is better than
 * (ox, oy): the mean over its pixels of how much nearer the reference it is, over the
 * error of that mean. The search keeps the best of some 250 shifts, which by the noise
 * alone comes to 3 or so: HDR_TELL is well over. 0: not to be compared (at the photo's edge). */
#define HDR_TELL 4.5
static inline double hdr_better(const hdr_img_t *r, const hdr_img_t *f, int x0, int y0, int T, int dx, int dy, int ox, int oy)
{
    double s = 0, ss = 0;
    int x, y, n = 0;
    for (y = y0; y < y0 + T && y < r->h; ++y) {
        if (y + dy < 0 || y + oy < 0 || y + dy >= f->h || y + oy >= f->h) continue;
        for (x = x0; x < x0 + T && x < r->w; ++x) {
            double a, e;
            if (x + dx < 0 || x + ox < 0 || x + dx >= f->w || x + ox >= f->w) continue;
            a = r->p[(size_t)y * r->w + x];
            e = fabs(a - f->p[(size_t)(y + oy) * f->w + x + ox]) - fabs(a - f->p[(size_t)(y + dy) * f->w + x + dx]);
            s += e; ss += e * e; ++n;
        }
    }
    if (n * 2 < T * T) return 0;
    ss = ss / n - (s / n) * (s / n);             /* e's variance */
    return ss > 0 ? s / n / sqrt(ss / n) : 0;
}

typedef struct { const hdr_img_t *r, *f; hdr_field_t *fld; const double *m; uint8_t *tells; int *odx, *ody; } hdr_settle_ctx_t;
/* Which tiles tell: any step of two to a side is worse than the noise explains. */
static inline void hdr_tells_rows(void *p, int ty0, int ty1)
{
    static const int side[4][2] = { { -2, 0 }, { 2, 0 }, { 0, -2 }, { 0, 2 } };
    const hdr_settle_ctx_t *c = p;
    const int T = hdr_tile[0];
    int tx, ty, k;
    for (ty = ty0; ty < ty1; ++ty)
        for (tx = 0; tx < c->fld->tw; ++tx) {
            const int t = ty * c->fld->tw + tx, dx = c->fld->dx[t], dy = c->fld->dy[t];
            c->tells[t] = 1;
            for (k = 0; k < 4 && c->tells[t]; ++k)
                if (hdr_better(c->r, c->f, tx * T, ty * T, T, dx, dy, dx + side[k][0], dy + side[k][1]) < HDR_TELL) c->tells[t] = 0;
        }
}
/* The shift expected at a tile: the hand's, m, and what the tiles that tell around it
 * have more than that (the lens's distortion, a nearer or farther thing). */
static inline void hdr_expected(const hdr_settle_ctx_t *c, int tx, int ty, int *dx, int *dy)
{
    enum { R = 4 };
    const int tw = c->fld->tw, th = c->fld->th;
    double sx = 0, sy = 0, sw = 0.5;             /* (the hand's own part) */
    int i, j;
    for (j = ty > R ? ty - R : 0; j <= ty + R && j < th; ++j)
        for (i = tx > R ? tx - R : 0; i <= tx + R && i < tw; ++i) {
            const int t = j * tw + i;
            double w, ex, ey;
            if (!c->tells[t]) continue;
            w = exp2(-((i - tx) * (i - tx) + (j - ty) * (j - ty)) / 4.0);
            ex = c->odx[t] - (c->m[0] + c->m[1] * i + c->m[2] * j); ey = c->ody[t] - (c->m[3] + c->m[4] * i + c->m[5] * j);
            if (ex * ex + ey * ey > 36) continue;            /* something that moves: its own affair */
            sw += w; sx += w * ex; sy += w * ey;
        }
    *dx = (int)lrint(c->m[0] + c->m[1] * tx + c->m[2] * ty + sx / sw);
    *dy = (int)lrint(c->m[3] + c->m[4] * tx + c->m[5] * ty + sy / sw);
}
/* Each tile's shift: the expected one, unless its own is better: a little
 * for a tile that tells, beyond what the noise explains for the others. */
static inline void hdr_settle_rows(void *p, int ty0, int ty1)
{
    const hdr_settle_ctx_t *c = p;
    const int T = hdr_tile[0];
    int tx, ty, dx, dy;
    for (ty = ty0; ty < ty1; ++ty)
        for (tx = 0; tx < c->fld->tw; ++tx) {
            const int t = ty * c->fld->tw + tx;
            hdr_expected(c, tx, ty, &dx, &dy);
            if (hdr_better(c->r, c->f, tx * T, ty * T, T, c->odx[t], c->ody[t], dx, dy) > (c->tells[t] ? 0 : HDR_TELL)) continue;
            c->fld->dx[t] = dx; c->fld->dy[t] = dy;
        }
}
static inline int hdr_cmp_int(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }
/* The hand's movement from the n tiles that tell, into m: dx = m0 + m1 tx + m2 ty, dy
 * likewise. First their median shift; then with a turn, by the tiles near it, and again
 * by those near the result, so that what moves by itself does not count; last, when they
 * are spread over the photo, a plane for each, which a tilted phone makes. Tiles in one
 * corner alone would say anything of the opposite one: no plane then. */
static inline void hdr_hand(const hdr_field_t *f, const uint8_t *tells, int n, int *tmp, double m[6])
{
    const int all = f->tw * f->th;
    const double cx = f->tw / 2.0, cy = f->th / 2.0;
    int i, k, round;
    memset(m, 0, 6 * sizeof *m);
    for (k = 0; k < 2; ++k) {
        const int *d = k ? f->dy : f->dx;
        int j = 0;
        for (i = 0; i < all; ++i) if (tells[i] || n < 12) tmp[j++] = d[i];       /* hardly any: all of them */
        qsort(tmp, (size_t)j, sizeof *tmp, hdr_cmp_int);
        m[3 * k] = tmp[j / 2];
    }
    for (round = 0; round < 8; ++round) {
        const double close = round < 2 ? 12 : round < 4 ? 6 : round < 6 ? 4 : 2;     /* grey pixels */
        double s[6] = { 0 }, b[2][3] = { { 0 } }, mx, my, xx, xy, yy;
        for (i = 0; i < all; ++i) if (tells[i]) {
            const double x = i % f->tw, y = i / f->tw;
            const double ex = f->dx[i] - (m[0] + m[1] * x + m[2] * y), ey = f->dy[i] - (m[3] + m[4] * x + m[5] * y);
            if (ex * ex + ey * ey > close * close) continue;
            s[0] += 1; s[1] += x - cx; s[2] += y - cy;
            s[3] += (x - cx) * (x - cx); s[4] += (x - cx) * (y - cy); s[5] += (y - cy) * (y - cy);
            for (k = 0; k < 2; ++k) {
                const double d = k ? f->dy[i] : f->dx[i];
                b[k][0] += d; b[k][1] += d * (x - cx); b[k][2] += d * (y - cy);
            }
        }
        if (s[0] < 40) return;                   /* too few: the shift alone */
        mx = s[1] / s[0]; my = s[2] / s[0];
        xx = s[3] - s[1] * mx; xy = s[4] - s[1] * my; yy = s[5] - s[2] * my;       /* their spread */
        if (round < 5) {                         /* a turn t: dx = -t y, dy = t x */
            const double t = (b[1][1] - b[1][0] * mx - (b[0][2] - b[0][0] * my)) / (xx + yy + 1e-9);
            m[1] = 0; m[2] = -t; m[4] = t; m[5] = 0;
        } else {
            const double det = xx * yy - xy * xy;
            if (xx < 0.03 * s[0] * f->tw * f->tw || yy < 0.03 * s[0] * f->th * f->th || det < 0.1 * xx * yy) return;     /* (all over it: 0.083) */
            for (k = 0; k < 2; ++k) {
                const double bx = b[k][1] - b[k][0] * mx, by = b[k][2] - b[k][0] * my;
                m[3 * k + 1] = (bx * yy - by * xy) / det;
                m[3 * k + 2] = (by * xx - bx * xy) / det;
            }
        }
        for (k = 0; k < 2; ++k) m[3 * k] = b[k][0] / s[0] - m[3 * k + 1] * (mx + cx) - m[3 * k + 2] * (my + cy);
    }
}
/* All of it, on the finest level's field. 0 / -1. */
static inline int hdr_settle(const hdr_pyr_t *r, const hdr_pyr_t *f, int nt, hdr_field_t *fld)
{
    const int all = fld->tw * fld->th;
    double m[6];
    hdr_settle_ctx_t c = { &r->l[0], &f->l[0], fld, m, calloc((size_t)all, 1), malloc((size_t)all * sizeof(int)), malloc((size_t)all * sizeof(int)) };
    int *tmp = c.odx, i, n = 0;
    if (!c.tells || !c.odx || !c.ody) { free(c.tells); free(c.odx); free(c.ody); return -1; }
    hdr_parallel(hdr_tells_rows, &c, fld->th, nt);
    for (i = 0; i < all; ++i) n += c.tells[i];
    hdr_hand(fld, c.tells, n, tmp, m);
    memcpy(c.odx, fld->dx, (size_t)all * sizeof(int));     /* the tiles' own, read while the others are written */
    memcpy(c.ody, fld->dy, (size_t)all * sizeof(int));
    hdr_parallel(hdr_settle_rows, &c, fld->th, nt);
    free(c.tells); free(c.odx); free(c.ody);
    return 0;
}

/* The sharpness of a grey level: the mean absolute gradient. */
static inline double hdr_sharpness(const hdr_img_t *g)
{
    double s = 0;
    int x, y;
    for (y = 0; y + 1 < g->h; ++y)
        for (x = 0; x + 1 < g->w; ++x) {
            const float *a = g->p + (size_t)y * g->w + x;
            s += fabsf(a[1] - a[0]) + fabsf(a[g->w] - a[0]);
        }
    return g->w > 1 && g->h > 1 ? s / ((double)(g->w - 1) * (g->h - 1)) : 0;
}

/* ---- the noise model ---------------------------------------------------- */

/* A frame's variance at signal x (its own range), colour ph. */
static inline double hdr_var(const hdr_frame_t *f, int ph, double x)
{
    double v = f->noise_s[ph] * (x > 0 ? x : 0) + f->noise_o[ph];
    return v > 1e-12 ? v : 1e-12;
}

static inline int hdr_cmp_float(const void *a, const void *b)
{
    float x = *(const float *)a, y = *(const float *)b;
    return x < y ? -1 : x > y;
}

/* Measures a noise model (variance = s x + o) from two short frames of the
 * same exposure, b shifted by (dx, dy) pixels (even) onto a: the variance
 * of their difference is twice a frame's. Robust (the median absolute
 * difference, in 16 bands of signal), then a line fitted through the bands.
 * 0, or -1 when too few bands could be measured. */
static inline int hdr_fit_noise(const hdr_in_t *in, const hdr_frame_t *a, const hdr_frame_t *b,
                                const hdr_field_t *fld, double *s_out, double *o_out)
{
    enum { NB = 16, PER = 4096 };
    float *d[NB];
    int nb[NB], i, x, y, ok = 0;
    double X[NB], V[NB], sw = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
    const double W = in->white;
    for (i = 0; i < NB; ++i) { nb[i] = 0; d[i] = malloc(PER * sizeof(float)); if (!d[i]) ok = -1; }
    if (ok) { for (i = 0; i < NB; ++i) free(d[i]); return -1; }
    /* every 3rd row and column, so that the samples are spread evenly */
    for (y = 2; y < in->h - 2; y += 3)
        for (x = 2; x < in->w - 2; x += 3) {
            const int ph = ((y & 1) << 1) | (x & 1);
            const int t = (y / 2 / hdr_tile[0]) * fld->tw + (x / 2 / hdr_tile[0]);
            const int sx_ = x + 2 * fld->dx[t], sy_ = y + 2 * fld->dy[t];
            double va, vb;
            int band;
            if (sx_ < 0 || sy_ < 0 || sx_ >= in->w || sy_ >= in->h) continue;
            va = (a->px[(size_t)y * in->w + x] - a->black[ph]) / (W - a->black[ph]);
            vb = (b->px[(size_t)sy_ * in->w + sx_] - b->black[ph]) / (W - b->black[ph]);
            if (va >= 0.95 || vb >= 0.95) continue;               /* clipped: no noise left */
            band = (int)(((va + vb) * 0.5 > 0 ? (va + vb) * 0.5 : 0) * NB / 0.95);
            if (band >= NB) band = NB - 1;
            if (nb[band] < PER) d[band][nb[band]++] = (float)fabs(va - vb);
        }
    for (i = 0; i < NB; ++i) {
        if (nb[i] >= 256) {
            double mad, w;
            qsort(d[i], (size_t)nb[i], sizeof(float), hdr_cmp_float);
            mad = d[i][nb[i] / 2];
            /* |a - b| of a normal difference: median = 0.6745 sigma_d, and
             * sigma_d^2 = 2 sigma^2 */
            V[ok] = (mad / 0.6745) * (mad / 0.6745) / 2.0;
            X[ok] = (i + 0.5) * 0.95 / NB;
            w = nb[i];
            sw += w; sx += w * X[ok]; sy += w * V[ok]; sxx += w * X[ok] * X[ok]; sxy += w * X[ok] * V[ok];
            ++ok;
        }
        free(d[i]);
    }
    if (ok < 2) {
        if (ok == 1) { *s_out = 0; *o_out = V[0]; return 0; }   /* one band: a flat model */
        return -1;
    }
    {
        double den = sw * sxx - sx * sx, s, o;
        s = den > 0 ? (sw * sxy - sx * sy) / den : 0;
        o = (sy - s * sx) / sw;
        if (s < 0) { s = 0; o = sy / sw; }
        if (o < 1e-9) o = 1e-9;
        *s_out = s; *o_out = o;
    }
    return 0;
}

/* The least variance a frame can have: that of rounding to whole steps. */
static inline double hdr_rounding(const hdr_in_t *in, const hdr_frame_t *f)
{
    const double range = in->white - f->black[1];
    return 1.0 / (12.0 * range * range);
}
/* The read noise's variance (O) alone, from two short frames of the same exposure, b
 * aligned on a: half the variance of their difference in the darkest tenth, less the
 * part that grows with the light, told by the middle third. By the mean square and not
 * the median, which is 0 or 1 where the noise is under one step; what is far beyond the
 * rest (an edge, something that moved) is left out, three rounds. 0: not enough dark
 * pixels in common. */
static inline double hdr_read_noise(const hdr_in_t *in, const hdr_frame_t *a, const hdr_frame_t *b, const hdr_field_t *fld)
{
    enum { NB = 4096 };
    uint32_t hist[NB];
    long n = 0, acc = 0;
    double V[2] = { 0, 0 }, X[2] = { 0, 0 }, cut[2] = { 1, 1 }, s, o;
    int pass, i, x, y, q[3] = { 0, 0, 0 };
    memset(hist, 0, sizeof hist);
    for (pass = 0; pass < 5; ++pass) {           /* the light's shares, then the variance, trimmed */
        double sd[2] = { 0, 0 }, sx[2] = { 0, 0 };
        long c[2] = { 0, 0 };
        for (y = 2; y < in->h - 2; y += 3)
            for (x = 2; x < in->w - 2; x += 3) {
                const int ph = ((y & 1) << 1) | (x & 1);
                const int t = (y / 2 / hdr_tile[0]) * fld->tw + (x / 2 / hdr_tile[0]);
                const int bx = x + 2 * fld->dx[t], by = y + 2 * fld->dy[t];
                double va, vb, m, d;
                int k;
                if (bx < 0 || by < 0 || bx >= in->w || by >= in->h) continue;
                va = (a->px[(size_t)y * in->w + x] - a->black[ph]) / (in->white - a->black[ph]);
                vb = (b->px[(size_t)by * in->w + bx] - b->black[ph]) / (in->white - b->black[ph]);
                if (va >= 0.95 || vb >= 0.95) continue;
                m = (va + vb) / 2;
                i = m > 0 ? (int)(m * NB) : 0;
                if (!pass) { ++hist[i]; ++n; continue; }
                k = i <= q[0] ? 0 : i >= q[1] && i <= q[2] ? 1 : -1;
                if (k < 0) continue;
                d = (va - vb) * (va - vb);
                if (d > cut[k]) continue;
                sd[k] += d; sx[k] += m > 0 ? m : 0; ++c[k];
            }
        if (!pass) {
            if (n < 4096) return 0;
            for (i = 0; i < NB; ++i) {
                acc += hist[i];
                if (acc * 10 < n) q[0] = i + 1;
                if (acc * 3 < n) q[1] = i + 1;
                if (acc * 3 < 2 * n) q[2] = i + 1;
            }
            if (q[1] <= q[0]) q[1] = q[0] + 1;
            continue;
        }
        if (c[0] < 512) return 0;
        for (i = 0; i < 2; ++i) if (c[i]) { V[i] = sd[i] / c[i] / 2; X[i] = sx[i] / c[i]; cut[i] = 25 * 2 * V[i]; }   /* 5 sigmas */
        if (c[1] < 512) X[1] = 0;
    }
    s = X[1] > X[0] ? (V[1] - V[0]) / (X[1] - X[0]) : 0;
    o = V[0] - (s > 0 ? s : 0) * X[0];
    if (o < V[0] / 4) o = V[0] / 4;              /* a scene without dark parts: a guess, on the safe side */
    if (o < hdr_rounding(in, a)) o = hdr_rounding(in, a);
    return o;
}

/* ---- the merge ---------------------------------------------------------- */

typedef struct {
    const hdr_in_t *in;
    const hdr_frame_t *f[HDR_MAX_FRAMES];   /* f[0] the reference, then the others */
    const hdr_field_t *fld[HDR_MAX_FRAMES]; /* fld[0] unused */
    int n;
    uint16_t *out;
    /* each thread's sums for the report (indexed by band) */
    double wsum[8][HDR_MAX_FRAMES];
    long wcnt[8][HDR_MAX_FRAMES];
    int nt;
} hdr_merge_ctx_t;

/* The mean of the 3x3 same-colour neighbours of (x, y) in frame f, at the
 * short frames' scale, and whether one of them reaches `clip` of the
 * frame's own range. The caller keeps (x, y) two pixels inside the frame. */
static inline double hdr_local_mean(const hdr_in_t *in, const hdr_frame_t *f, int x, int y, int ph, double clip, int *clipped)
{
    const uint16_t *p = f->px + (size_t)y * in->w + x;
    const int w = in->w;
    const double b = f->black[ph], lim = b + clip * (in->white - b);
    double s = 0;
    int i, j;
    *clipped = 0;
    for (j = -2; j <= 2; j += 2)
        for (i = -2; i <= 2; i += 2) {
            const double v = p[j * w + i];
            if (v >= lim) *clipped = 1;
            s += v;
        }
    return (s / 9.0 - b) / (in->white - b) / f->gain;
}

static inline void hdr_merge_rows_band(hdr_merge_ctx_t *c, int band, int y0, int y1)
{
    const hdr_in_t *in = c->in;
    const hdr_frame_t *r = c->f[0];
    const int w = in->w, h = in->h, T = hdr_tile[0];
    const double W = in->white;
    int X, Y, x, y, k, ph;
    /* Quad by quad (y0, y1: rows of quads): a frame is taken or left for its four colours
     * together. Each deciding for itself, an edge out by a pixel took one colour of the
     * long frame and not the next: coloured specks along it. */
    for (Y = y0; Y < y1; ++Y)
        for (X = 0; X < w / 2; ++X) {
            const int inner = X >= 1 && Y >= 1 && X < w / 2 - 1 && Y < h / 2 - 1;
            double num[4], den[4], mr[4] = { 0 }, varr[4] = { 0 }, xr[4] = { 0 };
            int clip;
            for (ph = 0; ph < 4; ++ph) {
                x = 2 * X + (ph & 1); y = 2 * Y + (ph >> 1);
                num[ph] = (r->px[(size_t)y * w + x] - r->black[ph]) / (W - r->black[ph]);
                den[ph] = 1;
                if (!inner) continue;
                mr[ph] = hdr_local_mean(in, r, x, y, ph, 2.0, &clip);
                xr[ph] = mr[ph] > 0 ? mr[ph] : 0;
                varr[ph] = hdr_var(r, ph, xr[ph]);
            }
            for (k = 1; inner && k < c->n; ++k) {
                const hdr_frame_t *f = c->f[k];
                const hdr_field_t *fd = c->fld[k];
                const int t = (Y / T) * fd->tw + X / T, SX = X + fd->dx[t], SY = Y + fd->dy[t];
                double iv[4], wr = 0;
                int left = 0;
                if (SX < 1 || SY < 1 || SX >= w / 2 - 1 || SY >= h / 2 - 1) continue;   /* shifted outside */
                c->wcnt[band][k]++;
                for (ph = 0; ph < 4 && !left; ++ph) {
                    const double mf = hdr_local_mean(in, f, 2 * SX + (ph & 1), 2 * SY + (ph >> 1), ph, f->is_long ? HDR_LONG_CLIP : 2.0, &clip);
                    /* the frame's variance at the reference's signal, at the
                     * short frames' scale: its own model at x * gain, / gain^2 */
                    const double vark = hdr_var(f, ph, xr[ph] * f->gain) / (f->gain * f->gain);
                    const double d2 = (mr[ph] - mf) * (mr[ph] - mf);
                    const double smd = (varr[ph] + vark) / 9.0;          /* the variance of the means' difference */
                    wr += d2 / smd / 4;          /* the four colours' mean: noise strays in one, a real difference in all */
                    left = clip;                 /* the long frame clips here */
                    iv[ph] = varr[ph] / vark;            /* inverse-variance: the long frame counts more */
                }
                wr = 1.0 - wr / (HDR_ROBUST_SIGMAS * HDR_ROBUST_SIGMAS);
                if (left || wr <= 0) continue;   /* wr: a real difference */
                wr *= wr;
                c->wsum[band][k] += wr;
                for (ph = 0; ph < 4; ++ph) {
                    x = 2 * SX + (ph & 1); y = 2 * SY + (ph >> 1);
                    num[ph] += wr * iv[ph] * ((f->px[(size_t)y * w + x] - f->black[ph]) / (W - f->black[ph]) / f->gain);
                    den[ph] += wr * iv[ph];
                }
            }
            for (ph = 0; ph < 4; ++ph) {
                double v = num[ph] / den[ph];
                if (v < 0) v = 0;
                if (v > 1) v = 1;
                v = in->out_scale * (in->out_black[ph] + v * (W - in->out_black[ph]));
                c->out[(size_t)(2 * Y + (ph >> 1)) * w + 2 * X + (ph & 1)] = (uint16_t)(v < 65535.0 ? v + 0.5 : 65535.0);
            }
        }
}

static inline void hdr_merge_rows(void *p, int y0, int y1)
{
    hdr_merge_ctx_t *c = p;
    /* the band's index: the one hdr_parallel started at y0 (its own cut),
     * so that each thread adds to its own sums */
    int band = 0, i;
    for (i = 0; i < c->nt; ++i) if ((int)((long)(c->in->h / 2) * i / c->nt) == y0) { band = i; break; }
    hdr_merge_rows_band(c, band, y0, y1);
}

/* The whole merge: picks the reference among the first three short frames,
 * aligns every other frame on it, measures a noise model if no frame has
 * one, merges into in->... out (w x h). 0; -1 bad arguments; -2 out of memory. */
static inline int hdr_merge(const hdr_in_t *in, uint16_t *out, hdr_report_t *rep)
{
    hdr_pyr_t rp, fp;
    hdr_field_t fld[HDR_MAX_FRAMES];
    hdr_merge_ctx_t mc;
    hdr_frame_t fr[HDR_MAX_FRAMES];             /* the frames, noise models filled */
    int i, k, ref = -1, nt = in ? in->threads : 0, rc = 0, have_noise = 1, nshort = 0;
    double t0, best = -1;
    if (!in || !out || !rep || in->n < 2 || in->n > HDR_MAX_FRAMES || in->w < 64 || in->h < 64 ||
        (in->w & 1) || (in->h & 1) || !(in->white > 0))
        return -1;
    for (i = 0; i < in->n; ++i) {
        if (!in->f[i].px || !(in->f[i].gain > 0)) return -1;
        for (k = 0; k < 4; ++k) if (!(in->f[i].black[k] < in->white)) return -1;
        if (!in->f[i].is_long) ++nshort;
        if (!in->f[i].have_noise) have_noise = 0;
    }
    if (nshort < 1) return -1;
    if (nt <= 0) { long np = sysconf(_SC_NPROCESSORS_ONLN); nt = np > 0 ? (int)np : 4; }
    if (nt > 8) nt = 8;
    memset(rep, 0, sizeof *rep);
    memset(fld, 0, sizeof fld);
    memcpy(fr, in->f, sizeof fr);
    t0 = hdr_now_ms();

    /* The reference: the sharpest of the first three short frames. */
    for (i = 0, k = 0; i < in->n && k < 3; ++i) {
        double s;
        if (fr[i].is_long) continue;
        if (hdr_pyr_build(in, &fr[i], 0, nt, &rp)) return -2;
        s = hdr_sharpness(&rp.l[1]);
        hdr_pyr_free(&rp);
        rep->sharp[i] = (float)s;
        if (s > best) { best = s; ref = i; }
        ++k;
    }
    rep->ref = ref;
    if (hdr_pyr_build(in, &fr[ref], 0, nt, &rp)) return -2;
    for (i = 0; i < in->n && !rc; ++i) {
        hdr_pyr_t rc_pyr, *rpp = &rp;
        double clip = 0;
        if (i == ref) continue;
        /* The long frame clips at 1 / gain of the short scale: both grey
         * images are clipped there, so that its blown highlights do not
         * pull the alignment. */
        if (fr[i].is_long) {
            clip = HDR_LONG_CLIP / fr[i].gain;
            if (hdr_pyr_build(in, &fr[ref], clip, nt, &rc_pyr)) { rc = -2; break; }
            rpp = &rc_pyr;
        }
        if (hdr_pyr_build(in, &fr[i], clip, nt, &fp)) { if (rpp != &rp) hdr_pyr_free(&rc_pyr); rc = -2; break; }
        if (hdr_align(rpp, &fp, nt, &fld[i]) || hdr_settle(rpp, &fp, nt, &fld[i])) rc = -2;
        hdr_pyr_free(&fp);
        if (rpp != &rp) hdr_pyr_free(&rc_pyr);
        if (!rc) {                               /* the median shift, for the report */
            const int n = fld[i].tw * fld[i].th;
            int *tmp = malloc((size_t)n * sizeof(int)), j, m;
            if (tmp) {
                for (m = 0; m < 2; ++m) {
                    const int *src = m ? fld[i].dy : fld[i].dx;
                    int lo, hi;
                    for (j = 0; j < n; ++j) tmp[j] = src[j];
                    /* a small selection: the median of the tiles' shifts */
                    for (lo = 0, hi = n - 1; lo < hi;) {
                        int pv = tmp[(lo + hi) / 2], a = lo, b = hi;
                        while (a <= b) {
                            while (tmp[a] < pv) ++a;
                            while (tmp[b] > pv) --b;
                            if (a <= b) { int t = tmp[a]; tmp[a] = tmp[b]; tmp[b] = t; ++a; --b; }
                        }
                        if (n / 2 <= b) hi = b; else if (n / 2 >= a) lo = a; else break;
                    }
                    if (m) rep->dy[i] = 2 * tmp[n / 2]; else rep->dx[i] = 2 * tmp[n / 2];
                }
                free(tmp);
            }
        }
    }
    hdr_pyr_free(&rp);
    rep->ms_align = hdr_now_ms() - t0;
    if (rc) goto done;

    /* No noise model from the camera: measured on the reference and the
     * short frame best aligned (the first other short one), then scaled to
     * each frame's ISO. */
    if (!have_noise) {
        double s = 0, o = 0;
        int other = -1;
        for (i = 0; i < in->n; ++i) if (i != ref && !fr[i].is_long) { other = i; break; }
        if (other < 0 || hdr_fit_noise(in, &fr[ref], &fr[other], &fld[other], &s, &o)) {
            s = 2e-4; o = 2e-6;                  /* a last resort: a plausible phone sensor */
        }
        for (i = 0; i < in->n; ++i) {
            const double gr = fr[ref].iso > 0 && fr[i].iso > 0 ? (double)fr[i].iso / fr[ref].iso : 1.0;
            for (k = 0; k < 4; ++k) { fr[i].noise_s[k] = s * gr; fr[i].noise_o[k] = o * gr * gr; }
        }
        rep->noise_measured = 1;
    } else {
        /* a read noise under the rounding's is none: measured. Taken to another ISO,
         * its variance grows as the gain does, not as its square: on the JP2 1.45 times
         * at 4 times the gain, 3 at 8 (docs/measurements/jp2-dark-noise.csv). */
        double o = 0;
        int other = -1;
        for (i = 0; i < in->n; ++i) if (i != ref && !fr[i].is_long) { other = i; break; }
        for (i = 0; i < in->n; ++i) {
            const double gr = fr[ref].iso > 0 && fr[i].iso > 0 ? (double)fr[i].iso / fr[ref].iso : 1.0, least = hdr_rounding(in, &fr[i]);
            const double own = (fr[i].noise_o[0] + fr[i].noise_o[1] + fr[i].noise_o[2] + fr[i].noise_o[3]) / 4;
            if (own >= least) continue;
            if (!(o > 0)) {
                if (other >= 0) o = hdr_read_noise(in, &fr[ref], &fr[other], &fld[other]);
                if (!(o > 0)) o = 4 * least;     /* not measurable: half a step, about */
                rep->read_noise = sqrt(o) * (in->white - fr[ref].black[1]);
            }
            for (k = 0; k < 4; ++k) fr[i].noise_o[k] = o * gr;
        }
    }
    rep->noise_s = fr[ref].noise_s[1];
    rep->noise_o = fr[ref].noise_o[1];

    /* The merge. */
    t0 = hdr_now_ms();
    memset(&mc, 0, sizeof mc);
    mc.in = in; mc.out = out; mc.nt = nt;
    mc.f[0] = &fr[ref]; mc.n = 1;
    for (i = 0; i < in->n; ++i) {
        if (i == ref) continue;
        mc.f[mc.n] = &fr[i]; mc.fld[mc.n] = &fld[i]; ++mc.n;
    }
    hdr_parallel(hdr_merge_rows, &mc, in->h / 2, nt);
    rep->used_pct[ref] = 100.0f;
    for (i = 0, k = 1; i < in->n; ++i) {
        double ws = 0;
        long wc = 0;
        int b;
        if (i == ref) continue;
        for (b = 0; b < 8; ++b) { ws += mc.wsum[b][k]; wc += mc.wcnt[b][k]; }
        rep->used_pct[i] = wc > 0 ? (float)(100.0 * ws / wc) : 0.0f;
        ++k;
    }
    rep->ms_merge = hdr_now_ms() - t0;
done:
    for (i = 0; i < HDR_MAX_FRAMES; ++i) { free(fld[i].dx); free(fld[i].dy); }
    return rc;
}

#endif /* INDRAW_HDRMERGE_H */
