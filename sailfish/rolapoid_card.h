/* rolapoid_card.h -- the Rolapoid's card: its shape, and the dark edge
 * between it and the picture (patch 0707: out of rolapoid_photo.c). Shared by
 * the photo (rolapoid_photo.c) and the viewfinder (app/rawfish-ir-preview.cpp),
 * so that both draw the same; C and C++, all static. */
#ifndef ROLAPOID_CARD_H
#define ROLAPOID_CARD_H

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* The card's shape, in tenths of a millimetre: that of the square instant
 * films, a picture of 79 mm in a card of 88 x 107, 6.2 mm from its top. */
#define CARD_W 880
#define CARD_H 1070
#define CARD_PIC 790
#define CARD_TOP 62
#define CARD_SIDE ((CARD_W - CARD_PIC) / 2.0f)     /* 4.5 mm on each side */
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

/* --- the picture's edge ---------------------------------------------------------
 * The card is a sheet of plastic cut around the picture, and the scans show
 * how: the cut is not straight, nibbled here and there, its corners a little
 * round; the plastic swells up to it and turns down, a fine light rim; a dark
 * line of about a tenth of a millimetre lies between it and the picture, never
 * the same on two sides. The shipped cards bring their own outline (their .rim
 * file) and their own rim (in their paper); without them an outline is drawn
 * by chance. The rest is, for each photo:
 * - the light comes from one corner. The two sides towards it throw a soft
 *   shadow on the picture; the plastic is not flat, so the shadow's end is
 *   now and then a curve, not a line along the side;
 * - the two sides across catch the light on their swell: the plastic grows
 *   lighter towards the picture;
 * - the dark line, another width and strength on each side.
 * In pixels of the new photo. */
#define EDGE_KNOTS 790           /* one every tenth of a millimetre */

/* A shipped card's outline: how far its paper comes over the square, in
 * millimetres, along each side; its corners' radii (top left, top right,
 * bottom left, bottom right). */
typedef struct { float in[4][EDGE_KNOTS + 1], corner[4]; } rim_t;
/* card's .rim file (beside card-N.jpg, card-N.rim): 0, or -1 (none, or not
 * one). over: the card is turned over, left to right. */
static int rim_load(const char *card, int over, rim_t *r)
{
    static const char *const names[4] = { "left", "right", "top", "bottom" };
    char path[1400], word[16];
    const char *dot = strrchr(card, '.');
    int seen = 0, i, k, v, c;
    FILE *f;
    if (!dot || (size_t)(dot - card) + 5 > sizeof path) return -1;
    memcpy(path, card, (size_t)(dot - card)); memcpy(path + (dot - card), ".rim", 5);
    if (!(f = fopen(path, "r"))) return -1;
    while (fscanf(f, "%15s", word) == 1) {
        if (word[0] == '#') { while ((c = fgetc(f)) != EOF && c != '\n') { } continue; }
        if (!strcmp(word, "corners")) {
            for (k = 0; k < 4 && fscanf(f, "%d", &v) == 1 && v >= 0 && v <= 200; ++k) r->corner[over ? k ^ 1 : k] = (float)v / 100.0f;
            if (k == 4) seen |= 16;
            continue;
        }
        for (i = 0; i < 4 && strcmp(word, names[i]); ++i) { }
        if (i == 4) break;
        /* turned over: left and right change places, top and bottom run backwards */
        for (k = 0; k <= EDGE_KNOTS && fscanf(f, "%d", &v) == 1 && v >= 0 && v <= 200; ++k)
            r->in[over && i < 2 ? i ^ 1 : i][over && i >= 2 ? EDGE_KNOTS - k : k] = (float)v / 100.0f;
        if (k == EDGE_KNOTS + 1) seen |= 1 << i;
    }
    fclose(f);
    return seen == 31 ? 0 : -1;
}

typedef struct {
    float in[EDGE_KNOTS + 1];    /* how far the card comes over the picture, along the side */
    float dark[EDGE_KNOTS + 1];  /* the dark line's strength along it, 0..1    */
    float wide, soft;            /* the line's width, and how it ends          */
    float shadow, fade;          /* its own thin shadow's strength, and how far it goes */
    float cast, blur;            /* the card's shadow, on the two sides towards the light (0 on the others), and how soft its end is */
    float far[EDGE_KNOTS + 1];   /* how far it reaches, along the side: its curve */
    float swell[EDGE_KNOTS + 1]; /* what the plastic gains in light at the cut */
    float round;                 /* and over what width                        */
} side_t;
typedef struct {
    side_t s[4];                 /* left, right, top, bottom                   */
    float corner[4];             /* as rim_t's                                 */
    float reach;                 /* nothing is drawn on the picture beyond it  */
} edge_t;
/* A slow curve along a side, about 0: one or two waves, never the same. */
static float edge_bow(float t, const float *p) { return p[0] * sinf(6.2831853f * (p[1] * t + p[2])) + p[3] * sinf(6.2831853f * (p[4] * t + p[5])); }
/* strength: dark_edge, 0..100; mm: a millimetre in pixels; rim: the card's
 * own outline, or NULL. */
static void edge_make(edge_t *e, int strength, float mm, const rim_t *rim, uint32_t *seed)
{
    const float amount = (float)strength / 50.0f;
    const float photo = 0.55f + 0.45f * rnd(seed);       /* a photo's own share, over the sides' */
    /* the corner the light comes from: 0 or 1, left or right; 2 or 3, top or bottom */
    const int lx = rnd(seed) < 0.5f ? 0 : 1, ly = rnd(seed) < 0.5f ? 2 : 3;
    const float round = rnd(seed) < 0.5f ? 0 : (0.15f + 0.30f * rnd(seed)) * mm;
    int i, k;
    e->reach = 0;
    for (i = 0; i < 4; ++i) { e->corner[i] = rim ? rim->corner[i] * mm : round; e->reach = fmaxf(e->reach, e->corner[i]); }
    for (i = 0; i < 4; ++i) {
        side_t *s = &e->s[i];
        const int lit = i == lx || i == ly;              /* towards the light: in its own shadow */
        const float a = rnd(seed), lean = (rnd(seed) - 0.5f) * 0.10f;
        const float dark = fminf(amount * photo * (0.08f + 1.05f * a), 1.0f);
        const float far = (0.55f + 0.85f * rnd(seed)) * mm;
        /* the plastic's bend: on some sides hardly any, on others the shadow's end is a clear curve */
        const float bend = rnd(seed) < 0.55f ? 0.40f + 0.40f * rnd(seed) : 0.08f + 0.17f * rnd(seed);
        const float bow[6] = { bend, 0.35f + 0.75f * rnd(seed), rnd(seed), 0.35f * bend, 1.4f + 1.4f * rnd(seed), rnd(seed) };
        const float sw[6] = { 0.22f, 0.4f + 0.8f * rnd(seed), rnd(seed), 0.10f, 1.6f + 1.6f * rnd(seed), rnd(seed) };
        const float swell = fminf(amount, 1.4f) * (lit ? 0.010f + 0.012f * rnd(seed) : 0.075f + 0.035f * rnd(seed));
        float slow = rnd_normal(seed), nick = 0, most = 0;
        s->wide = (0.03f + 0.11f * rnd(seed)) * mm * (0.6f + 0.4f * amount);
        s->soft = (0.03f + 0.04f * rnd(seed)) * mm;
        s->shadow = fminf(0.30f * amount * rnd(seed), 0.6f);
        s->fade = (0.10f + 0.25f * rnd(seed)) * mm;
        s->cast = lit ? fminf((0.24f + 0.22f * rnd(seed)) * amount, 0.7f) : 0;
        s->blur = 0.22f * far + 0.06f * mm;
        s->round = (lit ? 0.7f + 0.4f * rnd(seed) : 1.5f + 1.2f * rnd(seed)) * mm;
        for (k = 0; k <= EDGE_KNOTS; ++k) {
            const float t = (float)k / EDGE_KNOTS;
            slow = 0.99f * slow + 0.141f * rnd_normal(seed);
            s->dark[k] = fmaxf(0, fminf(dark * (1 + 0.22f * slow), 0.95f));
            s->far[k] = far * fmaxf(0.12f, 1 + edge_bow(t, bow) + 0.05f * slow);
            s->swell[k] = swell * (1 + edge_bow(t, sw) + 0.08f * slow);
            most = fmaxf(most, s->far[k]);
            if (rim) { s->in[k] = rim->in[i][k] * mm; continue; }
            /* no outline of its own: nearly straight, a nick now and then */
            nick = rnd(seed) < 0.004f ? (rnd(seed) - 0.3f) * 0.12f : 0.8f * nick;
            s->in[k] = fmaxf(0, 0.06f + lean * (t - 0.5f) + 0.008f * slow + nick) * mm;
        }
        e->reach = fmaxf(e->reach, 0.6f * mm + s->wide + s->soft + 5 * s->fade);
        if (s->cast > 0) e->reach = fmaxf(e->reach, 0.6f * mm + fmaxf(most + 6 * s->blur, 3 * far));
    }
}
static float along(const float *v, float t)              /* t 0..1 along the side */
{
    const float x = t * EDGE_KNOTS;
    const int i = x < 0 ? 0 : x >= EDGE_KNOTS ? EDGE_KNOTS - 1 : (int)x;
    const float a = x - (float)i;
    return v[i] + (v[i + 1] - v[i]) * (a < 0 ? 0 : a > 1 ? 1 : a);
}
/* The light a side's shadow leaves at d from the cut: dense against it, then
 * even up to its end, which is soft. */
static float edge_cast(const side_t *s, float t, float d)
{
    const float far = along(s->far, t), x = d < 0 ? 0 : d;
    if (s->cast <= 0) return 1;
    return 1 - s->cast * (0.40f * expf(-x / (0.35f * far)) + 0.60f / (1 + expf((x - far) / s->blur)));
}
/* At px, py of a picture `side` wide, or beside it (the card): the share of
 * the picture there (0: the card), what the line and the shadows leave of
 * its light, and what the card gains by its swell. */
static float edge_at(const edge_t *e, int px, int py, int side, float *light, float *gain)
{
    const int right = px >= side / 2, low = py >= side / 2;
    const side_t *v = &e->s[right], *h = &e->s[2 + low];
    const float x = (float)px + 0.5f, y = (float)py + 0.5f, s = (float)side, r = e->corner[2 * low + right];
    float dx = right ? s - x : x, dy = low ? s - y : y;
    const float tv = y / s, th = x / s;
    float d, q, w;                                       /* w: the upright side's part, near a corner */
    *light = 1; *gain = 1;
    if (dx > e->reach && dy > e->reach) return 1;
    dx -= along(v->in, tv); dy -= along(h->in, th);
    if (dx < r && dy < r) {                              /* a corner, round, or the card beyond it */
        const float a = r - dx, b = r - dy, n = a * a + b * b;
        d = r - sqrtf(n); w = n > 0 ? a * a / n : 0.5f;
    } else { d = fminf(dx, dy); w = dx < dy ? 1.0f : 0.0f; }
#define MIX(a, b) (w * (a) + (1 - w) * (b))
    if (d < 0.5f) {                                      /* the card, or a pixel across the cut */
        const float o = d < 0 ? -d : 0;
        *gain = 1 + MIX(along(v->swell, tv), along(h->swell, th)) * expf(-o / MIX(v->round, h->round));
        if (d <= -0.5f) return 0;
    }
    q = 1 - (d - MIX(v->wide, h->wide)) / MIX(v->soft, h->soft);
    *light = 1 - MIX(along(v->dark, tv), along(h->dark, th)) * (q < 0 ? 0 : q > 1 ? 1 : q);
    *light *= 1 - MIX(v->shadow, h->shadow) * expf(-fmaxf(d, 0) / MIX(v->fade, h->fade));
#undef MIX
    /* each of the two sides throws its shadow down the whole of it: they add
     * up in their corner */
    *light *= edge_cast(v, tv, dx) * edge_cast(h, th, dy);
    return d >= 0.5f ? 1 : d + 0.5f;
}

#endif
