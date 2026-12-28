/* dngread.h -- reads back one of OUR DNGs (dngwrite.c: little-endian, one
 * uncompressed strip of 16-bit Bayer pixels, everything in the first directory and
 * the Exif one), to develop it again; and what the JPG saved with it says (its
 * description, size and zoom). Another program's DNG is refused, not guessed.
 * Every offset is checked against the file's size: a truncated or strange file
 * gives an error, never a read outside it. Host test: tests/dngread_test.c. */
#ifndef INDRAW_DNGREAD_H
#define INDRAW_DNGREAD_H
#include "dngwrite.h"
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    dng_params_t p;              /* its pointers are to what follows */
    uint16_t *px;
    float *gains;                /* the GainMap's: [R, Ge, Go, B] per point, as written (dosed) */
    char description[1800], make[64], model[64], datetime[24];
} dng_file_t;

/* What a JPG of ours says (jpg_text). */
typedef struct { int w, h, orientation, iso, focal_eq; int64_t exposure_ns; double zoom; char description[1800]; } dng_text_t;

/* ---- a TIFF directory in memory: b, n bytes, offsets from its start ---- */
typedef struct { const uint8_t *b; size_t n; } dgr_buf_t;
typedef struct { int type; uint32_t count; const uint8_t *v; } dgr_tag_t;    /* v: its values, checked to be inside */
static inline uint32_t dgr_u16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static inline uint32_t dgr_u32(const uint8_t *p) { return dgr_u16(p) | dgr_u16(p + 2) << 16; }
static inline uint32_t dgr_be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static inline int dgr_find(const dgr_buf_t *f, uint32_t dir, int tag, dgr_tag_t *t)
{
    static const uint8_t size[13] = { 0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8 };
    uint32_t i, n;
    if ((size_t)dir + 2 > f->n) return 0;
    n = dgr_u16(f->b + dir);
    if ((size_t)dir + 2 + 12 * (size_t)n > f->n) return 0;
    for (i = 0; i < n; ++i) {
        const uint8_t *e = f->b + dir + 2 + 12 * (size_t)i;
        uint64_t len, at;
        if ((int)dgr_u16(e) != tag) continue;
        t->type = (int)dgr_u16(e + 2); t->count = dgr_u32(e + 4);
        if (t->type < 1 || t->type > 12) return 0;
        len = (uint64_t)t->count * size[t->type];
        at = len <= 4 ? (uint64_t)(e + 8 - f->b) : dgr_u32(e + 8);
        if (!t->count || at + len > f->n) return 0;
        t->v = f->b + at;
        return 1;
    }
    return 0;
}
/* The k-th value of a tag, whatever its type. */
static inline double dgr_num(const dgr_tag_t *t, uint32_t k)
{
    if (k >= t->count) return 0;
    if (t->type == 1 || t->type == 7) return t->v[k];
    if (t->type == 3) return dgr_u16(t->v + 2 * k);
    if (t->type == 4) return dgr_u32(t->v + 4 * k);
    if (t->type == 5) { const uint32_t d = dgr_u32(t->v + 8 * k + 4); return d ? (double)dgr_u32(t->v + 8 * k) / d : 0; }
    if (t->type == 10) { const int32_t d = (int32_t)dgr_u32(t->v + 8 * k + 4); return d ? (double)(int32_t)dgr_u32(t->v + 8 * k) / d : 0; }
    return 0;
}
static inline double dgr_get(const dgr_buf_t *f, uint32_t dir, int tag, double def)
{
    dgr_tag_t t;
    return dgr_find(f, dir, tag, &t) ? dgr_num(&t, 0) : def;
}
static inline void dgr_text(const dgr_buf_t *f, uint32_t dir, int tag, char *out, size_t n)
{
    dgr_tag_t t;
    size_t len;
    out[0] = '\0';
    if (!dgr_find(f, dir, tag, &t) || t.type != 2) return;
    len = t.count < n ? t.count : n - 1;
    memcpy(out, t.v, len); out[len] = '\0';
}
static inline void dgr_matrix(const dgr_buf_t *f, uint32_t dir, int tag, dng_matrix_t *m)
{
    dgr_tag_t t;
    int i;
    memset(m, 0, sizeof *m);
    if (!dgr_find(f, dir, tag, &t) || t.type != 10 || t.count != 9) return;
    for (i = 0; i < 9; ++i) { m->num[i] = (int32_t)dgr_u32(t.v + 8 * i); m->den[i] = (int32_t)dgr_u32(t.v + 8 * i + 4); }
    m->have = 1;
}
/* The four GainMaps (build_gainmap, dngwrite.c), back to 4 gains per point. */
static inline float *dgr_gains(const dgr_tag_t *t, int cfa, int *cols, int *rows)
{
    static const int chan[4][4] = { { 0, 1, 2, 3 }, { 1, 0, 3, 2 }, { 2, 3, 0, 1 }, { 3, 1, 2, 0 } };
    const uint8_t *q = t->v, *end = t->v + t->count;
    float *g = NULL;
    int ph;
    if (t->count < 4 || dgr_be32(q) != 4) return NULL;
    q += 4;
    for (ph = 0; ph < 4; ++ph) {
        uint32_t size, r, c, i;
        if (end - q < 16 + 76 || dgr_be32(q) != 9) goto bad;
        size = dgr_be32(q + 12); q += 16;
        r = dgr_be32(q + 32); c = dgr_be32(q + 36);
        if (r < 2 || c < 2 || r > 1024 || c > 1024 || size != 76 + 4 * r * c || (size_t)(end - q) < size) goto bad;
        if (!g) { *rows = (int)r; *cols = (int)c; g = malloc(sizeof(float) * 4 * r * c); if (!g) return NULL; }
        else if ((int)r != *rows || (int)c != *cols) goto bad;
        for (i = 0; i < r * c; ++i) {
            const uint32_t bits = dgr_be32(q + 76 + 4 * i);
            float v;
            memcpy(&v, &bits, 4);
            if (!(v > 1e-4f && v < 1e4f)) goto bad;
            g[4 * i + chan[cfa & 3][ph]] = v;
        }
        q += size;
    }
    return g;
bad:
    free(g);
    return NULL;
}

static inline void dng_file_free(dng_file_t *d) { free(d->px); free(d->gains); memset(d, 0, sizeof *d); }

/* Reads the DNG at path. 0; an errno; -1: not one of ours. dng_file_free after. */
static inline int dng_read(const char *path, dng_file_t *d)
{
    FILE *f = fopen(path, "rb");
    dgr_buf_t t = { NULL, 0 };
    dgr_tag_t g;
    uint8_t *b = NULL;
    uint32_t dir, exif, strip, bytes;
    long size;
    int rc = EIO, i;
    memset(d, 0, sizeof *d);
    if (!f) return errno;
    if (fseek(f, 0, SEEK_END) || (size = ftell(f)) < 0) goto done;
    rc = -1;
    if (size < 64) goto done;
    /* the whole file at once: the description may be at its end (dngpair.h) */
    b = malloc((size_t)size);
    if (!b) { rc = ENOMEM; goto done; }
    rc = EIO;
    if (fseek(f, 0, SEEK_SET) || fread(b, 1, (size_t)size, f) != (size_t)size) goto done;
    rc = -1;
    if (memcmp(b, "II*\0", 4)) goto done;
    t.b = b; t.n = (size_t)size;
    dir = dgr_u32(b + 4);
    d->p.width = (int)dgr_get(&t, dir, 256, 0); d->p.height = (int)dgr_get(&t, dir, 257, 0);
    strip = (uint32_t)dgr_get(&t, dir, 273, 0); bytes = (uint32_t)dgr_get(&t, dir, 279, 0);
    if (d->p.width < 64 || d->p.height < 64 || d->p.width > 20000 || d->p.height > 20000 || (d->p.width & 1) || (d->p.height & 1) ||
        dgr_get(&t, dir, 258, 0) != 16 || dgr_get(&t, dir, 259, 0) != 1 || dgr_get(&t, dir, 262, 0) != 32803 ||
        !dgr_find(&t, dir, 273, &g) || g.count != 1 || bytes != (uint64_t)d->p.width * d->p.height * 2 || (uint64_t)strip + bytes > t.n) goto done;
    {   /* the mosaic: 0 red, 1 green, 2 blue, on its 2x2 square */
        static const uint8_t pat[4][4] = { { 0, 1, 1, 2 }, { 1, 0, 2, 1 }, { 1, 2, 0, 1 }, { 2, 1, 1, 0 } };
        if (!dgr_find(&t, dir, 33422, &g) || g.count != 4) goto done;
        for (i = 0; i < 4 && memcmp(g.v, pat[i], 4); ++i) {}
        if (i == 4) goto done;
        d->p.cfa = i;
    }
    d->p.white = (int)dgr_get(&t, dir, 50717, 65535);
    if (dgr_find(&t, dir, 50714, &g)) {
        d->p.black = (int)dgr_num(&g, 0);
        if (g.count == 4) { d->p.have_black4 = 1; for (i = 0; i < 4; ++i) d->p.black4[i] = (int)dgr_num(&g, (uint32_t)i); }
    }
    if (d->p.white <= d->p.black || d->p.white > 65535) goto done;
    d->p.illuminant1 = (int)dgr_get(&t, dir, 50778, 0); d->p.illuminant2 = (int)dgr_get(&t, dir, 50779, 0);
    dgr_matrix(&t, dir, 50721, &d->p.color1); dgr_matrix(&t, dir, 50722, &d->p.color2);
    dgr_matrix(&t, dir, 50723, &d->p.calibration1); dgr_matrix(&t, dir, 50724, &d->p.calibration2);
    dgr_matrix(&t, dir, 50964, &d->p.forward1); dgr_matrix(&t, dir, 50965, &d->p.forward2);
    if (dgr_find(&t, dir, 50728, &g) && g.count == 3 && g.type == 5) {
        d->p.have_neutral = 1;
        for (i = 0; i < 3; ++i) {
            d->p.neutral_num[i] = (int32_t)dgr_u32(g.v + 8 * i); d->p.neutral_den[i] = (int32_t)dgr_u32(g.v + 8 * i + 4);
            if (d->p.neutral_num[i] <= 0 || d->p.neutral_den[i] <= 0) d->p.have_neutral = 0;
        }
    }
    if (dgr_find(&t, dir, 50730, &g)) { d->p.have_baseline_exposure = 1; d->p.baseline_exposure = dgr_num(&g, 0); }
    d->p.orientation = (int)dgr_get(&t, dir, 274, 1);
    if (dgr_find(&t, dir, 51009, &g) && (d->gains = dgr_gains(&g, d->p.cfa, &d->p.shading.cols, &d->p.shading.rows))) {
        d->p.shading.have = 1; d->p.shading.cfa = d->p.cfa; d->p.shading.gains = d->gains;
    }
    dgr_text(&t, dir, 270, d->description, sizeof d->description);
    dgr_text(&t, dir, 271, d->make, sizeof d->make);
    dgr_text(&t, dir, 272, d->model, sizeof d->model);
    if ((exif = (uint32_t)dgr_get(&t, dir, 34665, 0))) {
        d->p.exposure_ns = (int64_t)llround(dgr_get(&t, exif, 33434, 0) * 1e9);
        d->p.iso = (int)dgr_get(&t, exif, 34855, 0);
        d->p.focal_mm = dgr_get(&t, exif, 37386, 0);
        d->p.aperture = dgr_get(&t, exif, 33437, 0);
        d->p.wb_manual = (int)dgr_get(&t, exif, 41987, 0);
        dgr_text(&t, exif, 36867, d->datetime, sizeof d->datetime);
    }
    d->p.description = d->description; d->p.make = d->make; d->p.model = d->model; d->p.datetime = d->datetime;
    /* the pixels: to the front of the same block, theirs from now on */
    memmove(b, b + strip, bytes);
    d->px = (uint16_t *)(void *)b;
    b = NULL;
    d->p.pixels = d->px;
    rc = 0;
done:
    fclose(f);
    free(b);
    if (rc) dng_file_free(d);
    return rc;
}

/* The gains a DNG was given are dosed for the RAW developers (shading_compose,
 * shading.h: 1 + s (full / pivot - 1), s its strength, 0..1), which would leave
 * the corners darker here. Full gains are 1 at their least: that gives the pivot
 * back. n points. A map that is not dosed (1 at its least already) stays. */
static inline void dng_gains_full(float *g, int n, double s)
{
    float lo = 1e9f;
    int i;
    if (!(s > 0.05 && s <= 1.0)) return;
    for (i = 0; i < 4 * n; ++i) if (g[i] < lo) lo = g[i];
    if (lo > 0.985f) return;
    lo = (float)(1.0 + (lo - 1.0) / s);
    if (lo < 0.05f) return;                          /* another strength than the one it had: left as it is */
    for (i = 0; i < 4 * n; ++i) g[i] = (float)(1.0 + (g[i] - 1.0) / s) / lo;
}

/* What a JPG of ours says: 0, or -1. (Its Exif segment, and its size.) */
static inline int jpg_text(const char *path, dng_text_t *o)
{
    FILE *f = fopen(path, "rb");
    uint8_t h[10], *b = NULL;
    int rc = -1, k;
    memset(o, 0, sizeof *o);
    o->zoom = 1; o->orientation = 1;
    if (!f) return -1;
    if (fread(h, 1, 2, f) != 2 || h[0] != 0xff || h[1] != 0xd8) goto done;
    for (k = 0; k < 40 && !o->w; ++k) {
        uint32_t len;
        if (fread(h, 1, 4, f) != 4 || h[0] != 0xff) break;
        len = (uint32_t)h[2] << 8 | h[3];
        if (len < 2) break;
        len -= 2;
        if (h[1] >= 0xc0 && h[1] <= 0xc2) {
            if (len < 5 || fread(h, 1, 5, f) != 5) break;
            o->h = h[1] << 8 | h[2]; o->w = h[3] << 8 | h[4];
        } else if (h[1] == 0xe1 && !b && len > 14) {
            b = malloc(len);
            if (!b || fread(b, 1, len, f) != len) break;
            if (!memcmp(b, "Exif\0\0II*\0", 10)) {
                dgr_buf_t t = { b + 6, len - 6 };
                const uint32_t dir = dgr_u32(t.b + 4), exif = (uint32_t)dgr_get(&t, dir, 34665, 0);
                dgr_text(&t, dir, 270, o->description, sizeof o->description);
                o->orientation = (int)dgr_get(&t, dir, 274, 1);
                if (exif) {
                    o->zoom = dgr_get(&t, exif, 41988, 1);
                    o->iso = (int)dgr_get(&t, exif, 34855, 0); o->focal_eq = (int)dgr_get(&t, exif, 41989, 0);
                    o->exposure_ns = (int64_t)llround(dgr_get(&t, exif, 33434, 0) * 1e9);
                }
            } else { free(b); b = NULL; }
        } else if (fseek(f, (long)len, SEEK_CUR)) break;
    }
    if (!(o->zoom >= 1 && o->zoom < 100)) o->zoom = 1;
    if (o->w > 0 && o->h > 0) rc = 0;
done:
    free(b);
    fclose(f);
    return rc;
}

/* A value of the look a description gives ("...; HDR look: exposure +0.3, highlights
 * 20, ...", or "; look: ..."): the number after the name.
 * 1 when it is there. "(contrast": the one that opens the parenthesis, not "local contrast". */
static inline int look_value(const char *desc, const char *name, double *v)
{
    const char *p = strstr(desc, " look:");
    char key[48];
    if (!p) return 0;
    snprintf(key, sizeof key, "%s%s ", name[0] == '(' ? "" : " ", name);
    p = strstr(p, key);
    if (!p) return 0;
    *v = strtod(p + strlen(key), NULL);
    return 1;
}
/* One tone's settings, "; shadows: luminosity +20 contrast +0 warmth +0 tint +0
 * saturation -10": into v, 1; not there: left as they were, 0. */
static inline int tone_values(const char *desc, const char *tone, int v[5])
{
    const char *p = strstr(desc, " look:");
    char key[80];
    int t[5];
    if (!p) return 0;
    snprintf(key, sizeof key, "; %s: luminosity", tone);
    p = strstr(p, key);
    if (!p || sscanf(p + strlen(key), "%d contrast %d warmth %d tint %d saturation %d", t, t + 1, t + 2, t + 3, t + 4) != 5) return 0;
    memcpy(v, t, sizeof t);
    return 1;
}
#endif
