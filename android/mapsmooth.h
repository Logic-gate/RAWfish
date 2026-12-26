/* mapsmooth.h -- a lens-shading map given more points, along smooth curves.
 *
 * The camera's map is coarse (16 x 12 points on the Jolla Phone 2), and what
 * reads it joins its points by straight lines: raw developers do (the DNG
 * specification), and so does our own development. The true gains curve
 * between the points; the straight lines bend at each of them, and on a
 * smooth, dim wall the bends show as a grid. So the points in between are
 * worked out here first, on Catmull-Rom curves that go through the camera's
 * own points: four times finer, a straight line is then 16 times closer to
 * the curve. Plain C; host test android/tests/hdrrender_test.c. */
#ifndef INDRAW_MAPSMOOTH_H
#define INDRAW_MAPSMOOTH_H

#include <stdlib.h>

#define MAPSMOOTH_X 4            /* new steps for one of the map's */
#define MAPSMOOTH_MAX 64         /* a map with more points each way is fine enough */

/* The curve at t (0..1) between v[i] and v[i + 1], n values `step` apart; past
 * the ends the map goes on straight. */
static inline float mapsmooth_at(const float *v, int n, int step, int i, float t)
{
    const float p1 = v[i * step], p2 = v[(i + 1) * step];
    const float p0 = i > 0 ? v[(i - 1) * step] : 2 * p1 - p2, p3 = i + 2 < n ? v[(i + 2) * step] : 2 * p2 - p1;
    return p1 + 0.5f * t * (p2 - p0 + t * (2 * p0 - 5 * p1 + 4 * p2 - p3 + t * (3 * (p1 - p2) + p3 - p0)));
}

/* map (*rows x *cols points of 4 gains, row by row) with more points: a new
 * buffer to be freed, *rows and *cols changed to its size. NULL, and nothing
 * changed: no memory, or a map too small or already fine. */
static inline float *mapsmooth(const float *map, int *rows, int *cols)
{
    const int h = *rows, w = *cols, H = (h - 1) * MAPSMOOTH_X + 1, W = (w - 1) * MAPSMOOTH_X + 1;
    float *mid, *out;
    int x, y, k;
    if (!map || h < 2 || w < 2 || h > MAPSMOOTH_MAX || w > MAPSMOOTH_MAX) return NULL;
    mid = malloc(sizeof(float) * 4 * (size_t)h * (size_t)W);
    out = malloc(sizeof(float) * 4 * (size_t)H * (size_t)W);
    if (!mid || !out) { free(mid); free(out); return NULL; }
    for (y = 0; y < h; ++y) for (x = 0; x < W; ++x) {         /* along the rows ... */
        const int i = x / MAPSMOOTH_X < w - 1 ? x / MAPSMOOTH_X : w - 2;
        for (k = 0; k < 4; ++k) mid[(y * W + x) * 4 + k] = mapsmooth_at(map + y * w * 4 + k, w, 4, i, (float)x / MAPSMOOTH_X - i);
    }
    for (y = 0; y < H; ++y) for (x = 0; x < W; ++x) {         /* ... then down the columns */
        const int i = y / MAPSMOOTH_X < h - 1 ? y / MAPSMOOTH_X : h - 2;
        for (k = 0; k < 4; ++k) out[(y * W + x) * 4 + k] = mapsmooth_at(mid + x * 4 + k, h, W * 4, i, (float)y / MAPSMOOTH_X - i);
    }
    free(mid);
    *rows = H; *cols = W;
    return out;
}

#endif /* INDRAW_MAPSMOOTH_H */
