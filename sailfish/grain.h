/* grain.h -- the filter's film grain (docs/FILTERS.md; patch 0611): grains
 * as a film has them, the same on the viewfinder's frame and on a photo of
 * any size.
 *
 * What a real grain is, and what is kept of it here:
 *  - Grains sown at random, of varied sizes, overlapping: a Boolean model
 *    (Newson, Delon, Galerne 2017, "A Stochastic Film Grain Model for
 *    Resolution-Independent Rendering"): discs dropped at random (Poisson),
 *    their radii log-normal, the picture covered where any disc falls --
 *    no grid, no single frequency. Drawn once into a tile of GRAIN_TILE
 *    texels a side that wraps around (a torus), at about half covered, its
 *    edges smoothed a little (the emulsion's light scatter), then made zero
 *    on average and of standard deviation 1.
 *  - The size follows the film's speed: GRAIN_SIZES steps named as films
 *    ("100", "400", "1600", "3200" pushed), each a mean grain radius in
 *    picture heights, so that the grain is the same on a 1 Mpx viewfinder
 *    and a 50 Mpx photo. Where a pixel spans several grains, it shows
 *    their average (a mip-map of the tile: what the eye sees of the photo
 *    at that size), so fine grain is faint on a small picture, as it is.
 *  - How much shows depends on the tone (more silver, more grain): almost
 *    none in the blacks, the most in the mid to light tones, a little in
 *    the whites (grainy skies) -- grain_weight.
 *  - Colour film: each layer has its own dye clouds, so a little coloured
 *    grain, in proportion to the colour's saturation (none on a black and
 *    white or toned picture) -- two more readings of the tile.
 *  - Coarse grain goes with a softer picture: the picture under it blurred
 *    by about the grain's size (grain_soft_px), the grain the finest detail.
 *  - No visible repetition: four readings of the tile, each turned by
 *    another angle and shifted (the shifts drawn from the seed), so no two
 *    repeat together.
 *
 * The interface's GPU draws the same: the tile (8-bit, grain_tile8) as a
 * mip-mapped texture, the same readings and formulas (kLutGlsl: grainApply).
 * Plain C (C11), thread-safe; checked by sailfish/tests/grain_test.c. */
#ifndef INDRAW_GRAIN_H
#define INDRAW_GRAIN_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GRAIN_TILE 1024                /* texels a side, a power of 2 */
#define GRAIN_LEVELS 11                /* 1024 .. 1 */
#define GRAIN_SIZES 4
#define GRAIN_TEXEL_RADII 2.5f         /* a visible grain (a clump) a size's radius, in texels */
#define GRAIN_DISC_RADIUS 0.9f         /* the discs' mean radius, in texels: grains clump */
#define GRAIN_BLUR 1.0f                /* the emulsion's scatter, in texels (a Gaussian's sigma) */
#define GRAIN_AMOUNT 0.045f            /* the grain at full strength (a level-0 standard deviation) */
#define GRAIN_CHROMA 0.35f             /* the coloured part, at full saturation */
/* The Grain filter's slider at 100 %: half the full strength above (the
 * user's choice, patch 0619: what 50 % gave before), the softness under
 * it likewise. */
#define GRAIN_FILTER_MAX 0.5f
/* The Super 8 film's own grain (patch 0619; until then a value noise of
 * 500 cells): this model at the coarsest size, a Super 8 frame being about
 * six times smaller than a 35 mm one, at GRAIN_SUPER8 x the film's
 * strength -- 0.52 gives at 100 % about what the old grain gave at 75 %
 * (the user's choice). */
#define GRAIN_SUPER8_SIZE 3            /* "3200" */
#define GRAIN_SUPER8 0.52f

/* The sizes' names ("100", "400", "1600", "3200") and a name's index (-1:
 * unknown); a size's mean grain radius in picture heights. */
const char *grain_size_name(int kind);
int grain_size_find(const char *name);
float grain_radius(int kind);

/* The tile, made at the first call: level 0 as 8 bits (128 + 32 x value),
 * GRAIN_TILE x GRAIN_TILE; level L as floats ((GRAIN_TILE >> L) a side). */
const uint8_t *grain_tile8(void);
const float *grain_level(int level);

/* The four readings' turns and shifts for a seed: angle[i] (radians),
 * shift[i][2] (texels). The GPU computes the same from the same seed. */
void grain_readings(unsigned seed, float angle[4], float shift[4][2]);

/* What one picture needs: the tile at its pixels' footprint, ready to read
 * (grain_view), freed by grain_view_free. frame_h: the picture's height in
 * pixels; kind: the size. */
typedef struct {
    float *img;                        /* the tile at the right level, blended; n x n */
    int n;
    float texel;                       /* a level-0 texel, in picture heights */
    float scale;                       /* level-0 texels per texel of img */
    float angle[4], shift[4][2];
    float cs[4][2];                    /* cos, sin of the angles (grain_view_turns) */
} grain_view_t;
/* Fills cs from angle (grain_view does it). */
void grain_view_turns(grain_view_t *gv);
int grain_view(grain_view_t *gv, int kind, int frame_h, unsigned seed);
void grain_view_free(grain_view_t *gv);

/* The four readings at a point (x, y in picture heights from the top-left
 * corner): mono (standard deviation about 1 at level 0), and the two
 * chroma readings. */
void grain_read(const grain_view_t *gv, float x, float y, float *mono, float *ca, float *cb);

/* How much of the grain shows at luminance l (0..1). */
float grain_weight(float l);
/* One colour (0..1) with the grain added at strength s (0..1). */
void grain_colour(float s, float mono, float ca, float cb, const float in[3], float out[3]);
/* The blur under the grain, in pixels, for a picture frame_h high. */
float grain_soft_px(int kind, float s, int frame_h);

#ifdef __cplusplus
}
#endif
#endif
