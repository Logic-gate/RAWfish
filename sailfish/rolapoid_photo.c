/* rolapoid_photo.c -- see rolapoid_photo.h. */
#define _POSIX_C_SOURCE 200809L
#include "rolapoid_photo.h"

#include <dirent.h>
#include <math.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <jpeglib.h>

/* The card's shape, in tenths of a millimetre: that of the square instant
 * films, a picture of 79 mm in a card of 88 x 107, 6.2 mm from its top. */
#define CARD_W 880
#define CARD_H 1070
#define CARD_PIC 790
#define CARD_TOP 62
/* The sizes in pixels below were set on a picture of this side. */
#define REF_SIDE 1580.0f
/* The paper's level in the shipped cards (grey, their mean): the card's
 * colour (frame_colour) takes its place, the relief and the dust stay. */
#define PAPER 220.0f

/* --- chance --------------------------------------------------------------- */
static uint32_t rnd_u32(uint32_t *s) { uint32_t x = *s; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return *s = x; }
static float rnd(uint32_t *s) { return (float)(rnd_u32(s) >> 8) / 16777216.0f; }                 /* 0..1 */
static float rnd_normal(uint32_t *s)                     /* mean 0, standard deviation 1 (Box and Muller) */
{
    const float a = rnd(s), b = rnd(s);
    return sqrtf(-2.0f * logf(a + 1e-7f)) * cosf(6.2831853f * b);
}

/* --- rows shared between the processors ------------------------------------ */
typedef void (*rows_fn)(void *ctx, int y0, int y1);
typedef struct { rows_fn fn; void *ctx; int y0, y1; } rows_job_t;
static void *rows_run(void *p) { rows_job_t *j = p; j->fn(j->ctx, j->y0, j->y1); return NULL; }
static void rows(rows_fn fn, void *ctx, int h)
{
    rows_job_t job[8];
    pthread_t th[8];
    int started[8] = { 0 }, k;
    const long np = sysconf(_SC_NPROCESSORS_ONLN);
    const int n = np < 1 ? 1 : np > 8 ? 8 : (int)np;
    for (k = 0; k < n; ++k) {
        job[k].fn = fn; job[k].ctx = ctx;
        job[k].y0 = (int)((long)h * k / n); job[k].y1 = (int)((long)h * (k + 1) / n);
        if (k) started[k] = pthread_create(&th[k], NULL, rows_run, &job[k]) == 0;
    }
    rows_run(&job[0]);
    for (k = 1; k < n; ++k) if (started[k]) pthread_join(th[k], NULL); else rows_run(&job[k]);
}

/* --- smooth random maps ------------------------------------------------------ */
#define MAP 128
typedef struct { float v[MAP * MAP]; } map_t;
/* Clouds about 1/cells of the picture wide; mean 0, standard deviation 1. */
static void map_make(map_t *m, int cells, uint32_t *seed)
{
    float g[20][20], sum = 0, sq = 0;
    int x, y, i, j;
    for (y = 0; y < cells + 3; ++y) for (x = 0; x < cells + 3; ++x) g[y][x] = rnd_normal(seed);
    for (y = 0; y < MAP; ++y) for (x = 0; x < MAP; ++x) {
        const float fx = (float)x * (float)cells / MAP, fy = (float)y * (float)cells / MAP;
        const int ix = (int)fx, iy = (int)fy;
        const float a = fx - (float)ix, b = fy - (float)iy;
        /* the cubic B-spline's four weights: smooth, no grid to be seen */
        const float wx[4] = { (1 - a) * (1 - a) * (1 - a) / 6, (4 - 6 * a * a + 3 * a * a * a) / 6, (1 + 3 * a + 3 * a * a - 3 * a * a * a) / 6, a * a * a / 6 };
        const float wy[4] = { (1 - b) * (1 - b) * (1 - b) / 6, (4 - 6 * b * b + 3 * b * b * b) / 6, (1 + 3 * b + 3 * b * b - 3 * b * b * b) / 6, b * b * b / 6 };
        float v = 0;
        for (j = 0; j < 4; ++j) for (i = 0; i < 4; ++i) v += wy[j] * wx[i] * g[iy + j][ix + i];
        m->v[y * MAP + x] = v; sum += v; sq += v * v;
    }
    {
        const float mean = sum / (MAP * MAP), var = sq / (MAP * MAP) - mean * mean, k = var > 1e-9f ? 1.0f / sqrtf(var) : 0.0f;
        for (i = 0; i < MAP * MAP; ++i) m->v[i] = (m->v[i] - mean) * k;
    }
}
static float map_at(const map_t *m, float u, float v)            /* u, v 0..1 */
{
    const float x = u * (MAP - 1), y = v * (MAP - 1);
    const int ix = x < MAP - 2 ? (int)x : MAP - 2, iy = y < MAP - 2 ? (int)y : MAP - 2;
    const float a = x - (float)ix, b = y - (float)iy;
    const float *p = m->v + iy * MAP + ix;
    return (p[0] * (1 - a) + p[1] * a) * (1 - b) + (p[MAP] * (1 - a) + p[MAP + 1] * a) * b;
}

/* The fine mottle: a tile of soft noise that wraps around. */
#define TILE 512
static void tile_make(float *t, float *tmp, float sigma, uint32_t *seed)
{
    float w[13], sum = 0, sq = 0;
    int x, y, k, r = (int)ceilf(2.5f * sigma);
    if (r > 6) r = 6;
    for (k = -r; k <= r; ++k) sum += w[k + r] = expf(-0.5f * (float)(k * k) / (sigma * sigma));
    for (k = 0; k <= 2 * r; ++k) w[k] /= sum;
    for (k = 0; k < TILE * TILE; ++k) t[k] = rnd_normal(seed);
    for (y = 0; y < TILE; ++y) for (x = 0; x < TILE; ++x) {
        float v = 0;
        for (k = -r; k <= r; ++k) v += w[k + r] * t[y * TILE + ((x + k) & (TILE - 1))];
        tmp[y * TILE + x] = v;
    }
    for (y = 0; y < TILE; ++y) for (x = 0; x < TILE; ++x) {
        float v = 0;
        for (k = -r; k <= r; ++k) v += w[k + r] * tmp[((y + k) & (TILE - 1)) * TILE + x];
        t[y * TILE + x] = v; sq += v * v;
    }
    sq = sqrtf(sq / (TILE * TILE));
    for (k = 0; k < TILE * TILE; ++k) t[k] /= sq;
}

/* --- the picture's edge ---------------------------------------------------------
 * Between the picture and the card, the scans show a dark line of about a
 * tenth of a millimetre, never the same: another width and another strength on
 * each side, now and then hardly there, a nick here and there; the card's thin
 * shadow beside it; corners square on some, rounded on others. All of it is
 * drawn by chance for each photo. In pixels of the new photo. */
#define EDGE_KNOTS 160
typedef struct {
    float in[EDGE_KNOTS + 1];    /* how far the card comes over the picture, along the side */
    float dark[EDGE_KNOTS + 1];  /* the line's strength along it, 0..1         */
    float wide, soft;            /* the line's width, and how it ends          */
    float shadow, fade;          /* the shadow's strength, and how far it goes */
} side_t;
typedef struct { side_t s[4]; float radius, reach; } edge_t;    /* left, right, top, bottom; nothing is drawn beyond reach */
static void edge_make(edge_t *e, int strength, float mm, uint32_t *seed)
{
    const float amount = (float)strength / 50.0f;
    const float photo = 0.55f + 0.45f * rnd(seed);       /* a photo's own share, over the sides' */
    int i, k;
    e->radius = rnd(seed) < 0.5f ? 0 : (0.15f + 0.45f * rnd(seed)) * mm;
    e->reach = e->radius;
    for (i = 0; i < 4; ++i) {
        side_t *s = &e->s[i];
        const float a = rnd(seed), b = rnd(seed), lean = (rnd(seed) - 0.5f) * 0.10f * mm;
        const float dark = fminf(amount * photo * (0.08f + 1.05f * a), 1.0f);
        const float rag = (0.003f + 0.010f * b * b) * mm;
        float slow = rnd_normal(seed), nick = 0, far;
        s->wide = (0.03f + 0.11f * rnd(seed)) * mm * (0.6f + 0.4f * amount);
        s->soft = (0.03f + 0.04f * rnd(seed)) * mm;
        s->shadow = fminf(0.30f * amount * rnd(seed), 0.6f);
        s->fade = (0.10f + 0.25f * rnd(seed)) * mm;
        for (k = 0; k <= EDGE_KNOTS; ++k) {
            float v;
            slow = 0.95f * slow + 0.31f * rnd_normal(seed);
            /* a nick now and then, where the card was cut less clean */
            nick = rnd(seed) < 0.02f ? (rnd(seed) - 0.3f) * 0.10f * mm : 0.35f * nick;
            v = 0.03f * mm + lean * ((float)k / EDGE_KNOTS - 0.5f) + 0.006f * mm * slow + rag * rnd_normal(seed) + nick;
            s->in[k] = v < 0 ? 0 : v;
            s->dark[k] = fmaxf(0, fminf(dark * (1 + 0.22f * slow), 0.95f));
        }
        far = 0.3f * mm + s->wide + s->soft + 5 * s->fade;
        if (far > e->reach) e->reach = far;
    }
}
static float along(const float *v, float t)              /* t 0..1 along the side */
{
    const float x = t * EDGE_KNOTS;
    const int i = x < 0 ? 0 : x >= EDGE_KNOTS ? EDGE_KNOTS - 1 : (int)x;
    return v[i] + (v[i + 1] - v[i]) * (x - (float)i);
}
/* At px, py of a picture `side` wide: the share of the picture there (0: the
 * card), and what the line and the shadow leave of its light. */
static float edge_at(const edge_t *e, int px, int py, int side, float *light)
{
    const int right = px >= side / 2, low = py >= side / 2;
    const side_t *v = &e->s[right], *h = &e->s[2 + low];
    const float x = (float)px + 0.5f, y = (float)py + 0.5f, s = (float)side, r = e->radius;
    float dx = right ? s - x : x, dy = low ? s - y : y;
    const float tv = y / s, th = x / s;
    float d, q, w;                                       /* w: the upright side's part, near a corner */
    *light = 1;
    if (dx > e->reach && dy > e->reach) return 1;
    dx -= along(v->in, tv); dy -= along(h->in, th);
    d = dx < r && dy < r ? r - hypotf(r - dx, r - dy) : fminf(dx, dy);
    w = dx < r && dy < r && r > 0 ? (r - dx) / (2 * r - dx - dy) : dx < dy ? 1.0f : 0.0f;
    if (d <= -0.5f) return 0;
#define MIX(a, b) (w * (a) + (1 - w) * (b))
    q = 1 - (d - MIX(v->wide, h->wide)) / MIX(v->soft, h->soft);
    *light = 1 - MIX(along(v->dark, tv), along(h->dark, th)) * (q < 0 ? 0 : q > 1 ? 1 : q);
    *light *= 1 - MIX(v->shadow, h->shadow) * expf(-fmaxf(d, 0) / MIX(v->fade, h->fade));
#undef MIX
    return d >= 0.5f ? 1 : d + 0.5f;
}

/* --- the picture --------------------------------------------------------------
 * Worked on as the sensor reads it (its turn comes with the card): side x side,
 * three planes of 16 bits, R, G, B, 0..65535 for 0..1. */
typedef struct {
    const ir_yuv_t *in;
    int side, from, x0, y0;      /* the picture's side; the square's in the frame, and where */
    uint16_t *pic[3];            /* the square, sharp                          */
    uint16_t *soft[3];           /* the same through the lens                  */
    /* the blur of the plane in hand */
    const uint16_t *bsrc; uint16_t *bmid, *bdst;
    const float *bw; int br;
    /* the glow: a small copy */
    float *glow; int gs;
    float glow_k;
    /* the colours, the development */
    rolapoid_tone_t tone;
    const map_t *clouds, *edges;
    const float *tile; int tx, ty;
    float tint[3], cloud_k, edge_k, mottle_k, edge_px;
    float strength;
    /* the card */
    ir_yuv_t *out;
    const uint8_t *cardrgb;      /* the scanned one, cw x ch x 3, or NULL      */
    float cardc[3];
    const edge_t *edge;          /* the dark line around the picture, or NULL */
    int own;                     /* the card is one of the user's scans       */
    int left, top, quarter;
} job_t;

/* The square out of the frame, brought to `side`: the mean of the pixels each
 * new one covers (the chroma planes, coarser, read between their points). */
static void take_rows(void *p, int y0, int y1)
{
    job_t *j = p;
    const ir_yuv_t *f = j->in;
    const int cw = f->w / 2, ch = f->h / 2;
    const float step = (float)j->from / (float)j->side;
    int x, y, k;
    for (y = y0; y < y1; ++y) {
        const float ya = (float)j->y0 + (float)y * step, yb = ya + step;
        const float cy = (ya + yb) * 0.25f - 0.5f;
        const int cy0 = cy > 0 ? (int)cy : 0, cy1 = cy0 + 1 < ch ? cy0 + 1 : cy0;
        const float cb = cy > 0 ? cy - (float)cy0 : 0;
        for (x = 0; x < j->side; ++x) {
            const float xa = (float)j->x0 + (float)x * step, xb = xa + step;
            const float cx = (xa + xb) * 0.25f - 0.5f;
            const int cx0 = cx > 0 ? (int)cx : 0, cx1 = cx0 + 1 < cw ? cx0 + 1 : cx0;
            const float ca = cx > 0 ? cx - (float)cx0 : 0;
            float sum = 0, wsum = 0, u, v, c[3];
            int ix, iy;
            for (iy = (int)ya; iy < f->h && (float)iy < yb; ++iy) {
                const float wy = fminf(yb, (float)iy + 1) - fmaxf(ya, (float)iy);
                const uint8_t *r = f->y + (size_t)iy * f->w;
                for (ix = (int)xa; ix < f->w && (float)ix < xb; ++ix) {
                    const float w = wy * (fminf(xb, (float)ix + 1) - fmaxf(xa, (float)ix));
                    sum += w * r[ix]; wsum += w;
                }
            }
            sum /= wsum > 0 ? wsum : 1;
#define CHROMA(q) (((q)[(size_t)cy0 * cw + cx0] * (1 - ca) + (q)[(size_t)cy0 * cw + cx1] * ca) * (1 - cb) \
                 + ((q)[(size_t)cy1 * cw + cx0] * (1 - ca) + (q)[(size_t)cy1 * cw + cx1] * ca) * cb - 128.0f)
            u = CHROMA(f->u); v = CHROMA(f->v);
#undef CHROMA
            c[0] = sum + 1.402f * v; c[1] = sum - 0.344136f * u - 0.714136f * v; c[2] = sum + 1.772f * u;
            for (k = 0; k < 3; ++k)
                j->pic[k][(size_t)y * j->side + x] = (uint16_t)((c[k] < 0 ? 0 : c[k] > 255 ? 255 : c[k]) * 257.0f + 0.5f);
        }
    }
}

/* A Gaussian blur, along the rows then down the columns. */
static void blur_across(void *p, int y0, int y1)
{
    job_t *j = p;
    const int s = j->side, r = j->br;
    int x, y, k;
    for (y = y0; y < y1; ++y) {
        const uint16_t *q = j->bsrc + (size_t)y * s;
        uint16_t *d = j->bmid + (size_t)y * s;
        for (x = 0; x < s; ++x) {
            float v = 0;
            for (k = -r; k <= r; ++k) { const int xx = x + k; v += j->bw[k + r] * q[xx < 0 ? 0 : xx >= s ? s - 1 : xx]; }
            d[x] = (uint16_t)(v + 0.5f);
        }
    }
}
static void blur_down(void *p, int y0, int y1)
{
    job_t *j = p;
    const int s = j->side, r = j->br;
    int x, y, k;
    for (y = y0; y < y1; ++y) for (x = 0; x < s; ++x) {
        float v = 0;
        for (k = -r; k <= r; ++k) { const int yy = y + k; v += j->bw[k + r] * j->bmid[(size_t)(yy < 0 ? 0 : yy >= s ? s - 1 : yy) * s + x]; }
        j->bdst[(size_t)y * s + x] = (uint16_t)(v + 0.5f);
    }
}
#define BLUR_R 32
static int blur_weights(float *w, float sigma)           /* its radius */
{
    int k, r = (int)ceilf(3 * sigma);
    float sum = 0;
    if (r > BLUR_R) r = BLUR_R;
    for (k = -r; k <= r; ++k) sum += w[k + r] = expf(-0.5f * (float)(k * k) / (sigma * sigma));
    for (k = 0; k <= 2 * r; ++k) w[k] /= sum;
    return r;
}

/* The glow: the light above a bright grey, on a copy GLOW times smaller,
 * blurred wide. */
#define GLOW 8
static int glow_make(job_t *j, float sigma)
{
    const int s = j->side, gs = (s + GLOW - 1) / GLOW;
    const size_t n = (size_t)gs * gs;
    float w[2 * BLUR_R + 1], *tmp = malloc(n * sizeof(float));
    const int r = blur_weights(w, sigma / GLOW);
    int x, y, i, k, c;
    j->glow = malloc(3 * n * sizeof(float));
    if (!tmp || !j->glow) { free(tmp); return -1; }
    j->gs = gs;
    for (c = 0; c < 3; ++c) {
        float *g = j->glow + (size_t)c * n;
        for (y = 0; y < gs; ++y) for (x = 0; x < gs; ++x) {
            float v = 0;
            int m = 0;
            for (k = 0; k < GLOW; k += 2) for (i = 0; i < GLOW; i += 2) {      /* one pixel in four is enough */
                const int yy = y * GLOW + k, xx = x * GLOW + i;
                float l;
                if (yy >= s || xx >= s) continue;
                l = powf((float)j->soft[c][(size_t)yy * s + xx] / 65535.0f, 2.2f) - 0.5f;
                v += l > 0 ? l : 0; ++m;
            }
            g[(size_t)y * gs + x] = m ? v / (float)m : 0;
        }
        for (y = 0; y < gs; ++y) for (x = 0; x < gs; ++x) {
            float v = 0;
            for (k = -r; k <= r; ++k) { const int xx = x + k; v += w[k + r] * g[(size_t)y * gs + (xx < 0 ? 0 : xx >= gs ? gs - 1 : xx)]; }
            tmp[(size_t)y * gs + x] = v;
        }
        for (y = 0; y < gs; ++y) for (x = 0; x < gs; ++x) {
            float v = 0;
            for (k = -r; k <= r; ++k) { const int yy = y + k; v += w[k + r] * tmp[(size_t)(yy < 0 ? 0 : yy >= gs ? gs - 1 : yy) * gs + x]; }
            g[(size_t)y * gs + x] = v;
        }
    }
    free(tmp);
    return 0;
}
static float glow_at(const job_t *j, int c, int x, int y)
{
    const float fx = ((float)x + 0.5f) / GLOW - 0.5f, fy = ((float)y + 0.5f) / GLOW - 0.5f;
    const int gs = j->gs, ix = fx > 0 ? (int)fx : 0, iy = fy > 0 ? (int)fy : 0;
    const int ix1 = ix + 1 < gs ? ix + 1 : ix, iy1 = iy + 1 < gs ? iy + 1 : iy;
    const float a = fx > 0 ? fx - (float)ix : 0, b = fy > 0 ? fy - (float)iy : 0;
    const float *g = j->glow + (size_t)c * gs * gs;
    return (g[(size_t)iy * gs + ix] * (1 - a) + g[(size_t)iy * gs + ix1] * a) * (1 - b)
         + (g[(size_t)iy1 * gs + ix] * (1 - a) + g[(size_t)iy1 * gs + ix1] * a) * b;
}

/* The film: the colours, the clouds of the development, its paler edges, the
 * mottle, over pic (which soft and the glow no longer need). */
static void film_rows(void *p, int y0, int y1)
{
    static const float cloud_c[3] = { 1.0f, 0.5f, -1.0f }, edge_c[3] = { 1.0f, 0.85f, 0.35f };
    job_t *j = p;
    const int s = j->side;
    int x, y, k;
    for (y = y0; y < y1; ++y) for (x = 0; x < s; ++x) {
        const size_t i = (size_t)y * s + x;
        const float u = ((float)x + 0.5f) / (float)s, v = ((float)y + 0.5f) / (float)s;
        const float d2 = 2 * ((u - 0.5f) * (u - 0.5f) + (v - 0.5f) * (v - 0.5f));
        const int ex = x < s - 1 - x ? x : s - 1 - x, ey = y < s - 1 - y ? y : s - 1 - y;
        const float edge = (float)(ex < ey ? ex : ey);
        float c[3], o[3], g[3], cloud, pale = 0, mottle;
        for (k = 0; k < 3; ++k) { c[k] = (float)j->soft[k][i] / 65535.0f; g[k] = j->glow ? j->glow_k * glow_at(j, k, x, y) : 0; }
        rolapoid_colour(&j->tone, c, d2, g, o);
        cloud = j->cloud_k * map_at(j->clouds, u, v);
        if (edge < 6 * j->edge_px) {
            float e = map_at(j->edges, u, v);
            e = e < -1 ? -1 : e > 1 ? 1 : e;
            pale = j->edge_k * expf(-edge / j->edge_px) * (0.55f + 0.45f * e);
        }
        /* two readings of the tile, one turned: no repeat to be seen */
        mottle = j->mottle_k * (0.8f * j->tile[((y + j->ty) & (TILE - 1)) * TILE + ((x + j->tx) & (TILE - 1))]
                                + 0.6f * j->tile[((x + j->ty) & (TILE - 1)) * TILE + ((s - y + j->tx) & (TILE - 1))]);
        for (k = 0; k < 3; ++k) {
            const float sharp = (float)j->pic[k][i] / 65535.0f;
            float q = o[k] + j->tint[k] + cloud * cloud_c[k] + pale * edge_c[k] + mottle;
            q = sharp + j->strength * ((q < 0 ? 0 : q > 1 ? 1 : q) - sharp);
            j->pic[k][i] = (uint16_t)(q * 65535.0f + 0.5f);
        }
    }
}

/* --- the card -------------------------------------------------------------- */
static uint8_t byte(float v) { return (uint8_t)(v <= 0 ? 0 : v >= 255 ? 255 : v + 0.5f); }
/* The card's rows by twos, the picture turned upright in its place. */
static void card_rows(void *p, int r0, int r1)
{
    job_t *j = p;
    ir_yuv_t *o = j->out;
    const int s = j->side;
    int r, x, a, k;
    for (r = r0; r < r1; ++r) for (x = 0; x < o->w; x += 2) {
        float su = 0, sv = 0;
        for (a = 0; a < 4; ++a) {
            const int X = x + (a & 1), Y = 2 * r + (a >> 1), px = X - j->left, py = Y - j->top;
            float c[3], pic[3] = { 0, 0, 0 }, part = 0, light = 1;
            if (px >= 0 && py >= 0 && px < s && py < s) {
                /* where the sensor has it: the photo is shown turned by
                 * quarter x 90 degrees clockwise */
                const int sx = j->quarter == 0 ? px : j->quarter == 1 ? py : j->quarter == 2 ? s - 1 - px : s - 1 - py;
                const int sy = j->quarter == 0 ? py : j->quarter == 1 ? s - 1 - px : j->quarter == 2 ? s - 1 - py : px;
                for (k = 0; k < 3; ++k) pic[k] = (float)j->pic[k][(size_t)sy * s + sx] / 257.0f;
                part = j->edge ? edge_at(j->edge, px, py, s, &light) : 1;
                /* a user's scan still has its own picture there: never shown */
                if (j->own) part = 1;
            }
            if (part >= 1) for (k = 0; k < 3; ++k) c[k] = 0;
            else if (j->cardrgb) {
                const uint8_t *q = j->cardrgb + ((size_t)Y * o->w + X) * 3;
                for (k = 0; k < 3; ++k) c[k] = q[k];
            } else for (k = 0; k < 3; ++k) c[k] = j->cardc[k] * 255.0f;
            if (part > 0) for (k = 0; k < 3; ++k) c[k] += part * (pic[k] * light - c[k]);
            o->y[(size_t)Y * o->w + X] = byte(0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2]);
            su += -0.168736f * c[0] - 0.331264f * c[1] + 0.5f * c[2];
            sv += 0.5f * c[0] - 0.418688f * c[1] - 0.081312f * c[2];
        }
        o->u[(size_t)r * (o->w / 2) + x / 2] = byte(su * 0.25f + 128.0f);
        o->v[(size_t)r * (o->w / 2) + x / 2] = byte(sv * 0.25f + 128.0f);
    }
}

typedef struct { struct jpeg_error_mgr pub; jmp_buf jb; } jerr_t;
static void jerr_exit(j_common_ptr c) { longjmp(((jerr_t *)c->err)->jb, 1); }
static void jerr_quiet(j_common_ptr c) { (void)c; }
/* A JPEG file as RGB, *w x *h (malloc'd); NULL: not one, or too large. */
static uint8_t *jpeg_read(const char *path, int *w, int *h)
{
    struct jpeg_decompress_struct d;
    jerr_t err;
    uint8_t *volatile px = NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    d.err = jpeg_std_error(&err.pub);
    err.pub.error_exit = jerr_exit; err.pub.output_message = jerr_quiet;
    if (setjmp(err.jb)) { jpeg_destroy_decompress(&d); fclose(f); free(px); return NULL; }
    jpeg_create_decompress(&d);
    jpeg_stdio_src(&d, f);
    jpeg_read_header(&d, TRUE);
    /* a scan larger than needed: read at a half, a quarter or an eighth */
    d.scale_num = 1; d.scale_denom = 1;
    while (d.scale_denom < 8 && d.image_width / (d.scale_denom * 2) >= 1800) d.scale_denom *= 2;
    d.out_color_space = JCS_RGB;
    jpeg_start_decompress(&d);
    if (d.output_width < 64 || d.output_height < 64 || d.output_width > 8000 || d.output_height > 8000) longjmp(err.jb, 1);
    px = malloc((size_t)d.output_width * d.output_height * 3);
    if (!px) longjmp(err.jb, 1);
    while (d.output_scanline < d.output_height) {
        JSAMPROW row = px + (size_t)d.output_scanline * d.output_width * 3;
        jpeg_read_scanlines(&d, &row, 1);
    }
    *w = (int)d.output_width; *h = (int)d.output_height;
    jpeg_finish_decompress(&d);
    jpeg_destroy_decompress(&d);
    fclose(f);
    return px;
}
static int is_jpeg_name(const char *n)
{
    const char *dot = strrchr(n, '.');
    return n[0] != '.' && dot && (!strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg"));
}
/* One of the folder's scans, by chance, brought to w x h; NULL: none, or it
 * cannot be used (why said). paper: NULL for the user's, left as they are; the
 * card's colour for the shipped ones, which are grey: it takes the paper's
 * place, and the card is turned over, left to right, one time in two. */
static uint8_t *card_scan(const char *dir, int w, int h, const float *paper, uint32_t *seed, char *name, size_t n, char *why, size_t m)
{
    DIR *d = dir ? opendir(dir) : NULL;
    struct dirent *e;
    char path[1400];
    uint8_t *src, *dst;
    float lift[3] = { 1, 1, 1 };
    int count = 0, sw, sh, x, y, k, over = 0;
    if (!d) return NULL;
    /* one pass: the k-th file replaces the one held with a chance of 1 in k */
    while ((e = readdir(d))) if (is_jpeg_name(e->d_name) && strlen(e->d_name) < n && rnd_u32(seed) % (uint32_t)++count == 0)
        memcpy(name, e->d_name, strlen(e->d_name) + 1);
    closedir(d);
    if (!count) return NULL;
    src = snprintf(path, sizeof path, "%s/%s", dir, name) < (int)sizeof path ? jpeg_read(path, &sw, &sh) : NULL;
    dst = src ? malloc((size_t)w * h * 3) : NULL;
    if (!dst) {
        snprintf(why, m, "%s cannot be read as a JPEG", name);
        free(src); name[0] = '\0';
        return NULL;
    }
    if (paper) {
        over = (int)(rnd_u32(seed) >> 9 & 1);
        for (k = 0; k < 3; ++k) lift[k] = paper[k] * 255.0f / PAPER;
    }
    for (y = 0; y < h; ++y) for (x = 0; x < w; ++x) {
        const float fx = fmaxf(((float)x + 0.5f) * (float)sw / (float)w - 0.5f, 0), fy = fmaxf(((float)y + 0.5f) * (float)sh / (float)h - 0.5f, 0);
        const int ix = (int)fx < sw - 2 ? (int)fx : sw - 2, iy = (int)fy < sh - 2 ? (int)fy : sh - 2;
        const float a = fminf(fx - (float)ix, 1), b = fminf(fy - (float)iy, 1);
        const uint8_t *q = src + ((size_t)iy * sw + ix) * 3, *t = q + (size_t)sw * 3;
        for (k = 0; k < 3; ++k)
            dst[((size_t)y * w + (over ? w - 1 - x : x)) * 3 + k] = byte(lift[k] * (((float)q[k] * (1 - a) + (float)q[k + 3] * a) * (1 - b) + ((float)t[k] * (1 - a) + (float)t[k + 3] * a) * b));
    }
    free(src);
    return dst;
}

/* A setting moved by chance, at most `by` of its value either way. */
static int vary(int v, float by, uint32_t *s)
{
    const int r = (int)lroundf((float)v * (1.0f + by * (2.0f * rnd(s) - 1.0f)));
    return r < 0 ? 0 : r > 100 ? 100 : r;
}

int rolapoid_photo(const rolapoid_set_t *set, int strength, uint32_t seed, const char *frames, const char *shipped,
                   const ir_yuv_t *in, ir_yuv_t *out, char *card, size_t n, char *why, size_t m)
{
    job_t j;
    rolapoid_set_t s;
    map_t *maps = NULL;
    edge_t edge;
    float *tile = NULL, weights[2 * BLUR_R + 1], by, scale, uneven;
    uint16_t *px = NULL;
    uint8_t *scan = NULL;
    size_t area;
    int k, w, h, rc = -2;
    memset(&j, 0, sizeof j);
    if (n) card[0] = '\0';
    if (m) why[0] = '\0';
    if (!set || !in || !out || !in->y || !in->u || !in->v || in->w < 64 || in->h < 64 || (in->w & 1) || (in->h & 1) || !n || !m) return -1;
    memset(out, 0, sizeof *out);
    seed = seed * 2654435761u ^ 0x9e3779b9u;
    if (!seed) seed = 1;                                  /* the generator never leaves 0 */
    s = *set;

    /* The square: the middle of the frame, never enlarged; sizes by fours, so
     * that the card's edges fall on whole pairs of pixels. */
    j.in = in;
    j.from = (in->w < in->h ? in->w : in->h) & ~3;
    j.side = (s.size < j.from ? s.size : j.from) & ~3;
    j.x0 = (in->w - j.from) / 2; j.y0 = (in->h - j.from) / 2;
    scale = (float)j.side / REF_SIDE;
    j.left = 2 * (int)lroundf((float)j.side * (CARD_W - CARD_PIC) / 2 / CARD_PIC / 2);
    j.top = 2 * (int)lroundf((float)j.side * CARD_TOP / CARD_PIC / 2);
    w = j.side + 2 * j.left;
    h = 2 * (int)lroundf((float)j.side * CARD_H / CARD_PIC / 2);

    *out = *in;                                           /* the exposure, the phone ... */
    out->w = w; out->h = h; out->orientation_deg = 0;     /* upright from here on */
    memset(out->field, 0, sizeof out->field);
    area = (size_t)j.side * j.side;
    out->y = malloc((size_t)w * h); out->u = malloc((size_t)(w / 2) * (h / 2)); out->v = malloc((size_t)(w / 2) * (h / 2));
    px = malloc(area * 7 * sizeof(uint16_t));
    maps = malloc(2 * sizeof(map_t));
    tile = malloc((size_t)TILE * TILE * 2 * sizeof(float));
    if (!out->y || !out->u || !out->v || !px || !maps || !tile) goto done;
    for (k = 0; k < 3; ++k) { j.pic[k] = px + (size_t)k * area; j.soft[k] = px + (size_t)(3 + k) * area; }
    j.bmid = px + 6 * area;
    rows(take_rows, &j, j.side);

    if (strength > 0) {
        /* this photo's own values */
        by = (float)s.variation / 100.0f;
        s.blue_blacks = vary(s.blue_blacks, by, &seed); s.milky_blacks = vary(s.milky_blacks, by, &seed);
        s.yellow_whites = vary(s.yellow_whites, by, &seed); s.colours = vary(s.colours, by * 0.5f, &seed);
        s.contrast = vary(s.contrast, by * 0.5f, &seed); s.softness = vary(s.softness, by, &seed);
        s.glow = vary(s.glow, by, &seed); s.dark_corners = vary(s.dark_corners, by, &seed);
        s.unevenness = vary(s.unevenness, by, &seed);
        for (k = 0; k < 3; ++k) j.tint[k] = 0.05f * by * rnd_normal(&seed);
        rolapoid_tone(&s, &j.tone);
        j.strength = strength > 100 ? 1.0f : (float)strength / 100.0f;
        uneven = (float)s.unevenness / 50.0f;
        j.cloud_k = 0.012f * uneven; j.mottle_k = 0.010f * uneven;
        j.edge_k = 0.045f * uneven * 0.02f * (float)s.yellow_whites;
        j.edge_px = 45.0f * scale;
        /* the lens */
        if (s.softness > 0) {
            j.br = blur_weights(weights, 0.034f * (float)s.softness * scale); j.bw = weights;
            for (k = 0; k < 3; ++k) {
                j.bsrc = j.pic[k]; j.bdst = j.soft[k];
                rows(blur_across, &j, j.side); rows(blur_down, &j, j.side);
            }
        } else for (k = 0; k < 3; ++k) memcpy(j.soft[k], j.pic[k], area * sizeof(uint16_t));
        j.glow_k = (float)s.glow / 100.0f;
        if (s.glow > 0 && glow_make(&j, 30.0f * scale)) goto done;
        /* the development */
        map_make(&maps[0], 5, &seed); map_make(&maps[1], 16, &seed);
        tile_make(tile, tile + TILE * TILE, 1.3f * scale, &seed);
        j.clouds = &maps[0]; j.edges = &maps[1]; j.tile = tile;
        j.tx = (int)(rnd_u32(&seed) & (TILE - 1)); j.ty = (int)(rnd_u32(&seed) & (TILE - 1));
        rows(film_rows, &j, j.side);
    }

    j.out = out;
    j.quarter = ((in->orientation_deg % 360 + 360) % 360) / 90;
    for (k = 0; k < 3; ++k) j.cardc[k] = s.frame[k];
    scan = card_scan(frames, w, h, NULL, &seed, card, n, why, m);
    j.own = scan != NULL;
    if (!scan) {                                          /* none of the user's: a shipped one */
        char no[8];                                       /* what was said of the user's stays */
        scan = card_scan(shipped, w, h, s.frame, &seed, card, n, why[0] ? no : why, why[0] ? sizeof no : m);
    }
    j.cardrgb = scan;
    if (s.dark_edge > 0) { edge_make(&edge, s.dark_edge, (float)j.side * 10.0f / CARD_PIC, &seed); j.edge = &edge; }
    rows(card_rows, &j, h / 2);
    rc = 0;
done:
    free(px); free(maps); free(tile); free(scan); free(j.glow);
    if (rc) { free(out->y); free(out->u); free(out->v); memset(out, 0, sizeof *out); }
    return rc;
}
