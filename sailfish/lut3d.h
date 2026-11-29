/* lut3d.h -- 3D colour lookup tables (LUTs), the colour part of a filter
 * (docs/FILTERS.md). A LUT maps every colour to another: it carries any
 * global colour edit -- curves, levels, saturation, colour balance, a film
 * look -- made in another program and exported, whatever that program did.
 *
 * Two file formats exist for the same table:
 *   - .cube (Adobe/IRIDAS text: "LUT_3D_SIZE N" then N^3 lines "R G B",
 *     red changing fastest), read here (lut3d_load_cube);
 *   - Hald CLUT (a PNG: an identity image of every colour, edited in the
 *     program, exported): its pixels are turned into a table here
 *     (lut3d_from_hald); decoding the PNG is the caller's (the app, with
 *     Qt), and the app writes the result as a .cube (lut3d_write_cube) for
 *     the CLI, which has no PNG decoder.
 *
 * Applied to our JPG before it is compressed (lut3d_apply_yuv): each pixel
 * of the planar 4:2:0 frame goes to RGB (JFIF, full range: what the frame
 * is and what the JPEG says), through the table (trilinear), back to YUV;
 * the two colour planes average the four pixels they cover.
 *
 * Plain C (C11), no dependency: the CLI and the app both build it (the app
 * as a C file of its qmake project, through this header from C++),
 * and a host test checks it (sailfish/tests/lut3d_test.c). */
#ifndef INDRAW_LUT3D_H
#define INDRAW_LUT3D_H
#include <stddef.h>
#include <stdint.h>
#include "../android/yuvframe.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The table sizes accepted: 2 to 65 points per side (65^3 x 3 floats is
 * 3.3 MB). A larger Hald CLUT is resampled to 64 (lut3d_from_hald). */
#define LUT3D_MIN 2
#define LUT3D_MAX 65

typedef struct {
    int n;             /* points per side                                      */
    float *rgb;        /* n^3 entries of 3 floats, 0..1, red fastest then green */
    char title[64];    /* the file's TITLE, "" if none                         */
} lut3d_t;

/* Parses the text of a .cube file (len bytes, need not end in '\0').
 * Accepted: comments (#), TITLE, LUT_3D_SIZE, DOMAIN_MIN / DOMAIN_MAX
 * (values rescaled to 0..1), then the N^3 lines; values outside 0..1 are
 * clamped. Refused (-1, the reason in err): a 1D LUT (LUT_1D_SIZE), a size
 * out of 2..65, a short or malformed table. 0 on success (out->rgb
 * malloc'd: lut3d_free). */
int lut3d_parse_cube(const char *text, size_t len, lut3d_t *out, char *err, size_t errn);

/* The same from a file (at most 16 MB). */
int lut3d_load_cube(const char *path, lut3d_t *out, char *err, size_t errn);

/* The table of a Hald CLUT image: w x h pixels of 3 bytes (R, G, B), rows
 * `stride` bytes apart. A Hald of level L is a square of L^3 pixels a side
 * holding (L^2)^3 colours (level 8: 512 x 512, 64 per side); levels 2 to 16
 * are accepted; above 8 (more than 64 per side) the table is resampled to
 * 64. 0, or -1 with the reason in err (not square, not a Hald size). */
int lut3d_from_hald(const uint8_t *rgb, int w, int h, int stride, lut3d_t *out, char *err, size_t errn);

/* Writes l as a .cube file (TITLE given if not NULL/empty). 0 or -1. */
int lut3d_write_cube(const lut3d_t *l, const char *path, const char *title);

/* Frees the table (l->rgb), leaves l empty. */
void lut3d_free(lut3d_t *l);

/* The table's colour for (r, g, b), each 0..1: trilinear interpolation
 * between the 8 nearest points. */
void lut3d_sample(const lut3d_t *l, float r, float g, float b, float out[3]);

/* Applies l to f in place, at strength 0..100 (100: the table's colours;
 * 50: half way between the photo's and the table's; 0: nothing). On as
 * many threads as there are cores (8 at most). 0, or -1 (bad frame). */
int lut3d_apply_yuv(const lut3d_t *l, int strength, ir_yuv_t *f);

#ifdef __cplusplus
}
#endif
#endif
