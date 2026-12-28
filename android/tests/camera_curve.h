/* camera_curve.h -- the camera's own curve, as the tests take it (the doses of
 * photowhite.h and colourfix.c stand for it): a light of 1, the viewfinder's white, to 0..1,
 * gamma included: a little gain, straight up to a knee, a shoulder (the DNG
 * preview's curve, set against the JP2's own JPEG), then sRGB's gamma; and back. */
#ifndef INDRAW_CAMERA_CURVE_H
#define INDRAW_CAMERA_CURVE_H
#include <math.h>
#define CAM_GAIN 1.2
#define CAM_KNEE 0.45
static inline double cam_tone(double v)
{
    double s = v * CAM_GAIN;
    if (s <= 0) return 0;
    if (s > CAM_KNEE) s = CAM_KNEE + (1 - CAM_KNEE) * (1 - exp(-(s - CAM_KNEE) / (1 - CAM_KNEE)));
    return s <= 0.0031308 ? 12.92 * s : 1.055 * pow(s, 1 / 2.4) - 0.055;
}
static inline double cam_untone(double e)
{
    double s;
    if (e <= 0) return 0;
    if (e > 0.995) e = 0.995;
    s = e <= 0.04045 ? e / 12.92 : pow((e + 0.055) / 1.055, 2.4);
    if (s > CAM_KNEE) s = CAM_KNEE - (1 - CAM_KNEE) * log(1 - (s - CAM_KNEE) / (1 - CAM_KNEE));
    return s / CAM_GAIN;
}
#endif
