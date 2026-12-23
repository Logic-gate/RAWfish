/* adjust.h -- the haze removal, contrast, vibrance and saturation of our
 * JPG, on the merged frame (the formulas: android/adjust.h). */
#ifndef INDRAW_ADJUST_YUV_H
#define INDRAW_ADJUST_YUV_H
#include "../android/adjust.h"
#include "../android/yuvframe.h"
/* On the frame in place, on several threads. *haze_t (or NULL): the mean
 * share of light let through that the haze removal found (1: no haze).
 * 0; -1 a frame it cannot take; -2 memory. */
int adjust_apply_yuv(const adjust_t *a, ir_yuv_t *f, float *haze_t);
#endif
