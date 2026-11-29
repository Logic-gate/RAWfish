/* looks.h -- a filter's effects applied to our JPG (docs/FILTERS.md): the
 * soft focus first (it blurs the frame as a lens would), then in one pass
 * the colour table (LUT, lut3d.h), the bleach bypass, the vignette and the
 * film grain, each at its strength, on the frame just before it is
 * compressed. The interface's GPU draws the same, with the same formulas,
 * in the viewfinder (app/rawfish-ir-preview.cpp, kLutGlsl).
 *
 *  - Toning (its toners, sepia first: patch 0611) and split toning (patch
 *    0589): right after the table, in that order (tones.h).
 *  - Bleach bypass (the film process that skips the bleach: the silver
 *    stays with the colour): each colour blended with its own luminance --
 *    multiplied below a mid grey, screened above, a soft switch between
 *    0.45 and 0.55 -- which lowers the saturation and hardens the contrast.
 *    The classic formula (NVIDIA's shader library, "bleach bypass").
 *  - Vignette: the picture darkened towards its edges: d, the distance
 *    from the centre in the picture's own proportions (0 at the centre, 1
 *    in the corners; an ellipse on a non-square picture), nothing up to
 *    0.4, then smoothly (smoothstep) down to 1 - 0.8 x strength of the
 *    brightness in the corners.
 *  - Film grain (patch 0611; grain.h): grains sown as a film's are, of the
 *    size chosen (as a film's speed), faint in the blacks, a little
 *    coloured on a coloured picture, the picture under them softened by
 *    about their size (before the pixel pass, as the soft focus). The
 *    photo's pattern comes from its seed. The slider's 100 % is
 *    GRAIN_FILTER_MAX of the model's full strength (patch 0619).
 *  - Soft focus (patch 0583): the frame blurred (two box blurs of radius
 *    width / 250 on Y, half that on U and V) and mixed in at 0.75 x
 *    strength: an old lens's softness, edges kept faintly.
 *  - Light leaks (patch 0586): after the vignette, warm glows coming in
 *    from an edge (leaks.h), the moment given in lf.
 *  - Super 8 (patch 0584): last, one moment of a Super 8 film (super8.h:
 *    its colour, flicker, scratches, dust, a hair, the gate's frame), the
 *    moment given in s8; just before it, the film's grain: the grain
 *    model at its coarsest size (GRAIN_SUPER8_SIZE, GRAIN_SUPER8; patch
 *    0619).
 *
 * Each pixel goes to RGB (JFIF, full range), through the effects, back to
 * YUV; as in lut3d_apply_yuv, the CHANGE at the colour clamped to the RGB
 * cube is what is added, so that effects at 0 change nothing at all.
 * Plain C (C11); a host test checks it (sailfish/tests/looks_test.c). */
#ifndef INDRAW_LOOKS_H
#define INDRAW_LOOKS_H
#include "lut3d.h"
#include "super8.h"
#include "leaks.h"
#include "tones.h"
#include "grain.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const lut3d_t *lut;      /* the colour table, NULL for none            */
    int lut_strength;        /* 0..100                                     */
    int bleach;              /* the bleach bypass, 0..100 (0: none)        */
    int vignette;            /* the vignette, 0..100 (0: none)             */
    int grain;               /* the film grain, 0..100 (0: none)           */
    int grain_size;          /* its size (grain.h: 0 "100" .. 3 "3200")    */
    const grain_view_t *gv;  /* the tile at the picture's scale (set by
                                looks_apply_yuv; NULL: level 0)            */
    const grain_view_t *gv8; /* the same at the Super 8 grain's size
                                (GRAIN_SUPER8_SIZE; NULL: level 0)         */
    int soft;                /* the soft focus, 0..100 (0: none)           */
    unsigned seed;           /* the grain's pattern                        */
    int super8;              /* the Super 8 effect, 0..100 (0: none)       */
    super8_frame_t s8;       /* its moment (super8_moment)                 */
    int super8_on;           /* the film on: its gate drawn even at 0 %
                                (patch 0590)                               */
    int leaks;               /* the light leaks, 0..100 (0: none)          */
    leaks_frame_t lf;        /* their moment (leaks_moment)                */
    int tone, tone_kind;     /* the toning, 0..100, its toner (tones.h)    */
    int split, split_kind;   /* the split toning, 0..100, its pair         */
    float aspect;            /* the picture's width / height (the grain's grid;
                                looks_apply_yuv sets it from the frame)     */
} looks_t;

/* 1 when the effects change anything. */
int looks_active(const looks_t *lk);

/* One colour (each 0..1, clamped) through the effects of the pixel pass
 * (not the soft focus, which needs the neighbours); u, v: where it lies in
 * the picture, 0..1 from its top-left corner (the vignette, the grain).
 * out may be in. */
void looks_colour(const looks_t *lk, const float in[3], float u, float v, float out[3]);

/* The effects on f in place: the soft focus, then the pixel pass on as
 * many threads as there are cores (8 at most). 0, -1 (a bad frame) or -2
 * (no memory for the soft focus: nothing done). */
int looks_apply_yuv(const looks_t *lk, ir_yuv_t *f);

#ifdef __cplusplus
}
#endif
#endif
