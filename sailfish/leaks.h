/* leaks.h -- the light leaks of a filter (docs/FILTERS.md;
 * patch 0586): light that got into an old camera's body and fogged the
 * film -- warm glows (orange, red, amber) coming in from an edge of the
 * picture, made procedurally, never from a file.
 *
 * Two glows at most, each an ellipse centred just outside an edge, whose
 * light is added in "screen" mode (1 - (1 - c)(1 - a x colour): never
 * darker, never past white). A small simulation moves them: each drifts
 * slowly along its edge and breathes (its light rising and falling over two
 * to six seconds), lasts some seconds, fades out, and another comes in at
 * another place; now and then there is only one. The viewfinder steps it at
 * every frame; a photo runs it from a random seed for a random number of
 * frames and takes the moment reached (leaks_moment), as for the Super 8
 * film. The GPU draws the same with the same formula
 * (app/rawfish-ir-preview.cpp, kLookGlsl). Coordinates: X = u x aspect,
 * Y = v. Plain C (C11); a host test checks it (sailfish/tests/leaks_test.c). */
#ifndef INDRAW_LEAKS_H
#define INDRAW_LEAKS_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LEAKS_N 2

typedef struct { float x, y, rx, ry, r, g, b, a; } leak_glow_t;   /* centre, radii, colour, intensity (a 0: none) */
typedef struct { leak_glow_t glow[LEAKS_N]; } leaks_frame_t;

typedef struct {
    uint32_t rng;
    float aspect;
    int side[LEAKS_N];              /* 0 left, 1 right, 2 top, 3 bottom */
    float along[LEAKS_N], speed[LEAKS_N], phase[LEAKS_N], pace[LEAKS_N], peak[LEAKS_N];
    int life[LEAKS_N], length[LEAKS_N];
    leaks_frame_t f;
} leaks_state_t;

void leaks_init(leaks_state_t *st, uint32_t seed, float aspect);
void leaks_step(leaks_state_t *st);
/* A moment chosen by chance: a simulation from `seed` run for 30 to 900 frames. */
void leaks_moment(uint32_t seed, float aspect, leaks_frame_t *out);
/* The frame a simulation from `seed` reached after `steps` frames: the
 * viewfinder's, for a photo the same as the viewfinder at the shutter
 * (patch 0588). */
void leaks_replay(uint32_t seed, float aspect, uint32_t steps, leaks_frame_t *out);
/* One colour (0..1) of frame f at strength s (0..1), at u, v of a picture of `aspect`. out may be in. */
void leaks_colour(const leaks_frame_t *f, float s, const float in[3], float u, float v, float aspect, float out[3]);

#ifdef __cplusplus
}
#endif
#endif
