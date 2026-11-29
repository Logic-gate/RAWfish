/* tones_test.c -- host test of sailfish/tones.c (check-host.sh): the names
 * found back (sepia the first toner, patch 0611); strength 0 changes
 * nothing; each toner makes a
 * grey picture's mid grey their colour and keep black and white, the
 * tones in order; a split toning keeps black, white and the luminance,
 * and pushes the shadows and the lights towards their hues. */
#include "tones.h"

#include <math.h>
#include <stdio.h>

static int failed;
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failed = 1; } } while (0)
static float luma(const float c[3]) { return 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2]; }

int main(void)
{
    int i, k, cases = 0;
    float mid[3], o[3], sh[3], li[3];
    const float grey[3] = { 0.5f, 0.5f, 0.5f }, black[3] = { 0, 0, 0 }, white[3] = { 1, 1, 1 }, red[3] = { 0.8f, 0.2f, 0.1f };

    for (i = 0; i < TONES_KINDS; ++i) CHECK(tones_find(tones_name(i)) == i, "toner %d's name", i);
    for (i = 0; i < SPLITS_KINDS; ++i) CHECK(splits_find(splits_name(i)) == i, "split %d's name", i);
    CHECK(tones_find("nope") < 0 && splits_find("") < 0, "an unknown name found");
    cases += 4;

    CHECK(tones_find("sepia") == 0, "sepia not the first toner");
    tones_mid(tones_find("sepia"), mid);
    tones_duotone(mid, 0.0f, red, o);
    CHECK(o[0] == red[0] && o[1] == red[1] && o[2] == red[2], "strength 0 changed the colour");
    tones_duotone(mid, 1.0f, grey, o);
    CHECK(fabsf(o[0] - mid[0]) < 1e-5f && o[0] > o[1] && o[1] > o[2], "sepia's mid grey: %f %f %f", o[0], o[1], o[2]);
    cases += 2;
    for (i = 0; i < TONES_KINDS; ++i) {
        float a[3], b[3], prev = -1;
        tones_mid(i, mid);
        CHECK(fabsf(luma(mid) - 0.5f) < 0.03f, "toner %d's mid colour: luminance %f", i, luma(mid));
        tones_duotone(mid, 1.0f, black, a); tones_duotone(mid, 1.0f, white, b);
        CHECK(a[0] < 1e-6f && a[1] < 1e-6f && b[0] > 0.9999f && b[2] > 0.9999f, "toner %d moved black or white", i);
        for (k = 0; k <= 10; ++k) {
            float g[3] = { k / 10.0f, k / 10.0f, k / 10.0f };
            tones_duotone(mid, 1.0f, g, o);
            CHECK(luma(o) >= prev, "toner %d: the tones out of order at %d", i, k);
            prev = luma(o);
        }
        tones_duotone(mid, 1.0f, red, a); tones_duotone(mid, 1.0f, (const float[3]){ 0.3685f, 0.3685f, 0.3685f }, b);
        CHECK(fabsf(a[0] - b[0]) < 0.02f, "toner %d: not black and white first", i);
        cases += 4;
    }
    for (i = 0; i < SPLITS_KINDS; ++i) {
        float a[3], b[3], dark[3] = { 0.25f, 0.25f, 0.25f }, light[3] = { 0.75f, 0.75f, 0.75f };
        tones_split_pushes(i, sh, li);
        tones_split(sh, li, 1.0f, black, a); tones_split(sh, li, 1.0f, white, b);
        CHECK(a[0] == 0 && a[1] == 0 && a[2] == 0 && b[0] == 1 && b[1] == 1 && b[2] == 1, "split %d moved black or white", i);
        tones_split(sh, li, 1.0f, dark, a); tones_split(sh, li, 1.0f, light, b);
        CHECK(fabsf(luma(a) - 0.25f) < 1e-4f && fabsf(luma(b) - 0.75f) < 1e-4f, "split %d changed the luminance", i);
        for (k = 0; k < 3; ++k) {
            if (fabsf(sh[k]) > 0.05f) CHECK((a[k] - 0.25f) * sh[k] > 0.0f, "split %d: a shadow not towards its hue (%d)", i, k);
            if (fabsf(li[k]) > 0.05f) CHECK((b[k] - 0.75f) * li[k] > 0.0f, "split %d: a light not towards its hue (%d)", i, k);
        }
        cases += 4;
    }
    if (failed) { printf("tones: FAILED\n"); return 1; }
    printf("tones: OK (%d cases)\n", cases);
    return 0;
}
