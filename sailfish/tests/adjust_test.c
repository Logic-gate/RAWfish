/* Host test of the adjustments (android/adjust.h, sailfish/adjust.c):
 *   1. all at 0: the frame is not touched;
 *   2. the contrast curve rises everywhere, holds black, middle and white,
 *      for every setting; greys stay grey;
 *   3. saturation -100: no colour left; +100: more colour, no hue change;
 *   4. vibrance: more effect on a weak colour than on a strong one;
 *   5. haze removal: a scene veiled by a known haze comes back close to what
 *      it was, a clear scene hardly changes (6 levels of 255 at most, at full strength);
 *   6. a frame it cannot take is refused. */
#include "../adjust.h"
#include <stdio.h>

static int fails;
#define CHECK(c, ...) do { if (c) printf("  ok: "); else { printf("  FAIL: "); ++fails; } printf(__VA_ARGS__); printf("\n"); } while (0)
#define W 1024
#define H 768

static ir_yuv_t make(void)
{
    ir_yuv_t f; memset(&f, 0, sizeof f);
    f.w = W; f.h = H; f.y = malloc(W * H); f.u = malloc(W * H / 4); f.v = malloc(W * H / 4);
    return f;
}
static void drop(ir_yuv_t *f) { free(f->y); free(f->u); free(f->v); }
static void put(ir_yuv_t *f, int bx, int by, const float c[3])
{
    const float y = .299f * c[0] + .587f * c[1] + .114f * c[2];
    int i, j;
    for (j = 0; j < 2; ++j) for (i = 0; i < 2; ++i) f->y[(size_t)(by * 2 + j) * W + bx * 2 + i] = (uint8_t)(y * 255 + .5f);
    f->u[(size_t)by * W / 2 + bx] = (uint8_t)((c[2] - y) * .564334f * 255 + 128.5f);
    f->v[(size_t)by * W / 2 + bx] = (uint8_t)((c[0] - y) * .713267f * 255 + 128.5f);
}
static void flat(ir_yuv_t *f, float r, float g, float b)
{
    const float c[3] = { r, g, b }; int x, y;
    for (y = 0; y < H / 2; ++y) for (x = 0; x < W / 2; ++x) put(f, x, y, c);
}
static float chroma(const ir_yuv_t *f) { return hypotf(f->u[1000] - 128.0f, f->v[1000] - 128.0f); }

/* a scene of coloured patches with dark gaps, veiled more and more upwards */
static void scene(int bx, int by, float veil, float c[3])
{
    const unsigned p = (unsigned)(bx / 24) * 7919u + (unsigned)(by / 24) * 104729u;
    const int gap = bx % 24 < 5 || by % 24 < 5;
    const float A[3] = { .80f, .84f, .88f }, t = 1 - veil * (1 - (float)by / (H / 2));
    int k;
    for (k = 0; k < 3; ++k) {
        const float j = gap ? 0.02f : 0.05f + 0.75f * (float)((p >> (5 * k)) % 32) / 31;
        c[k] = j * t + A[k] * (1 - t);
    }
}
static double diff(const ir_yuv_t *a, const ir_yuv_t *b)
{
    double s = 0; size_t i;
    for (i = 0; i < (size_t)W * H; ++i) s += abs(a->y[i] - b->y[i]);
    return s / (W * H);
}

int main(void)
{
    ir_yuv_t f = make(), g = make();
    adjust_t a;
    int i, k, x, y, ok;
    float weak, strong, c0, t;
    memset(&a, 0, sizeof a);
    flat(&f, .6f, .4f, .3f); flat(&g, .6f, .4f, .3f);
    CHECK(adjust_apply_yuv(&a, &f, &t) == 0 && diff(&f, &g) == 0 && t == 1, "all at 0: untouched");
    for (ok = 1, k = -100; k <= 100; k += 10) {
        float last = -1;
        for (i = 0; i <= 1000; ++i) { const float v = adjust_curve(i / 1000.0f, k / 100.0f); if (v <= last) ok = 0; last = v; }
        if (fabsf(adjust_curve(0, k / 100.f)) > 1e-6f || fabsf(adjust_curve(1, k / 100.f) - 1) > 1e-6f || fabsf(adjust_curve(.5f, k / 100.f) - .5f) > 1e-6f) ok = 0;
    }
    CHECK(ok, "contrast: always rising; black, middle and white held");
    a.contrast = 100; a.vibrance = 100; a.saturation = 100;
    flat(&f, .3f, .3f, .3f); adjust_apply_yuv(&a, &f, NULL);
    CHECK(f.u[1000] == 128 && f.v[1000] == 128, "a grey stays grey, everything at +100");
    memset(&a, 0, sizeof a); a.saturation = -100;
    flat(&f, .8f, .3f, .2f); adjust_apply_yuv(&a, &f, NULL);
    CHECK(chroma(&f) == 0, "saturation -100: black and white");
    a.saturation = 100; flat(&f, .5f, .45f, .35f); c0 = chroma(&f); t = atan2f(f.v[1000] - 128.f, f.u[1000] - 128.f);
    adjust_apply_yuv(&a, &f, NULL);
    CHECK(fabsf(chroma(&f) / c0 - 2) < .08f && fabsf(atan2f(f.v[1000] - 128.f, f.u[1000] - 128.f) - t) < .06f, "saturation +100: doubled (%.2f), the hue kept", chroma(&f) / c0);
    memset(&a, 0, sizeof a); a.vibrance = 100;
    flat(&f, .40f, .45f, .50f); c0 = chroma(&f); adjust_apply_yuv(&a, &f, NULL); weak = chroma(&f) / c0;
    flat(&f, .15f, .30f, .75f); c0 = chroma(&f); adjust_apply_yuv(&a, &f, NULL); strong = chroma(&f) / c0;
    CHECK(weak > 1.5f && strong < 1.3f && strong >= 1, "vibrance +100: a weak colour x%.2f, a strong one x%.2f", weak, strong);
    /* haze */
    memset(&a, 0, sizeof a); a.haze = 100;
    {
        ir_yuv_t clear = make(); double before, after, change;
        for (y = 0; y < H / 2; ++y) for (x = 0; x < W / 2; ++x) {
            float c[3]; scene(x, y, 0, c); put(&clear, x, y, c); put(&g, x, y, c); scene(x, y, .7f, c); put(&f, x, y, c);
        }
        before = diff(&f, &clear); k = adjust_apply_yuv(&a, &f, &t); after = diff(&f, &clear);
        CHECK(k == 0 && after < before * .35, "haze: distance to the clear scene %.1f -> %.1f levels (light let through %.2f)", before, after, t);
        adjust_apply_yuv(&a, &g, &t); change = diff(&g, &clear);
        CHECK(change < 6, "a clear scene hardly changed: %.2f levels (%.2f)", change, t);
        /* a white window in the veiled room: it must not cancel the effect, nor change colour */
        for (y = 0; y < H / 2; ++y) for (x = 0; x < W / 2; ++x) {
            float c[3]; scene(x, y, .7f, c); if (x < W / 8 && y < H / 4) c[0] = c[1] = c[2] = 1; put(&f, x, y, c); put(&g, x, y, c);
        }
        k = adjust_apply_yuv(&a, &f, &t);
        CHECK(k == 0 && diff(&f, &g) > 10 && f.y[(H / 8) * W + W / 8] > 235 && abs(f.u[(H / 8) * (W / 2) + W / 16] - 128) < 4,
              "haze beside a white window: %.1f levels removed, the window still white", diff(&f, &g));
        drop(&clear);
    }
    {   /* the vibrance, every hue: the strong colours left alone, the pale ones
         * made stronger, and the order of strengths kept at both ends */
        int h, q, strong = 1, pale = 1, order = 1;
        for (h = 0; h < 36; ++h) {
            float lastp = -1, lastm = -1;
            for (q = 0; q <= 100; ++q) {
                const float x = q / 100.0f, hh = h / 6.0f;
                float c[3], y, d, p, m;
                int k;
                for (k = 0; k < 3; ++k) {                     /* hue h x 10 degrees, strength x, value 0.7 */
                    const float z = fmodf(hh + (k == 0 ? 5 : k == 1 ? 3 : 1), 6.0f);
                    c[k] = 0.7f * (1 - x * fmaxf(0, fminf(1, fminf(z, 4 - z))));
                }
                y = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
                p = adjust_chroma(c, y, 1, 0); m = adjust_chroma(c, y, -1, 0); d = 0.7f * x;
                if (x >= 0.76f && (fabsf(p - 1) > 1e-4f || fabsf(m - 1) > 1e-4f)) strong = 0;
                if (x > 0.05f && x < 0.2f && p < 1.4f) pale = 0;
                if (d * p < lastp - 1e-4f || d * m < lastm - 1e-4f) order = 0;
                lastp = d * p; lastm = d * m;
            }
        }
        CHECK(strong, "vibrance: the strong colours of every hue left as they are");
        CHECK(pale, "vibrance: the pale ones of every hue stronger");
        CHECK(order, "vibrance: a stronger colour stays the stronger");
    }
    f.w = 1023; CHECK(adjust_apply_yuv(&a, &f, NULL) == -1, "an odd size: refused"); f.w = W;
    drop(&f); drop(&g);
    printf(fails ? "adjust: %d FAILED\n" : "adjust: OK\n", fails);
    return fails != 0;
}
