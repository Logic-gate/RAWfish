/* demosaic.h -- a full colour at every pixel of a Bayer mosaic.
 *
 * Each photosite measured one colour; the two others are worked out from its
 * neighbours. Done carelessly this draws zips along the edges and false
 * colours in fine patterns, so the interpolation follows the edges:
 *   1. along the rows, then along the columns, the difference between green
 *      and the photosite's own colour is estimated everywhere (a colour's
 *      difference to green varies much more slowly than the colour itself);
 *   2. at each red or blue photosite the four directions (up, down, left,
 *      right) are blended, each counted by how smooth that difference is
 *      that way: across an edge it jumps, and the direction hardly counts;
 *   3. green = the photosite + that difference; then red and blue from their
 *      differences to green at their nearest neighbours, blended likewise.
 * Steps 1 and 2 are the published method of I. Pekkucuksen and Y. Altunbasak,
 * "Gradient Based Threshold Free Color Filter Array Interpolation", ICIP
 * 2010; the weaker second-derivative term of step 1 (1/6 instead of 1/4) and
 * the blending of step 3 are ours. Written from the paper's description; no
 * code of another program.
 *
 * To be given SQUARE ROOTS of the light (dm_encode), not the light itself:
 * the error the eye sees is then spread evenly, and bright edges stop
 * weighing more than dark ones. Measured on 40 pictures whose true colours
 * are known (blurred as by a phone's lens, a merged burst's noise): 5 dB
 * nearer to the truth than on the light itself, and 2 dB (photographs) and
 * 0.6 dB (vivid colours) nearer than Malvar, He and Cutler's filter of 2004
 * given the same roots.
 *
 * Works on a tile with a margin: the caller gives DM_MARGIN more pixels on
 * each side (mirrored outside the picture) and keeps the inside.
 */
#ifndef INDRAW_DEMOSAIC_H
#define INDRAW_DEMOSAIC_H

#include <math.h>
#include <stddef.h>

#define DM_MARGIN 14             /* what the reach of the three steps adds up to, made even */
#define DM_OFFSET 0.01f          /* light added before the root: the noise around black stays usable */

static inline float dm_encode(float v) { v += DM_OFFSET; return v > 0.0f ? sqrtf(v) : 0.0f; }
static inline float dm_decode(float r) { return r * r - DM_OFFSET; }

/* c: the tile's mosaic, w x h, encoded (dm_encode). col[4]: the colour (0
 * red, 1 green, 2 blue) of the four places of a 2x2 square, ((y & 1) << 1) |
 * (x & 1). rgb: w x h x 3, right inside the margin only. work: w x h x 5. */
static inline void dm_tile(const float *c, int w, int h, const int col[4], float *rgb, float *work)
{
    static const float fall[5] = { 0.40f, 0.25f, 0.20f, 0.10f, 0.05f };   /* a direction's five samples, the near ones first */
    const size_t n = (size_t)w * h;
    float *dh = work, *dv = work + n, *gh = work + 2 * n, *gv = work + 3 * n, *df = work + 4 * n;
    const float lap = 1.0f / 6.0f, e = 1e-4f;
    int x, y, a, b, k, q;
#define DM_COL(y, x) col[(((y) & 1) << 1) | ((x) & 1)]
    /* 1. green minus the colour, along the row and along the column */
    for (y = 2; y < h - 2; ++y) for (x = 2; x < w - 2; ++x) {
        const float *p = c + (size_t)y * w + x;
        const float s = DM_COL(y, x) == 1 ? -1.0f : 1.0f;   /* at a green, it is the colour that is estimated */
        dh[p - c] = s * (0.5f * (p[-1] + p[1]) + lap * (2 * p[0] - p[-2] - p[2]) - p[0]);
        dv[p - c] = s * (0.5f * (p[-w] + p[w]) + lap * (2 * p[0] - p[-2 * w] - p[2 * w]) - p[0]);
    }
    for (y = 3; y < h - 3; ++y) for (x = 3; x < w - 3; ++x) {
        const size_t i = (size_t)y * w + x;
        gh[i] = fabsf(dh[i - 1] - dh[i + 1]);
        gv[i] = fabsf(dv[i - w] - dv[i + w]);
    }
    /* 2. at the reds and blues: the four directions blended */
    for (y = 7; y < h - 7; ++y) for (x = 7; x < w - 7; ++x) {
        const size_t i = (size_t)y * w + x;
        float up = e, dn = e, lf = e, rt = e, v = 0;
        if (DM_COL(y, x) == 1) continue;
        for (a = 0; a < 5; ++a) for (b = -2; b <= 2; ++b) {
            up += gv[i - (size_t)a * w + b]; dn += gv[i + (size_t)a * w + b];
            lf += gh[i + (ptrdiff_t)b * w - a]; rt += gh[i + (ptrdiff_t)b * w + a];
        }
        up = 1 / (up * up); dn = 1 / (dn * dn); lf = 1 / (lf * lf); rt = 1 / (rt * rt);
        for (a = 0; a < 5; ++a)
            v += fall[a] * (up * dv[i - (size_t)a * w] + dn * dv[i + (size_t)a * w] + lf * dh[i - a] + rt * dh[i + a]);
        df[i] = v / (up + dn + lf + rt);
    }
    /* 3. green everywhere */
    for (y = 7; y < h - 7; ++y) for (x = 7; x < w - 7; ++x) {
        const size_t i = (size_t)y * w + x;
        k = DM_COL(y, x);
        rgb[3 * i + 1] = k == 1 ? c[i] : c[i] + df[i];
        if (k != 1) rgb[3 * i + k] = c[i];
    }
    /* red at the blues, blue at the reds: the four diagonal neighbours */
    for (y = 10; y < h - 10; ++y) for (x = 10; x < w - 10; ++x) {
        const size_t i = (size_t)y * w + x;
        const ptrdiff_t d[4] = { -(ptrdiff_t)w - 1, -(ptrdiff_t)w + 1, (ptrdiff_t)w - 1, (ptrdiff_t)w + 1 };
        float sw = 0, sv = 0;
        k = DM_COL(y, x);
        if (k == 1) continue;
        for (q = 0; q < 4; ++q) {
            const float g = 1e-3f + fabsf(c[i + d[q]] - c[i - d[q]]) + fabsf(c[i + d[q]] - c[i + 3 * d[q]])
                          + fabsf(rgb[3 * i + 1] - rgb[3 * (i + 2 * d[q]) + 1]), wt = 1 / (g * g);
            sw += wt; sv += wt * df[i + d[q]];
        }
        rgb[3 * i + 2 - k] = rgb[3 * i + 1] - sv / sw;
    }
    /* red and blue at the greens: the four side neighbours */
    for (y = 13; y < h - 13; ++y) for (x = 13; x < w - 13; ++x) {
        const size_t i = (size_t)y * w + x;
        const ptrdiff_t d[4] = { -(ptrdiff_t)w, (ptrdiff_t)w, -1, 1 };
        if (DM_COL(y, x) != 1) continue;
        for (k = 0; k < 3; k += 2) {
            float sw = 0, sv = 0;
            for (q = 0; q < 4; ++q) {
                const float *n1 = rgb + 3 * (i + d[q]);
                const float g = 1e-3f + fabsf(n1[k] - rgb[3 * (i - d[q]) + k]) + fabsf(n1[k] - rgb[3 * (i + 3 * d[q]) + k])
                              + fabsf(rgb[3 * i + 1] - rgb[3 * (i + 2 * d[q]) + 1]), wt = 1 / (g * g);
                sw += wt; sv += wt * (n1[1] - n1[k]);
            }
            rgb[3 * i + k] = rgb[3 * i + 1] - sv / sw;
        }
    }
#undef DM_COL
}
#endif /* INDRAW_DEMOSAIC_H */
