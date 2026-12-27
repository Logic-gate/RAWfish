/* rolapoid_surface.h -- the surface of the Rolapoid's photo: a clear film that
 * shines, has buckled a little and has been handled (patch 0715). In the photo
 * only: included by rolapoid_photo.c alone, apart from it for its length.
 *
 *  - Reflections. A film bends one way at a time: each wave is a piece of
 *    cylinder, so its reflection is a straight streak, never a turning one.
 *    Its width is the bend's radius, and its two flanks differ. It starts at
 *    a side of the picture and dies out in it, uneven along its length. Now
 *    and then, a small bump: an oval spot.
 *  - Scratches, of five kinds seen on real prints, a few of them on each
 *    photo, now and then none (patch 0749): scratches_draw. Brighter when they
 *    lie across the light. Light lines, but dark ones where the film already
 *    reflects.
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
 * millimetre in pixels. The marks do not add up: where two cross, the stronger
 * one is seen. */
typedef struct { uint8_t *map; int side; float mm, light; uint32_t *seed; } scratches_t;    /* light: across which direction it comes */

/* A dot, its edge soft: px, py and soft in pixels, k its strength 0..1. */
static void scratch_dot(const scratches_t *t, float px, float py, float k, float soft)
{
    const int r = (int)(2.2f * soft) + 1;
    int x, y;
    for (y = (int)floorf(py) - r; y <= (int)floorf(py) + r; ++y) for (x = (int)floorf(px) - r; x <= (int)floorf(px) + r; ++x) {
        const float dx = (float)x + 0.5f - px, dy = (float)y + 0.5f - py;
        uint8_t *at;
        float q;
        if (x < 0 || y < 0 || x >= t->side || y >= t->side) continue;
        q = clip(255 * k * expf(-0.5f * (dx * dx + dy * dy) / (soft * soft)), 0, 255);
        at = &t->map[(size_t)y * t->side + x];
        if (q > (float)*at) *at = (uint8_t)q;
    }
}
/* A line from x, y (pixels) towards a, dots half a pixel apart, pressed more
 * or less along it. len and w (its width) in mm; turn: its curve, radians a
 * mm; k: its strength; lifted: the share of its length left out, a mm at a
 * time; taper: how much its ends thin out (0: blunt). */
static void scratch_line(const scratches_t *t, float x, float y, float a, float len, float turn, float w, float k, float lifted, float taper)
{
    const float soft = fmaxf(w * t->mm, 0.5f);           /* never under half a pixel: fainter instead */
    const int steps = (int)(2 * len * t->mm) + 2, knot = 1 + (int)(0.5f * t->mm), piece = 1 + (int)(1.1f * t->mm);
    float was = 1, next = 1, on = 1;
    int i;
    k *= w * t->mm / soft;
    for (i = 0; i < steps; ++i) {
        float press;
        if (i % knot == 0) { was = next; next = clip(next + 0.16f * rnd_normal(t->seed), 0.2f, 1.35f); }
        if (i % piece == 0) on = rnd(t->seed) < lifted ? 0.06f : 1;
        press = on * (was + (next - was) * (float)(i % knot) / (float)knot);
        if (taper > 0) press *= powf(sinf(0.08f + 2.98f * (float)i / (float)steps), taper);
        scratch_dot(t, x, y, k * press, soft);
        a += 0.5f * turn / t->mm; x += 0.5f * cosf(a); y += 0.5f * sinf(a);
    }
}
/* How bright a line at a is, from least to 1: the most across the light. */
static float scratch_lit(const scratches_t *t, float a, float least) { const float c = fabsf(cosf(a - t->light)); return least + (1 - least) * c * c * c; }
/* A place in the picture, `in` of its side away from its edges (under 0: beyond). */
static float scratch_place(const scratches_t *t, float in) { return between(t->seed, in, 1 - in) * (float)t->side; }

/* Fine, short, slightly curved lines, often several nearly side by side. */
static void scratches_short(const scratches_t *t)
{
    uint32_t *seed = t->seed;
    int left = 33 + (int)(24 * rnd(seed));
    while (left > 0) {
        const float r = rnd(seed);
        int family = r < 0.25f ? 1 : r < 0.45f ? 2 : r < 0.70f ? 5 : r < 0.90f ? 9 : 16;
        const float x = scratch_place(t, 0.03f), y = scratch_place(t, 0.03f);
        const float dir = between(seed, 0, TURN / 2), bend = 0.03f * rnd_normal(seed), apart = between(seed, 3, 11) * t->mm;
        for (; family > 0 && left > 0; --family, --left) {
            const float px = x + apart * rnd_normal(seed), py = y + apart * rnd_normal(seed), a = dir + 0.10f * rnd_normal(seed);
            const float len = fminf(expf(1.35f + 0.6f * rnd_normal(seed)), 22), turn = bend + 0.008f * rnd_normal(seed);
            const float w = between(seed, 0.022f, 0.034f), k = powf(between(seed, 0.15f, 1), 1.6f) * scratch_lit(t, a, 0.3f);
            scratch_line(t, px, py, a, len, turn, w, k, 0, 0.6f);
        }
    }
}
/* Wiped: one to five passes of a cloth or a sleeve, long arcs side by side. */
static void scratches_wiped(const scratches_t *t)
{
    uint32_t *seed = t->seed;
    int pass = 1 + (int)(5 * rnd(seed)), i;
    for (; pass > 0; --pass) {
        const float x = scratch_place(t, 0.05f), y = scratch_place(t, 0.05f), a = t->light + 0.35f * rnd_normal(seed);
        const float turn = between(seed, -0.035f, 0.035f), wide = between(seed, 4, 11) * t->mm;
        for (i = 6 + (int)(16 * rnd(seed)); i > 0; --i) {
            const float across = wide * (rnd(seed) - 0.5f), along = 3 * rnd_normal(seed) * t->mm, a1 = a + 0.035f * rnd_normal(seed);
            const float len = between(seed, 6, 24), turn1 = turn + 0.004f * rnd_normal(seed), w = between(seed, 0.010f, 0.022f);
            const float k = between(seed, 0.15f, 0.75f) * scratch_lit(t, a1, 0.3f);
            scratch_line(t, x - across * sinf(a) + along * cosf(a), y + across * cosf(a) + along * sinf(a), a1, len, turn1, w, k, 0.12f, 0.5f);
        }
    }
}
/* A thumb or a nail: one or two fans of lines, opening from one side. */
static void scratches_fan(const scratches_t *t)
{
    uint32_t *seed = t->seed;
    int fan = 1 + (int)(2 * rnd(seed)), i;
    for (; fan > 0; --fan) {
        const float x = scratch_place(t, 0.1f), y = scratch_place(t, 0.1f), a = between(seed, 0, TURN);
        const float turn = between(seed, -0.05f, 0.05f), open = between(seed, 0.18f, 0.5f);
        for (i = 9 + (int)(12 * rnd(seed)); i > 0; --i) {
            const float a1 = a + open * (rnd(seed) - 0.5f), px = x + 2.2f * rnd_normal(seed) * t->mm, py = y + 2.2f * rnd_normal(seed) * t->mm;
            const float len = between(seed, 5, 20), turn1 = turn + 0.006f * rnd_normal(seed), w = between(seed, 0.010f, 0.018f);
            const float k = between(seed, 0.2f, 0.6f) * scratch_lit(t, a1, 0.4f);
            scratch_line(t, px, py, a1, len, turn1, w, k, 0.15f, 0.6f);
        }
    }
}
/* Nicks: one or two, short and blunt. */
static void scratches_nicks(const scratches_t *t)
{
    uint32_t *seed = t->seed;
    int n = 1 + (int)(2 * rnd(seed));
    for (; n > 0; --n) {
        const float x = scratch_place(t, 0.02f), y = scratch_place(t, 0.02f), a = t->light + 0.55f * rnd_normal(seed);
        const float len = between(seed, 0.5f, 2.4f), turn = 0.05f * rnd_normal(seed), w = between(seed, 0.03f, 0.065f);
        scratch_line(t, x, y, a, len, turn, w, between(seed, 0.45f, 0.95f) * scratch_lit(t, a, 0.5f), 0, 0.25f);
    }
}
/* Pits: one or two, most with a short tail, as a comet. */
static void scratches_pits(const scratches_t *t)
{
    uint32_t *seed = t->seed;
    int n = 1 + (int)(2 * rnd(seed)), i;
    for (; n > 0; --n) {
        const float x = scratch_place(t, 0.05f), y = scratch_place(t, 0.05f), a = between(seed, 0, TURN);
        const float k = between(seed, 0.6f, 0.95f), soft = fmaxf(between(seed, 0.035f, 0.065f) * t->mm, 0.5f);
        scratch_dot(t, x, y, k, soft);
        for (i = rnd(seed) < 0.6f ? 2 : 0; i > 0; --i) {
            const float a1 = a + 0.05f * rnd_normal(seed);
            scratch_line(t, x, y, a1, between(seed, 1, 3), 0, 0.018f, 0.6f, 0, 0.6f);
        }
    }
}
/* Hairlines: very fine, long, nearly straight, any way. */
static void scratches_hairlines(const scratches_t *t)
{
    uint32_t *seed = t->seed;
    int n;
    for (n = 13; n > 0; --n) {
        const float x = scratch_place(t, -0.1f), y = scratch_place(t, -0.1f), a = between(seed, 0, TURN);
        const float len = between(seed, 18, 55), turn = 0.004f * rnd_normal(seed), w = between(seed, 0.011f, 0.019f);
        scratch_line(t, x, y, a, len, turn, w, between(seed, 0.45f, 1) * scratch_lit(t, a, 0.5f), 0.05f, 0.5f);
    }
}
/* A photo's own: which kinds it has. angle: the waves', for the light comes
 * across them. */
static void scratches_draw(uint8_t *map, int side, float mm, float angle, uint32_t *seed)
{
    const scratches_t t = { map, side, mm, angle, seed };
    const float many = rnd(seed), alone = rnd(seed);
    const int some = rnd(seed) < 0.75f, hairs = rnd(seed) < 0.25f;
    if (some) scratches_short(&t);                       /* three photos in four */
    if (many < 0.25f) scratches_wiped(&t);               /* one in four, */
    else if (many < 0.50f) scratches_fan(&t);            /* and one in four: never both */
    if (alone < 0.19f) scratches_nicks(&t);              /* one in five, */
    else if (alone < 0.38f) scratches_pits(&t);          /* and one in five: never both */
    if (hairs) scratches_hairlines(&t);                  /* one in four */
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
