/* devtone.h and devfinish.h, Develop's formulas: what darktable 4.6.1 itself gives for
 * the same colours and settings (kept here as numbers); the zones cover every light and
 * overlap as little as said; each slider acts on its zone and nowhere else; the local
 * contrast and the sharpness leave an even picture alone and an edge without a rim.
 * gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -O1 -I android \
 *     android/tests/devtone_test.c -lpthread -lm */
#include "devfinish.h"
#include <stdio.h>

static int fails;
#define CHECK(c, msg) do { if (c) printf("  %s: OK\n", msg); else { printf("  %s: FAILED (%s)\n", msg, #c); ++fails; } } while (0)

/* Linear sRGB in; out, for a contrast and a saturation of ours: darktable-cli 4.6.1,
 * "color balance rgb" (global chroma) then "sigmoid", its other settings by default. */
static const float in[12][3] = { { .0005f, .0005f, .0005f }, { .01f, .008f, .006f }, { .05f, .03f, .02f }, { .1845f, .1845f, .1845f }, { .2f, .35f, .1f }, { .3f, .15f, .08f },
                                 { .1f, .2f, .5f }, { .9f, .7f, .4f }, { 1.5f, 1.6f, 2.2f }, { 6, 5, 3.5f }, { .02f, .05f, .03f }, { 20, 20, 20 } };
static const struct { int contrast, saturation; float out[12][3]; } dt[] = {
    { 0, 0, { { 0.00024f, 0.00024f, 0.00024f }, { 0.00332f, 0.00254f, 0.00176f }, { 0.03008f, 0.01568f, 0.00848f }, { 0.18450f, 0.18450f, 0.18450f },
{ 0.20102f, 0.37333f, 0.08605f }, { 0.32217f, 0.14345f, 0.06007f }, { 0.09375f, 0.19819f, 0.51151f }, { 0.72782f, 0.61253f, 0.43960f }, { 0.84418f,
0.85298f, 0.90577f }, { 0.97909f, 0.96853f, 0.95269f }, { 0.00723f, 0.03125f, 0.01523f }, { 0.99620f, 0.99620f, 0.99620f } } },
    { -100, 0, { { 0.00252f, 0.00252f, 0.00252f }, { 0.02394f, 0.02015f, 0.01636f }, { 0.07815f, 0.05303f, 0.04047f }, { 0.18450f, 0.18450f, 0.18450f
}, { 0.18846f, 0.27102f, 0.13341f }, { 0.25577f, 0.15765f, 0.11187f }, { 0.14185f, 0.18902f, 0.33053f }, { 0.43698f, 0.38076f, 0.29644f }, {
0.53025f, 0.54041f, 0.60134f }, { 0.76724f, 0.73477f, 0.68606f }, { 0.04177f, 0.07726f, 0.05360f }, { 0.89012f, 0.89012f, 0.89012f } } },
    { 100, 0, { { 0.00017f, 0.00017f, 0.00017f }, { 0.00057f, 0.00047f, 0.00036f }, { 0.00710f, 0.00328f, 0.00137f }, { 0.18450f, 0.18450f, 0.18450f
}, { 0.24103f, 0.57350f, 0.01932f }, { 0.41104f, 0.14118f, 0.01529f }, { 0.01472f, 0.21698f, 0.82377f }, { 0.98693f, 0.87956f, 0.71852f }, {
0.99035f, 0.99130f, 0.99695f }, { 0.99988f, 0.99964f, 0.99926f }, { 0.00036f, 0.00811f, 0.00294f }, { 0.99998f, 0.99998f, 0.99998f } } },
    { 0, 50, { { 0.00024f, 0.00024f, 0.00024f }, { 0.00362f, 0.00250f, 0.00139f }, { 0.03515f, 0.01503f, 0.00497f }, { 0.18451f, 0.18449f, 0.18450f
}, { 0.15675f, 0.39565f, 0.00000f }, { 0.37626f, 0.13254f, 0.01881f }, { 0.02439f, 0.18519f, 0.66768f }, { 0.77242f, 0.58979f, 0.31590f }, {
0.83854f, 0.85071f, 0.92375f }, { 0.98379f, 0.96548f, 0.93801f }, { 0.00000f, 0.03443f, 0.01144f }, { 0.99620f, 0.99620f, 0.99620f } } },
    { 0, -60, { { 0.00024f, 0.00024f, 0.00024f }, { 0.00293f, 0.00260f, 0.00226f }, { 0.02322f, 0.01691f, 0.01376f }, { 0.18451f, 0.18450f, 0.18450f
}, { 0.26789f, 0.34108f, 0.21911f }, { 0.24146f, 0.16214f, 0.12516f }, { 0.16384f, 0.20310f, 0.32093f }, { 0.67447f, 0.63075f, 0.56518f }, {
0.85121f, 0.85514f, 0.87869f }, { 0.97423f, 0.97048f, 0.96486f }, { 0.01708f, 0.02719f, 0.02045f }, { 0.99620f, 0.99620f, 0.99620f } } },
};
static devt_t t;
static double level(double v) { return 255 * devt_encode(v); }
static void run(const devt_look_t *l, const float a[3], float o[3])
{
    devt_make(l, &t);
    devt_matrix(devt_to2020, a, o);
    devt_pixel(&t, o);
}
/* The light that is shown as the level d with the look at 0. */
static float light(double d) { const devt_curve_t c = devt_curve(DEVT_CONTRAST_0); return (float)devt_unsig(&c, devt_decode(d / 255)); }

/* The room between a zone's Luminosity slider and the next one's, in their points, at
 * the Contrast -100, -50, 0, 50, 100: 85 % of the engine's (devt_room), so that the tones
 * stay apart. HdrTuner.qml has the same table, which check-host.sh compares with this one. */
static const int ROOMS[5][DEVT_ZONES - 1] = {
    { 56, 48, 46, 79 },
    { 45, 38, 36, 64 },
    { 36, 29, 27, 49 },
    { 29, 22, 21, 32 },
    { 24, 18, 16, 22 }
};
static double slider_room(int contrast, int i)
{
    const int k = contrast >= 100 ? 3 : (contrast + 100) / 50;
    return ROOMS[k][i] + (ROOMS[k + 1][i] - ROOMS[k][i]) * ((contrast + 100) / 50.0 - k);
}

int main(int argc, char **argv)
{
    static uint8_t a[320 * 240], b[320 * 240];
    devt_look_t l, none;
    char msg[200];
    double worst, w[DEVT_ZONES], shared[DEVT_ZONES] = { 0 }, all[DEVT_ZONES] = { 0 };
    float o[3], p[3];
    int i, j, k, m, x, y, bad;
    if (argc > 1 && !strcmp(argv[1], "--rooms")) {               /* the table, as HdrTuner.qml writes it */
        for (k = 0; k < 5; ++k) printf("[%d, %d, %d, %d]%s", ROOMS[k][0], ROOMS[k][1], ROOMS[k][2], ROOMS[k][3], k < 4 ? ", " : "\n");
        return 0;
    }
    memset(&none, 0, sizeof none);
    for (k = 0; k < (int)(sizeof dt / sizeof dt[0]); ++k) {
        l = none; l.g[DEVT_CONTRAST] = dt[k].contrast; l.g[DEVT_SATURATION] = dt[k].saturation;
        for (worst = 0, i = 0; i < 12; ++i) {
            run(&l, in[i], o);
            for (m = 0; m < 3; ++m) worst = fmax(worst, fabs(level(o[m]) - level(dt[k].out[i][m])));
        }
        snprintf(msg, sizeof msg, "as darktable, contrast %+d, saturation %+d: %.1f levels of 255 away at most", l.g[DEVT_CONTRAST], l.g[DEVT_SATURATION], worst);
        CHECK(worst < (dt[k].saturation > 0 ? 9 : 2.5), msg);
    }

    /* the zones */
    for (bad = 0, i = 0; i <= 2550; ++i) {
        double s = 0;
        int in_it = 0;
        devt_weights(i / 10.0, w);
        for (k = 0; k < DEVT_ZONES; ++k) { s += w[k]; in_it += w[k] > 0; all[k] += w[k]; shared[k] += fmin(w[k], 1 - w[k]); }
        if (fabs(s - 1) > 1e-9 || in_it > 2) bad = 1;
    }
    CHECK(!bad, "the zones add up to 1 from black to white, two at most for a light");
    for (bad = 0, k = 0; k < DEVT_ZONES; ++k) if (shared[k] / all[k] > 0.27) bad = 1;
    snprintf(msg, sizeof msg, "shared with the neighbours: %.0f, %.0f, %.0f, %.0f, %.0f %%", 100 * shared[0] / all[0], 100 * shared[1] / all[1], 100 * shared[2] / all[2], 100 * shared[3] / all[3], 100 * shared[4] / all[4]);
    CHECK(!bad, msg);
    for (bad = 0, k = 0; k < DEVT_ZONES; ++k) for (m = 0; m < DEVT_Z_SHARPNESS; ++m) for (j = -40; j <= 40; j += 80) {
        l = none; l.z[k][m] = j;
        for (i = 4; i <= 254; i += 5) {
            const float g = light(i), c[3] = { g * 1.1f, g, g * 0.8f };
            double d = 0;
            run(&none, c, p); run(&l, c, o);
            devt_weights(level(devt_y(p)), w);                          /* (near enough: p is what is shown) */
            for (x = 0; x < 3; ++x) d = fmax(d, fabs(level(p[x]) - level(o[x])));
            devt_weights(i, w);
            if (w[k] <= 0 && d > 1.5 && fabs(i - devt_zone[k][0]) > 40 && fabs(i - devt_zone[k][1]) > 40) bad = 1;
            if (w[k] >= 1 && m != DEVT_Z_CONTRAST && m != DEVT_Z_SATURATION && m != DEVT_Z_TINT && i > 12 && i < 250 && d < 1) bad = 2;
        }
    }
    snprintf(msg, sizeof msg, "each slider moves its zone, and no other (%d)", bad);
    CHECK(!bad, msg);
    {   /* the tones stay in order, whatever the five luminosities and the curve's contrast */
        double down = 0;
        for (j = 0; j < 3 * 243; ++j) {
            double top = -1;
            l = none; l.g[DEVT_CONTRAST] = (j / 243 - 1) * 100;
            for (i = j % 243, k = 0; k < DEVT_ZONES; ++k, i /= 3) l.z[k][DEVT_Z_LIGHT] = (i % 3 - 1) * 100;
            devt_make(&l, &t);
            for (i = 1; i <= 255; ++i) {
                const float g = (float)(i < 255 ? light(i) : 32);
                float q[3] = { g, g, g };
                devt_pixel(&t, q);
                down = fmax(down, top - level(q[1])); top = fmax(top, level(q[1]));
            }
        }
        snprintf(msg, sizeof msg, "243 extreme settings at three contrasts: no tone passes a lighter one (%.2f level)", down);
        CHECK(down < 0.1, msg);
    }
    {   /* the sliders' own rooms (ROOMS, the table of HdrTuner.qml): inside the engine's at
         * every contrast, so that what they push is taken as it is */
        double least = 1, most = 0;
        for (j = -100; j <= 100; ++j) {
            const devt_curve_t c = devt_curve(DEVT_CONTRAST_0 * exp2(j / 100.0));
            for (i = 0; i < DEVT_ZONES - 1; ++i) {
                const double part = slider_room(j, i) * DEVT_Z_EV / 100 / devt_room(&c, i);
                least = fmin(least, part); most = fmax(most, part);
            }
        }
        snprintf(msg, sizeof msg, "the sliders push within the engine's room: %.0f to %.0f %% of it", 100 * least, 100 * most);
        CHECK(least > 0.7 && most < 0.96, msg);
        for (least = 1e9, k = 0; k < DEVT_ZONES; ++k) for (j = -100; j <= 100; j += 200) {
            const devt_curve_t c = devt_curve(DEVT_CONTRAST_0);
            double ev[DEVT_ZONES] = { 0 }, was[DEVT_ZONES];
            ev[k] = j;                           /* one slider at its end, the others pushed by it, as HdrTuner.qml does */
            for (i = k + 1; i < DEVT_ZONES; ++i) ev[i] = fmax(ev[i], ev[i - 1] - slider_room(0, i - 1));
            for (i = k - 1; i >= 0; --i) ev[i] = fmin(ev[i], ev[i + 1] + slider_room(0, i));
            for (i = 0; i < DEVT_ZONES; ++i) was[i] = ev[i] = ev[i] * DEVT_Z_EV / 100;
            devt_hold(&c, ev);
            for (i = 0; i < DEVT_ZONES; ++i) least = fmin(least, -fabs(ev[i] - was[i]));
        }
        CHECK(least > -1e-9, "a slider at its end, its neighbours pushed: the engine changes nothing");
    }
    {   /* the zones are the photo's before the exposure: two stops under, its whites answer the whites' slider alone */
        double by[2] = { 0, 0 };
        for (k = 0; k < 2; ++k) {
            const float g = light(248) / 4;                        /* the exposure, made before devt_pixel */
            const float q[3] = { g, g, g };
            l = none; l.g[DEVT_EXPOSURE] = -20; run(&l, q, p);
            l.z[k ? DEVT_MIDS : DEVT_WHITES][DEVT_Z_LIGHT] = -20; run(&l, q, o);
            by[k] = level(p[1]) - level(o[1]);
        }
        snprintf(msg, sizeof msg, "a white brought down to %.0f by the exposure: the whites move it (%.0f levels), the mids do not (%.1f)", level(p[1]), by[0], by[1]);
        CHECK(by[0] > 10 && fabs(by[1]) < 0.1, msg);

    }
    {   /* pure white, in a window three stops over: reached too */
        const float c[3] = { 8, 8, 8 };
        l = none; l.z[DEVT_WHITES][DEVT_Z_LIGHT] = -100; l.z[DEVT_WHITES][DEVT_Z_TEMPERATURE] = -100;
        run(&none, c, p); run(&l, c, o);
        snprintf(msg, sizeof msg, "the brightest light is the whites' too: %.0f %.0f %.0f to %.0f %.0f %.0f", level(p[0]), level(p[1]), level(p[2]), level(o[0]), level(o[1]), level(o[2]));
        CHECK(level(o[0]) < level(p[0]) - 3 && o[2] > o[0], msg);
    }
    {   /* the highlights' contrast: a step there wider, one in the shadows the same */
        double s0, s1, h0, h1;
        l = none; l.z[DEVT_HIGHLIGHTS][DEVT_Z_CONTRAST] = 50;
#define STEP(look, u, v, r) do { float q[3] = { light(v), light(v), light(v) }; run(look, q, o); r = level(o[1]); q[0] = q[1] = q[2] = light(u); run(look, q, o); r -= level(o[1]); } while (0)
        STEP(&none, 185, 210, h0); STEP(&l, 185, 210, h1); STEP(&none, 48, 68, s0); STEP(&l, 48, 68, s1);
        snprintf(msg, sizeof msg, "contrast in the highlights alone: %.0f to %.0f levels, in the shadows %.0f to %.0f", h0, h1, s0, s1);
        CHECK(h1 > 1.25 * h0 && fabs(s1 - s0) < 0.5, msg);
    }
    for (bad = 0, j = 0; j < 400; ++j) {         /* any setting, any light: a number between 0 and 1 */
        for (i = 0; i < DEVT_N; ++i) { int lo, hi; devt_limits(i, &lo, &hi); *(i < DEVT_GLOBALS ? &l.g[i] : &l.z[(i - DEVT_GLOBALS) / 6][(i - DEVT_GLOBALS) % 6]) = j % 3 ? lo + (j * 7919 + i * 104729) % (hi - lo + 1) : (j * 31 + i * 17) % 2 ? lo : hi; }
        if (!devt_ok(&l)) bad = 1;
        devt_make(&l, &t);
        for (i = 0; i < 60; ++i) {
            float c[3] = { (float)exp2((i % 17) - 12.0), (float)exp2((i % 13) - 9.0), (float)((i * 37 % 11) * 0.7 - 0.3) };
            devt_pixel(&t, c);
            for (m = 0; m < 3; ++m) if (!(c[m] >= 0 && c[m] <= 1)) bad = 1;
        }
    }
    CHECK(!bad, "400 settings, the extreme ones too: always a colour");
    l = none; l.z[2][1] = 101;
    CHECK(!devt_ok(&l) && devt_ok(&none), "a setting out of its limits: told");

    /* the finish */
    l = none; l.g[DEVT_LOCAL] = 100; l.g[DEVT_SHARPNESS] = 100;
    memset(a, 90, sizeof a);
    CHECK(devf_apply(a, 320, 240, &l, 1, 2) == 0 && a[0] == 90 && a[320 * 120 + 160] == 90 && a[320 * 240 - 1] == 90, "an even picture: left as it is");
    for (y = 0; y < 240; ++y) for (x = 0; x < 320; ++x) a[y * 320 + x] = (uint8_t)((x < 160 ? 60 : 200) + 6 * sin(x / 2.0) * sin(y / 2.0));
    memcpy(b, a, sizeof a);
    l = none; l.g[DEVT_LOCAL] = 50;
    CHECK(devf_apply(b, 320, 240, &l, 1, 3) == 0, "local contrast at 50");
    {
        double t0 = 0, t1 = 0, m0 = 0, m1 = 0, rim = 0;
        for (y = 40; y < 200; ++y) for (x = 40; x < 120; ++x) { m0 += a[y * 320 + x]; m1 += b[y * 320 + x]; }
        m0 /= 12800; m1 /= 12800;
        for (y = 40; y < 200; ++y) for (x = 40; x < 120; ++x) { t0 += fabs(a[y * 320 + x] - m0); t1 += fabs(b[y * 320 + x] - m1); }
        for (y = 40; y < 200; ++y) for (x = 150; x < 158; ++x) rim += b[y * 320 + x] - a[y * 320 + x];
        snprintf(msg, sizeof msg, "  its texture x %.2f, its mean %.0f to %.0f, along the edge %+.1f", t1 / t0, m0, m1, rim / 1280);
        CHECK(t1 > 1.3 * t0 && fabs(m1 - m0) < 3 && fabs(rim / 1280) < 6, msg);
    }
    memcpy(b, a, sizeof a);
    l = none; l.z[DEVT_HIGHLIGHTS][DEVT_Z_SHARPNESS] = 60;
    devf_apply(b, 320, 240, &l, 1, 2);
    for (bad = 0, k = 0, y = 20; y < 220; ++y) for (x = 20; x < 300; ++x) { if (x < 150 && a[y * 320 + x] != b[y * 320 + x]) bad = 1; if (x > 170 && a[y * 320 + x] != b[y * 320 + x]) ++k; }
    snprintf(msg, sizeof msg, "sharpness in the highlights alone: %d pixels there, none in the shadows (%d)", k, bad);
    CHECK(!bad && k > 5000, msg);
    l = none;
    memcpy(b, a, sizeof a);
    CHECK(devf_apply(b, 320, 240, &l, 1, 2) == 0 && !memcmp(a, b, sizeof a), "at 0: nothing done");
    printf(fails ? "devtone: %d FAILED\n" : "devtone: darktable's formulas, five zones (OK)\n", fails);
    return fails != 0;
}
