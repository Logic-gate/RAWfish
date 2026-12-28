/* Host test of android/photowhite.h: the dose against the curve it stands
 * for (cam_tone), the gains asked, and telling whether a photo took them.
 * gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -I android \
 *     android/tests/photowhite_test.c -lpthread -lm */
#include "photowhite.h"
#include "tests/camera_curve.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c, msg) do { if (c) printf("ok    %s\n", msg); else { printf("FAIL  %s\n", msg); ++fails; } } while (0)

int main(void)
{
    char msg[160];
    double e = 0, eo = 0, dim, sh;
    const double ks[2] = { 1.1402, 1 / 1.1402 };
    long vf[3][64], ph[3][64], zero[3][64];
    int i, j, c, ok;

    for (j = 0; j < 2; ++j) for (i = 1; i < 255; ++i) {        /* the real thing: the light undone, multiplied, the curve again */
        const double v = i / 255.0, t = cam_tone(ks[j] * cam_untone(v));
        e = fmax(e, fabs(v * pow(ks[j], tone_dose((float)v)) - t) * 255);
        eo = fmax(eo, fabs(v * pow(ks[j], 1 / 2.2) - t) * 255);
    }
    snprintf(msg, sizeof msg, "the dose follows the curve: %.1f level at most (one exponent for all: %.1f)", e, eo);
    CHECK(e < 1.5 && eo > 10, msg);
    CHECK(tone_dose(0) == 1.0f && tone_dose(1) == 0.0f && fabsf(tone_dose(0.5f) - 0.4625f) < 1e-3f, "1 at black, 0 at white");
    for (ok = 1, i = 1; i <= 255; ++i) if (tone_dose(i / 255.0f) > tone_dose((i - 1) / 255.0f) + 1e-4f) ok = 0;
    CHECK(ok, "it only goes down as the level rises");

    {
        const float base[4] = { 1.6f, 1, 1, 1.9f };
        const double warm[3] = { 1.14, 1, 1 / 1.14 }, mag[3] = { 1, 1 / 1.2, 1 };
        float g[4];
        pw_gains(base, warm, g, &dim);
        CHECK(dim == 1.0 && fabsf(g[0] - 1.824f) < 1e-3f && g[1] == 1 && fabsf(g[3] - 1.6667f) < 1e-3f, "warmer: red up, blue down, no gain under 1");
        pw_gains(base, mag, g, &dim);
        CHECK(fabs(dim - 1 / 1.2) < 1e-6 && fabsf(g[1] - 1) < 1e-6f && fabsf(g[0] - 1.92f) < 1e-3f, "magenta: red and blue up instead of green down, the exposure lowered");
    }

    memset(zero, 0, sizeof zero);
    for (c = 0; c < 3; ++c) for (i = 0; i < 64; ++i) vf[c][i] = (long)(1000 * exp(-(i - 22.0 - 3 * c) * (i - 22.0 - 3 * c) / 300)) + (i == 63 ? 500 : 0);
    for (j = 0; j < 4; ++j) {
        /* the photo: the viewfinder's histogram with a share of the white, half a stop darker */
        static const double part[4] = { 0, 0.5, 1, 1 };
        const double k[3] = { j == 3 ? 1.0 : 1.14, j == 3 ? 1 / 1.15 : 1.0, j == 3 ? 1.0 : 1 / 1.14 };
        memset(ph, 0, sizeof ph);
        for (c = 0; c < 3; ++c) for (i = 0; i < 64; ++i) {
            const double v = (4 * i + 1.5) / 255;
            int b = (int)(cam_tone(cam_untone(v) * pow(k[c], part[j]) * 0.7) * 255 / 4);
            ph[c][b > 63 ? 63 : b] += vf[c][i];
        }
        i = pw_share((const long (*)[64])vf, (const long (*)[64])ph, k, &sh);
        snprintf(msg, sizeof msg, "%s, %.0f %% taken: %.2f seen", j == 3 ? "tint 15" : "warmth 30", 100 * part[j], sh);
        CHECK(!i && fabs(sh - part[j]) < 0.25, msg);
    }
    {
        const double one[3] = { 1.005, 1, 1 / 1.005 }, k[3] = { 1.14, 1, 1 / 1.14 };
        CHECK(pw_share((const long (*)[64])vf, (const long (*)[64])vf, one, &sh) == -1 &&
              pw_share((const long (*)[64])zero, (const long (*)[64])vf, k, &sh) == -1, "cannot tell: a white too small, no viewfinder image");
    }
    {   /* a photo far brighter than the viewfinder (a long exposure): no verdict */
        const double k[3] = { 1.14, 1, 1 / 1.14 };
        memset(ph, 0, sizeof ph); memset(zero, 0, sizeof zero);
        for (c = 0; c < 3; ++c) for (i = 0; i < 64; ++i) { zero[c][i / 5] += vf[c][i]; ph[c][32 + i / 2] += vf[c][i]; }
        CHECK(pw_share((const long (*)[64])zero, (const long (*)[64])ph, k, &sh) == -1, "cannot tell: a photo far brighter");
    }
    printf(fails ? "photowhite: %d FAILED\n" : "photowhite: all OK\n", fails);
    return fails != 0;
}
