/* sunlight.h -- is the scene lit by the sun? What the sun does to the colour of
 * the lens's shading (its red centre is the strongest of the daylights') cannot be
 * told from its colour temperature: on the JP2 it reads as a cool LED lamp, which
 * hardly has any (docs/LENS-SHADING.md, "The light"). Its brightness tells them
 * apart: EV100 11.5 and more, against 10 for that lamp held against the lens and
 * less for lamps in a room.
 *
 * Both must agree, bright AND of the sun's temperature: a bright shade is bluer,
 * a warm lamp yellower. In between, in proportion: no jump from one photo to the
 * next. Measured on the JP2's 26 mm, 27 and 29 Dec 2026: the sun reads 4590 to
 * 4800 K (six scenes and two plates), the shade 4990. Used by the RAW's map
 * (shading.h, an entry "sun") and our JPG's fix (../sailfish/colourfix.h, sun=): a
 * camera without either is not concerned. Plain C, no state. */
#ifndef INDRAW_SUNLIGHT_H
#define INDRAW_SUNLIGHT_H
#include <math.h>

/* The light of a scene as EV at ISO 100, from an exposure the camera chose for it
 * and the compensation asked of it (stops, > 0 brighter, so a scene that looks
 * darker than it is). NAN when something is missing. */
static inline double scene_ev100(double f_number, double exposure_s, double iso, double comp_stops)
{
    if (!(f_number > 0) || !(exposure_s > 0) || !(iso > 0)) return NAN;
    return log2(f_number * f_number / exposure_s * 100.0 / iso) + comp_stops;
}

static inline double sun_ramp(double x, double none, double all)
{
    const double t = (x - none) / (all - none);
    return t < 0 ? 0 : t > 1 ? 1 : t;
}
/* 0: not the sun, or not known (ev NAN, k <= 0); 1: the sun. */
static inline double sun_share(double ev, double k)
{
    if (isnan(ev) || !(k > 0)) return 0;
    return sun_ramp(ev, 10.5, 12.0) * sun_ramp(k, 4000, 4300) * sun_ramp(k, 5000, 4800);
}
#endif
