/* colourfix.c -- see colourfix.h. */
#define _POSIX_C_SOURCE 200809L
#include "colourfix.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* A measured profile v[0..n-1] at r (0 centre, 1 corner): a Catmull-Rom
 * curve through the rings (ring i at (i + 0.5) / n), mirrored about the
 * centre so that it is flat there, held beyond the first ring and the last.
 * ring_at reads a ring, mirrored or held. */
static double ring_at(const float *v, int n, int i)
{
    if (i < 0) i = -i;                       /* mirrored about the centre */
    if (i > n - 1) i = n - 1;
    return v[i];
}
static double curve_at(const float *v, int n, double r)
{
    double pos, t, p0, p1, m0, m1;
    int i;
    if (n <= 0) return 0.0;
    pos = r * n - 0.5;                       /* ring i is centred at (i + 0.5) / n */
    if (pos <= 0.0) return v[0];
    if (pos >= n - 1) return v[n - 1];
    i = (int)pos; t = pos - i;
    p0 = ring_at(v, n, i); p1 = ring_at(v, n, i + 1);
    m0 = (p1 - ring_at(v, n, i - 1)) / 2.0;  /* 0 at the first ring: flat at the centre */
    m1 = (ring_at(v, n, i + 2) - p0) / 2.0;
    return (2 * t * t * t - 3 * t * t + 1) * p0 + (t * t * t - 2 * t * t + t) * m0
           + (-2 * t * t * t + 3 * t * t) * p1 + (t * t * t - t * t) * m1;
}
static double red_at(const colourfix_t *cf, double r) { return curve_at(cf->red_pct, cf->rings, r) / 100.0; }

/* The red/blue ratio's factor for a warmth W (+W: x (1 + W/100), -W: the
 * inverse) and the green's for a tint T (+T magenta: / (1 + T/100), -T:
 * x (1 + |T|/100)), on linear light. */
static double warmth_ratio(int w) { return w >= 0 ? 1.0 + w / 100.0 : 1.0 / (1.0 - w / 100.0); }
static double tint_gain(int t) { return t >= 0 ? 1.0 / (1.0 + t / 100.0) : 1.0 - t / 100.0; }

/* The two tables from the values read: the red factor (the cast's share
 * removed, then the warmth) and the vignetting's factor, both by r^2; the
 * blue and green factors (the warmth, the tint) are the same everywhere. */
static void build(colourfix_t *cf)
{
    /* a structure zeroed, never read from a description: effect 0 is 100 */
    const double s = cf->strength / 100.0 * (1.0 - cf->light_less), x = cf->effect > 0 ? cf->effect / 100.0 : 1.0;
    const double w = pow(warmth_ratio(cf->warmth), x);
    int i;
    for (i = 0; i < COLOURFIX_LUT; ++i) {
        const double r2 = (double)i / (COLOURFIX_LUT - 1);
        double p = red_at(cf, sqrt(r2)), lin;
        if (p < -0.9) p = -0.9;               /* a nonsense cast cannot invert the red */
        lin = pow(1.0 + p, -s) * sqrt(w);     /* warmth: red up by sqrt(w), blue down by it */
        cf->red_lut[i] = (float)pow(lin, 1.0 / 2.2);
    }
    cf->red_white = (float)pow(sqrt(w), 1.0 / 2.2);
    cf->blue = (float)pow(1.0 / sqrt(w), 1.0 / 2.2);
    cf->green = (float)pow(tint_gain(cf->tint), x / 2.2);
    /* The vignetting: where the light is v (fraction of the centre's), the
     * gain (v / ref)^-sv evens out the share sv of the fall, in EV. ref is
     * the light kept, vmin^pivot: pivot 0 keeps the centre (ref 1), 100 the
     * darkest place (ref vmin), 50 halfway in EV. */
    {
        const double sv = cf->vig_rings > 0 ? cf->vignette / 100.0 : 0.0;
        double vmin = 1e9;
        for (i = 0; i < COLOURFIX_LUT; ++i) {
            const double v = curve_at(cf->vig_pct, cf->vig_rings, sqrt((double)i / (COLOURFIX_LUT - 1))) / 100.0;
            if (v < vmin) vmin = v;
        }
        for (i = 0; i < COLOURFIX_LUT; ++i) {
            double v = curve_at(cf->vig_pct, cf->vig_rings, sqrt((double)i / (COLOURFIX_LUT - 1))) / 100.0;
            if (sv <= 0.0 || vmin <= 0.0) { cf->lum_lut[i] = 1.0f; continue; }
            if (v < vmin) v = vmin;
            cf->lum_lut[i] = (float)pow(pow(v / pow(vmin, cf->pivot / 100.0), -sv), 1.0 / 2.2);
        }
    }
}

/* The tables, and whether there is anything to do. */
static void finish(colourfix_t *cf)
{
    build(cf);
    cf->on = (cf->rings > 0 && cf->strength > 0) || cf->warmth != 0 || cf->tint != 0 || (cf->vig_rings > 0 && cf->vignette > 0);
}

static double light_part(const colourfix_t *cf, double k)
{
    double w;
    if (!(cf->light_lo > 0) || !(k > 0)) return 1.0;
    w = (1.0 / cf->light_lo - 1.0 / k) / (1.0 / cf->light_lo - 1.0 / cf->light_hi);   /* in mireds, as the RAW's map (shading.h) */
    return w < 0 ? 0 : w > 1 ? 1 : w;
}
double colourfix_share(const colourfix_t *cf, double k, double sun)
{
    const double p = light_part(cf, k);
    if (cf->sun < 0 || cf->strength <= 0 || !(sun > 0)) return p;
    return p + (sun > 1 ? 1 : sun) * ((double)cf->sun / cf->strength - p);
}
void colourfix_light(colourfix_t *cf, double k, double sun)
{
    cf->light_less = 1.0 - colourfix_share(cf, k, sun);
    finish(cf);
}

int colourfix_parse(const char *spec, colourfix_t *cf, char *err, size_t errn)
{
    char buf[1024], *save = NULL, *tok;
    memset(cf, 0, sizeof *cf);
    cf->strength = 100;
    cf->dark = 100;
    cf->sun = -1;
    cf->vignette = 100;
    cf->pivot = 50;
    cf->effect = 100;
    if (err && errn) err[0] = '\0';
    if (!spec || strlen(spec) >= sizeof buf) { if (err) snprintf(err, errn, "missing or too long"); return -1; }
    snprintf(buf, sizeof buf, "%s", spec);
    for (tok = strtok_r(buf, " \t;", &save); tok; tok = strtok_r(NULL, " \t;", &save)) {
        char *e;
        if (!strncmp(tok, "red=", 4)) {
            const char *p = tok + 4;
            cf->rings = 0;
            while (*p) {
                double v = strtod(p, &e);
                if (e == p || v < -50.0 || v > 100.0 || cf->rings >= COLOURFIX_RINGS_MAX) {
                    if (err) snprintf(err, errn, "red=: values from -50 to 100, at most %d", COLOURFIX_RINGS_MAX);
                    memset(cf, 0, sizeof *cf); return -1;
                }
                cf->red_pct[cf->rings++] = (float)v;
                p = e;
                if (*p == ',') ++p;
                else if (*p) { if (err) snprintf(err, errn, "red=: numbers separated by commas"); memset(cf, 0, sizeof *cf); return -1; }
            }
            if (cf->rings < 2) { if (err) snprintf(err, errn, "red=: at least 2 rings"); memset(cf, 0, sizeof *cf); return -1; }
        } else if (!strncmp(tok, "vig=", 4)) {
            const char *p = tok + 4;
            cf->vig_rings = 0;
            while (*p) {
                double v = strtod(p, &e);
                if (e == p || v < 5.0 || v > 200.0 || cf->vig_rings >= COLOURFIX_RINGS_MAX) {
                    if (err) snprintf(err, errn, "vig=: values from 5 to 200, at most %d", COLOURFIX_RINGS_MAX);
                    memset(cf, 0, sizeof *cf); return -1;
                }
                cf->vig_pct[cf->vig_rings++] = (float)v;
                p = e;
                if (*p == ',') ++p;
                else if (*p) { if (err) snprintf(err, errn, "vig=: numbers separated by commas"); memset(cf, 0, sizeof *cf); return -1; }
            }
            if (cf->vig_rings < 2) { if (err) snprintf(err, errn, "vig=: at least 2 rings"); memset(cf, 0, sizeof *cf); return -1; }
        } else if (!strncmp(tok, "vignette=", 9)) {
            long v = strtol(tok + 9, &e, 10);
            if (e == tok + 9 || *e || v < 0 || v > 100) { if (err) snprintf(err, errn, "vignette=: 0..100"); memset(cf, 0, sizeof *cf); return -1; }
            cf->vignette = (int)v;
        } else if (!strncmp(tok, "pivot=", 6)) {
            long v = strtol(tok + 6, &e, 10);
            if (e == tok + 6 || *e || v < 0 || v > 100) { if (err) snprintf(err, errn, "pivot=: 0..100"); memset(cf, 0, sizeof *cf); return -1; }
            cf->pivot = (int)v;
        } else if (!strncmp(tok, "strength=", 9)) {
            long v = strtol(tok + 9, &e, 10);
            if (e == tok + 9 || *e || v < 0 || v > 100) { if (err) snprintf(err, errn, "strength=: 0..100"); memset(cf, 0, sizeof *cf); return -1; }
            cf->strength = (int)v;
        } else if (!strncmp(tok, "dark=", 5)) {
            long v = strtol(tok + 5, &e, 10);
            if (e == tok + 5 || *e || v < 100 || v > 500) { if (err) snprintf(err, errn, "dark=: 100..500"); memset(cf, 0, sizeof *cf); return -1; }
            cf->dark = (int)v;
        } else if (!strncmp(tok, "light=", 6)) {
            if (sscanf(tok + 6, "%lf,%lf", &cf->light_lo, &cf->light_hi) != 2 || !(cf->light_lo >= 1000) || !(cf->light_hi <= 20000) ||
                !(cf->light_lo < cf->light_hi)) {
                if (err) snprintf(err, errn, "light=: two temperatures A,B in K, 1000..20000, A under B");
                memset(cf, 0, sizeof *cf); return -1;
            }
        } else if (!strncmp(tok, "sun=", 4)) {
            long v = strtol(tok + 4, &e, 10);
            if (e == tok + 4 || *e || v < 0 || v > 100) { if (err) snprintf(err, errn, "sun=: 0..100"); memset(cf, 0, sizeof *cf); return -1; }
            cf->sun = (int)v;
        } else if (!strncmp(tok, "warmth=", 7)) {
            long v = strtol(tok + 7, &e, 10);
            if (e == tok + 7 || *e || v < -50 || v > 50) { if (err) snprintf(err, errn, "warmth=: -50..50"); memset(cf, 0, sizeof *cf); return -1; }
            cf->warmth = (int)v;
        } else if (!strncmp(tok, "tint=", 5)) {
            long v = strtol(tok + 5, &e, 10);
            if (e == tok + 5 || *e || v < -50 || v > 50) { if (err) snprintf(err, errn, "tint=: -50..50"); memset(cf, 0, sizeof *cf); return -1; }
            cf->tint = (int)v;
        } else if (!strncmp(tok, "effect=", 7)) {
            long v = strtol(tok + 7, &e, 10);
            if (e == tok + 7 || *e || v < 100 || v > 300) { if (err) snprintf(err, errn, "effect=: 100..300"); memset(cf, 0, sizeof *cf); return -1; }
            cf->effect = (int)v;
        } else if (!strncmp(tok, "array=", 6)) {
            if (sscanf(tok + 6, "%dx%d", &cf->aw, &cf->ah) != 2 || cf->aw < 16 || cf->ah < 16) {
                if (err) snprintf(err, errn, "array=: WxH");
                memset(cf, 0, sizeof *cf); return -1;
            }
        } else {
            if (err) snprintf(err, errn, "unknown \"%.40s\" (red=, strength=, dark=, light=, sun=, warmth=, tint=, effect=, vig=, vignette=, pivot=, array=)", tok);
            memset(cf, 0, sizeof *cf); return -1;
        }
    }
    finish(cf);
    return 0;
}

void colourfix_factors(const colourfix_t *cf, float r2, float *kr, float *kb, float *kl)
{
    int i;
    if (r2 < 0.0f) r2 = 0.0f;
    if (r2 > 1.0f) r2 = 1.0f;
    i = (int)(r2 * (COLOURFIX_LUT - 1) + 0.5f);
    *kr = cf->red_lut[i];
    *kb = cf->blue;
    *kl = cf->lum_lut[i];
}

void colourfix_gains(const colourfix_t *cf, double *gr, double *gg, double *gb)
{
    double w;
    *gr = *gg = *gb = 1.0;
    if (!cf || !cf->on) return;
    w = warmth_ratio(cf->warmth);
    *gr = sqrt(w); *gb = 1.0 / sqrt(w);
    *gg = tint_gain(cf->tint);
}

void colourfix_split(const colourfix_t *cf, colourfix_t *white, colourfix_t *rest)
{
    *white = *rest = *cf;
    white->rings = white->vig_rings = 0;
    rest->warmth = rest->tint = 0;
    finish(white); finish(rest);
}

static double poly_fit(const float *lut, double c[8]);
double colourfix_poly(const colourfix_t *cf, double c[8])
{
    memset(c, 0, 8 * sizeof c[0]);
    if (!cf || !cf->on) return -1.0;
    return poly_fit(cf->red_lut, c);
}
double colourfix_poly_lum(const colourfix_t *cf, double c[8])
{
    memset(c, 0, 8 * sizeof c[0]);
    if (!cf || !cf->on) return -1.0;
    return poly_fit(cf->lum_lut, c);
}
static double poly_fit(const float *lut, double c[8])
{
    double a[8][9], err = 0.0;
    int i, j, k;
    memset(a, 0, sizeof a);
    for (k = 0; k < COLOURFIX_LUT; ++k) {        /* the normal equations, in t (well conditioned) */
        const double t = 2.0 * k / (COLOURFIX_LUT - 1) - 1.0;
        double p[8];
        p[0] = 1.0;
        for (i = 1; i < 8; ++i) p[i] = p[i - 1] * t;
        for (i = 0; i < 8; ++i) {
            for (j = 0; j < 8; ++j) a[i][j] += p[i] * p[j];
            a[i][8] += p[i] * lut[k];
        }
    }
    for (i = 0; i < 8; ++i) {                    /* Gauss-Jordan, partial pivoting */
        int piv = i;
        for (j = i + 1; j < 8; ++j) if (fabs(a[j][i]) > fabs(a[piv][i])) piv = j;
        if (piv != i) for (k = 0; k < 9; ++k) { double tmp = a[i][k]; a[i][k] = a[piv][k]; a[piv][k] = tmp; }
        if (fabs(a[i][i]) < 1e-300) return -1.0;
        for (j = 0; j < 8; ++j) {
            double m;
            if (j == i) continue;
            m = a[j][i] / a[i][i];
            for (k = i; k < 9; ++k) a[j][k] -= m * a[i][k];
        }
    }
    for (i = 0; i < 8; ++i) c[i] = a[i][8] / a[i][i];
    for (k = 0; k < COLOURFIX_LUT; ++k) {
        const double t = 2.0 * k / (COLOURFIX_LUT - 1) - 1.0;
        double v = 0.0;
        for (i = 7; i >= 0; --i) v = v * t + c[i];
        if (fabs(v - lut[k]) > err) err = fabs(v - lut[k]);
    }
    return err;
}

void colourfix_words(const colourfix_t *cf, char *out, size_t n)
{
    size_t l;
    int i;
    if (!n) return;
    out[0] = '\0';
    if (!cf) return;
    l = 0;
    if (cf->rings > 0) {
        l += (size_t)snprintf(out + l, l < n ? n - l : 0, "red=");
        for (i = 0; i < cf->rings && l < n; ++i)
            l += (size_t)snprintf(out + l, n - l, "%s%+.2f", i ? "," : "", cf->red_pct[i]);
        if (l < n) l += (size_t)snprintf(out + l, n - l, " ");
    }
    if (l < n) l += (size_t)snprintf(out + l, n - l, "strength=%d warmth=%d tint=%d", cf->strength, cf->warmth, cf->tint);
    if (l < n && cf->dark > 100) l += (size_t)snprintf(out + l, n - l, " dark=%d", cf->dark);
    if (l < n && cf->light_lo > 0) l += (size_t)snprintf(out + l, n - l, " light=%.0f,%.0f", cf->light_lo, cf->light_hi);
    if (l < n && cf->sun >= 0) l += (size_t)snprintf(out + l, n - l, " sun=%d", cf->sun);
    if (l < n && cf->effect > 100) l += (size_t)snprintf(out + l, n - l, " effect=%d", cf->effect);
    if (cf->vig_rings > 0 && l < n) {
        l += (size_t)snprintf(out + l, n - l, " vig=");
        for (i = 0; i < cf->vig_rings && l < n; ++i)
            l += (size_t)snprintf(out + l, n - l, "%s%.2f", i ? "," : "", cf->vig_pct[i]);
        if (l < n) l += (size_t)snprintf(out + l, n - l, " vignette=%d pivot=%d", cf->vignette, cf->pivot);
    }
    if (l < n && cf->aw > 0) snprintf(out + l, n - l, " array=%dx%d", cf->aw, cf->ah);
}

typedef struct {
    const colourfix_t *cf;
    ir_yuv_t *f;
    int by0, by1;
    double ox, oy, sx, sy;                    /* frame pixel -> centred array pixel: (p * s) + o */
    double inv_d2;                            /* 1 / half-diagonal^2 of the array */
} job_t;

/* tone_dose (../android/photowhite.h) by level, times 2.2: the exponent
 * that turns a factor of the tables (gain^(1/2.2)) into the gain's effect
 * at that level. */
static float g_dose[256], g_dark[256];       /* colourfix_dark, by level */
static pthread_once_t g_dose_once = PTHREAD_ONCE_INIT;
static void dose_make(void) { int i; for (i = 0; i < 256; ++i) { g_dose[i] = 2.2f * tone_dose(i / 255.0f); g_dark[i] = colourfix_dark(i / 255.0f); } }
/* exp(x) - 1 for the small x here (|x| < 0.7: 0.0002 off at most). */
static float expm1_small(float x) { return x * (1.0f + x * (0.5f + x * (1.0f / 6 + x * (1.0f / 24 + x * (1.0f / 120))))); }
static uint8_t to_byte(float v) { return v <= 0.0f ? 0 : v >= 255.0f ? 255 : (uint8_t)(v + 0.5f); }
/* A dither in -0.5 .. 0.5 for pixel (x, y) of plane p, the same at every
 * run (a hash). Added to a change before rounding, never to a pixel left
 * alone (see the top of colourfix.h). */
static float dither(uint32_t x, uint32_t y, uint32_t p)
{
    uint32_t h = x * 374761393u + y * 668265263u + p * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return (float)(h & 0xffffu) / 65536.0f - 0.5f;
}
static float clamp255(float v) { return v < 0.0f ? 0.0f : v > 255.0f ? 255.0f : v; }

/* One band of 2x2 blocks (a U, V pair and its four Y): the factors at the
 * block's centre (they change slowly), each pixel's R', G', B' changed by
 * them, the changes taken back to Y (each pixel) and U, V (their mean). */
static void *apply_job(void *arg)
{
    job_t *j = arg;
    ir_yuv_t *f = j->f;
    const int cw = f->w / 2;
    const float more = j->cf->dark > 100 && j->cf->rings > 0 ? j->cf->dark / 100.0f - 1.0f : 0.0f;
    int bx, by, dy, dx;
    for (by = j->by0; by < j->by1; ++by) {
        uint8_t *up = f->u + (size_t)by * cw, *vp = f->v + (size_t)by * cw;
        const double ay = (2.0 * by + 1.0) * j->sy + j->oy, ay2 = ay * ay;
        for (bx = 0; bx < cw; ++bx) {
            const double ax = (2.0 * bx + 1.0) * j->sx + j->ox;
            const float u = up[bx] - 128.0f, v = vp[bx] - 128.0f;
            const float cr = 1.402f * v, cg = -0.344136f * u - 0.714136f * v, cb = 1.772f * u;
            float kr, kb, kl, du = 0.0f, dv = 0.0f;
            colourfix_factors(j->cf, (float)((ax * ax + ay2) * j->inv_d2), &kr, &kb, &kl);
            float lr = logf(kr * kl);
            const float lg = logf(j->cf->green * kl), lb = logf(kb * kl);   /* colour and vignetting */
            if (more > 0.0f) {       /* the cast alone, stronger in the dark: at the block's own mean level (one pixel's would add its noise) */
                const uint8_t *q = f->y + (size_t)(by * 2) * f->w + bx * 2;
                lr += more * g_dark[(q[0] + q[1] + q[f->w] + q[f->w + 1] + 2) >> 2] * logf(kr / j->cf->red_white);
            }
            for (dy = 0; dy < 2; ++dy) {
                uint8_t *yp = f->y + (size_t)(by * 2 + dy) * f->w + bx * 2;
                for (dx = 0; dx < 2; ++dx) {
                    const float yv = yp[dx];
                    const float r = clamp255(yv + cr), g = clamp255(yv + cg), b = clamp255(yv + cb);
                    /* each at its level's dose: none at white, what the sensor clipped stays white */
                    const float dr = r * expm1_small(lr * g_dose[(int)(r + 0.5f)]), dg = g * expm1_small(lg * g_dose[(int)(g + 0.5f)]);
                    const float db = b * expm1_small(lb * g_dose[(int)(b + 0.5f)]);
                    const float dyv = 0.299f * dr + 0.587f * dg + 0.114f * db;
                    yp[dx] = to_byte(yv + dyv + (dyv != 0.0f ? dither((uint32_t)(bx * 2 + dx), (uint32_t)(by * 2 + dy), 0u) : 0.0f));
                    du += -0.168736f * dr - 0.331264f * dg + 0.5f * db;
                    dv += 0.5f * dr - 0.418688f * dg - 0.081312f * db;
                }
            }
            if (du != 0.0f) up[bx] = to_byte(up[bx] + du * 0.25f + dither((uint32_t)bx, (uint32_t)by, 1u));
            if (dv != 0.0f) vp[bx] = to_byte(vp[bx] + dv * 0.25f + dither((uint32_t)bx, (uint32_t)by, 2u));
        }
    }
    return NULL;
}

int colourfix_apply_yuv(const colourfix_t *cf, const int32_t field[4], ir_yuv_t *f)
{
    job_t jobs[8];
    pthread_t th[8];
    int started[8] = { 0 };
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    int n = ncpu < 1 ? 1 : ncpu > 8 ? 8 : (int)ncpu, k, ch;
    double aw, ah, ox, oy, sx, sy;
    if (!f || !f->y || !f->u || !f->v || f->w < 2 || f->h < 2 || (f->w & 1) || (f->h & 1)) return -1;
    if (!cf || !cf->on) return 0;
    /* Where the frame's pixels were on the array, measured from its
     * middle: array pixel = frame pixel x s + o. */
    if (cf->aw > 0 && field && field[2] > 0 && field[3] > 0) {        /* the field known */
        aw = cf->aw; ah = cf->ah;
        sx = (double)field[2] / f->w; sy = (double)field[3] / f->h;
        ox = field[0] - aw / 2.0; oy = field[1] - ah / 2.0;
    } else if (cf->aw > 0) {                                          /* centred, the array's width */
        aw = cf->aw; ah = cf->ah;
        sx = sy = aw / f->w;
        ox = -aw / 2.0; oy = -f->h * sy / 2.0;
    } else {                                                          /* the frame is the array */
        aw = f->w; ah = f->h;
        sx = sy = 1.0;
        ox = -aw / 2.0; oy = -ah / 2.0;
    }
    ch = f->h / 2;
    pthread_once(&g_dose_once, dose_make);
    for (k = 0; k < n; ++k) {
        jobs[k].cf = cf; jobs[k].f = f;
        jobs[k].ox = ox; jobs[k].oy = oy; jobs[k].sx = sx; jobs[k].sy = sy;
        jobs[k].inv_d2 = 1.0 / (aw * aw / 4.0 + ah * ah / 4.0);
        jobs[k].by0 = (int)((long)ch * k / n);
        jobs[k].by1 = (int)((long)ch * (k + 1) / n);
        if (k > 0) started[k] = pthread_create(&th[k], NULL, apply_job, &jobs[k]) == 0;
    }
    apply_job(&jobs[0]);
    for (k = 1; k < n; ++k) {
        if (started[k]) pthread_join(th[k], NULL);
        else apply_job(&jobs[k]);
    }
    return 0;
}
