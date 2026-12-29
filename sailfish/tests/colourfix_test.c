/* colourfix_test.c -- the colour shading fix of our JPG (colourfix.c):
 * reading the description, the factors, and the correction of a frame.
 * Host-only (check-host.sh). */
#include "colourfix.h"
#include "../../android/tests/camera_curve.h"   /* the curve the doses stand for */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

/* A w x h frame of one colour (Y, U, V). */
static void frame(ir_yuv_t *f, int w, int h, int y, int u, int v)
{
    memset(f, 0, sizeof *f);
    f->w = w; f->h = h;
    f->y = malloc((size_t)w * h); f->u = malloc((size_t)w * h / 4); f->v = malloc((size_t)w * h / 4);
    memset(f->y, y, (size_t)w * h); memset(f->u, u, (size_t)w * h / 4); memset(f->v, v, (size_t)w * h / 4);
}
static void unframe(ir_yuv_t *f) { free(f->y); free(f->u); free(f->v); }
/* R' - B' at pixel (x, y): > 0 warmer / redder. */
static int red_minus_blue(const ir_yuv_t *f, int x, int y)
{
    const int u = f->u[(y / 2) * (f->w / 2) + x / 2] - 128, v = f->v[(y / 2) * (f->w / 2) + x / 2] - 128;
    return (int)lround(1.402 * v - 1.772 * u);
}

static const char *const k_jp2 =
    "red=+17.9,+16.4,+12.4,+6.5,+1.1,-1.9,-2.6,-2.0,-1.8,-0.5 strength=50 warmth=10 array=4096x3072";

int main(void)
{
    colourfix_t cf;
    char err[160];
    float kr, kb, kl;
    ir_yuv_t f;

    /* reading */
    CHECK(colourfix_parse(k_jp2, &cf, err, sizeof err) == 0, "the JP2's description: %s", err);
    CHECK(cf.on && cf.rings == 10 && cf.strength == 50 && cf.warmth == 10 && cf.aw == 4096 && cf.ah == 3072, "fields read");
    CHECK(colourfix_parse("red=5", &cf, err, sizeof err) != 0 && !cf.on, "one ring refused");
    CHECK(colourfix_parse("red=5,x", &cf, err, sizeof err) != 0, "a bad number refused");
    CHECK(colourfix_parse("warmth=60", &cf, err, sizeof err) != 0, "warmth out of range refused");
    CHECK(colourfix_parse("strength=101", &cf, err, sizeof err) != 0, "strength out of range refused");
    CHECK(colourfix_parse("hue=3", &cf, err, sizeof err) != 0 && strstr(err, "unknown"), "an unknown word refused");
    CHECK(colourfix_parse("tint=60", &cf, err, sizeof err) != 0, "tint out of range refused");
    CHECK(colourfix_parse("tint=-10", &cf, err, sizeof err) == 0 && cf.on && cf.tint == -10, "a tint alone: something to do");
    CHECK(colourfix_parse("array=4096", &cf, err, sizeof err) != 0, "a bad array refused");
    {   /* light=: the red cast alone follows the light, not the white nor the vignetting */
        static const char *const bad[] = { "light=3600", "light=5000,3600", "light=3600,3600", "light=10,5000", "light=nan,5000" };
        char words[600];
        colourfix_t full, l, back;
        size_t i;
        const char *spec = "red=20,10,0 strength=80 light=3600,5000 warmth=10 vig=100,60";
        for (i = 0; i < sizeof bad / sizeof bad[0]; ++i) CHECK(colourfix_parse(bad[i], &l, err, sizeof err) != 0, "refused: %s", bad[i]);
        CHECK(colourfix_parse(spec, &full, err, sizeof err) == 0, "light read: %s", err);
        CHECK(colourfix_share(&full, 0, 0) == 1 && colourfix_share(&full, 3000, 1) == 0 && colourfix_share(&full, 3600, 0) == 0 &&
              colourfix_share(&full, 5000, 0) == 1 && colourfix_share(&full, 9000, 1) == 1, "in full above, none below, in full when unknown");
        CHECK(fabs(colourfix_share(&full, 2.0 / (1.0 / 3600 + 1.0 / 5000), 0) - 0.5) < 1e-9, "half way in mireds");
        l = full; colourfix_light(&l, 3500, 0);
        CHECK(fabsf(l.red_lut[0] - l.red_white) < 1e-6f && l.blue == full.blue && l.lum_lut[200] == full.lum_lut[200], "an LED: no red fix, the rest unchanged");
        colourfix_light(&l, 5500, 0);
        CHECK(l.red_lut[0] == full.red_lut[0] && l.red_lut[100] == full.red_lut[100], "daylight again: the whole fix again");
        colourfix_words(&full, words, sizeof words);
        CHECK(colourfix_parse(words, &back, err, sizeof err) == 0 && back.light_lo == 3600 && back.light_hi == 5000, "light read back: %s", words);
        colourfix_parse("red=20,0", &l, err, sizeof err);
        CHECK(colourfix_share(&l, 3000, 0) == 1, "without light=: whatever the light");
        /* sun=: a strength of its own, in proportion to the sun's share */
        CHECK(colourfix_parse("red=20,20 strength=80 light=3600,5000 sun=100", &full, err, sizeof err) == 0 && full.sun == 100, "sun read: %s", err);
        CHECK(fabs(colourfix_share(&full, 4600, 1) - 1.25) < 1e-9, "the sun: 100 instead of 80");
        CHECK(fabs(colourfix_share(&full, 5000, 0.5) - 1.125) < 1e-9, "half the sun: half way");
        l = full; colourfix_light(&l, 4600, 1);
        colourfix_parse("red=20,20 strength=100", &back, err, sizeof err);
        CHECK(fabsf(l.red_lut[0] - back.red_lut[0]) < 1e-6f, "the tables of strength 100");
        colourfix_words(&full, words, sizeof words);
        CHECK(colourfix_parse(words, &back, err, sizeof err) == 0 && back.sun == 100, "sun read back: %s", words);
        CHECK(colourfix_parse("sun=101", &back, err, sizeof err) != 0, "sun out of range refused");
    }
    CHECK(colourfix_parse("", &cf, err, sizeof err) == 0 && !cf.on, "empty: nothing to do");
    CHECK(colourfix_parse("red=10,0 strength=0", &cf, err, sizeof err) == 0 && !cf.on, "strength 0: nothing to do");

    /* the factors: half the centre's +17.9 % removed, half the edge's -2 % given back, the warmth */
    colourfix_parse("red=+17.9,+16.4,+12.4,+6.5,+1.1,-1.9,-2.6,-2.0,-1.8,-0.5 strength=50", &cf, err, sizeof err);
    colourfix_factors(&cf, 0.0f, &kr, &kb, &kl);
    CHECK(fabsf(kr - (float)pow(pow(1.179, -0.5), 1 / 2.2)) < 0.002f && fabsf(kb - 1.0f) < 1e-6f, "centre: kr %.4f kb %.4f", kr, kb);
    colourfix_factors(&cf, 0.65f * 0.65f, &kr, &kb, &kl);
    CHECK(kr > 1.0f && kr < 1.01f, "edge (r 0.65): a little red back, kr %.4f", kr);
    colourfix_parse("warmth=10", &cf, err, sizeof err);
    colourfix_factors(&cf, 0.5f, &kr, &kb, &kl);
    CHECK(fabsf(kr * kr / 1.0f - (float)pow(sqrt(1.1), 2 / 2.2)) < 0.002f && fabsf(kb - (float)pow(1 / sqrt(1.1), 1 / 2.2)) < 1e-4f,
          "warmth 10: kr %.4f kb %.4f", kr, kb);
    {   /* in linear light, R/B grows by 10 % */
        const double lr = pow(kr, 2.2), lb = pow(kb, 2.2);
        CHECK(fabs(lr / lb - 1.10) < 0.002, "warmth 10: linear R/B x %.4f", lr / lb);
    }

    /* a grey frame: the centre less red, the edge a little redder, the brightness kept */
    colourfix_parse(k_jp2, &cf, err, sizeof err);
    cf.warmth = 0; cf.aw = 0;                                   /* the frame is the array, no warmth */
    colourfix_parse("red=+17.9,+16.4,+12.4,+6.5,+1.1,-1.9,-2.6,-2.0,-1.8,-0.5 strength=50", &cf, err, sizeof err);
    frame(&f, 400, 300, 128, 128, 128);
    CHECK(colourfix_apply_yuv(&cf, NULL, &f) == 0, "applied");
    CHECK(red_minus_blue(&f, 200, 150) < -3, "centre turned bluer/greener: %d", red_minus_blue(&f, 200, 150));
    CHECK(red_minus_blue(&f, 200 + 130, 150) >= 0, "edge not less red: %d", red_minus_blue(&f, 330, 150));
    CHECK(abs((int)f.y[150 * 400 + 200] - 128) <= 3, "centre brightness about kept: %d", f.y[150 * 400 + 200]);
    unframe(&f);

    /* white stays white */
    frame(&f, 64, 48, 255, 128, 128);
    colourfix_parse(k_jp2, &cf, err, sizeof err);
    colourfix_apply_yuv(&cf, NULL, &f);
    CHECK(f.y[24 * 64 + 32] == 255 && f.u[12 * 32 + 16] == 128 && f.v[12 * 32 + 16] == 128, "white unchanged");
    unframe(&f);

    /* warmth only: a grey frame warmer everywhere */
    frame(&f, 64, 48, 120, 128, 128);
    colourfix_parse("warmth=10", &cf, err, sizeof err);
    colourfix_apply_yuv(&cf, NULL, &f);
    CHECK(red_minus_blue(&f, 2, 2) > 2 && red_minus_blue(&f, 32, 24) > 2, "warmer: %d %d", red_minus_blue(&f, 2, 2), red_minus_blue(&f, 32, 24));
    unframe(&f);

    /* effect=: the white as strong as a camera's own (a power of its
     * gains); not in the gains asked, kept by the words */
    {
        colourfix_t one, two;
        double g1, g2, g3;
        char words[400];
        colourfix_parse("warmth=40 tint=4", &one, err, sizeof err);
        CHECK(colourfix_parse("warmth=40 tint=4 effect=200", &two, err, sizeof err) == 0, "effect read: %s", err);
        CHECK(fabsf(two.blue - one.blue * one.blue) < 1e-5f && fabsf(two.green - one.green * one.green) < 1e-5f &&
              fabsf(two.red_lut[9] - one.red_lut[9] * one.red_lut[9]) < 1e-5f, "effect 200: each factor squared");
        colourfix_gains(&two, &g1, &g2, &g3);
        CHECK(fabs(g1 * g1 - 1.4) < 1e-9 && fabs(g2 * 1.04 - 1) < 1e-9, "the gains asked are without the effect");
        colourfix_words(&two, words, sizeof words);
        CHECK(colourfix_parse(words, &one, err, sizeof err) == 0 && one.effect == 200 && one.blue == two.blue, "effect read back: %s", words);
        CHECK(colourfix_parse("effect=99", &one, err, sizeof err) != 0, "effect under 100 refused");
    }

    /* each level its dose (patch 0677): against the light itself warmed
     * before the curve (cam_tone), at six levels; and in two halves
     * (colourfix_split) as in one */
    {
        static const int lev[6] = { 12, 30, 80, 160, 205, 235 };
        int i;
        for (i = 0; i < 6; ++i) {
            colourfix_t white, rest;
            const double x = cam_untone(lev[i] / 255.0), k = pow(1.3, 0.25) * pow(1.3, 0.25);
            const int want = (int)lround(255 * (cam_tone(x * k) - cam_tone(x / k)));
            int got, got2;
            frame(&f, 64, 48, lev[i], 128, 128);
            colourfix_parse("warmth=30", &cf, err, sizeof err);
            colourfix_apply_yuv(&cf, NULL, &f);
            got = red_minus_blue(&f, 32, 24);
            unframe(&f);
            CHECK(abs(got - want) <= 2, "warmth 30 at level %d: red - blue %d, %d before the curve", lev[i], got, want);
            frame(&f, 64, 48, lev[i], 128, 128);
            colourfix_parse("red=5,0 warmth=30 vig=100,60", &cf, err, sizeof err);
            colourfix_split(&cf, &white, &rest);
            CHECK(white.on && rest.on && white.warmth == 30 && !white.rings && !white.vig_rings && !rest.warmth && rest.rings == 2, "split");
            colourfix_apply_yuv(&white, NULL, &f); colourfix_apply_yuv(&rest, NULL, &f);
            got = f.y[24 * 64 + 32]; got2 = red_minus_blue(&f, 32, 24);
            unframe(&f);
            frame(&f, 64, 48, lev[i], 128, 128);
            colourfix_apply_yuv(&cf, NULL, &f);
            CHECK(abs(got - f.y[24 * 64 + 32]) <= 2 && abs(got2 - red_minus_blue(&f, 32, 24)) <= 4, "level %d: split %d %d, whole %d %d", lev[i], got, got2, f.y[24 * 64 + 32], red_minus_blue(&f, 32, 24));
            unframe(&f);
        }
        colourfix_parse("warmth=30", &cf, err, sizeof err);
        { colourfix_t white, rest; colourfix_split(&cf, &white, &rest); CHECK(white.on && !rest.on, "a white alone: nothing else left"); }
    }

    /* dark=: the cast alone (not the warmth) stronger in the dark tones, as
     * before in the light ones; read back from the words */
    {
        static const int lev[3] = { 50, 70, 160 };
        colourfix_t one, more;
        char words[400];
        int i;
        colourfix_parse("red=20,20 strength=50 warmth=10", &one, err, sizeof err);
        CHECK(colourfix_parse("red=20,20 strength=50 dark=300 warmth=10", &more, err, sizeof err) == 0 && more.dark == 300, "dark read: %s", err);
        colourfix_words(&more, words, sizeof words);
        CHECK(colourfix_parse(words, &cf, err, sizeof err) == 0 && cf.dark == 300, "dark read back: %s", words);
        for (i = 0; i < 3; ++i) {
            double k[2];
            int n;
            for (n = 0; n < 2; ++n) {
                double sum = 0;
                int q;
                frame(&f, 64, 48, lev[i], 128, 128);
                colourfix_apply_yuv(n ? &more : &one, NULL, &f);
                for (q = 0; q < 64 * 48; ++q) sum += f.y[q] + 1.402 * (f.v[(q / 64 / 2) * 32 + (q % 64) / 2] - 128);
                k[n] = log(sum / (64 * 48) / lev[i]) / tone_dose(lev[i] / 255.0f);
                unframe(&f);
            }
            /* the red's gain on the light: warmth / 2, less the cast's half, once or three times */
            CHECK(fabs(k[0] - (log(1.1) / 2 - log(1.2) / 2)) < 0.02, "level %d: %.3f", lev[i], k[0]);
            CHECK(fabs(k[1] - (log(1.1) / 2 - (lev[i] > 140 ? 1 : 3) * log(1.2) / 2)) < 0.03, "level %d, dark=300: %.3f", lev[i], k[1]);
        }
        CHECK(colourfix_parse("dark=90", &cf, err, sizeof err) != 0, "dark under 100 refused");
        CHECK(colourfix_dark(0.2f) == 1.0f && colourfix_dark(0.6f) == 0.0f && fabsf(colourfix_dark(0.425f) - 0.5f) < 1e-5f, "where it counts");
    }

    /* the tint: + magenta (green down), - green (green up); a later word
     * replaces an earlier one (the user's warmth after the profile's) */
    frame(&f, 64, 48, 120, 128, 128);
    colourfix_parse("tint=20", &cf, err, sizeof err);
    colourfix_apply_yuv(&cf, NULL, &f);
    {
        const int u = f.u[12 * 32 + 16] - 128, v = f.v[12 * 32 + 16] - 128;
        const double g = f.y[24 * 64 + 32] - 0.344136 * u - 0.714136 * v;
        CHECK(g < 118.0 && red_minus_blue(&f, 32, 24) == 0, "tint 20: green %.1f below 120, red = blue (%d)", g, red_minus_blue(&f, 32, 24));
    }
    unframe(&f);
    CHECK(colourfix_parse("warmth=30 tint=5 warmth=-30 tint=0", &cf, err, sizeof err) == 0 && cf.warmth == -30 && cf.tint == 0,
          "the last word wins: warmth %d tint %d", cf.warmth, cf.tint);
    {
        /* the DNG's gains: -30 undoes +30, the tint on green alone */
        double r1, g1, b1, r2, g2, b2;
        colourfix_parse("warmth=30 tint=20", &cf, err, sizeof err);
        colourfix_gains(&cf, &r1, &g1, &b1);
        colourfix_parse("warmth=-30 tint=-20", &cf, err, sizeof err);
        colourfix_gains(&cf, &r2, &g2, &b2);
        CHECK(fabs(r1 / b1 - 1.30) < 1e-9 && fabs(r1 * r2 - 1.0) < 1e-9 && fabs(b1 * b2 - 1.0) < 1e-9,
              "warmth 30: R/B x %.4f, undone by -30 (%.4f %.4f)", r1 / b1, r1 * r2, b1 * b2);
        CHECK(fabs(g1 - 1.0 / 1.2) < 1e-9 && fabs(g1 * g2 - 1.0) < 1e-9, "tint 20: green x %.4f, undone by -20", g1);
        colourfix_parse("", &cf, err, sizeof err);
        colourfix_gains(&cf, &r1, &g1, &b1);
        CHECK(r1 == 1.0 && g1 == 1.0 && b1 == 1.0, "off: gains 1");
    }

    /* the field: a frame showing the array's top-left quarter has its
     * bottom-right corner at the array's centre (the reddest place, so the
     * most corrected) */
    frame(&f, 200, 150, 128, 128, 128);
    colourfix_parse(k_jp2, &cf, err, sizeof err);
    cf.warmth = 0;
    colourfix_parse("red=+17.9,+16.4,+12.4,+6.5,+1.1,-1.9,-2.6,-2.0,-1.8,-0.5 strength=50 array=4096x3072", &cf, err, sizeof err);
    {
        const int32_t field[4] = { 0, 0, 2048, 1536 };
        colourfix_apply_yuv(&cf, field, &f);
        CHECK(red_minus_blue(&f, 198, 148) < red_minus_blue(&f, 1, 1) - 3, "the array's centre in the frame's corner: %d vs %d",
              red_minus_blue(&f, 198, 148), red_minus_blue(&f, 1, 1));
    }
    unframe(&f);

    /* the viewfinder's polynomial follows the table; the words read back */
    {
        double c[8], e;
        colourfix_t back;
        char words[400];
        colourfix_parse(k_jp2, &cf, err, sizeof err);
        e = colourfix_poly(&cf, c);
        CHECK(e >= 0.0 && e < 0.002, "polynomial error %.5f", e);
        colourfix_words(&cf, words, sizeof words);
        CHECK(colourfix_parse(words, &back, err, sizeof err) == 0 && back.rings == 10 && back.strength == 50 &&
              back.warmth == 10 && back.aw == 4096 && fabsf(back.red_pct[0] - 17.9f) < 0.01f, "words read back: %s", words);
        colourfix_parse("red=5,0 vig=100,60 vignette=40 pivot=30", &cf, err, sizeof err);
        colourfix_words(&cf, words, sizeof words);
        CHECK(colourfix_parse(words, &back, err, sizeof err) == 0 && back.vig_rings == 2 && back.vignette == 40 && back.pivot == 30 &&
              fabsf(back.vig_pct[1] - 60.0f) < 0.01f, "vignetting words read back: %s", words);
        memset(&back, 0, sizeof back);
        CHECK(colourfix_poly(&back, c) < 0.0, "off: no polynomial");
    }

    /* the vignetting (patch 0627): the darkest place kept, the centre
     * darkened by fall^strength, never brightened; a grey frame darker in
     * the middle than at the corner, the corner unchanged */
    {
        double c[8];
        CHECK(colourfix_parse("vig=100,98.6,95.4,91.0,85.5,79.2,72.5,66.2,61.3,57.0 vignette=50 pivot=100", &cf, err, sizeof err) == 0 && cf.on,
              "vignetting read: %s", err);
        colourfix_factors(&cf, 0.0f, &kr, &kb, &kl);
        CHECK(fabsf(kl - (float)pow(pow(0.57, 0.5), 1 / 2.2)) < 0.003f && kr == 1.0f && kb == 1.0f, "centre: kl %.4f", kl);
        colourfix_factors(&cf, 1.0f, &kr, &kb, &kl);
        CHECK(fabsf(kl - 1.0f) < 1e-4f, "corner kept: kl %.4f", kl);
        colourfix_factors(&cf, 0.25f, &kr, &kb, &kl);
        CHECK(kl < 1.0f && kl > (float)pow(pow(0.57, 0.5), 1 / 2.2), "half way between: kl %.4f", kl);
        CHECK(colourfix_poly_lum(&cf, c) < 0.002, "the vignetting's polynomial");
        frame(&f, 400, 300, 128, 128, 128);
        colourfix_apply_yuv(&cf, NULL, &f);
        CHECK(f.y[150 * 400 + 200] < 120 && f.y[0] >= 127 && abs(f.u[75 * 200 + 100] - 128) <= 1 && abs(f.v[75 * 200 + 100] - 128) <= 1,
              "grey: centre %d, corner %d, still grey", f.y[150 * 400 + 200], f.y[0]);
        unframe(&f);
        frame(&f, 64, 48, 255, 128, 128);
        colourfix_apply_yuv(&cf, NULL, &f);
        CHECK(f.y[24 * 64 + 32] == 255, "white stays white under the vignetting");
        unframe(&f);
        /* pivot 50 (the default, as the DNG's map): the centre darkened as
         * much as the corners are brightened, in EV; pivot 0: the centre kept */
        colourfix_parse("vig=100,98.6,95.4,91.0,85.5,79.2,72.5,66.2,61.3,57.0 vignette=50", &cf, err, sizeof err);
        {
            float kc, kk;
            colourfix_factors(&cf, 0.0f, &kr, &kb, &kc);
            colourfix_factors(&cf, 1.0f, &kr, &kb, &kk);
            CHECK(fabsf(kc * kk - 1.0f) < 0.003f && kc < 1.0f && fabsf(kc - (float)pow(pow(0.57, 0.25), 1 / 2.2)) < 0.003f,
                  "pivot 50: centre %.4f corner %.4f", kc, kk);
            colourfix_parse("vig=100,98.6,95.4,91.0,85.5,79.2,72.5,66.2,61.3,57.0 vignette=50 pivot=0", &cf, err, sizeof err);
            colourfix_factors(&cf, 0.0f, &kr, &kb, &kc);
            colourfix_factors(&cf, 1.0f, &kr, &kb, &kk);
            CHECK(fabsf(kc - 1.0f) < 1e-4f && fabsf(kk - (float)pow(pow(0.57, -0.5), 1 / 2.2)) < 0.003f, "pivot 0: centre %.4f corner %.4f", kc, kk);
            CHECK(colourfix_parse("vig=100,57 pivot=101", &cf, err, sizeof err) != 0, "pivot out of range refused");
        }
        colourfix_parse("vig=100,57 vignette=0", &cf, err, sizeof err);
        CHECK(!cf.on, "vignette 0: nothing to do");
        colourfix_parse("vig=100,57 pivot=100", &cf, err, sizeof err);
        colourfix_factors(&cf, 0.0f, &kr, &kb, &kl);
        CHECK(fabsf(kl - (float)pow(0.57, 1 / 2.2)) < 0.003f, "vignette default 100: kl %.4f", kl);
        CHECK(colourfix_parse("vig=100,2", &cf, err, sizeof err) != 0, "a fall below 5 %% refused");
    }

    /* off and bad frames */
    frame(&f, 64, 48, 100, 140, 120);
    memset(&cf, 0, sizeof cf);
    CHECK(colourfix_apply_yuv(&cf, NULL, &f) == 0 && f.y[0] == 100 && f.u[0] == 140 && f.v[0] == 120, "off: unchanged");
    f.w = 63;
    colourfix_parse(k_jp2, &cf, err, sizeof err);
    CHECK(colourfix_apply_yuv(&cf, NULL, &f) == -1, "odd width refused");
    f.w = 64;
    unframe(&f);

    if (fails) { printf("colourfix: %d FAILED\n", fails); return 1; }
    printf("colourfix: OK\n");
    return 0;
}
