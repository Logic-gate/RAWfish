/* colourfix.h -- the colour shading fix of our JPG.
 *
 * Some cameras render a colour cast that changes with the distance from the
 * centre: the JP2's 26 mm (camera 0) gives a red centre (R/G about +16 to
 * +20 % over the median on a grey diffuser, under daylight and lamplight
 * alike, fading out by half the radius) and slightly green edges (-2 %).
 * The camera's processing does not remove it from the YUV frames our JPG is
 * made from. This module corrects a part of it, can warm or cool the whole
 * picture, and evens out a part of the light's fall towards the corners
 * (the vignetting), from a description in the camera's device profile
 * (docs/DEVICE-PROFILES.md, "jpg_colour_fix"):
 *
 *   "red=+18.0,+16.4,... strength=50 warmth=10 vig=100,98.6,... vignette=50
 *    array=4096x3072"
 *
 *   red=      the red cast measured (R/G, % over the median) on rings at
 *             (i + 0.5) / n of the half-diagonal, centre first (2 to 32
 *             values; scripts/jpg-shading-measure.py gives them); a
 *             smooth curve through the rings (Catmull-Rom, flat at the
 *             centre; patch 0625: straight lines bent at each ring, which
 *             showed as rings on a smooth surface), held beyond the first
 *             and the last.
 *   strength= the part of the cast removed, 0..100 % (50: the red centre
 *             loses half its excess, the green edges get half their
 *             deficit back). Default 100.
 *   warmth=   a change of the whole picture's red/blue ratio, -50..50 %
 *             (10: red x 1.049, blue / 1.049). Default 0.
 *   vig=      the light's fall measured on the same flat fields (the
 *             luminance, % of the centre's), on the same kind of rings,
 *             joined the same way (patch 0627);
 *   vignette= the part of that fall evened out, 0..100 % (in log terms;
 *             default 100);
 *   pivot=    where the light is kept, as the DNG's map (patch 0629):
 *             0 keeps the centre and brightens the rest, 100 keeps the
 *             darkest place and darkens the rest (no noise lifted, nothing
 *             pushed to clipping), 50 halfway in EV, the default (vignette
 *             50 on a fall to 57 %: the centre x 0.87, -0.2 EV, the corners
 *             x 1.15, +0.2 EV).
 *   array=    the active array the photo's field is given in (the radius
 *             is measured on it, so a zoomed or 16:9 photo is corrected
 *             where its pixels were on the sensor). Absent: the frame is
 *             taken as the whole array.
 *
 * The factors are gains on the linear light, applied to the gamma-encoded
 * R' and B' as gain^(1/2.2), with a dither of under a level on the change
 * (patch 0625: rounded as it was, it stepped by a level along circles,
 * visible as rings on the camera's smooth colour planes). Near white (the
 * brightest channel above 85 %) the correction fades out, so that clipped
 * highlights stay white. Plain
 * C, no other module; host-tested (tests/colourfix_test.c). The
 * interface draws the viewfinder with the same correction (the CLI's
 * "colourfix" event; colourfix_poly gives its shader the red factor). */
#ifndef RAWFISH_COLOURFIX_H
#define RAWFISH_COLOURFIX_H

#include <stddef.h>
#include "../android/yuvframe.h"

#define COLOURFIX_RINGS_MAX 32
#define COLOURFIX_LUT 256          /* the red factor by r^2, 0 (centre) .. 1 (corner) */

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int on;                        /* a correction to apply                        */
    int rings;                     /* the red cast's rings read (0: none)          */
    float red_pct[COLOURFIX_RINGS_MAX];
    int strength;                  /* 0..100                                       */
    int warmth;                    /* -50..50                                      */
    int aw, ah;                    /* the active array (0: the frame)              */
    float red_lut[COLOURFIX_LUT];  /* the factor on R' by r^2 (warmth included)    */
    float blue;                    /* the factor on B' (the warmth)                */
    int vig_rings;                 /* the light's fall measured (0: none)          */
    float vig_pct[COLOURFIX_RINGS_MAX];
    int vignette;                  /* 0..100                                       */
    int pivot;                     /* 0..100: where the light is kept (patch 0629) */
    float lum_lut[COLOURFIX_LUT];  /* the factor on R', G', B' by r^2 (vignetting) */
} colourfix_t;

/* Reads a description (see the top) into cf; cf->on when it changes
 * anything. 0, or -1 with the reason in err (cf then off). */
int colourfix_parse(const char *spec, colourfix_t *cf, char *err, size_t errn);

/* The factors on R' and B' (gamma-encoded; the colour) and on all three
 * (kl, the vignetting) at a distance r2 = r^2 from the centre (r: 1 at the
 * array's corners), before the highlight fade. */
void colourfix_factors(const colourfix_t *cf, float r2, float *kr, float *kb, float *kl);

/* The red factor as a polynomial for a shader (the viewfinder, which must
 * show what the photo will): kr ~ sum c[i] t^i, t = 2 r^2 - 1, fitted on
 * the table (least squares, degree 7). The largest error over the table
 * is returned (about 0.001 on the JP2's description); -1 when off. */
double colourfix_poly(const colourfix_t *cf, double c[8]);
/* The same for the vignetting's factor kl (1 everywhere without it). */
double colourfix_poly_lum(const colourfix_t *cf, double c[8]);

/* The description's own words again (for an event: no spaces inside a
 * value): "red=...", "strength=...", "warmth=...", "vig=...",
 * "vignette=...", "pivot=..." (when vig= is given), "array=WxH" (when
 * given), separated by spaces. */
void colourfix_words(const colourfix_t *cf, char *out, size_t n);

/* Corrects f in place (planar 4:2:0, even sizes). field: what the frame
 * shows of the active array (x, y, w, h), or NULL / w 0 when unknown.
 * 0 (also when off), -1 on a bad frame. */
int colourfix_apply_yuv(const colourfix_t *cf, const int32_t field[4], ir_yuv_t *f);

#ifdef __cplusplus
}
#endif

#endif
