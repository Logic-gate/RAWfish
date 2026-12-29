/* colourfix.h -- the colour shading and vignetting fix of our JPG.
 *
 * What it corrects. Some cameras leave in their YUV frames (which our JPG
 * is made from) a colour cast that changes with the distance from the
 * centre, and a fall of the light towards the corners. On the JP2's 26 mm
 * (camera 0): a red centre (R/G +11 to +19 % over the median on flat
 * fields, fading out by half the radius), slightly green edges (-2 to
 * -3 %), the corners at 57 % of the centre's light.
 *
 * How it is described: one line in the camera's device profile
 * (docs/DEVICE-PROFILES.md, "jpg_colour_fix"), words separated by spaces:
 *
 *   red=+14.7,+13.6,... strength=50 warmth=30 vig=100,98.6,... vignette=50
 *   pivot=50 array=4096x3072
 *
 *   red=       the red cast measured on rings (R/G, % over the median),
 *              ring i centred at (i + 0.5) / n of the half-diagonal, centre
 *              first, 2 to 32 values (scripts/jpg-shading-measure.py
 *              prints them);
 *   strength=  the part of the cast removed, 0..100 (default 100);
 *   dark=      how many times stronger the cast is in the dark tones than in
 *              the light ones, in %, 100..500 (default 100: the same). The
 *              camera's tone curve is steep there and makes any cast
 *              stronger; see colourfix_dark;
 *   light=     two colour temperatures A,B in K: the cast is removed in full
 *              under a light of B or more, not at all at A or less, in
 *              between in proportion (in mireds). Default: in full everywhere.
 *              The JP2's comes with daylight and filament bulbs but not with
 *              LED lamps, where removing it made the centre green
 *              (docs/LENS-SHADING.md, "The light"); see colourfix_light;
 *   sun=       the strength in the sun, 0..100, in place of the two above
 *              (../android/sunlight.h: a bright scene of the sun's temperature;
 *              in proportion in between). Default: none, as in any light;
 *   warmth=    the whole picture's red/blue ratio changed by -50..50 %
 *              (default 0): +W multiplies it by 1 + W/100, -W divides
 *              it by the same, so -30 undoes +30 (red and blue each take
 *              the square root of it);
 *   tint=      the whole picture's green changed by -50..50 % (default
 *              0): + is magenta (green divided by 1 + T/100), - green
 *              (multiplied by 1 + |T|/100), the same rule as the camera's
 *              manual tint;
 *   effect=    how strong the warmth and the tint come out, 100..300 %
 *              (default 100), as a power of their gains: a camera asked
 *              for a white applies it before its own colour matrix, which
 *              makes it stronger in the picture (the JP2: about 185);
 *   vig=       the light measured on the same rings, % of the centre's;
 *   vignette=  the part of its fall evened out, 0..100, in EV (default
 *              100);
 *   pivot=     where the light is kept, as the DNG map's pivot: 0 the
 *              centre (the rest brightened), 100 the darkest place (the
 *              rest darkened), 50 halfway in EV (default);
 *   array=     the active array the photo's field is given in, so that a
 *              zoomed or 16:9 photo is corrected where its pixels were on
 *              the sensor (absent: the photo is taken as the whole array).
 *
 * How it is applied. The rings are joined by a smooth curve (Catmull-Rom,
 * flat at the centre): straight segments would bend at each ring, and a
 * bend shows as a ring on a smooth wall. The factors are gains on linear
 * light, kept in the tables as gain^(1/2.2) and applied to the
 * gamma-encoded R', G', B' with the strength each level calls for
 * (tone_dose, ../android/photowhite.h: more in the shadows, less in the
 * light tones, none at white, so that what the sensor clipped stays white).
 * Until patch 0677 the factor was the same at every level up to 85 %: a
 * veil in the light tones, too little in the shadows. The
 * change is dithered by under a level before it is rounded: rounded as it
 * is, a slowly growing change steps by one level along circles, visible as
 * rings on the camera's very smooth colour planes.
 *
 * The warmth and the tint of the device profile are only its defaults:
 * the interface sends the user's for each camera (the Settings page),
 * which replace them ("colourfix base", rawfish-ir.c). For a photo they
 * are first asked of the camera itself (../android/photowhite.h); a frame
 * that has them gets the rest only here (colourfix_split). The same two are
 * written into the DNG's as-shot white (colourfix_gains), so that a
 * developer opens it as warm as our JPG; its pixels are not changed.
 *
 * The viewfinder draws the same correction on the GPU (the CLI sends the
 * description in a "colourfix" event; colourfix_poly and
 * colourfix_poly_lum give its shader the two factors). Plain C, no other
 * module; host-tested (tests/colourfix_test.c). */
#ifndef RAWFISH_COLOURFIX_H
#define RAWFISH_COLOURFIX_H

#include <stddef.h>
#include "../android/yuvframe.h"
#include "../android/photowhite.h"  /* tone_dose */

#define COLOURFIX_RINGS_MAX 32
#define COLOURFIX_LUT 256          /* the factors by r^2, 0 (centre) .. 1 (corner) */

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int on;                        /* a correction to apply                        */
    int rings;                     /* the red cast's rings read (0: none)          */
    float red_pct[COLOURFIX_RINGS_MAX];
    int strength;                  /* 0..100                                       */
    int dark;                      /* 100..500: the cast's strength in the dark tones, % */
    double light_lo, light_hi;     /* light=, K (0: whatever the light)            */
    int sun;                       /* sun=, 0..100 (-1: not given)                 */
    double light_less;             /* the part of the strength taken off for the light, up to 1; < 0 when the
                                    * sun asks for more than it (colourfix_light)  */
    float red_white;               /* the warmth's part of red_lut (the same everywhere) */
    int warmth;                    /* -50..50                                      */
    int tint;                      /* -50..50 (+ magenta)                          */
    int effect;                    /* 100..300: the strength of the two in the picture */
    int aw, ah;                    /* the active array (0: the frame)              */
    float red_lut[COLOURFIX_LUT];  /* the factor on R' by r^2 (warmth included)    */
    float blue;                    /* the factor on B' (the warmth)                */
    float green;                   /* the factor on G' (the tint)                  */
    int vig_rings;                 /* the light's fall measured (0: none)          */
    float vig_pct[COLOURFIX_RINGS_MAX];
    int vignette;                  /* 0..100                                       */
    int pivot;                     /* 0..100: where the light is kept              */
    float lum_lut[COLOURFIX_LUT];  /* the factor on R', G', B' by r^2 (vignetting) */
} colourfix_t;

/* Reads a description (see the top) into cf; cf->on when it changes
 * anything. 0, or -1 with the reason in err (cf then off). */
int colourfix_parse(const char *spec, colourfix_t *cf, char *err, size_t errn);

/* The part of the strength to use under a light of k kelvins with the sun's
 * share in it (0..1): light= alone gives 0..1, 1 without it or when the light is
 * unknown (k <= 0); in the sun, sun= over strength= (100 over 80: 1.25). */
double colourfix_share(const colourfix_t *cf, double k, double sun);
/* The same applied to cf, its tables made again: the red cast alone, neither the
 * white nor the vignetting. */
void colourfix_light(colourfix_t *cf, double k, double sun);

/* The factors on R' and B' (gamma-encoded; the colour) and on all three
 * (kl, the vignetting) at a distance r2 = r^2 from the centre (r: 1 at the
 * array's corners), before each level's dose. */
void colourfix_factors(const colourfix_t *cf, float r2, float *kr, float *kb, float *kl);

/* Where the dark= word counts: 1 up to a luminance of 0.30 (gamma-encoded,
 * 0..1), 0 from 0.55 on, smooth between. Measured on our JPGs of the JP2's 26 mm
 * against the RAW of the same places (ten scenes, 24 and 26 Dec 2026): about
 * three times the RAW's cast below 0.3 in all of them, about once above 0.5
 * in most, one or the other between, as the scene goes. The viewfinder's
 * shader has the same formula. */
static inline float colourfix_dark(float y)
{
    const float t = y <= 0.30f ? 0.0f : y >= 0.55f ? 1.0f : (y - 0.30f) / 0.25f;
    return 1.0f - t * t * (3.0f - 2.0f * t);
}

/* The warmth's and the tint's gains on LINEAR red, green and blue (the
 * whole picture's, without the cast and the vignetting), as asked: before
 * the colour matrix, so without the effect. What the camera is asked for
 * and the DNG's as-shot white is divided by. 1, 1, 1 when off. */
void colourfix_gains(const colourfix_t *cf, double *gr, double *gg, double *gb);

/* cf in two: the white alone (the warmth and the tint) and the rest (the
 * red cast and the vignetting); one after the other they are cf. */
void colourfix_split(const colourfix_t *cf, colourfix_t *white, colourfix_t *rest);

/* The red factor as a polynomial for a shader (the viewfinder, which must
 * show what the photo will): kr ~ sum c[i] t^i, t = 2 r^2 - 1, fitted on
 * the table (least squares, degree 7). The largest error over the table
 * is returned (about 0.001 on the JP2's description); -1 when off. */
double colourfix_poly(const colourfix_t *cf, double c[8]);
/* The same for the vignetting's factor kl (1 everywhere without it). */
double colourfix_poly_lum(const colourfix_t *cf, double c[8]);

/* The description's own words again (for an event: no spaces inside a
 * value): "red=...", "strength=...", "dark=..." (over 100), "light=..." and "sun=..." (when given), "warmth=...", "tint=...", "vig=...",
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
