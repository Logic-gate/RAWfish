/* leaks.c -- see leaks.h. */
#include "leaks.h"

#include <math.h>
#include <string.h>

static uint32_t next(leaks_state_t *st)
{
    uint32_t x = st->rng ? st->rng : 0x6d2b79f5u;   /* xorshift32 */
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return st->rng = x;
}
static float rnd(leaks_state_t *st) { return (float)(next(st) >> 8) / 16777216.0f; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float smoothstepf(float e0, float e1, float x)
{
    float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

/* A new glow in slot i: an edge, a place along it, a colour, a size, a
 * life of three to ten seconds (or, one time in four for the second slot,
 * a pause with none). */
static void spawn(leaks_state_t *st, int i)
{
    static const float colours[4][3] = { { 1.0f, 0.45f, 0.10f }, { 1.0f, 0.22f, 0.08f },
                                         { 1.0f, 0.72f, 0.30f }, { 1.0f, 0.32f, 0.35f } };
    leak_glow_t *g = &st->f.glow[i];
    const float *c = colours[next(st) % 4u];
    st->side[i] = (int)(next(st) % 4u);
    st->along[i] = rnd(st);
    st->speed[i] = (rnd(st) - 0.5f) * 0.004f;
    st->phase[i] = rnd(st) * 6.2831853f;
    st->pace[i] = 6.2831853f / (60.0f + rnd(st) * 120.0f);       /* a breath of 2 to 6 s at 30 frames a second */
    st->peak[i] = (i == 1 && rnd(st) < 0.25f) ? 0.0f : 0.5f + 0.5f * rnd(st);
    st->length[i] = st->life[i] = 90 + (int)(rnd(st) * 210.0f);
    g->r = c[0]; g->g = c[1]; g->b = c[2];
    g->rx = 0.25f + rnd(st) * 0.4f;
    g->ry = 0.3f + rnd(st) * 0.5f;
    if (st->side[i] >= 2) { float t = g->rx; g->rx = g->ry; g->ry = t; }   /* along a top or bottom edge: wider */
    g->a = 0.0f;
}

/* Where glow i stands now: just outside its edge, at its place along it. */
static void place(leaks_state_t *st, int i)
{
    leak_glow_t *g = &st->f.glow[i];
    const float a = st->aspect, t = st->along[i];
    switch (st->side[i]) {
    case 0: g->x = -0.08f; g->y = t; break;
    case 1: g->x = a + 0.08f; g->y = t; break;
    case 2: g->x = t * a; g->y = -0.08f; break;
    default: g->x = t * a; g->y = 1.08f; break;
    }
}

void leaks_init(leaks_state_t *st, uint32_t seed, float aspect)
{
    int i;
    memset(st, 0, sizeof *st);
    st->rng = seed ? seed : 1u;
    st->aspect = aspect > 0.0f ? aspect : 4.0f / 3.0f;
    next(st); next(st);
    for (i = 0; i < LEAKS_N; ++i) { spawn(st, i); st->life[i] = 1 + (int)(rnd(st) * (float)st->length[i]); place(st, i); }
}

void leaks_step(leaks_state_t *st)
{
    int i;
    for (i = 0; i < LEAKS_N; ++i) {
        leak_glow_t *g = &st->f.glow[i];
        float env, breath;
        if (--st->life[i] <= 0) spawn(st, i);
        st->along[i] = clampf(st->along[i] + st->speed[i], -0.1f, 1.1f);
        st->phase[i] += st->pace[i];
        place(st, i);
        /* faded in over its first second, out over its last */
        env = smoothstepf(0.0f, 30.0f, (float)(st->length[i] - st->life[i])) * smoothstepf(0.0f, 30.0f, (float)st->life[i]);
        breath = 0.55f + 0.45f * sinf(st->phase[i]);
        g->a = st->peak[i] * env * breath;
    }
}

void leaks_moment(uint32_t seed, float aspect, leaks_frame_t *out)
{
    leaks_state_t st;
    int n, i;
    leaks_init(&st, seed, aspect);
    n = 30 + (int)(next(&st) % 871u);
    for (i = 0; i < n; ++i) leaks_step(&st);
    *out = st.f;
}

void leaks_replay(uint32_t seed, float aspect, uint32_t steps, leaks_frame_t *out)
{
    leaks_state_t st;
    uint32_t i;
    leaks_init(&st, seed, aspect);
    for (i = 0; i < steps; ++i) leaks_step(&st);
    *out = st.f;
}

void leaks_colour(const leaks_frame_t *f, float s, const float in[3], float u, float v, float aspect, float out[3])
{
    const float X = u * aspect, Y = v;
    float c[3] = { in[0], in[1], in[2] };
    int i, k;
    if (s > 1.0f) s = 1.0f;
    for (i = 0; s > 0.0f && i < LEAKS_N; ++i) {
        const leak_glow_t *g = &f->glow[i];
        float dx, dy, a;
        if (g->a <= 0.0f) continue;
        dx = (X - g->x) / g->rx; dy = (Y - g->y) / g->ry;
        a = (1.0f - smoothstepf(0.0f, 1.0f, sqrtf(dx * dx + dy * dy))) * g->a * s;
        {
            const float col[3] = { g->r, g->g, g->b };
            for (k = 0; k < 3; ++k) c[k] = 1.0f - (1.0f - clampf(c[k], 0.0f, 1.0f)) * (1.0f - a * col[k]);
        }
    }
    for (k = 0; k < 3; ++k) out[k] = c[k];
}
