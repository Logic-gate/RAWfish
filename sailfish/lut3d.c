/* lut3d.c -- see lut3d.h. */
#define _POSIX_C_SOURCE 200809L
#include "lut3d.h"

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void lut3d_free(lut3d_t *l)
{
    if (!l) return;
    free(l->rgb);
    l->rgb = NULL;
    l->n = 0;
    l->title[0] = '\0';
}

static float clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

/* --- .cube ---------------------------------------------------------------- */
/* The keyword of a line (its first word) is `kw`: 1, and *rest after it. */
static int keyword(const char *line, const char *kw, const char **rest)
{
    size_t k = strlen(kw);
    if (strncmp(line, kw, k) || (line[k] && line[k] != ' ' && line[k] != '\t')) return 0;
    *rest = line + k;
    return 1;
}

/* One decimal number at s ("-0.25", "1", ".5", "1e-3"), whatever the
 * locale: strtod reads "0,5" under a French locale, which the app (Qt) may
 * have set. 1 and *end after it, or 0. */
static int number(const char *s, double *v, const char **end)
{
    double m = 0.0, scale = 1.0;
    int sign = 1, digits = 0, ex = 0, esign = 1;
    while (*s == ' ' || *s == '\t') ++s;
    if (*s == '-' || *s == '+') { if (*s == '-') sign = -1; ++s; }
    while (*s >= '0' && *s <= '9') { m = m * 10.0 + (*s++ - '0'); ++digits; }
    if (*s == '.') {
        ++s;
        while (*s >= '0' && *s <= '9') { scale /= 10.0; m += (*s++ - '0') * scale; ++digits; }
    }
    if (!digits) return 0;
    if ((*s == 'e' || *s == 'E') && ((s[1] >= '0' && s[1] <= '9') || ((s[1] == '-' || s[1] == '+') && s[2] >= '0' && s[2] <= '9'))) {
        ++s;
        if (*s == '-' || *s == '+') { if (*s == '-') esign = -1; ++s; }
        while (*s >= '0' && *s <= '9') { if (ex < 400) ex = ex * 10 + (*s - '0'); ++s; }
        m *= pow(10.0, esign * ex);
    }
    *v = sign * m;
    *end = s;
    return 1;
}

/* Up to `want` numbers from s; the count read. *end after the last. */
static int numbers(const char *s, float *v, int want, const char **end)
{
    int k = 0;
    double d;
    while (k < want && number(s, &d, &s)) v[k++] = (float)d;
    *end = s;
    return k;
}

/* Nothing left on a line but blanks or a comment. */
static int blank_rest(const char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\r') ++s;
    return *s == '\0' || *s == '#';
}

int lut3d_parse_cube(const char *text, size_t len, lut3d_t *out, char *err, size_t errn)
{
    char *buf, *line, *save = NULL;
    float dmin[3] = { 0, 0, 0 }, dmax[3] = { 1, 1, 1 };
    long count = 0, total = 0;
    int n = 0, lineno = 0, k;
    if (!text || !out) { snprintf(err, errn, "no text"); return -1; }
    memset(out, 0, sizeof *out);
    buf = malloc(len + 1);                       /* a copy that ends in '\0'    */
    if (!buf) { snprintf(err, errn, "out of memory"); return -1; }
    memcpy(buf, text, len);
    buf[len] = '\0';
    for (line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        const char *s = line, *rest;
        ++lineno;
        while (*s == ' ' || *s == '\t' || *s == '\r') ++s;
        if (*s == '\0' || *s == '#') continue;
        if ((*s >= '0' && *s <= '9') || *s == '-' || *s == '+' || *s == '.') {   /* a data line */
            float v[3];
            if (!n) { snprintf(err, errn, "line %d: values before LUT_3D_SIZE", lineno); goto fail; }
            if (count >= total) { snprintf(err, errn, "line %d: more than %d^3 values", lineno, n); goto fail; }
            if (numbers(s, v, 3, &rest) != 3 || !blank_rest(rest)) { snprintf(err, errn, "line %d: not three numbers", lineno); goto fail; }
            for (k = 0; k < 3; ++k) {
                float span = dmax[k] - dmin[k];
                out->rgb[count * 3 + k] = clamp01((v[k] - dmin[k]) / span);
            }
            ++count;
            continue;
        }
        if (keyword(s, "TITLE", &rest)) {
            const char *a = strchr(rest, '"'), *b = a ? strchr(a + 1, '"') : NULL;
            if (a && b) {
                size_t l = (size_t)(b - a - 1);
                if (l >= sizeof out->title) l = sizeof out->title - 1;
                memcpy(out->title, a + 1, l);
                out->title[l] = '\0';
            }
        } else if (keyword(s, "LUT_1D_SIZE", &rest)) {
            snprintf(err, errn, "a 1D LUT (LUT_1D_SIZE): only 3D LUTs are read");
            goto fail;
        } else if (keyword(s, "LUT_3D_SIZE", &rest)) {
            float v;
            if (n) { snprintf(err, errn, "line %d: LUT_3D_SIZE twice", lineno); goto fail; }
            if (numbers(rest, &v, 1, &rest) != 1 || v != floorf(v) || v < LUT3D_MIN || v > LUT3D_MAX) {
                snprintf(err, errn, "line %d: LUT_3D_SIZE must be %d to %d", lineno, LUT3D_MIN, LUT3D_MAX);
                goto fail;
            }
            n = (int)v;
            total = (long)n * n * n;
            out->rgb = malloc(sizeof(float) * 3 * (size_t)total);
            if (!out->rgb) { snprintf(err, errn, "out of memory"); goto fail; }
        } else if (keyword(s, "DOMAIN_MIN", &rest) || keyword(s, "DOMAIN_MAX", &rest)) {
            float *d = s[7] == 'M' && s[8] == 'I' ? dmin : dmax;   /* DOMAIN_MIN / DOMAIN_MAX */
            if (numbers(rest, d, 3, &rest) != 3) { snprintf(err, errn, "line %d: DOMAIN needs three numbers", lineno); goto fail; }
        } else if (keyword(s, "LUT_3D_INPUT_RANGE", &rest)) {   /* DaVinci Resolve's: one range for the three */
            float r[2];
            if (numbers(rest, r, 2, &rest) != 2) { snprintf(err, errn, "line %d: LUT_3D_INPUT_RANGE needs two numbers", lineno); goto fail; }
            for (k = 0; k < 3; ++k) { dmin[k] = r[0]; dmax[k] = r[1]; }
        }
        /* any other keyword: not ours, skipped */
        for (k = 0; k < 3; ++k)
            if (!(dmax[k] > dmin[k])) { snprintf(err, errn, "line %d: DOMAIN_MAX must exceed DOMAIN_MIN", lineno); goto fail; }
    }
    if (!n) { snprintf(err, errn, "no LUT_3D_SIZE"); goto fail; }
    if (count != total) { snprintf(err, errn, "%ld values for %d^3 = %ld", count, n, total); goto fail; }
    out->n = n;
    free(buf);
    return 0;
fail:
    free(buf);
    lut3d_free(out);
    return -1;
}

int lut3d_load_cube(const char *path, lut3d_t *out, char *err, size_t errn)
{
    FILE *f = fopen(path, "rb");
    char *text;
    long len;
    int rc;
    if (out) memset(out, 0, sizeof *out);
    if (!f) { snprintf(err, errn, "cannot open %s: %s", path, strerror(errno)); return -1; }
    if (fseek(f, 0, SEEK_END) || (len = ftell(f)) <= 0 || len > 16L << 20 || fseek(f, 0, SEEK_SET)) {
        fclose(f); snprintf(err, errn, "%s: empty or larger than 16 MB", path); return -1;
    }
    text = malloc((size_t)len);
    if (!text) { fclose(f); snprintf(err, errn, "out of memory"); return -1; }
    if (fread(text, 1, (size_t)len, f) != (size_t)len) { free(text); fclose(f); snprintf(err, errn, "%s: short read", path); return -1; }
    fclose(f);
    rc = lut3d_parse_cube(text, (size_t)len, out, err, errn);
    free(text);
    return rc;
}

int lut3d_write_cube(const lut3d_t *l, const char *path, const char *title)
{
    FILE *f;
    long i, total;
    if (!l || !l->rgb || l->n < LUT3D_MIN || !path) return -1;
    f = fopen(path, "w");
    if (!f) return -1;
    if (title && title[0]) {
        fputs("TITLE \"", f);
        for (; *title; ++title) if (*title != '"' && *title != '\n' && *title != '\r') fputc(*title, f);
        fputs("\"\n", f);
    }
    fprintf(f, "LUT_3D_SIZE %d\n", l->n);
    total = (long)l->n * l->n * l->n;
    /* each value 0..1 with six decimals, written by hand: fprintf's %f
     * would write "0,500000" under a French locale (the app's) */
    for (i = 0; i < total; ++i) {
        int c;
        for (c = 0; c < 3; ++c) {
            long q = lround((double)clamp01(l->rgb[i * 3 + c]) * 1e6);
            fprintf(f, "%ld.%06ld%c", q / 1000000, q % 1000000, c < 2 ? ' ' : '\n');
        }
    }
    if (fclose(f)) { unlink(path); return -1; }
    return 0;
}

/* --- Hald CLUT ------------------------------------------------------------- */
/* Colour index i of a Hald image (red fastest), as a pixel's 3 bytes. */
static const uint8_t *hald_px(const uint8_t *rgb, int side, int stride, long i)
{
    return rgb + (size_t)(i / side) * (size_t)stride + (size_t)(i % side) * 3;
}

int lut3d_from_hald(const uint8_t *rgb, int w, int h, int stride, lut3d_t *out, char *err, size_t errn)
{
    int level = 0, L, hn, n, ri, gi, bi, c;
    if (!out) { snprintf(err, errn, "no table"); return -1; }
    memset(out, 0, sizeof *out);
    if (!rgb || w <= 0 || w != h || stride < w * 3) { snprintf(err, errn, "not a Hald CLUT: the image must be square"); return -1; }
    for (L = 2; L <= 16; ++L) if (L * L * L == w) level = L;
    if (!level) { snprintf(err, errn, "not a Hald CLUT: %dx%d is not a Hald size (512x512 for level 8)", w, h); return -1; }
    hn = level * level;                          /* the Hald's points per side  */
    n = hn <= LUT3D_MAX ? hn : 64;               /* ours                        */
    out->rgb = malloc(sizeof(float) * 3 * (size_t)n * n * n);
    if (!out->rgb) { snprintf(err, errn, "out of memory"); return -1; }
    out->n = n;
    for (bi = 0; bi < n; ++bi)
        for (gi = 0; gi < n; ++gi)
            for (ri = 0; ri < n; ++ri) {
                float *o = out->rgb + (((size_t)bi * n + gi) * n + ri) * 3;
                if (n == hn) {                   /* the Hald's own points        */
                    const uint8_t *p = hald_px(rgb, w, stride, ((long)bi * hn + gi) * hn + ri);
                    for (c = 0; c < 3; ++c) o[c] = p[c] / 255.0f;
                } else {                         /* resampled: trilinear on the Hald */
                    float pos[3] = { (float)ri * (hn - 1) / (n - 1), (float)gi * (hn - 1) / (n - 1), (float)bi * (hn - 1) / (n - 1) };
                    int i0[3], i1[3];
                    float f[3], acc[3] = { 0, 0, 0 };
                    int k, corner;
                    for (k = 0; k < 3; ++k) {
                        i0[k] = (int)pos[k];
                        if (i0[k] > hn - 2) i0[k] = hn - 2;
                        i1[k] = i0[k] + 1;
                        f[k] = pos[k] - i0[k];
                    }
                    for (corner = 0; corner < 8; ++corner) {
                        int r = corner & 1 ? i1[0] : i0[0], g = corner & 2 ? i1[1] : i0[1], b = corner & 4 ? i1[2] : i0[2];
                        float wgt = (corner & 1 ? f[0] : 1 - f[0]) * (corner & 2 ? f[1] : 1 - f[1]) * (corner & 4 ? f[2] : 1 - f[2]);
                        const uint8_t *p = hald_px(rgb, w, stride, ((long)b * hn + g) * hn + r);
                        for (c = 0; c < 3; ++c) acc[c] += wgt * p[c];
                    }
                    for (c = 0; c < 3; ++c) o[c] = acc[c] / 255.0f;
                }
            }
    return 0;
}

/* --- sampling and the photo ---------------------------------------------- */
void lut3d_sample(const lut3d_t *l, float r, float g, float b, float out[3])
{
    const int n = l->n;
    float pos[3] = { clamp01(r) * (n - 1), clamp01(g) * (n - 1), clamp01(b) * (n - 1) };
    int i0[3], k, c;
    float f[3];
    const float *base;
    size_t dr = 3, dg = (size_t)n * 3, db = (size_t)n * n * 3;
    for (k = 0; k < 3; ++k) {
        i0[k] = (int)pos[k];
        if (i0[k] > n - 2) i0[k] = n - 2;
        f[k] = pos[k] - i0[k];
    }
    base = l->rgb + ((size_t)i0[2] * n * n + (size_t)i0[1] * n + i0[0]) * 3;
    for (c = 0; c < 3; ++c) {
        /* along red, then green, then blue */
        float c00 = base[c] + f[0] * (base[dr + c] - base[c]);
        float c10 = base[dg + c] + f[0] * (base[dg + dr + c] - base[dg + c]);
        float c01 = base[db + c] + f[0] * (base[db + dr + c] - base[db + c]);
        float c11 = base[db + dg + c] + f[0] * (base[db + dg + dr + c] - base[db + dg + c]);
        float c0 = c00 + f[1] * (c10 - c00), c1 = c01 + f[1] * (c11 - c01);
        out[c] = c0 + f[2] * (c1 - c0);
    }
}

static uint8_t to_byte(float v) { return v <= 0.0f ? 0 : v >= 255.0f ? 255 : (uint8_t)(v + 0.5f); }

typedef struct {
    const lut3d_t *l;
    ir_yuv_t *f;
    float s;                         /* strength, 0..1 */
    int by0, by1;                    /* rows of 2x2 blocks (chroma rows) */
} job_t;

/* One band of 2x2 blocks. Each pixel: YUV -> RGB (JFIF), the table's change
 * at that colour (taken where the colour is clamped to 0..255) added at the
 * strength, -> YUV; the block's U and V the mean of its four pixels'. The
 * change, not the table's colour, is what is added: a colour outside the
 * RGB cube (YUV holds some) keeps what the cube cannot hold, so that an
 * identity table changes nothing at all. */
static void *apply_job(void *arg)
{
    job_t *j = arg;
    ir_yuv_t *f = j->f;
    const int cw = f->w / 2;
    int bx, by, dy, dx;
    for (by = j->by0; by < j->by1; ++by) {
        uint8_t *up = f->u + (size_t)by * cw, *vp = f->v + (size_t)by * cw;
        for (bx = 0; bx < cw; ++bx) {
            const float u = up[bx] - 128.0f, v = vp[bx] - 128.0f;
            const float cr = 1.402f * v, cg = -0.344136f * u - 0.714136f * v, cb = 1.772f * u;
            float su = 0.0f, sv = 0.0f;
            for (dy = 0; dy < 2; ++dy) {
                uint8_t *yp = f->y + (size_t)(by * 2 + dy) * f->w + bx * 2;
                for (dx = 0; dx < 2; ++dx) {
                    const float yv = yp[dx];
                    float r = yv + cr, g = yv + cg, b = yv + cb, t[3];
                    const float rc = clamp01(r / 255.0f), gc = clamp01(g / 255.0f), bcl = clamp01(b / 255.0f);
                    lut3d_sample(j->l, rc, gc, bcl, t);
                    r += j->s * (t[0] - rc) * 255.0f;
                    g += j->s * (t[1] - gc) * 255.0f;
                    b += j->s * (t[2] - bcl) * 255.0f;
                    yp[dx] = to_byte(0.299f * r + 0.587f * g + 0.114f * b);
                    su += -0.168736f * r - 0.331264f * g + 0.5f * b;
                    sv += 0.5f * r - 0.418688f * g - 0.081312f * b;
                }
            }
            up[bx] = to_byte(su * 0.25f + 128.0f);
            vp[bx] = to_byte(sv * 0.25f + 128.0f);
        }
    }
    return NULL;
}

int lut3d_apply_yuv(const lut3d_t *l, int strength, ir_yuv_t *f)
{
    job_t jobs[8];
    pthread_t th[8];
    int started[8] = { 0 };
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    int n = ncpu < 1 ? 1 : ncpu > 8 ? 8 : (int)ncpu, k, ch;
    if (!l || !l->rgb || l->n < LUT3D_MIN || !f || !f->y || !f->u || !f->v || f->w < 2 || f->h < 2 || (f->w & 1) || (f->h & 1)) return -1;
    if (strength <= 0) return 0;                 /* nothing to do               */
    if (strength > 100) strength = 100;
    ch = f->h / 2;
    for (k = 0; k < n; ++k) {                    /* bands of block rows         */
        jobs[k].l = l; jobs[k].f = f; jobs[k].s = strength / 100.0f;
        jobs[k].by0 = (int)((long)ch * k / n);
        jobs[k].by1 = (int)((long)ch * (k + 1) / n);
        if (k > 0) started[k] = pthread_create(&th[k], NULL, apply_job, &jobs[k]) == 0;
    }
    apply_job(&jobs[0]);
    for (k = 1; k < n; ++k) {
        if (started[k]) pthread_join(th[k], NULL);
        else apply_job(&jobs[k]);                /* no thread: done here        */
    }
    return 0;
}
