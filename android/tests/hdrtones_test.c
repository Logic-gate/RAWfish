/* The five tones (hdrtones.h): at 0 nothing changes; whatever the sliders, the
 * curve rises and keeps black and white; each tone acts on itself, less on its
 * neighbours, not beyond; greys stay grey but for the warmth and the tint. */
#include "../hdrtones.h"
#include <stdio.h>
#include <stdlib.h>
static int fails;
#define CHECK(c, what) do { if (c) printf("  %s: OK\n", what); else { printf("  %s: FAILED (%s)\n", what, #c); fails = 1; } } while (0)
static const float lum[3] = { 0.299f, 0.587f, 0.114f };
static hdrt_t h;
static float grey(float y) { float o[3] = { y, y, y }; return hdrt_apply(&h, lum, o, y); }
int main(void)
{
    static const char *const name[] = { "blacks", "shadows", "mids", "highlights", "whites" };
    int v[HDRT_TONES][HDRT_VALUES] = { { 0 } }, i, k, n, bad = 0;
    float least = 9, most = 0, o[3];
    char text[200];
    CHECK(!hdrt_active(v), "all at 0: not run");
    hdrt_make(v, &h);
    for (i = 0; i <= 255; ++i) if (fabsf(grey(i / 255.0f) * 255 - i) > 0.02f) bad = 1;
    CHECK(!bad, "all at 0: nothing changes");
    srand(1);
    for (n = 0, bad = 0; n < 3000; ++n) {
        for (i = 0; i < HDRT_TONES; ++i) for (k = 0; k < HDRT_VALUES; ++k) {
            const int m = k == HDRT_WARMTH || k == HDRT_TINT ? 50 : 100;
            v[i][k] = n % 3 == 0 ? (rand() % 2 ? m : -m) : rand() % (2 * m + 1) - m;
        }
        hdrt_make(v, &h);
        for (i = 0; i < HDRT_N; ++i) {
            const float s = (h.t[i + 1].y - h.t[i].y) * HDRT_N;
            if (s < least) least = s;
            if (s > most) most = s;
            if (!(h.t[i].r > 0.5f && h.t[i].r < 2 && h.t[i].s >= 0 && h.t[i].s <= 2)) bad = 1;
        }
        if (h.t[0].y != 0 || fabsf(h.t[HDRT_N].y - 1) > 1e-6f) bad = 1;
    }
    snprintf(text, sizeof text, "3000 settings, the extreme ones too: the curve rises everywhere (slope %.2f to %.1f), black and white kept", least, most);
    CHECK(!bad && least > 0.1f, text);
    for (k = 0; k < HDRT_TONES; ++k) {
        float far = 0;
        memset(v, 0, sizeof v);
        v[k][HDRT_LIGHT] = 40; v[k][HDRT_SATURATION] = -100;
        hdrt_make(v, &h);
        for (i = 0; i <= 255; ++i) {
            const float y = i / 255.0f;
            if ((k > 1 && y < hdrt_centre[k - 2] - 0.04f) || (k < 3 && y > hdrt_centre[k + 2] + 0.04f)) far = fmaxf(far, fabsf(grey(y) - y));
        }
        o[0] = hdrt_centre[k] * 1.1f > 1 ? 1 : hdrt_centre[k] * 1.1f; o[1] = hdrt_centre[k]; o[2] = hdrt_centre[k] * 0.9f;
        hdrt_apply(&h, lum, o, lum[0] * o[0] + lum[1] * o[1] + lum[2] * o[2]);
        snprintf(text, sizeof text, "%s: +40 takes %.0f to %.0f, nothing beyond its neighbours, its colour gone at -100", name[k], hdrt_centre[k] * 255, grey(hdrt_centre[k]) * 255);
        CHECK(grey(hdrt_centre[k]) > hdrt_centre[k] + 0.01f && (k == 4 || grey(hdrt_centre[k + 1]) - hdrt_centre[k + 1] < grey(hdrt_centre[k]) - hdrt_centre[k] + 0.03f) && far < 1e-4f && fabsf(o[0] - o[2]) < 0.02f, text);
    }
    memset(v, 0, sizeof v);
    v[HDRT_MIDS][HDRT_WARMTH] = 20; v[HDRT_WHITES][HDRT_WARMTH] = 50;
    hdrt_make(v, &h);
    o[0] = o[1] = o[2] = 0.42f;
    k = fabsf(hdrt_apply(&h, lum, o, 0.42f) - 0.42f) < 1e-3f && o[0] > o[1] && o[1] > o[2];
    o[0] = o[1] = o[2] = 1;
    hdrt_apply(&h, lum, o, 1);
    CHECK(k && o[0] == 1 && o[2] == 1, "warmer mids: as light as before; pure white stays white");
    printf(fails ? "hdrtones: FAILED\n" : "hdrtones: each tone by itself, never inverted (OK)\n");
    return fails;
}
