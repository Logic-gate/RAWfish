/* rolapoid_card.h -- the Rolapoid's card: its shape, and the dark edge
 * between it and the picture (patch 0707: out of rolapoid_photo.c). Shared by
 * the photo (rolapoid_photo.c) and the viewfinder (app/rawfish-ir-preview.cpp),
 * so that both draw the same; C and C++, all static. */
#ifndef ROLAPOID_CARD_H
#define ROLAPOID_CARD_H

#include <math.h>
#include <stdint.h>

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
 * Between the picture and the card, the scans show a dark line of about a
 * tenth of a millimetre, never the same: another width and another strength on
 * each side, now and then hardly there, a nick here and there; the card's thin
 * shadow beside it; corners square on some, rounded on others. Over that
 * (patch 0711), a wider and softer shadow along two sides that meet, as the
 * card throws it on a picture set in it, the light coming from one corner:
 * which one, how strong, how wide, again by chance. All of it is
 * drawn by chance for each photo. In pixels of the new photo. */
#define EDGE_KNOTS 160
typedef struct {
    float in[EDGE_KNOTS + 1];    /* how far the card comes over the picture, along the side */
    float dark[EDGE_KNOTS + 1];  /* the line's strength along it, 0..1         */
    float wide, soft;            /* the line's width, and how it ends          */
    float shadow, fade;          /* the shadow's strength, and how far it goes */
    float cast, far;             /* the card's own, on the two sides towards the light: 0 on the others */
    float wave[EDGE_KNOTS + 1];  /* and how it varies along the side, about 1  */
} side_t;
typedef struct { side_t s[4]; float radius, reach; } edge_t;    /* left, right, top, bottom; nothing is drawn beyond reach */
static void edge_make(edge_t *e, int strength, float mm, uint32_t *seed)
{
    const float amount = (float)strength / 50.0f;
    const float photo = 0.55f + 0.45f * rnd(seed);       /* a photo's own share, over the sides' */
    /* the corner the light comes from: 0 or 1, left or right; 2 or 3, top or bottom */
    const int lx = rnd(seed) < 0.5f ? 0 : 1, ly = rnd(seed) < 0.5f ? 2 : 3;
    int i, k;
    e->radius = rnd(seed) < 0.5f ? 0 : (0.15f + 0.45f * rnd(seed)) * mm;
    e->reach = e->radius;
    for (i = 0; i < 4; ++i) {
        side_t *s = &e->s[i];
        const float a = rnd(seed), b = rnd(seed), lean = (rnd(seed) - 0.5f) * 0.10f * mm;
        const float dark = fminf(amount * photo * (0.08f + 1.05f * a), 1.0f);
        const float rag = (0.003f + 0.010f * b * b) * mm;
        const float c = rnd(seed), f = rnd(seed);
        float slow = rnd_normal(seed), nick = 0, wave = rnd_normal(seed), far;
        s->wide = (0.03f + 0.11f * rnd(seed)) * mm * (0.6f + 0.4f * amount);
        s->soft = (0.03f + 0.04f * rnd(seed)) * mm;
        s->shadow = fminf(0.30f * amount * rnd(seed), 0.6f);
        s->fade = (0.10f + 0.25f * rnd(seed)) * mm;
        s->cast = i == lx || i == ly ? fminf((0.20f + 0.25f * c) * amount, 0.7f) : 0;
        s->far = (0.45f + 0.75f * f) * mm;
        for (k = 0; k <= EDGE_KNOTS; ++k) {
            float v;
            wave = 0.97f * wave + 0.243f * rnd_normal(seed);
            s->wave[k] = fmaxf(0.4f, fminf(1 + 0.22f * wave, 1.6f));
            slow = 0.95f * slow + 0.31f * rnd_normal(seed);
            /* a nick now and then, where the card was cut less clean */
            nick = rnd(seed) < 0.02f ? (rnd(seed) - 0.3f) * 0.10f * mm : 0.35f * nick;
            v = 0.03f * mm + lean * ((float)k / EDGE_KNOTS - 0.5f) + 0.006f * mm * slow + rag * rnd_normal(seed) + nick;
            s->in[k] = v < 0 ? 0 : v;
            s->dark[k] = fmaxf(0, fminf(dark * (1 + 0.22f * slow), 0.95f));
        }
        far = 0.3f * mm + s->wide + s->soft + 5 * s->fade;
        if (s->cast > 0 && 0.3f * mm + 6 * s->far > far) far = 0.3f * mm + 6 * s->far;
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
    /* the card's shadow: each of its two sides throws its own, down the whole
     * of it, so that they add up in their corner */
    if (v->cast > 0) *light *= 1 - fminf(v->cast * along(v->wave, tv), 0.85f) * expf(-fmaxf(dx, 0) / v->far);
    if (h->cast > 0) *light *= 1 - fminf(h->cast * along(h->wave, th), 0.85f) * expf(-fmaxf(dy, 0) / h->far);
    return d >= 0.5f ? 1 : d + 0.5f;
}

#endif
