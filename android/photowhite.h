/* photowhite.h -- the user's white (each camera's warmth and tint) asked of
 * the camera itself, for our JPG.
 *
 * A white balance is a gain on each colour of LINEAR light, before the tone
 * curve: that is where raw developers and the cameras put it. Put on the
 * finished picture as one factor per colour, it colours the light tones too
 * much (a veil) and the shadows too little, because the curve is steep in
 * the shadows and nearly flat near white. So the photo's own request
 * carries the automatic white's gains times the user's (indraw_yuv,
 * indraw_yuv_burst), while the viewfinder's automatic white keeps running.
 *
 * Only on a camera whose device profile allows it (photo_white_in_camera).
 * Not every camera follows a request's white at once, or at all (some
 * apply the viewfinder's to every photo): each frame is therefore compared
 * with the viewfinder's last image, and a frame that did not take the white
 * is left to the CLI, which corrects it afterwards (sailfish/colourfix.h).
 *
 * This file: the gains, the comparison, and tone_dose, how strongly a gain
 * on the light shows at each level of a finished picture. Plain C, no
 * state; host test android/tests/photowhite_test.c. */
#ifndef INDRAW_PHOTOWHITE_H
#define INDRAW_PHOTOWHITE_H

#include <math.h>

/* The dose at level v (0..1, gamma-encoded): a gain K on the light changes
 * the level v to about v x K^dose. It is the slope, in logarithms, of the
 * curve between the two: sRGB's gamma (1 near black, 0.45 in the light
 * tones), then from 70 % on a shoulder as the cameras', which brings it
 * down to 0 at white: what is clipped stays white. The curve is the one our
 * DNG previews use (android/hdrrender.h, hdrr_tone), set against the JP2's
 * own JPEG; a camera adapts its own to each scene, so this is close, not
 * exact. Against that curve: under 1 level of error for a gain of 1.14
 * (warmth 30), where the single exponent 1/2.2 was up to 15 off. The
 * viewfinder's shader has the same formula (colourFix). */
#define TONE_KNEE 0.7014f
static inline float tone_dose(float v)
{
    float a, w;
    if (v < 0.0f) v = 0.0f;
    if (v > 1.0f) v = 1.0f;
    a = v > 0.04045f ? (v + 0.055f) / (2.4f * v) : 1.0f;
    w = (1.0f - v) / (1.0f - TONE_KNEE);
    if (w >= 1.0f) return a;
    return a * w * (1.9985f + w * (-1.9472f + w * 0.9487f));    /* the shoulder's slope, fitted (0.03 at most) */
}

/* The gains to ask: base (R, G even, G odd, B) times the user's k (R, G, B).
 * None below 1: a channel divided could no longer reach white, and clipped
 * lights would turn magenta. All are raised together instead, and *dim (1
 * or less) is what the exposure must be multiplied by to keep the picture's
 * brightness. */
static inline void pw_gains(const float base[4], const double k[3], float out[4], double *dim)
{
    double g[4], lo, want = 1.0;
    int i;
    g[0] = base[0] * k[0]; g[1] = base[1] * k[1]; g[2] = base[2] * k[1]; g[3] = base[3] * k[2];
    lo = g[0];
    for (i = 1; i < 4; ++i) if (g[i] < lo) lo = g[i];
    for (i = 0; i < 4; ++i) if (base[i] < want) want = base[i];    /* the camera's own gains under 1 are its business */
    *dim = lo > 0 && lo < want ? lo / want : 1.0;
    for (i = 0; i < 4; ++i) out[i] = (float)(g[i] / *dim);
}

/* The mean level of a histogram of 64 bins of 4 levels, 0..1, each level
 * first changed by the gain k; 0 when empty. */
static inline double pw_mean(const long h[64], double k)
{
    double s = 0, n = 0;
    int i;
    for (i = 0; i < 64; ++i) {
        const double v = (4.0 * i + 1.5) / 255.0;
        double t = v * pow(k, tone_dose((float)v));
        if (t > 1.0) t = 1.0;
        s += h[i] * t; n += h[i];
    }
    return n > 0 ? s / n : 0.0;
}

/* How much of the white asked (k) a photo shows: its histograms (R, G, B)
 * against the viewfinder's, which does not have it. 1: all of it; 0: none.
 * Only the colours are compared (a difference in exposure moves the three
 * alike). 0 and *share set; -1: cannot tell (no viewfinder image, a white
 * too close to none, or a photo so much brighter or darker than the
 * viewfinder, about 2 EV, that the curve has bent its colours). */
static inline int pw_share(const long vf[3][64], const long photo[3][64], const double k[3], double *share)
{
    double want[3], got[3], mw = 0, mg = 0, xx = 0, xy = 0;
    int c;
    *share = 0;
    for (c = 0; c < 3; ++c) {
        const double a = pw_mean(vf[c], 1.0), b = pw_mean(vf[c], k[c]), p = pw_mean(photo[c], 1.0);
        if (a < 0.01 || b <= 0 || p <= 0) return -1;
        want[c] = log(b / a); got[c] = log(p / a);
        mw += want[c] / 3; mg += got[c] / 3;
    }
    for (c = 0; c < 3; ++c) { xx += (want[c] - mw) * (want[c] - mw); xy += (want[c] - mw) * (got[c] - mg); }
    if (sqrt(xx) < 0.02 || fabs(mg) > 0.7) return -1;
    *share = xy / xx;
    return 0;
}

#endif /* INDRAW_PHOTOWHITE_H */
