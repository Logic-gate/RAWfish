/* grain_test.c -- host test of sailfish/grain.c (check-host.sh): the
 * sizes' names; the tile zero on average, of standard deviation 1, about
 * half its texels above the mean (a Boolean model half covered), seamless
 * (its wrap no rougher than inside), its 8-bit copy the same; its levels
 * fainter and fainter (each pixel the average of finer grains); the
 * weight none in the blacks, the most in the mid to light tones, some in
 * the whites; the grain grey on a grey and coloured only on a coloured
 * picture; a view at a picture's scale fainter for a smaller picture; the
 * softness growing with the size. */
#include "grain.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failed;
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failed = 1; } } while (0)

static double view_sd(int kind, int h, unsigned seed)
{
    grain_view_t gv;
    double s = 0, q = 0;
    int i, n = 20000;
    if (grain_view(&gv, kind, h, seed)) return -1;
    for (i = 0; i < n; ++i) {
        float m, a, b;
        grain_read(&gv, (i % 200) * (1.0f / h) * 3.7f, (i / 200) * (1.0f / h) * 3.7f, &m, &a, &b);
        s += m; q += (double)m * m;
    }
    grain_view_free(&gv);
    return sqrt(q / n - (s / n) * (s / n));
}

int main(void)
{
    const int n = GRAIN_TILE;
    const float *t = grain_level(0);
    const uint8_t *t8 = grain_tile8();
    double s = 0, q = 0, edge = 0, inner = 0, prev = 2;
    long above = 0, i;
    int k, L, cases = 0;
    float o[3];

    for (k = 0; k < GRAIN_SIZES; ++k) CHECK(grain_size_find(grain_size_name(k)) == k, "size %d's name", k);
    CHECK(grain_size_find("200") < 0, "an unknown size found");
    for (k = 1; k < GRAIN_SIZES; ++k) CHECK(grain_radius(k) > grain_radius(k - 1), "sizes not growing");
    cases += 3;

    CHECK(t && t8, "no tile");
    if (!t || !t8) { printf("grain: FAILED\n"); return 1; }
    for (i = 0; i < (long)n * n; ++i) { s += t[i]; q += (double)t[i] * t[i]; above += t[i] > 0; }
    s /= (double)n * n; q = sqrt(q / ((double)n * n) - s * s);
    CHECK(fabs(s) < 1e-3 && fabs(q - 1) < 1e-3, "tile mean %f sd %f", s, q);
    CHECK(above > (long)n * n * 0.4 && above < (long)n * n * 0.6, "tile: %ld of %d texels above the mean", above, n * n);
    for (i = 0; i < n; ++i) {   /* the step across the wrap, against a step inside */
        edge += fabs(t[(size_t)i * n + n - 1] - t[(size_t)i * n]) + fabs(t[(size_t)(n - 1) * n + i] - t[i]);
        inner += fabs(t[(size_t)i * n + n / 2] - t[(size_t)i * n + n / 2 + 1]) + fabs(t[(size_t)(n / 2) * n + i] - t[(size_t)(n / 2 + 1) * n + i]);
    }
    CHECK(edge < inner * 1.2, "the tile's wrap shows: %f against %f", edge / n, inner / n);
    for (i = 0; i < (long)n * n; i += 997) CHECK(fabsf((t8[i] - 128.0f) / 32.0f - t[i]) < 0.02f || t8[i] == 0 || t8[i] == 255, "8-bit tile at %ld", i);
    cases += 4;
    for (L = 1; L < GRAIN_LEVELS - 3; ++L) {
        const float *p = grain_level(L);
        const int m = n >> L;
        double sd = 0;
        for (i = 0; i < (long)m * m; ++i) sd += (double)p[i] * p[i];
        sd = sqrt(sd / ((double)m * m));
        CHECK(sd < prev, "level %d not fainter (%f)", L, sd);
        prev = sd;
    }
    cases += 1;

    CHECK(grain_weight(0.0f) < 1e-6f && grain_weight(0.02f) < 1e-6f, "grain in the blacks");
    CHECK(grain_weight(0.55f) > 0.99f && grain_weight(0.4f) > 0.6f, "the mid tones not the most");
    CHECK(grain_weight(1.0f) > 0.25f && grain_weight(1.0f) < 0.35f, "the whites: %f", grain_weight(1.0f));
    cases += 3;

    {
        const float grey[3] = { 0.5f, 0.5f, 0.5f }, red[3] = { 0.8f, 0.3f, 0.2f };
        grain_colour(1.0f, 0.7f, 1.0f, -1.0f, grey, o);
        CHECK(fabsf(o[0] - o[1]) < 1e-6f && fabsf(o[1] - o[2]) < 1e-6f && o[0] > 0.5f, "grain coloured a grey");
        grain_colour(1.0f, 0.0f, 1.0f, -1.0f, red, o);
        CHECK(fabsf(o[0] - red[0]) > 1e-3f && fabsf(o[2] - red[2]) > 1e-3f, "no colour in the grain of a red");
        grain_colour(0.0f, 2.0f, 1.0f, 1.0f, red, o);
        CHECK(o[0] == red[0] && o[1] == red[1] && o[2] == red[2], "strength 0 changed the colour");
        cases += 3;
    }

    {   /* a smaller picture: the grain fainter per pixel; the coarser grain stronger */
        const double small = view_sd(1, 1000, 5), big = view_sd(1, 6000, 5), coarse = view_sd(3, 1000, 5);
        printf("grain: 400 at 1000 px high sd %.3f, at 6000 %.3f; 3200 at 1000 %.3f\n", small, big, coarse);
        CHECK(small > 0 && small < big * 0.8, "the 400 at 1000 px (%f) not fainter than at 6000 (%f)", small, big);
        CHECK(coarse > small * 1.3, "the 3200 (%f) not stronger than the 400 (%f)", coarse, small);
        CHECK(grain_soft_px(3, 3000) > grain_soft_px(0, 3000) * 4 && fabsf(grain_soft_px(1, 3000) - 0.6f * 0.0006f * 3000) < 1e-3f, "the softness");
        cases += 3;
    }
    {   /* the seed: other shifts */
        float a1[4], a2[4], s1[4][2], s2[4][2];
        grain_readings(1, a1, s1); grain_readings(2, a2, s2);
        CHECK(memcmp(s1, s2, sizeof s1) != 0, "the seed changes nothing");
        cases += 1;
    }
    if (failed) { printf("grain: FAILED\n"); return 1; }
    printf("grain: OK (%d cases)\n", cases);
    return 0;
}
