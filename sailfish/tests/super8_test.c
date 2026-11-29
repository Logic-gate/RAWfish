/* super8_test.c -- host test of sailfish/super8.c (check-host.sh): the
 * simulation is made again the same from the same seed and differently
 * from another; over five minutes of film each event comes, some more
 * often than others (scratches, dust, hair; no burn since patch 0588), nine
 * in ten scratches dark; the flicker stays in
 * its bounds; a pixel: strength 0 changes nothing, the gate is black in
 * the corners, the middle is not, a scratch shows where it is; a replay
 * from a seed and a count of frames gives the viewfinder's frame;
 * (patch 0587) a hair's root is always at an edge and its waves and angle
 * move from frame to frame; a scratch on axis 1 runs along the width; the
 * gate's edge is not straight, but nearly (patch 0588). */
#include "super8.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failed;
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failed = 1; } } while (0)

int main(void)
{
    super8_state_t a, b;
    super8_frame_t m1, m2;
    int i, k, scr = 0, dust = 0, hair = 0, cases = 0, offedge = 0, still = 0, light = 0, dark = 0, badcol = 0, astray = 0;
    int faded = 0, notup = 0, left = 0, hairup = 0, hairdown = 0, partial = 0, entered = 0;
    float pangle = 0, pphase = 0, pstr[SUPER8_SCRATCHES] = { 0 }, py1[SUPER8_SCRATCHES] = { 0 }, phy = 0;
    int pleaving[SUPER8_SCRATCHES] = { 0 }, plife = 0;
    float fmin = 9, fmax = 0;
    const float aspect = 4.0f / 3.0f;

    super8_init(&a, 42, aspect); super8_init(&b, 42, aspect);
    for (i = 0; i < 9000; ++i) {                /* five minutes at 30 frames a second */
        super8_step(&a); super8_step(&b);
        if (memcmp(&a.f, &b.f, sizeof a.f)) { CHECK(0, "the same seed made another frame at %d", i); break; }
        for (k = 0; k < SUPER8_SCRATCHES; ++k) if (a.f.scratch[k].strength != 0.0f) { scr++; break; }
        for (k = 0; k < SUPER8_SCRATCHES; ++k) {
            const super8_scratch_t *sc = &a.f.scratch[k];
            if (sc->strength > 0.0f) { light++; if (!(sc->r > 0.85f && sc->r >= sc->g && sc->g >= sc->b && sc->b > 0.5f)) badcol++; }
            else if (sc->strength < 0.0f) { dark++; if (!(sc->r < 0.35f && sc->r >= sc->g && sc->g >= sc->b)) badcol++; }
        }
        /* a scratch never fades: its strength the same while it lasts; once
         * leaving it goes up (its extent's end lower and lower) until out */
        for (k = 0; k < SUPER8_SCRATCHES; ++k) {
            const super8_scratch_t *sc = &a.f.scratch[k];
            if (sc->strength != 0.0f && pstr[k] != 0.0f && sc->strength != pstr[k]) faded++;
            /* never partial: from the top as seen (its start gone by), or to the
             * bottom (its end not come yet), or both (patch 0593) */
            if (sc->strength != 0.0f && sc->y0 > 1e-6f && sc->y1 < 1.0f - 1e-6f) partial++;
            if (sc->strength != 0.0f && pstr[k] == 0.0f) { entered++; if (!(sc->y1 >= 1.0f && sc->y0 > 0.8f)) partial++; }
            if (a.scratch_life[k] < 0 && pleaving[k] && !(sc->y1 < py1[k])) notup++;
            if (pleaving[k] && sc->strength == 0.0f) { left++; if (py1[k] > 0.2f) notup++; }
            pstr[k] = sc->strength; py1[k] = sc->y1; pleaving[k] = a.scratch_life[k] < 0;
        }
        /* the hair, in its last 12 frames: up as seen (quarter 0: Y lower) */
        if (a.f.hlen > 0.0f && a.hair_life < 11 && plife == a.hair_life + 1) { if (a.f.hy < phy - 1e-4f) hairup++; else hairdown++; }
        phy = a.f.hy; plife = a.hair_life;
        for (k = 0; k < SUPER8_DUST; ++k) if (a.f.dust[k].r > 0.0f) { dust++; break; }
        if (a.f.hlen > 0.0f && a.hair_life >= 12) {
            /* the root at an edge (before it is carried off), never inside */
            const float ex = a.f.hx < aspect - a.f.hx ? a.f.hx : aspect - a.f.hx, ey = a.f.hy < 1.0f - a.f.hy ? a.f.hy : 1.0f - a.f.hy;
            if ((ex < ey ? ex : ey) > 0.005f) offedge++;
            {   /* pointing towards the centre: within 20 degrees and the quiver */
                const float want = atan2f(0.5f - a.hair_ry, 0.5f * aspect - a.hair_rx);
                float dd = a.f.hangle - want;
                while (dd > 3.14159265f) dd -= 6.2831853f;
                while (dd < -3.14159265f) dd += 6.2831853f;
                if (fabsf(dd) > 0.35f + 0.10f + 0.05f) astray++;
            }
            if (hair && a.f.hangle == pangle && a.f.hphase == pphase) still++;
            pangle = a.f.hangle; pphase = a.f.hphase;
            hair++;
        }
        if (a.f.flicker < fmin) fmin = a.f.flicker;
        if (a.f.flicker > fmax) fmax = a.f.flicker;
    }
    printf("super8: in 9000 frames, scratches %d (light %d, dark %d), dust %d, hair %d; flicker %.3f..%.3f\n", scr, light, dark, dust, hair, fmin, fmax);
    CHECK(scr > 900 && scr < 8000, "scratches in %d frames", scr);
    CHECK(dust > 1000 && dust < 6000, "dust in %d frames", dust);
    CHECK(hair > 200 && hair < 6000, "a hair in %d frames", hair);
    CHECK(light > 0 && light * 5 < dark, "light scratches %d, dark %d: not about one in ten", light, dark);
    CHECK(offedge == 0, "a hair's root away from the edges in %d frames", offedge);
    CHECK(astray == 0, "a hair not towards the centre in %d frames", astray);
    CHECK(badcol == 0, "a scratch neither beige nor brown in %d cases", badcol);
    printf("super8: scratches left upwards %d times; the hair going out up %d, not %d frames\n", left, hairup, hairdown);
    CHECK(faded == 0, "a scratch faded in %d frames", faded);
    CHECK(entered > 100 && partial == 0, "scratches: %d came, %d partial or not from the bottom", entered, partial);
    CHECK(left > 100 && notup == 0, "scratches leaving: %d, not upwards %d", left, notup);
    CHECK(hairup > 50 && hairdown * 10 < hairup, "the hair going out: up %d, other %d", hairup, hairdown);
    CHECK(still < hair / 20, "a hair still in %d of %d frames", still, hair);
    CHECK(fmin >= 0.88f && fmax <= 1.12f && fmax - fmin > 0.05f, "flicker %f..%f", fmin, fmax);
    cases += 14;
    super8_moment(1, aspect, 0, &m1); super8_moment(1, aspect, 0, &m2);
    CHECK(!memcmp(&m1, &m2, sizeof m1), "the same moment's seed, another moment");
    super8_moment(2, aspect, 0, &m2);
    CHECK(memcmp(&m1, &m2, sizeof m1), "another seed, the same moment");
    /* the viewfinder's frame again: 1234 frames from seed 42 */
    super8_init(&a, 42, aspect);
    for (i = 0; i < 1234; ++i) super8_step(&a);
    super8_replay(42, aspect, 1234, 0, &m1);
    CHECK(!memcmp(&m1, &a.f, sizeof m1), "the replay is not the viewfinder's frame");
    cases += 3;

    /* a pixel */
    {
        super8_frame_t f;
        float g[3] = { 0.5f, 0.5f, 0.5f }, o[3];
        memset(&f, 0, sizeof f);
        f.flicker = 1.0f;
        /* strength 0 (the film on at 0 %): the middle as it was, the gate drawn */
        super8_colour(&f, 0.0f, g, 0.5f, 0.5f, aspect, o);
        CHECK(o[0] == 0.5f && o[2] == 0.5f, "strength 0 changed the middle");
        super8_colour(&f, 0.0f, g, 0.001f, 0.001f, aspect, o);
        CHECK(o[0] < 0.01f, "strength 0: no gate in the corner (%f)", o[0]);
        super8_colour(&f, 1.0f, g, 0.001f, 0.001f, aspect, o);
        CHECK(o[0] < 0.01f && o[1] < 0.01f, "the corner is not black: %f", o[0]);
        super8_colour(&f, 1.0f, g, 0.5f, 0.5f, aspect, o);
        CHECK(o[0] > 0.3f && o[0] > o[2], "the middle: %f %f %f (not black, warm)", o[0], o[1], o[2]);
        f.scratch[0].x = 0.5f * aspect; f.scratch[0].w = 0.002f; f.scratch[0].strength = 1.0f; f.scratch[0].y0 = 0; f.scratch[0].y1 = 1;
        f.scratch[0].r = 0.95f; f.scratch[0].g = 0.9f; f.scratch[0].b = 0.8f;
        {
            float on[3], off[3];
            super8_colour(&f, 1.0f, g, 0.5f, 0.5f, aspect, on);
            super8_colour(&f, 1.0f, g, 0.6f, 0.5f, aspect, off);
            CHECK(on[1] > off[1] + 0.1f, "the scratch does not show: %f vs %f", on[1], off[1]);
        }
        /* a quarter turn: the same scratch runs along the width, at v = x / aspect */
        f.quarter = 1;
        {
            float on[3], off[3];
            super8_colour(&f, 1.0f, g, 0.3f, 0.5f, aspect, on);
            super8_colour(&f, 1.0f, g, 0.3f, 0.6f, aspect, off);
            CHECK(on[1] > off[1] + 0.1f, "the scratch at a quarter turn does not show: %f vs %f", on[1], off[1]);
        }
        /* half a turn: a scratch on the top half as seen lies on the frame's
         * bottom half */
        f.quarter = 2; f.scratch[0].y0 = 0.0f; f.scratch[0].y1 = 0.5f;
        {
            float top[3], bottom[3];
            super8_colour(&f, 1.0f, g, 0.5f, 0.25f, aspect, top);
            super8_colour(&f, 1.0f, g, 0.5f, 0.75f, aspect, bottom);
            CHECK(bottom[1] > top[1] + 0.1f, "half a turn: the scratch not on the frame's bottom half (%f vs %f)", bottom[1], top[1]);
        }
        f.quarter = 0; f.scratch[0].y1 = 1.0f;
        memset(&f.scratch, 0, sizeof f.scratch);
        /* the gate's edge ragged: along the left edge, where it turns black
         * moves */
        {
            float lo = 1, hi = 0;
            int y;
            for (y = 20; y < 80; ++y) {
                int x;
                for (x = 0; x < 400; ++x) {
                    super8_colour(&f, 1.0f, g, x / 4000.0f, y / 100.0f, aspect, o);
                    if (o[1] > 0.2f) break;
                }
                if (x / 4000.0f * aspect < lo) lo = x / 4000.0f * aspect;
                if (x / 4000.0f * aspect > hi) hi = x / 4000.0f * aspect;
            }
            CHECK(hi - lo > 0.0003f && hi - lo < 0.004f, "the gate's edge: %f..%f (not straight, nearly)", lo, hi);
        }
        cases += 8;
    }
    if (failed) { printf("super8: FAILED\n"); return 1; }
    printf("super8: OK (%d cases)\n", cases);
    return 0;
}
