/* leaks_test.c -- host test of sailfish/leaks.c (check-host.sh): the same
 * seed, the same leaks; over five minutes some light is there most of the
 * time, never everywhere, its glows moving; a pixel: strength 0 changes
 * nothing, a glow lights the edge it comes from and not the far side, never
 * darkens, never passes white. */
#include "leaks.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failed;
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failed = 1; } } while (0)

int main(void)
{
    leaks_state_t a, b;
    leaks_frame_t m1, m2;
    int i, lit = 0, cases = 0;
    float moved = 0, lastx = 0;
    const float aspect = 4.0f / 3.0f;
    leaks_init(&a, 9, aspect); leaks_init(&b, 9, aspect);
    for (i = 0; i < 9000; ++i) {
        leaks_step(&a); leaks_step(&b);
        if (memcmp(&a.f, &b.f, sizeof a.f)) { CHECK(0, "the same seed, other leaks at %d", i); break; }
        if (a.f.glow[0].a > 0.05f || a.f.glow[1].a > 0.05f) lit++;
        if (i) moved += fabsf(a.f.glow[0].x - lastx) + 0.0f;
        lastx = a.f.glow[0].x;
    }
    printf("leaks: lit in %d of 9000 frames\n", lit);
    CHECK(lit > 4500 && lit < 9000, "lit in %d frames", lit);
    CHECK(moved > 0.5f, "the glows do not move (%f)", moved);
    leaks_moment(3, aspect, &m1); leaks_moment(3, aspect, &m2);
    CHECK(!memcmp(&m1, &m2, sizeof m1), "the same seed, another moment");
    leaks_moment(4, aspect, &m2);
    CHECK(memcmp(&m1, &m2, sizeof m1), "another seed, the same moment");
    /* the viewfinder's frame again (patch 0588): 9000 frames from seed 9 */
    leaks_replay(9, aspect, 9000, &m1);
    CHECK(!memcmp(&m1, &a.f, sizeof m1), "the replay is not the viewfinder's frame");
    cases += 5;
    {
        leaks_frame_t f;
        float g[3] = { 0.3f, 0.3f, 0.3f }, w[3] = { 1, 1, 1 }, o[3], o2[3];
        memset(&f, 0, sizeof f);
        f.glow[0].x = -0.08f; f.glow[0].y = 0.5f; f.glow[0].rx = 0.5f; f.glow[0].ry = 0.6f;
        f.glow[0].r = 1.0f; f.glow[0].g = 0.45f; f.glow[0].b = 0.1f; f.glow[0].a = 1.0f;
        leaks_colour(&f, 0.0f, g, 0.05f, 0.5f, aspect, o);
        CHECK(o[0] == 0.3f && o[2] == 0.3f, "strength 0 changed a pixel");
        leaks_colour(&f, 1.0f, g, 0.05f, 0.5f, aspect, o);
        leaks_colour(&f, 1.0f, g, 0.95f, 0.5f, aspect, o2);
        CHECK(o[0] > 0.6f && o[0] > o[2] + 0.2f, "the left edge is not lit warm: %f %f %f", o[0], o[1], o[2]);
        CHECK(fabsf(o2[0] - 0.3f) < 1e-6f, "the far side was lit: %f", o2[0]);
        leaks_colour(&f, 1.0f, w, 0.05f, 0.5f, aspect, o);
        CHECK(o[0] <= 1.0f && o[1] <= 1.0f && o[2] <= 1.0f && o[2] >= 0.999f, "white passed or darkened: %f %f %f", o[0], o[1], o[2]);
        cases += 4;
    }
    if (failed) { printf("leaks: FAILED\n"); return 1; }
    printf("leaks: OK (%d cases)\n", cases);
    return 0;
}
