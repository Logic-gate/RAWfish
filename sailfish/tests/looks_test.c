/* looks_test.c -- host test of sailfish/looks.c (check-host.sh): nothing
 * on, nothing changed; the LUT alone, the same as lut3d_apply_yuv; the
 * bleach bypass (a grey darkened below mid grey, lightened above, the
 * saturation lowered); the vignette (the centre untouched, the corners at
 * 1 - 0.8 x strength, symmetric); the film grain (zero on average, its
 * size, weaker in the shadows, grey on a grey, the seed; patch 0611: the
 * coarser size stronger on a picture of a given size, the picture under
 * a coarse grain softened); the soft focus (a noisy frame smoother, its
 * mean kept). */
#define _POSIX_C_SOURCE 200809L
#include "looks.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failed;
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failed = 1; } } while (0)

static char *cube(int n)                              /* a table: 1 - x on red */
{
    size_t cap = 64 + (size_t)n * n * n * 40, len = 0;
    char *t = malloc(cap);
    int r, g, b;
    len += (size_t)snprintf(t + len, cap - len, "LUT_3D_SIZE %d\n", n);
    for (b = 0; b < n; ++b) for (g = 0; g < n; ++g) for (r = 0; r < n; ++r)
        len += (size_t)snprintf(t + len, cap - len, "%.6f %.6f %.6f\n", 1.0 - (double)r / (n - 1), (double)g / (n - 1), (double)b / (n - 1));
    return t;
}
static void frame(ir_yuv_t *f, int w, int h, unsigned seed)
{
    int i;
    memset(f, 0, sizeof *f);
    f->w = w; f->h = h;
    f->y = malloc((size_t)w * h); f->u = malloc((size_t)w * h / 4); f->v = malloc((size_t)w * h / 4);
    srand(seed);
    for (i = 0; i < w * h; ++i) f->y[i] = (uint8_t)(rand() & 255);
    for (i = 0; i < w * h / 4; ++i) { f->u[i] = (uint8_t)(rand() & 255); f->v[i] = (uint8_t)(rand() & 255); }
}
static void unframe(ir_yuv_t *f) { free(f->y); free(f->u); free(f->v); }
static int same(const ir_yuv_t *a, const ir_yuv_t *b)
{
    return !memcmp(a->y, b->y, (size_t)a->w * a->h) && !memcmp(a->u, b->u, (size_t)a->w * a->h / 4) && !memcmp(a->v, b->v, (size_t)a->w * a->h / 4);
}

int main(void)
{
    char err[200];
    lut3d_t l;
    char *t = cube(9);
    ir_yuv_t a, b;
    looks_t lk;
    float c[3], o[3], p1s8[3];
    int cases = 0;
    if (lut3d_parse_cube(t, strlen(t), &l, err, sizeof err)) { printf("cube: %s\n", err); return 1; }

    /* nothing on: no change */
    memset(&lk, 0, sizeof lk);
    lk.lut = &l; lk.lut_strength = 0;
    frame(&a, 64, 48, 3); frame(&b, 64, 48, 3);
    CHECK(!looks_active(&lk), "active with everything at 0");
    CHECK(looks_apply_yuv(&lk, &a) == 0 && same(&a, &b), "nothing on changed the frame");
    cases++;
    /* the LUT alone: the same bytes as lut3d_apply_yuv */
    lk.lut_strength = 60;
    looks_apply_yuv(&lk, &a);
    lut3d_apply_yuv(&l, 60, &b);
    {
        int i, worst = 0;
        for (i = 0; i < 64 * 48; ++i) if (abs(a.y[i] - b.y[i]) > worst) worst = abs(a.y[i] - b.y[i]);
        for (i = 0; i < 64 * 48 / 4; ++i) { if (abs(a.u[i] - b.u[i]) > worst) worst = abs(a.u[i] - b.u[i]); if (abs(a.v[i] - b.v[i]) > worst) worst = abs(a.v[i] - b.v[i]); }
        CHECK(worst <= 1, "LUT alone differs from lut3d_apply_yuv by %d", worst);
    }
    unframe(&a); unframe(&b);
    cases++;

    /* bleach bypass on greys and a colour */
    memset(&lk, 0, sizeof lk);
    lk.bleach = 100;
    c[0] = c[1] = c[2] = 0.3f; looks_colour(&lk, c, 0.5f, 0.5f, o);
    CHECK(fabsf(o[0] - 2 * 0.3f * 0.3f) < 1e-3f && fabsf(o[0] - o[2]) < 1e-5f, "grey 0.3 -> %f (want 0.18)", o[0]);
    c[0] = c[1] = c[2] = 0.8f; looks_colour(&lk, c, 0.5f, 0.5f, o);
    CHECK(fabsf(o[0] - (1 - 2 * 0.2f * 0.2f)) < 1e-3f, "grey 0.8 -> %f (want 0.92)", o[0]);
    c[0] = 0.8f; c[1] = 0.3f; c[2] = 0.2f; looks_colour(&lk, c, 0.5f, 0.5f, o);
    {
        float sat_in = c[0] - c[2], sat_out = o[0] - o[2];
        CHECK(sat_out < sat_in, "bleach did not lower the saturation (%f -> %f)", sat_in, sat_out);
    }
    lk.bleach = 50;
    c[0] = c[1] = c[2] = 0.3f; looks_colour(&lk, c, 0.5f, 0.5f, o);
    CHECK(fabsf(o[0] - (0.3f + 0.5f * (0.18f - 0.3f))) < 1e-3f, "bleach 50 %%: %f", o[0]);
    cases += 4;

    /* vignette: the centre untouched, the corners at 1 - 0.8 s, symmetric */
    memset(&lk, 0, sizeof lk);
    lk.vignette = 100;
    c[0] = c[1] = c[2] = 0.5f;
    looks_colour(&lk, c, 0.5f, 0.5f, o); CHECK(fabsf(o[0] - 0.5f) < 1e-6f, "centre %f", o[0]);
    looks_colour(&lk, c, 0.0f, 0.0f, o); CHECK(fabsf(o[0] - 0.5f * 0.2f) < 1e-4f, "corner %f (want 0.1)", o[0]);
    {
        float p[3], q[3];
        looks_colour(&lk, c, 0.1f, 0.3f, p); looks_colour(&lk, c, 0.9f, 0.7f, q);
        CHECK(fabsf(p[0] - q[0]) < 1e-6f, "not symmetric %f %f", p[0], q[0]);
        looks_colour(&lk, c, 0.5f + 0.4f * 0.70710678f * 0.5f, 0.5f, p);   /* d < 0.4: untouched */
        CHECK(fabsf(p[0] - 0.5f) < 1e-6f, "inside 0.4 darkened: %f", p[0]);
    }
    lk.vignette = 50;
    looks_colour(&lk, c, 1.0f, 1.0f, o); CHECK(fabsf(o[0] - 0.5f * 0.6f) < 1e-4f, "corner at 50 %%: %f (want 0.3)", o[0]);
    cases += 5;
    /* on a frame: a flat grey keeps its centre, darkens its corners */
    {
        ir_yuv_t f;
        int w = 64, h = 48;
        frame(&f, w, h, 1);
        memset(f.y, 128, (size_t)w * h); memset(f.u, 128, (size_t)w * h / 4); memset(f.v, 128, (size_t)w * h / 4);
        lk.vignette = 100;
        CHECK(looks_apply_yuv(&lk, &f) == 0, "apply");
        CHECK(f.y[(h / 2) * w + w / 2] == 128, "centre of the frame %d", f.y[(h / 2) * w + w / 2]);
        CHECK(f.y[0] < 40 && f.y[w * h - 1] < 40 && abs(f.y[0] - f.y[w * h - 1]) <= 1, "corners %d %d", f.y[0], f.y[w * h - 1]);
        CHECK(abs(f.u[0] - 128) <= 1 && abs(f.v[0] - 128) <= 1, "a grey got a colour: U %d V %d", f.u[0], f.v[0]);
        unframe(&f);
        cases += 3;
    }
    /* the Super 8 film's grain (patch 0619): the grain model at its
     * coarsest size, GRAIN_SUPER8 x the film's strength; none with the film
     * on at 0 % (its gate only) */
    {
        int i, nn = 0;
        double sum = 0, sq = 0;
        memset(&lk, 0, sizeof lk);
        lk.super8 = 100; lk.super8_on = 1; lk.aspect = 4.0f / 3.0f; lk.seed = 7;
        lk.s8.flicker = 1.0f;
        c[0] = c[1] = c[2] = 0.5f;
        for (i = 0; i < 20000; ++i) {
            float u = 0.2f + 0.6f * (float)(i % 200) / 200.0f, v = 0.2f + 0.6f * (float)(i / 200) / 100.0f;
            looks_colour(&lk, c, u, v, o);
            sum += o[1]; sq += o[1] * o[1]; nn++;
        }
        sum /= nn;
        CHECK(sqrt(sq / nn - sum * sum) > 0.012 && sqrt(sq / nn - sum * sum) < 0.03, "Super 8 grain sd %f", sqrt(sq / nn - sum * sum));
        lk.super8 = 0;
        looks_colour(&lk, c, 0.4f, 0.5f, o); looks_colour(&lk, c, 0.41f, 0.5f, p1s8);
        CHECK(fabsf(o[1] - 0.5f) < 1e-6f && fabsf(p1s8[1] - 0.5f) < 1e-6f, "Super 8 at 0 %%: grain inside the gate");
        cases += 2;
    }
    /* film grain (grain.h): zero on average, about GRAIN_AMOUNT x
     * GRAIN_FILTER_MAX x the weight (level 0: no view) in the mid tones at
     * the slider's 100 %, much less in the shadows; grey on a grey; another
     * seed, another pattern */
    {
        int i, nn = 0;
        double sum = 0, sq = 0, sum_w = 0;
        memset(&lk, 0, sizeof lk);
        lk.grain = 100; lk.aspect = 4.0f / 3.0f; lk.seed = 7;
        c[0] = c[1] = c[2] = 0.5f;
        for (i = 0; i < 20000; ++i) {
            float u = (float)(i % 200) / 200.0f, v = (float)(i / 200) / 100.0f;
            looks_colour(&lk, c, u, v, o);
            sum += o[0] - 0.5; sq += (o[0] - 0.5) * (o[0] - 0.5); nn++;
            CHECK(fabsf(o[0] - o[2]) < 1e-6f, "grain coloured a grey");
        }
        CHECK(fabs(sum / nn) < 0.004, "grain mean %f", sum / nn);
        CHECK(sqrt(sq / nn) > 0.02 && sqrt(sq / nn) < 0.04, "grain sd %f", sqrt(sq / nn));
        c[0] = c[1] = c[2] = 0.05f;
        for (i = 0; i < 2000; ++i) { looks_colour(&lk, c, (float)i / 2000.0f, 0.3f, o); sum_w += fabs(o[0] - 0.05f); }
        CHECK(sum_w / 2000 < sqrt(sq / nn) * 0.3, "grain not much weaker in the shadows (%f)", sum_w / 2000);
        {
            float p1[3], p2[3]; c[0] = c[1] = c[2] = 0.5f;
            looks_colour(&lk, c, 0.31f, 0.47f, p1); lk.seed = 8; looks_colour(&lk, c, 0.31f, 0.47f, p2);
            CHECK(fabsf(p1[0] - p2[0]) > 1e-4f, "the seed changes nothing");
        }
        cases += 4;
    }
    /* film grain on a frame (patch 0611): on a flat grey picture of a given
     * size, the coarser grain stronger per pixel than the finer (fine grains
     * average out within a pixel); under the coarsest grain, fine detail
     * (columns alternating black and white) softened */
    {
        ir_yuv_t f;
        int w = 1200, h = 900, i, k;
        double sd[2];
        for (k = 0; k < 2; ++k) {
            double m = 0, q = 0;
            memset(&f, 0, sizeof f);
            f.w = w; f.h = h;
            f.y = malloc((size_t)w * h); f.u = malloc((size_t)w * h / 4); f.v = malloc((size_t)w * h / 4);
            memset(f.y, 128, (size_t)w * h); memset(f.u, 128, (size_t)w * h / 4); memset(f.v, 128, (size_t)w * h / 4);
            memset(&lk, 0, sizeof lk);
            lk.grain = 100; lk.grain_size = k ? grain_size_find("3200") : grain_size_find("100"); lk.seed = 3;
            CHECK(looks_apply_yuv(&lk, &f) == 0, "grain apply");
            for (i = 0; i < w * h; ++i) m += f.y[i];
            m /= (double)w * h;
            for (i = 0; i < w * h; ++i) q += (f.y[i] - m) * (f.y[i] - m);
            sd[k] = sqrt(q / ((double)w * h));
            unframe(&f);
        }
        printf("looks: grain on a %dx%d grey: sd %.2f (100), %.2f (3200)\n", w, h, sd[0], sd[1]);
        CHECK(sd[1] > sd[0] * 1.5 && sd[0] > 0.5, "grain sizes: sd %f (100) %f (3200)", sd[0], sd[1]);
        {   /* the softness under the coarsest grain */
            double amp = 0;
            memset(&f, 0, sizeof f);
            f.w = w; f.h = h;
            f.y = malloc((size_t)w * h); f.u = malloc((size_t)w * h / 4); f.v = malloc((size_t)w * h / 4);
            for (i = 0; i < w * h; ++i) f.y[i] = (i % w) & 1 ? 200 : 56;
            memset(f.u, 128, (size_t)w * h / 4); memset(f.v, 128, (size_t)w * h / 4);
            memset(&lk, 0, sizeof lk);
            lk.grain = 100; lk.grain_size = grain_size_find("3200"); lk.seed = 3;
            CHECK(looks_apply_yuv(&lk, &f) == 0, "grain apply");
            for (i = h / 2 * w; i < h / 2 * w + 400; i += 2) amp += fabs((double)f.y[i + 1] - f.y[i]);
            amp /= 200;
            CHECK(amp < 144 * 0.7, "no softness under the coarse grain (%f of 144)", amp);
            unframe(&f);
        }
        cases += 5;
    }
    /* soft focus: a noisy frame gets smoother; 0 changes nothing */
    {
        ir_yuv_t f, g;
        int w = 640, h = 480, i;
        double v0 = 0, v1 = 0, m0 = 0, m1 = 0;
        frame(&f, w, h, 11); frame(&g, w, h, 11);
        memset(&lk, 0, sizeof lk);
        lk.soft = 0;
        CHECK(looks_apply_yuv(&lk, &f) == 0 && same(&f, &g), "soft 0 changed the frame");
        lk.soft = 100;
        CHECK(looks_apply_yuv(&lk, &f) == 0, "soft apply");
        for (i = 0; i < w * h; ++i) { m0 += g.y[i]; m1 += f.y[i]; }
        m0 /= w * h; m1 /= w * h;
        for (i = 0; i < w * h; ++i) { v0 += (g.y[i] - m0) * (g.y[i] - m0); v1 += (f.y[i] - m1) * (f.y[i] - m1); }
        CHECK(fabs(m0 - m1) < 1.0, "soft moved the mean %f -> %f", m0, m1);
        CHECK(v1 < v0 * 0.2, "soft did not smooth (variance %f -> %f)", v0 / (w * h), v1 / (w * h));
        unframe(&f); unframe(&g);
        cases += 3;
    }
    /* toning, split toning (patch 0589): a red goes brown with the sepia
     * toner (patch 0611), blue with the blue toner; the split keeps black;
     * the order: the toning before the bleach (a sepia picture bleached
     * stays warm) */
    {
        const float red[3] = { 0.8f, 0.2f, 0.1f }, black[3] = { 0, 0, 0 };
        float o[3];
        memset(&lk, 0, sizeof lk);
        lk.tone = 100; lk.tone_kind = tones_find("sepia");
        CHECK(looks_active(&lk), "the sepia not active");
        looks_colour(&lk, red, 0.5f, 0.5f, o);
        CHECK(o[0] > o[1] && o[1] > o[2] && o[0] < 0.6f, "sepia: %f %f %f", o[0], o[1], o[2]);
        lk.tone_kind = tones_find("blue");
        looks_colour(&lk, red, 0.5f, 0.5f, o);
        CHECK(o[2] > o[1] && o[1] > o[0], "blue toning: %f %f %f", o[0], o[1], o[2]);
        lk.tone = 0; lk.split = 100; lk.split_kind = 0;
        looks_colour(&lk, black, 0.5f, 0.5f, o);
        CHECK(o[0] == 0 && o[1] == 0 && o[2] == 0, "split moved black");
        lk.split = 0; lk.tone = 100; lk.tone_kind = tones_find("sepia"); lk.bleach = 100;
        looks_colour(&lk, red, 0.5f, 0.5f, o);
        CHECK(o[0] > o[2], "sepia then bleach: %f %f %f", o[0], o[1], o[2]);
        cases += 5;
    }
    lut3d_free(&l);
    free(t);
    if (failed) { printf("looks: FAILED\n"); return 1; }
    printf("looks: OK (%d cases)\n", cases);
    return 0;
}
