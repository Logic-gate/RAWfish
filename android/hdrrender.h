/* hdrrender.h -- a RAW mosaic, the HDR photo's (hdrmerge.h) or any DNG of ours,
 * developed into a picture: a planar YUV frame as the camera would give one, so that
 * the rest of our JPG's making (noise filters, lens fix, filters, compression, Exif) is
 * the same code as for any photo of ours.
 *
 * The steps, for each pixel, in floating point from end to end:
 *   1. black taken away, the lens's shading evened out, the white balance;
 *   2. a full colour at every pixel (demosaic.h);
 *   3. where the sensor clipped, a neutral highlight instead of a pink one;
 *   4. the haze removal (below);
 *   5. the sensor's colours turned into Rec. 2020's, the exposure;
 *   6. the zones, the saturation, the curve (devtone.h: darktable's formulas), sRGB;
 *   7. the filters' own contrast, vibrance and saturation (adjust.h), when the frame is
 *      a photo just taken.
 * The local contrast and the sharpness come later, on the whole frame (devfinish.h).
 *
 * But for the haze, a pixel gets what its own light calls for, whatever is around it:
 * no halo, no soft patch. Until patch 0771 a tone mapping of our own came first, two more
 * curves after it; one curve does it all now, a known one.
 *
 * Plain C, several threads; host test android/tests/hdrrender_test.c. */
#ifndef INDRAW_HDRRENDER_H
#define INDRAW_HDRRENDER_H

#include "adjust.h"
#include "demosaic.h"
#include "devtone.h"
#include "hdrmerge.h"            /* hdr_parallel, hdr_now_ms */

#define HDRR_TILE 128            /* the picture is developed in tiles this wide and high */
#define HDRR_CLIP 0.985f         /* a photosite from this share of its range on has clipped */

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
    devt_look_t look;            /* its temperature and tint are in wb_r, wb_b already, its local contrast and sharpness not done here */
    adjust_t adj;
    int threads;                 /* 0: one per processor, at most 8           */
} hdrr_in_t;

typedef struct {
    double range_stops;          /* how far the brightest 0.1 % is above the viewfinder's white */
    float haze_t;                /* the light the haze let through (1: none)  */
    double ms_maps, ms_render;
} hdrr_report_t;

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
 * blue) reached the sensor's limit. A clipped value only says "at least this much",
 * and not the same for each colour once balanced: the clipped ones take the highest of
 * these limits, and at least the mean of the others, a neutral guess (as the DNG's
 * preview does). */
static inline void hdrr_unclip(float c[3], int clip)
{
    float bound = 0, kept = 0;
    int n = 0, i;
    if (!clip) return;
    for (i = 0; i < 3; ++i) if (clip & (1 << i)) bound = fmaxf(bound, c[i]); else { kept += c[i]; ++n; }
    if (n && kept / n > bound) bound = kept / n;
    for (i = 0; i < 3; ++i) if (clip & (1 << i)) c[i] = bound;
}
static const float hdrr_601[3] = { 0.299f, 0.587f, 0.114f };     /* the weights of a JPEG's Y */
static inline uint8_t hdrr_byte(float v) { return (uint8_t)(v <= 0 ? 0 : v >= 1 ? 255 : (int)(v * 255.0f + 0.5f)); }
static inline int hdrr_cmp(const void *a, const void *b)
{
    const float x = *(const float *)a, y = *(const float *)b;
    return x < y ? -1 : x > y;
}

/* ---- the haze removal --------------------------------------------------------
 * darktable's module (src/iop/hazeremoval.c, 4.6), after K. He, J. Sun, X. Tang, 2009: on
 * the balanced RAW, before the exposure. Where nothing is dark, what light
 * remains is the veil's. Its own colour A: the mean of the brightest 5 % of the 5 %
 * most veiled places; t, the light let through: 1 - s x the darkest of a
 * place's colours over A's, s the slider; no less than exp(-0.2 x the picture's depth). It
 * darkens the picture, as it does in darktable.
 * Worked out on the small copy, as wide as darktable's own preview or nearly, its
 * windows of 6 and 9 pixels brought to it; t is then a line of a pixel's brightness, a x g + b. */
#define HDRR_HAZE_DISTANCE 0.2f                    /* darktable's default */
#define HDRR_HAZE_EPS 0.158f                       /* and its guided filter's */
static inline int hdrr_haze(const float *rgb, int w, int h, float s, haze_map_t *m, float *tmin)
{
    const size_t n = (size_t)w * h;
    const int r = w * 6 / 1400 > 1 ? w * 6 / 1400 : 1, rg = w * 9 / 1400 > 2 ? w * 9 / 1400 : 2;
    float *buf, *d, *dk, *t, *g, *gt, *gg, crit, bright;
    double air[3] = { 0, 0, 0 }, st = 0;
    size_t i, k, seen = 0;
    int c, rc = -1;
    memset(m, 0, sizeof *m);
    m->w = w; m->h = h;
    m->a = malloc(n * sizeof(float)); m->b = malloc(n * sizeof(float));
    buf = calloc(6 * n, sizeof(float));
    if (!m->a || !m->b || !buf) goto done;
    d = buf; dk = buf + n; t = buf + 2 * n; g = buf + 3 * n; gt = buf + 4 * n; gg = buf + 5 * n;
    for (i = 0; i < n; ++i) d[i] = fminf(rgb[3 * i], fminf(rgb[3 * i + 1], rgb[3 * i + 2]));
    haze_min(d, dk, t, w, h, r);
    memcpy(g, dk, n * sizeof(float));
    qsort(g, n, sizeof(float), hdrr_cmp);
    crit = g[(size_t)((double)(n - 1) * 0.95)];
    for (k = 0, i = 0; i < n; ++i) if (dk[i] >= crit) g[k++] = rgb[3 * i] + rgb[3 * i + 1] + rgb[3 * i + 2];
    qsort(g, k, sizeof(float), hdrr_cmp);
    bright = g[(size_t)((double)(k - 1) * 0.95)];
    for (i = 0; i < n; ++i)
        if (dk[i] >= crit && rgb[3 * i] + rgb[3 * i + 1] + rgb[3 * i + 2] >= bright) { for (c = 0; c < 3; ++c) air[c] += rgb[3 * i + c]; ++seen; }
    for (c = 0; c < 3; ++c) m->air[c] = fmaxf((float)(air[c] / (double)(seen ? seen : 1)), 1e-5f);
    *tmin = crit > 0 ? adjust_clamp(expf(HDRR_HAZE_DISTANCE * 1.125f * logf(crit)), 1 / 1024.0f, 1.0f) : 1 / 1024.0f;
    for (i = 0; i < n; ++i)
        d[i] = fminf(rgb[3 * i] / m->air[0], fminf(rgb[3 * i + 1] / m->air[1], rgb[3 * i + 2] / m->air[2]));
    haze_min(d, dk, t, w, h, r);                   /* the darkest around, then the lightest of these: a dark place keeps its shape */
    for (i = 0; i < n; ++i) d[i] = -dk[i];
    haze_min(d, dk, t, w, h, r);
    for (i = 0; i < n; ++i) {
        t[i] = 1.0f + s * dk[i];
        g[i] = (rgb[3 * i] + rgb[3 * i + 1] + rgb[3 * i + 2]) * (1 / 3.0f); gt[i] = g[i] * t[i]; gg[i] = g[i] * g[i];
    }
    if (haze_box(t, w, h, rg) || haze_box(g, w, h, rg) || haze_box(gt, w, h, rg) || haze_box(gg, w, h, rg)) goto done;
    for (i = 0; i < n; ++i) {
        m->a[i] = (gt[i] - g[i] * t[i]) / (gg[i] - g[i] * g[i] + HDRR_HAZE_EPS);
        m->b[i] = t[i] - m->a[i] * g[i];
        st += fmaxf(t[i], *tmin);
    }
    if (haze_box(m->a, w, h, rg) || haze_box(m->b, w, h, rg)) goto done;
    m->mean_t = (float)(st / (double)n);
    rc = 0;
done:
    free(buf);
    if (rc) haze_free(m);
    return rc;
}
/* A value of the map m at u, v (0..1 across it), for a pixel of brightness g. */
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
static inline void hdrr_clear(const haze_map_t *m, float tmin, float u, float v, float c[3])
{
    const float t = 1.0f / fmaxf(hdrr_read(m, u, v, (c[0] + c[1] + c[2]) * (1 / 3.0f)), tmin);
    int i;
    for (i = 0; i < 3; ++i) c[i] = (c[i] - m->air[i]) * t + m->air[i];
}

/* ---- the picture ------------------------------------------------------------ */

#define HDRR_ENCODE 4096
typedef struct {
    const hdrr_in_t *in;
    const devt_t *tone;
    const haze_map_t *haze;          /* NULL: none */
    float tmin;                      /* haze: the least light let through */
    float m[9];                      /* balanced sensor colours -> linear Rec. 2020, exposed */
    float gamma[HDRR_ENCODE + 2];    /* sRGB's, read in square roots */
    uint8_t *y, *u, *v;
    int fail;
} hdrr_ctx_t;

static inline float hdrr_gamma(const float *t, float v)          /* v: 0..1 */
{
    const float x = sqrtf(v) * HDRR_ENCODE;
    const int i = (int)x;
    return t[i] + (x - (float)i) * (t[i + 1] - t[i]);
}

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
        /* 3 to 7. */
        for (y = 0; y < th; y += 2) for (x = 0; x < tw; x += 2) {
            float su = 0, sv = 0;
            for (i = 0; i < 4; ++i) {
                const int xx = x + (i & 1), yy = y + (i >> 1);
                const size_t q = (size_t)(yy + M) * W + xx + M;
                float o[3] = { dm_decode(rgb[3 * q]), dm_decode(rgb[3 * q + 1]), dm_decode(rgb[3 * q + 2]) }, Y;
                const uint8_t *cl = clip + q;
                int m;
                hdrr_unclip(o, cl[-W - 1] | cl[-W] | cl[-W + 1] | cl[-1] | cl[0] | cl[1] | cl[W - 1] | cl[W] | cl[W + 1]);
                if (c->haze) hdrr_clear(c->haze, c->tmin, (tx + xx + 0.5f) / in->cw, (ty + yy + 0.5f) / in->ch, o);
                devt_matrix(c->m, o, o);
                devt_pixel(c->tone, o);
                for (m = 0; m < 3; ++m) o[m] = hdrr_gamma(c->gamma, o[m]);
                Y = hdrr_601[0] * o[0] + hdrr_601[1] * o[1] + hdrr_601[2] * o[2];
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

/* Develops in->cw x in->ch into the planes y (cw x ch), u and v (half the
 * size each way), as a JPEG wants them. 0; -1 bad arguments; -2 memory. */
static inline int hdrr_render(const hdrr_in_t *in, uint8_t *y, uint8_t *u, uint8_t *v, hdrr_report_t *rep)
{
    haze_map_t haze;
    hdrr_ctx_t *cx = NULL;
    devt_t *tone = NULL;
    float *rgb = NULL, *F;
    double t0 = hdr_now_ms(), e;
    int nt = in ? in->threads : 0, s, w, h, X, Z, i, j, col[4], rc = -2, haze_s;
    size_t n, p;
    if (!in || !in->px || !y || !u || !v || !rep || in->cw < 32 || in->ch < 32 || (in->cw & 1) || (in->ch & 1) || (in->cx & 1) || (in->cy & 1) ||
        in->cx < 0 || in->cy < 0 || in->cx + in->cw > in->w || in->cy + in->ch > in->h || (in->w & 1) || (in->h & 1) ||
        (in->shade && (in->sr < 2 || in->sc < 2)) || !devt_ok(&in->look))
        return -1;
    for (i = 0; i < 4; ++i) if (!(in->black[i] < in->white)) return -1;
    if (nt <= 0) { const long np = sysconf(_SC_NPROCESSORS_ONLN); nt = np > 0 ? (int)np : 4; }
    memset(rep, 0, sizeof *rep); rep->haze_t = 1;
    memset(&haze, 0, sizeof haze);
    haze_s = in->look.g[DEVT_HAZE] > in->adj.haze ? in->look.g[DEVT_HAZE] : in->adj.haze;     /* a filter's, when it is stronger */
    hdrr_cfa(in->cfa, col);

    /* The small copy, about 512 wide: the means of its 2x2 squares, balanced. */
    s = (in->cw / 2 + 256) / 512; if (s < 1) s = 1;
    w = in->cw / 2 / s; h = in->ch / 2 / s; n = (size_t)w * h;
    rgb = malloc(n * 4 * sizeof(float)); F = rgb + 3 * n;
    cx = calloc(1, sizeof *cx); tone = malloc(sizeof *tone);
    if (!rgb || !cx || !tone) goto done;
    for (i = 0; i < 3; ++i) for (j = 0; j < 3; ++j)
        cx->m[3 * i + j] = (float)(exp2(in->stops + in->look.g[DEVT_EXPOSURE] / 10.0)
                                   * (devt_to2020[3 * i] * in->m[j] + devt_to2020[3 * i + 1] * in->m[3 + j] + devt_to2020[3 * i + 2] * in->m[6 + j]));
    e = exp2(in->stops);
    for (Z = 0; Z < h; ++Z) for (X = 0; X < w; ++X) {
        double q[4] = { 0, 0, 0, 0 };
        float *c = rgb + 3 * ((size_t)Z * w + X);
        const float fx = in->cx + (X + 0.5f) * 2 * s, fy = in->cy + (Z + 0.5f) * 2 * s;
        int f = 0;
        c[0] = c[1] = c[2] = 0;
        for (j = 0; j < 2 * s; ++j) for (i = 0; i < 2 * s; ++i)
            q[((j & 1) << 1) | (i & 1)] += in->px[(size_t)(in->cy + Z * 2 * s + j) * in->w + in->cx + X * 2 * s + i];
        for (i = 0; i < 4; ++i) {
            const float a = (float)((q[i] / (s * s) - in->black[i]) / (in->white - in->black[i]));
            if (a >= 0.97f) f |= 1 << col[i];
            c[col[i]] += col[i] == 1 ? 0.5f * a : a;
        }
        c[0] *= (float)in->wb_r; c[2] *= (float)in->wb_b;
        if (in->shade) for (i = 0; i < 3; ++i) c[i] *= hdrr_shade(in, i, fx, fy);
        hdrr_unclip(c, f);
        F[(size_t)Z * w + X] = (float)(e * (0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]));
    }
    /* how bright the brightest light is */
    qsort(F, n, sizeof(float), hdrr_cmp);
    rep->range_stops = log2(fmaxf(F[(size_t)((double)(n - 1) * 0.999)], 0.05f));
    if (haze_s > 0) {
        for (p = 0; p < 3 * n; ++p) if (rgb[p] < 0) rgb[p] = 0;
        if (hdrr_haze(rgb, w, h, haze_s / 100.0f, &haze, &cx->tmin)) goto done;
        rep->haze_t = haze.mean_t;
        cx->haze = &haze;
    }
    devt_make(&in->look, tone);
    for (i = 0; i <= HDRR_ENCODE + 1; ++i) cx->gamma[i] = (float)devt_encode((double)i / HDRR_ENCODE * i / HDRR_ENCODE);
    rep->ms_maps = hdr_now_ms() - t0;
    t0 = hdr_now_ms();
    cx->in = in; cx->tone = tone; cx->y = y; cx->u = u; cx->v = v;
    hdr_parallel(hdrr_rows, cx, (in->ch + HDRR_TILE - 1) / HDRR_TILE, nt);
    rep->ms_render = hdr_now_ms() - t0;
    rc = cx->fail ? -2 : 0;
done:
    free(rgb); free(cx); free(tone); haze_free(&haze);
    return rc;
}

#endif /* INDRAW_HDRRENDER_H */
