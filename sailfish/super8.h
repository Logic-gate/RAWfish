/* super8.h -- the Super 8 effect of a filter (docs/FILTERS.md;
 * patch 0584): what a Super 8 film looks like as it runs, made
 * afresh at every frame -- never a loop:
 *  - its colour: muted, warm, the blacks lifted;
 *  - a brightness that flickers a little;
 *  - its grain: the grain model's at the coarsest size, added by looks.c
 *    just before super8_colour (GRAIN_SUPER8; patch 0619);
 *  - scratches, always vertical as the picture is seen (along its height,
 *    or along its width when the phone is turned a quarter: quarter,
 *    patches 0587, 0591), nine in ten dark (patch 0588), the dark ones
 *    brown and the light ones beige, each its own shade (patch 0590); they
 *    come in from the bottom as seen, cover the whole height for a few
 *    frames, drifting, and leave at the top, as the film runs: never
 *    partial, never fading (patches 0591, 0593);
 *  - now and then specks of dust, for one frame;
 *  - now and then a hair caught in the gate, for a second or two: it comes
 *    in from an edge (patch 0587), reaching towards the centre, waving
 *    little, quivering (patches 0588, 0590), and leaves upwards as seen,
 *    carried off as the film runs, as the scratches (patch 0591);
 *  - the gate's black frame with rounded corners, its edges uneven,
 *    wandering and their unevenness slowly crawling (patches 0587, 0588,
 *    0590); drawn even at strength 0, the film on (patch 0590);
 *  - in the viewfinder, the picture weaving slightly up and down (as seen).
 * (The burns of patch 0584 were taken out in patch 0588.)
 *
 * A small simulation (super8_state_t) makes the frames one after the
 * other, each from the one before (a scratch lasts, a hair trembles) and from
 * chance (a xorshift generator). The viewfinder steps it at every frame it
 * draws; a photo runs it from a random seed for a random number of frames
 * and takes the moment it reached (super8_moment): a moment chosen by
 * chance, as the user asked -- or, when the app gives the viewfinder's
 * seed and the frames it stepped (super8_replay, patch 0588), the very
 * frame the viewfinder showed when the shutter was pressed.
 *
 * super8_colour draws one pixel of a frame, at a strength 0..1; the GPU
 * draws the same with the same formulas (app/rawfish-ir-preview.cpp,
 * kLutGlsl). Coordinates: X = u x aspect, Y = v (the picture's height is
 * 1), so that a distance is the same across and down. Plain C (C11); a host
 * test checks it (sailfish/tests/super8_test.c). */
#ifndef INDRAW_SUPER8_H
#define INDRAW_SUPER8_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SUPER8_SCRATCHES 3
#define SUPER8_DUST 6

typedef struct { float x, w, strength, y0, y1, r, g, b; } super8_scratch_t;   /* X, width, >0 light <0 dark, extent
                                                                                * along it as seen (0 the top as seen,
                                                                                * 1 the bottom), its colour (patch 0590:
                                                                                * a beige or a brown, each its own) */
typedef struct { float x, y, r; } super8_dust_t;                      /* X, Y, radius (r 0: none) */

/* One frame's look. */
typedef struct {
    float flicker;                              /* the brightness factor (about 1) */
    super8_scratch_t scratch[SUPER8_SCRATCHES]; /* strength 0: none */
    super8_dust_t dust[SUPER8_DUST];
    float hx, hy, hangle, hlen;                 /* the hair: its root (at or beyond an edge), the angle
                                                 * it points at into the picture, length (0: none) */
    float hamp, hfreq, hphase, hwidth;          /* its first wave and thickness */
    float hfreq2, hphase2, hmix, hbend;         /* its second wave (hmix: its share), and its bend */
    float gx, gy;                               /* the gate's wander (X, Y units) */
    float gnx, gny;                             /* where its unevenness is read (it crawls) */
    float weave;                                /* the picture's shift along the scratches (viewfinder) */
    int quarter;                                /* the quarter turns clockwise the picture is shown at
                                                 * (0..3: 0, 90, 180, 270 degrees, as the Exif
                                                 * orientation): which way is up as seen, along which
                                                 * the scratches run and leave (patch 0591; from
                                                 * super8_state_t.quarter) */
    uint32_t seed;                              /* the coarse grain's pattern until patch 0619 (unused) */
} super8_frame_t;

/* The simulation: chance and what lasts from frame to frame. */
typedef struct {
    uint32_t rng;
    float aspect;
    int scratch_life[SUPER8_SCRATCHES];
    float scratch_drift[SUPER8_SCRATCHES];
    int hair_life;
    float hair_clear;                           /* how far up (as seen) it goes to leave the picture */
    int quarter;                                /* the quarter turns the picture is shown at (0..3),
                                                 * set by the caller before each step: the photo's
                                                 * orientation, in the viewfinder too (the phone's
                                                 * physical rotation; patches 0591, 0592) */
    float hair_rx, hair_ry, hair_angle, hair_amp, hair_bend;  /* the hair's root at its edge, its angle, waves, bend */
    float hair_vib;                             /* its quiver's phase */
    float flicker_slow;                         /* the flicker's slow part */
    super8_frame_t f;                           /* the frame made last */
} super8_state_t;

/* Starts a simulation (aspect: the picture's width / height). */
void super8_init(super8_state_t *st, uint32_t seed, float aspect);
/* The next frame (st->f). */
void super8_step(super8_state_t *st);
/* A moment chosen by chance: a simulation from `seed`, run for a random
 * number of frames (30 to 900: one to thirty seconds of film). */
void super8_moment(uint32_t seed, float aspect, int quarter, super8_frame_t *out);
/* The frame a simulation from `seed` reached after `steps` frames: the
 * viewfinder's (super8_init with that seed, then super8_step `steps`
 * times), for a photo the same as the viewfinder at the shutter. quarter:
 * as super8_state_t's, for every step (the orientation taken as it is at
 * the shutter). */
void super8_replay(uint32_t seed, float aspect, uint32_t steps, int quarter, super8_frame_t *out);

/* One colour (0..1 each) of frame f at strength s (0..1), at u, v (0..1
 * from the top-left corner) of a picture of `aspect`. out may be in. At
 * strength 0 only the gate's frame is drawn (the film on at 0 %). */
void super8_colour(const super8_frame_t *f, float s, const float in[3], float u, float v, float aspect, float out[3]);

#ifdef __cplusplus
}
#endif
#endif
