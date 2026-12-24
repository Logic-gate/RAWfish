/* rolapoid_surface.h -- the surface of the Rolapoid's photo: a clear film that
 * shines, has buckled a little and has been handled (patch 0715). In the photo
 * only: included by rolapoid_photo.c alone, apart from it for its length.
 *
 *  - Reflections. A film bends one way at a time: each wave is a piece of
 *    cylinder, so its reflection is a straight streak, never a turning one.
 *    Its width is the bend's radius, and its two flanks differ. It starts at
 *    a side of the picture and dies out in it, uneven along its length. Now
 *    and then, a small bump: an oval spot.
 *  - Scratches. Fine, short, slightly curved lines, often several nearly side
 *    by side, brighter when they lie across the light. Light lines, but dark
 *    ones where the film already reflects (seen on photos of real prints).
 *  - A fold, on a few photos: it cuts a corner of the card, across the plastic
 *    and the picture alike.
 * All of it is drawn by chance, another for each photo. */
#ifndef ROLAPOID_SURFACE_H
#define ROLAPOID_SURFACE_H

#include "rolapoid_card.h"
#include <stdlib.h>

#define TURN 6.2831853f
static float between(uint32_t *s, float lo, float hi) { return lo + (hi - lo) * rnd(s); }
static float smooth01(float a, float b, float x) { const float t = (x - a) / (b - a), c = t < 0 ? 0 : t > 1 ? 1 : t; return c * c * (3 - 2 * c); }
static float clip(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

/* A smooth chance curve along a line (t 0..1), about 0, `n` bends long. */
typedef struct { float v[34]; int n; } curve_t;
static void curve_make(curve_t *c, int n, uint32_t *seed) { int k; c->n = n; for (k = 0; k <= n + 1; ++k) c->v[k] = rnd_normal(seed); }
static float curve_at(const curve_t *c, float t)
{
    const float x = clip(t, 0, 1) * (float)c->n;
    const int i = (int)x;
    const float f = x - (float)i;
    return c->v[i] + (c->v[i + 1] - c->v[i]) * f * f * (3 - 2 * f);
}

/* --- the reflections ----------------------------------------------------------
 * Lengths in sides of the picture, from its middle. */
typedef struct {
    float c, s;                  /* its direction                              */
    float at, bow;               /* its distance from the middle; hardly a curve */
    float wide, grow[2];         /* its width; what it gains along it, each flank: a cone more than a cylinder */
    float flank;                 /* which flank is the steep one, -1 or 1      */
    float from, reach, k;        /* where it is brightest, how far it goes, its strength */
    curve_t wander, width[2], slow, fast;
} streak_t;
#define STREAKS 3
#define FILM 320                 /* the reflections' map: that many points a side */
typedef struct {
    streak_t streak[STREAKS];
    int streaks, bump;
    float bx, by, bc, bs, b1, b2;           /* the bump: its middle, direction, half axes */
    float angle;                 /* the waves' direction                       */
    float veil[(FILM + 1) * (FILM + 1)];    /* the light sent back, 0..1       */
    float relief[(FILM + 1) * (FILM + 1)];  /* the flanks, lighter or darker, -1..1 */
} film_t;

static void film_draw(film_t *f, uint32_t *seed)
{
    const int large = rnd(seed) < 0.28f;                 /* a wide bend, one photo in four */
    const float r = rnd(seed);
    const int thin = r < 0.17f ? 0 : r < 0.80f ? 1 : 2;
    float at = between(seed, -0.36f, 0.36f);
    int i;
    f->angle = between(seed, 0, TURN / 2);
    f->bump = rnd(seed) < 0.05f;
    f->streaks = large + thin;
    for (i = 0; i < f->streaks; ++i) {
        streak_t *s = &f->streak[i];
        const int wide = large && i == 0;
        const float a = f->angle + 0.17f * rnd_normal(seed);        /* not quite side by side */
        s->c = cosf(a); s->s = sinf(a);
        s->at = at; s->bow = 0.03f * rnd_normal(seed);
        s->wide = wide ? between(seed, 0.06f, 0.11f) : between(seed, 0.014f, 0.040f);
        s->k = (wide ? 0.42f : 0.62f) * between(seed, 0.70f, 1.15f);
        s->grow[0] = 0.7f * rnd_normal(seed); s->grow[1] = 0.7f * rnd_normal(seed);
        s->flank = rnd(seed) < 0.5f ? -1.0f : 1.0f;
        s->from = (rnd(seed) < 0.5f ? -0.5f : 0.5f) + 0.1f * rnd_normal(seed);
        s->reach = between(seed, 0.22f, 0.50f);
        curve_make(&s->wander, 5, seed); curve_make(&s->width[0], 4, seed); curve_make(&s->width[1], 5, seed);
        curve_make(&s->slow, 7, seed); curve_make(&s->fast, 17, seed);
        at += (rnd(seed) < 0.5f ? -1.0f : 1.0f) * (s->wide + between(seed, 0.12f, 0.34f));
        if (at > 0.45f) at -= 0.9f;
        if (at < -0.45f) at += 0.9f;
    }
    if (f->bump) {
        const float a = f->angle + 0.5f * rnd_normal(seed);
        f->bc = cosf(a); f->bs = sinf(a);
        f->bx = between(seed, -0.3f, 0.3f); f->by = between(seed, -0.3f, 0.3f);
        f->b1 = between(seed, 0.026f, 0.050f); f->b2 = f->b1 * between(seed, 0.45f, 0.75f);
    }
}
/* The map's rows, once film_draw has drawn. */
static void film_map(void *p, int y0, int y1)
{
    film_t *f = p;
    int ix, iy, i;
    for (iy = y0; iy < y1; ++iy) for (ix = 0; ix <= FILM; ++ix) {
        const float x = (float)ix / FILM - 0.5f, y = (float)iy / FILM - 0.5f;
        const float edge = fminf(0.5f - fabsf(x), 0.5f - fabsf(y));
        float dark = 1, relief = 0;
        for (i = 0; i < f->streaks; ++i) {
            const streak_t *s = &f->streak[i];
            const float along = s->c * x + s->s * y, t = (along + 0.75f) / 1.5f, e = (along - s->from) / s->reach;
            const float across = -s->s * x + s->c * y - s->at;
            float d, q, w, light;
            if (fabsf(across) > 0.1f + 9 * s->wide || fabsf(e) > 2.7f) continue;   /* nothing left of it there */
            d = across - 0.006f * curve_at(&s->wander, t) - s->bow * along * along;
            light = expf(-e * e) * clip(0.85f + 0.38f * curve_at(&s->slow, t) + 0.15f * curve_at(&s->fast, t), 0.12f, 1.3f);
            q = d * s->flank / s->wide;
            relief += light * s->k * (expf(-(q - 1.1f) * (q - 1.1f) / 0.81f) - expf(-(q + 1.5f) * (q + 1.5f) / 0.81f));
            if (d * s->flank < 0) { w = 0.55f * s->wide * expf(0.28f * curve_at(&s->width[0], t) + s->grow[0] * along); light *= expf(-powf(fabsf(d) / w, 1.7f)); }
            else { w = 1.15f * s->wide * expf(0.28f * curve_at(&s->width[1], t) + s->grow[1] * along); light *= expf(-powf(fabsf(d) / w, 1.5f)); }
            dark *= 1 - clip(s->k * light, 0, 1);
        }
        if (f->bump) {
            const float u = (f->bc * (x - f->bx) + f->bs * (y - f->by)) / f->b1, v = (-f->bs * (x - f->bx) + f->bc * (y - f->by)) / f->b2;
            dark *= 1 - 0.6f * expf(-powf(u * u + v * v, 0.85f)) * (1 + 0.25f * clip(u, -1, 1));
            relief -= 0.5f * expf(-((u - 0.9f) * (u - 0.9f) + (v - 1.4f) * (v - 1.4f)) / 1.6f);
        }
        /* held flat by the card, at its edge */
        f->veil[iy * (FILM + 1) + ix] = (1 - dark) * (0.5f + 0.5f * smooth01(0, 0.025f, edge));
        f->relief[iy * (FILM + 1) + ix] = clip(relief, -1, 1);
    }
}
/* Both at u, v (0..1) of the picture. */
static void film_at(const film_t *f, float u, float v, float *veil, float *relief)
{
    const float x = u * FILM, y = v * FILM;
    const int ix = x < FILM - 1 ? (int)x : FILM - 1, iy = y < FILM - 1 ? (int)y : FILM - 1;
    const float a = x - (float)ix, b = y - (float)iy;
    const int i = iy * (FILM + 1) + ix, l = i + FILM + 1;
#define MEAN(m) (((m)[i] * (1 - a) + (m)[i + 1] * a) * (1 - b) + ((m)[l] * (1 - a) + (m)[l + 1] * a) * b)
    *veil = MEAN(f->veil); *relief = MEAN(f->relief);
#undef MEAN
}

/* --- the scratches ------------------------------------------------------------
 * Into a map of side x side (0..255), its zeros set by the caller; mm: a
 * millimetre in pixels; angle: the waves', for the light comes across them. */
static void scratches_draw(uint8_t *map, int side, float mm, float angle, uint32_t *seed)
{
    int left = 110 + (int)(80 * rnd(seed)), i, k, x, y;
    while (left > 0) {
        const float r = rnd(seed);
        const int family = r < 0.25f ? 1 : r < 0.45f ? 2 : r < 0.70f ? 5 : r < 0.90f ? 9 : 16;
        const float cx = between(seed, 0.03f, 0.97f) * (float)side, cy = between(seed, 0.03f, 0.97f) * (float)side;
        const float dir = between(seed, 0, TURN / 2), bend = 0.03f * rnd_normal(seed), apart = between(seed, 3, 11) * mm;
        for (i = 0; i < family && left > 0; ++i, --left) {
            const float len = fminf(expf(1.35f + 0.6f * rnd_normal(seed)), 22) * mm;
            const float turn = (bend + 0.008f * rnd_normal(seed)) / mm;                 /* radians a pixel */
            const float a0 = dir + 0.10f * rnd_normal(seed), lit = fabsf(cosf(a0 - angle));
            const float w = between(seed, 0.022f, 0.034f) * mm, soft = fmaxf(w, 0.5f);   /* never under half a pixel: fainter instead */
            const float k0 = powf(between(seed, 0.15f, 1), 1.6f) * (0.3f + 0.7f * lit * lit * lit) * w / soft;
            const int steps = (int)(2 * len) + 2, knot = 1 + (int)(0.56f * mm);          /* half a pixel each */
            float px = cx + apart * rnd_normal(seed), py = cy + apart * rnd_normal(seed), a = a0, was = 1, next = 1;
            for (k = 0; k < steps; ++k) {
                float v;
                if (k % knot == 0) { was = next; next += 0.12f * rnd_normal(seed); }    /* pressed more or less */
                v = 255 * k0 * powf(sinf(0.12f + 2.9f * (float)k / (float)steps), 0.6f)
                    * clip(was + (next - was) * (float)(k % knot) / (float)knot, 0.15f, 1.3f);
                for (y = (int)floorf(py) - 2; y <= (int)floorf(py) + 2; ++y) for (x = (int)floorf(px) - 2; x <= (int)floorf(px) + 2; ++x) {
                    const float dx = (float)x + 0.5f - px, dy = (float)y + 0.5f - py;
                    float q;
                    if (x < 0 || y < 0 || x >= side || y >= side) continue;
                    q = v * expf(-0.5f * (dx * dx + dy * dy) / (soft * soft));
                    if (q > 255) q = 255;
                    if (q > (float)map[(size_t)y * side + x]) map[(size_t)y * side + x] = (uint8_t)q;
                }
                a += 0.5f * turn; px += 0.5f * cosf(a); py += 0.5f * sinf(a);
            }
        }
    }
}

/* --- the fold -----------------------------------------------------------------
 * Lengths in widths of the card, from its top left corner. */
typedef struct {
    float x, y, c, s, len;       /* where it starts, on the card's edge; its direction; to its other end, on the next edge */
    float fade, flank;
    curve_t wander, shake, slow, fast, width;
} fold_t;
static void fold_draw(fold_t *f, uint32_t *seed)
{
    const float high = (float)CARD_H / CARD_W;
    const int right = rnd(seed) < 0.5f, low = rnd(seed) < 0.25f;
    /* one end along the top (or the bottom), the other down the side; from
     * the bottom it goes further up: the card is wider there */
    const float a = between(seed, 0.12f, 0.45f), b = low ? between(seed, 0.40f, 0.65f) : between(seed, 0.12f, 0.50f);
    float x0 = right ? 1 - a : a, y0 = low ? high : 0, x1 = right ? 1 : 0, y1 = low ? high - b : b;
    if (rnd(seed) < 0.5f) { const float x = x0, y = y0; x0 = x1; y0 = y1; x1 = x; y1 = y; }
    f->len = sqrtf((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0));
    f->x = x0; f->y = y0; f->c = (x1 - x0) / f->len; f->s = (y1 - y0) / f->len;
    f->fade = between(seed, 0.25f, 0.60f); f->flank = rnd(seed) < 0.5f ? -1.0f : 1.0f;
    curve_make(&f->wander, 6, seed); curve_make(&f->shake, 23, seed);
    curve_make(&f->slow, 9, seed); curve_make(&f->fast, 31, seed); curve_make(&f->width, 8, seed);
}
/* At x, y: a light line with its thin shadow, and the two planes it parts,
 * one a little lighter, one a little darker. c (0..255): the picture's
 * colour (photo 1) or the card's. */
static void fold_at(const fold_t *f, float x, float y, int photo, float k, float c[3])
{
    static const float white[3] = { 0.97f, 0.98f, 0.97f };
    const float along = (x - f->x) * f->c + (y - f->y) * f->s, t = along / f->len;
    const float across = -(x - f->x) * f->s + (y - f->y) * f->c;
    float d, light, w, line, shade, plane;
    int i;
    if (fabsf(across) > 0.15f || t < -0.2f || t > 1.2f) return;
    d = (across - 0.0022f * curve_at(&f->wander, t) - 0.0008f * curve_at(&f->shake, t)) * f->flank;
    light = k * clip(1.05f - f->fade * t, 0, 1) * clip(0.72f + 0.33f * curve_at(&f->slow, t) + 0.25f * curve_at(&f->fast, t), 0.06f, 1.25f);
    w = 0.0016f * expf(0.35f * curve_at(&f->width, t));
    line = d / (w * (d < 0 ? 0.55f : 1.7f)); line = light * expf(-line * line) * (photo ? 0.40f : 0.55f);
    shade = (d + 1.6f * w) / (1.3f * w); shade = light * expf(-shade * shade) * (photo ? 0.30f : 0.20f);
    plane = light * (d >= 0 ? expf(-d / 0.028f) : -expf(d / 0.020f)) * smooth01(0, 0.004f, fabsf(d)) * (photo ? 0.10f : 0.045f);
    for (i = 0; i < 3; ++i) {
        const float v = c[i] * (1 + plane) * (1 - shade);
        c[i] = v + line * fmaxf(255 * white[i] - v, 0);
    }
}

/* --- all of it ---------------------------------------------------------------- */
typedef struct {
    film_t *film; float waves;   /* NULL: none; their strength (1: the setting at 50, the filter at 100 %) */
    uint8_t *scratch; float scratches;
    int folded; float fold_k; fold_t fold;
} surface_t;
/* The picture's colour c (0..255) at px, py of its side, under its film. */
static void surface_at(const surface_t *s, int px, int py, int side, float c[3])
{
    static const float tint[3] = { 0.96f, 0.985f, 1.0f };           /* the light sent back: a window's */
    float veil = 0, relief = 0, mark, in;
    int k;
    if (s->film) {
        film_at(s->film, ((float)px + 0.5f) / (float)side, ((float)py + 0.5f) / (float)side, &veil, &relief);
        for (k = 0; k < 3; ++k) {
            const float v = fminf(c[k] * (1 + 0.055f * s->waves * relief), 255);
            c[k] = v + 0.231f * s->waves * veil * tint[k] * (255 - v);      /* the dark tones rise the most */
        }
    }
    if (!s->scratch || !(mark = (float)s->scratch[(size_t)py * side + px] / 255.0f)) return;
    in = smooth01(0.25f, 0.70f, veil) * fminf(0.55f * s->waves, 1);
    for (k = 0; k < 3; ++k)
        c[k] += s->scratches * mark * (0.496f * (1 - in) * (255 - c[k]) - 0.24f * in * c[k]);
}
#endif
