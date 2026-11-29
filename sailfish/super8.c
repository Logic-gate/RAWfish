/* super8.c -- see super8.h. */
#include "super8.h"

#include <math.h>
#include <string.h>

/* --- chance ---------------------------------------------------------------- */
static uint32_t next(super8_state_t *st)
{
    uint32_t x = st->rng ? st->rng : 0x9e3779b9u;   /* xorshift32: never 0 */
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return st->rng = x;
}
static float rnd(super8_state_t *st) { return (float)(next(st) >> 8) / 16777216.0f; }   /* 0..1 */
static float centred(super8_state_t *st) { return rnd(st) + rnd(st) + rnd(st) - 1.5f; } /* about -1.5..1.5, peaked at 0 */
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

void super8_init(super8_state_t *st, uint32_t seed, float aspect)
{
    memset(st, 0, sizeof *st);
    st->rng = seed ? seed : 1u;
    st->aspect = aspect > 0.0f ? aspect : 4.0f / 3.0f;
    st->f.flicker = 1.0f;
    next(st); next(st);
}

void super8_step(super8_state_t *st)
{
    super8_frame_t *f = &st->f;
    const float a = st->aspect;
    const int q = st->quarter & 3;
    /* up as seen, in X, Y (Y down): the picture shown turned q quarters
     * clockwise -- at 90 its left edge is at the top */
    const float upx = q == 1 ? -1.0f : q == 3 ? 1.0f : 0.0f, upy = q == 0 ? -1.0f : q == 2 ? 1.0f : 0.0f;
    int i;
    f->quarter = q;
    /* the flicker: a slow wander and a quick tremble */
    st->flicker_slow = 0.9f * st->flicker_slow + 0.1f * centred(st) * 0.06f;
    f->flicker = clampf(1.0f + st->flicker_slow + 0.03f * centred(st), 0.88f, 1.12f);
    /* the scratches: a scratch runs along the film, so in a frame it is
     * never partial -- the whole height as seen -- but when its start or
     * its end passes: the film running upwards as seen, its start comes in
     * from the bottom and climbs to the top (y0 from 1 to 0: entering),
     * the whole height then shows a few frames, drifting, and its end
     * climbs out at the top in turn (y1 from 1 to 0: leaving), both at
     * about a tenth of the height a frame (patches 0591, 0593). Its
     * strength stays. scratch_life: full frames left, then -1 while
     * leaving. */
    for (i = 0; i < SUPER8_SCRATCHES; ++i) {
        super8_scratch_t *s = &f->scratch[i];
        if (st->scratch_life[i] > 0 || st->scratch_life[i] < 0) {
            const float sp = 0.08f + 0.06f * rnd(st);
            s->x += st->scratch_drift[i];
            if (st->scratch_life[i] < 0) {           /* leaving: its end climbs out */
                s->y0 = 0.0f; s->y1 -= sp;
                if (s->y1 <= 0.0f) { s->strength = 0.0f; st->scratch_life[i] = 0; }
            } else if (s->y0 > 0.0f) {               /* entering: its start climbs in */
                s->y0 -= sp;
                if (s->y0 < 0.0f) s->y0 = 0.0f;
            } else if (--st->scratch_life[i] == 0) st->scratch_life[i] = -1;
        } else if (rnd(st) < 0.012f) {             /* fewer since they come in and leave (patch 0593) */
            st->scratch_life[i] = 2 + (int)(rnd(st) * 10.0f);
            st->scratch_drift[i] = (rnd(st) - 0.5f) * 0.002f;
            s->x = rnd(st) * a;
            s->w = 0.0012f + rnd(st) * 0.002f;
            s->strength = (rnd(st) < 0.1f ? 1.0f : -1.0f)   /* one in ten light, the others dark */ * (0.3f + 0.5f * rnd(st));
            if (s->strength > 0.0f) {               /* a beige, pale to sandy */
                s->r = 0.88f + 0.10f * rnd(st);
                s->g = s->r - 0.04f - 0.07f * rnd(st);
                s->b = s->g - 0.07f - 0.10f * rnd(st);
            } else {                                /* a brown, dark to reddish */
                s->r = 0.16f + 0.16f * rnd(st);
                s->g = s->r * (0.50f + 0.18f * rnd(st));
                s->b = s->g * (0.40f + 0.25f * rnd(st));
            }
            s->y0 = 1.0f - (0.08f + 0.06f * rnd(st));   /* its start just in, at the bottom */
            s->y1 = 1.0f;
        }
    }
    /* the dust: specks for one frame, now and then */
    for (i = 0; i < SUPER8_DUST; ++i) {
        super8_dust_t *d = &f->dust[i];
        if (rnd(st) < 0.06f) { d->x = rnd(st) * a; d->y = rnd(st); d->r = 0.003f + rnd(st) * 0.008f; }
        else d->r = 0.0f;
    }
    /* the hair: caught in the gate for one to three seconds. It comes in
     * from an edge (its root at the edge, away from the corners, reaching
     * towards the picture's centre, within +-20 degrees), quivers there
     * (its angle swings fast and unevenly, its root shakes, its few waves
     * change), and in its last 12 frames is carried off upwards as seen,
     * as the film runs, out of the picture (patches 0587, 0588, 0590,
     * 0591). */
    if (st->hair_life > 0) {
        if (--st->hair_life == 0) f->hlen = 0.0f;
        else {
            const float out = st->hair_life < 12 ? (12 - st->hair_life) / 12.0f : 0.0f;  /* 0..1 going out */
            const float ca = cosf(st->hair_angle), sa = sinf(st->hair_angle);
            const float lift = out * out * st->hair_clear;        /* up as seen, faster and faster */
            const float jt = (rnd(st) - 0.5f) * 0.007f;            /* the root shakes along the edge */
            st->hair_vib += 1.2f + 1.4f * rnd(st);                  /* the quiver: fast, uneven */
            f->hangle = st->hair_angle + 0.10f * sinf(st->hair_vib) + 0.03f * centred(st);
            /* the waves change irregularly: each its own uneven pace, the
             * second's share and the bend wander */
            f->hamp = st->hair_amp * (0.6f + 0.8f * rnd(st));
            f->hphase += 0.3f + 0.9f * rnd(st);
            f->hphase2 -= 0.2f + 1.1f * rnd(st);
            f->hmix = clampf(f->hmix + 0.08f * centred(st), 0.2f, 0.7f);
            f->hbend = st->hair_bend + 0.083f * centred(st);
            f->hx = st->hair_rx - sa * jt + upx * lift;
            f->hy = st->hair_ry + ca * jt + upy * lift;
        }
    } else if (rnd(st) < 0.003f) {
        const int edge = (int)(rnd(st) * 4.0f);                    /* left, right, top, bottom */
        const float along = 0.15f + 0.7f * rnd(st), tilt = (rnd(st) - 0.5f) * 0.7f;   /* +-20 degrees */
        st->hair_life = 30 + (int)(rnd(st) * 60.0f);
        switch (edge) {
        case 0:  st->hair_rx = 0.0f; st->hair_ry = along;     st->hair_angle = 0.0f; break;
        case 1:  st->hair_rx = a;    st->hair_ry = along;     st->hair_angle = 3.14159265f; break;
        case 2:  st->hair_rx = along * a; st->hair_ry = 0.0f; st->hair_angle = 1.5707963f; break;
        default: st->hair_rx = along * a; st->hair_ry = 1.0f; st->hair_angle = -1.5707963f; break;
        }
        /* towards the centre */
        st->hair_angle = atan2f(0.5f - st->hair_ry, 0.5f * a - st->hair_rx) + tilt;
        st->hair_vib = rnd(st) * 6.2831853f;
        st->hair_amp = 0.0033f + rnd(st) * 0.01f;          /* a third back towards patch 0588's */
        f->hx = st->hair_rx; f->hy = st->hair_ry; f->hangle = st->hair_angle;
        f->hlen = 0.125f + rnd(st) * 0.15f;                 /* half patch 0590's (patch 0593) */
        f->hamp = st->hair_amp;
        f->hfreq = 8.0f + rnd(st) * 17.0f;
        f->hphase = rnd(st) * 6.2831853f;
        f->hwidth = 0.0015f + rnd(st) * 0.0015f;
        f->hfreq2 = f->hfreq * (1.7f + rnd(st) * 1.4f);           /* not a multiple: no pattern */
        f->hphase2 = rnd(st) * 6.2831853f;
        f->hmix = 0.25f + rnd(st) * 0.4f;
        st->hair_bend = (rnd(st) - 0.5f) * 0.73f;
        f->hbend = st->hair_bend;
        {   /* how far up as seen it goes to leave: the lower of its root and
             * tip as seen (their distance from the top as seen), and a margin */
            const float tx = st->hair_rx + f->hlen * cosf(st->hair_angle), ty = st->hair_ry + f->hlen * sinf(st->hair_angle);
            const float c0 = q == 2 ? 1.0f : q == 3 ? a : 0.0f;
            const float dr = c0 - (st->hair_rx * upx + st->hair_ry * upy), dt = c0 - (tx * upx + ty * upy);
            st->hair_clear = (dr > dt ? dr : dt) + 0.12f;
        }
    }
    /* the gate wanders slightly, smoothly (as the weave), the weave, and
     * the coarse grain's pattern */
    f->gx = 0.8f * f->gx + (rnd(st) - 0.5f) * 0.003f;
    f->gy = 0.8f * f->gy + (rnd(st) - 0.5f) * 0.003f;
    f->gnx += (rnd(st) - 0.5f) * 0.006f;                         /* the unevenness crawls */
    f->gny += (rnd(st) - 0.5f) * 0.006f;
    if (f->gnx > 100.0f || f->gnx < -100.0f) f->gnx = 0.0f;     /* kept small: float precision */
    if (f->gny > 100.0f || f->gny < -100.0f) f->gny = 0.0f;
    f->weave = 0.6f * f->weave + (rnd(st) - 0.5f) * 0.004f;
    f->seed = next(st);
}

void super8_moment(uint32_t seed, float aspect, int quarter, super8_frame_t *out)
{
    super8_state_t st;
    int n, i;
    super8_init(&st, seed, aspect);
    st.quarter = quarter;
    n = 30 + (int)(next(&st) % 871u);
    for (i = 0; i < n; ++i) super8_step(&st);
    *out = st.f;
}

void super8_replay(uint32_t seed, float aspect, uint32_t steps, int quarter, super8_frame_t *out)
{
    super8_state_t st;
    uint32_t i;
    super8_init(&st, seed, aspect);
    st.quarter = quarter;
    for (i = 0; i < steps; ++i) super8_step(&st);
    *out = st.f;
}

/* --- one pixel --------------------------------------------------------------- */
static float smoothstepf(float e0, float e1, float x)
{
    float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
/* value noise in -1..1 on a grid of `cells` across the height (X, Y units) */
static float node(int x, int y, uint32_t seed)
{
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return (float)(h & 0xffffffu) / 8388607.5f - 1.0f;
}
static float noise(float X, float Y, float cells, uint32_t seed)
{
    float gx = X * cells, gy = Y * cells;
    int ix = (int)floorf(gx), iy = (int)floorf(gy);
    float wx = gx - ix, wy = gy - iy;
    float a = node(ix, iy, seed), b = node(ix + 1, iy, seed), c = node(ix, iy + 1, seed), d = node(ix + 1, iy + 1, seed);
    float top = a + wx * (b - a), bot = c + wx * (d - c);
    return top + wy * (bot - top);
}

void super8_colour(const super8_frame_t *f, float s, const float in[3], float u, float v, float aspect, float out[3])
{
    const float X = u * aspect, Y = v;
    float c[3] = { clampf(in[0], 0, 1), clampf(in[1], 0, 1), clampf(in[2], 0, 1) }, l, m;
    int k, i;
    if (s > 1.0f) s = 1.0f;
    if (s <= 0.0f) { s = 0.0f; goto gate; }    /* the film on at 0 %: only its gate */
    /* the film's colour: a fifth less saturated, the blacks lifted, warm */
    {
        float t[3];
        l = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
        for (k = 0; k < 3; ++k) t[k] = 0.06f + 0.92f * (c[k] + 0.2f * (l - c[k]));
        t[0] = t[0] * 1.04f + 0.01f;
        t[2] = t[2] * 0.86f + 0.02f;
        for (k = 0; k < 3; ++k) c[k] += s * (t[k] - c[k]);
    }
    /* the flicker */
    for (k = 0; k < 3; ++k) c[k] *= 1.0f + s * (f->flicker - 1.0f);
    /* the coarse grain (500 cells down the picture) */
    l = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2]; m = 2.0f * l - 1.0f;
    {
        float g = 0.08f * s * (1.0f - 0.6f * m * m) * noise(X, Y, 500.0f, f->seed);
        for (k = 0; k < 3; ++k) c[k] += g;
    }
    /* the scratches: light or dark lines, vertical as the picture is seen:
     * shown at 0 or 180 degrees, across X and along v; at 90 or 270 (the
     * phone turned a quarter), across Y and along u, their place x
     * (0..aspect) scaled to 0..1; their extent counted from the top as
     * seen (at 180 and 270 the frame's coordinate runs the other way) */
    for (i = 0; i < SUPER8_SCRATCHES; ++i) {
        const super8_scratch_t *sc = &f->scratch[i];
        const int odd = f->quarter & 1, flip = (f->quarter & 3) >= 2;
        const float across = odd ? Y : X, pos = odd ? sc->x / aspect : sc->x;
        const float along = flip ? 1.0f - (odd ? u : v) : (odd ? u : v);
        float a;
        if (sc->strength == 0.0f || along < sc->y0 || along > sc->y1) continue;
        a = (1.0f - smoothstepf(0.0f, sc->w, fabsf(across - pos))) * fabsf(sc->strength) * s;
        if (a <= 0.0f) continue;
        c[0] += a * (sc->r - c[0]); c[1] += a * (sc->g - c[1]); c[2] += a * (sc->b - c[2]);
    }
    /* the dust */
    for (i = 0; i < SUPER8_DUST; ++i) {
        const super8_dust_t *d = &f->dust[i];
        float dx, dy, a;
        if (d->r <= 0.0f) continue;
        dx = X - d->x; dy = Y - d->y;
        a = 1.0f - smoothstepf(d->r * 0.6f, d->r, sqrtf(dx * dx + dy * dy));
        for (k = 0; k < 3; ++k) c[k] *= 1.0f - 0.85f * a * s;
    }
    /* the hair: a thin dark line from its root, bent, wavy (two waves of
     * unrelated lengths), its waves growing from nothing at the root (held
     * at the edge) */
    if (f->hlen > 0.0f) {
        float dx = X - f->hx, dy = Y - f->hy, ca = cosf(f->hangle), sa = sinf(f->hangle);
        float p = dx * ca + dy * sa, q = -dx * sa + dy * ca;
        if (p > 0.0f && p < f->hlen) {
            const float wave = (1.0f - f->hmix) * sinf(f->hfreq * p + f->hphase) + f->hmix * sinf(f->hfreq2 * p + f->hphase2);
            float d = fabsf(q - f->hamp * smoothstepf(0.0f, 0.06f, p) * wave - f->hbend * p * p);
            float a = (1.0f - smoothstepf(f->hwidth * 0.5f, f->hwidth, d)) * s;
            for (k = 0; k < 3; ++k) c[k] *= 1.0f - 0.9f * a;
        }
    }
    /* the gate: black outside a rectangle with rounded corners; its edge
     * uneven (two scales of noise; patch 0590: a third of patch 0587's),
     * the unevenness read where it has crawled to (gnx, gny), and the whole
     * wandering (gx, gy) */
gate:
    {
        const float inset = 0.03f, rad = 0.07f, soft = 0.01f;
        const float gX = X - f->gx, gY = Y - f->gy;
        float qx = fabsf(gX - aspect * 0.5f) - (aspect * 0.5f - inset - rad);
        float qy = fabsf(gY - 0.5f) - (0.5f - inset - rad);
        float ox = qx > 0.0f ? qx : 0.0f, oy = qy > 0.0f ? qy : 0.0f;
        float d = sqrtf(ox * ox + oy * oy) + (qx > qy ? (qx < 0.0f ? qx : 0.0f) : (qy < 0.0f ? qy : 0.0f)) - rad
                + 0.0025f * noise(gX + f->gnx, gY + f->gny, 40.0f, 91u) + 0.001f * noise(gX + f->gnx, gY + f->gny, 150.0f, 92u);
        float mask = 1.0f - smoothstepf(-soft, 0.0f, d);
        for (k = 0; k < 3; ++k) c[k] *= mask;
    }
    for (k = 0; k < 3; ++k) out[k] = c[k];
}
