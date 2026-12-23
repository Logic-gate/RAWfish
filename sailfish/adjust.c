/* adjust.c -- see adjust.h. */
#define _POSIX_C_SOURCE 200809L
#include "adjust.h"

#include <pthread.h>
#include <stdint.h>
#include <unistd.h>

/* the weights of Y in red, green and blue (BT.601, as our JPEGs) */
static const float k_lum[3] = { 0.299f, 0.587f, 0.114f };

typedef struct {
    const adjust_t *a;
    const haze_map_t *hz;       /* NULL: no haze removal */
    ir_yuv_t *f;
    int by0, by1;               /* rows of 2x2 blocks    */
} job_t;

static uint8_t to_byte(float v) { return (uint8_t)(v <= 0.0f ? 0 : v >= 255.0f ? 255 : (int)(v + 0.5f)); }

/* One band. A 2x2 block shares its U and V: haze removal and contrast work
 * on each pixel's Y, the colour's strength on the block's U and V (they are
 * the colour's distance from its grey). */
static void *band(void *p)
{
    const job_t *j = p;
    ir_yuv_t *f = j->f;
    const int cw = f->w / 2;
    const float k = j->a->contrast / 100.0f, vib = j->a->vibrance / 100.0f, sat = j->a->saturation / 100.0f;
    const float iw = 1.0f / f->w, ih = 1.0f / f->h, q = 1.0f / 255.0f;
    float ay = 0, au = 0, av = 0;
    int bx, by, i;
    if (j->hz) {                                 /* the haze's light, as Y U V */
        const float *A = j->hz->air;
        ay = k_lum[0] * A[0] + k_lum[1] * A[1] + k_lum[2] * A[2];
        au = 0.5f * (A[2] - ay) / (1 - k_lum[2]);
        av = 0.5f * (A[0] - ay) / (1 - k_lum[0]);
    }
    for (by = j->by0; by < j->by1; ++by) {
        uint8_t *y0 = f->y + (size_t)by * 2 * f->w, *up = f->u + (size_t)by * cw, *vp = f->v + (size_t)by * cw;
        for (bx = 0; bx < cw; ++bx) {
            uint8_t *yp[4] = { y0 + bx * 2, y0 + bx * 2 + 1, y0 + f->w + bx * 2, y0 + f->w + bx * 2 + 1 };
            float y[4], u = (up[bx] - 128.0f) * q, v = (vp[bx] - 128.0f) * q, my = 0;
            for (i = 0; i < 4; ++i) y[i] = *yp[i] * q;
            if (j->hz) {
                const float t = haze_t(j->hz, (bx * 2 + 1) * iw, (by * 2 + 1) * ih, 0.25f * (y[0] + y[1] + y[2] + y[3])), r = 1.0f / t;
                for (i = 0; i < 4; ++i) y[i] = (y[i] - ay) * r + ay;
                u = (u - au) * r + au; v = (v - av) * r + av;
            }
            if (k != 0.0f) for (i = 0; i < 4; ++i) y[i] = adjust_curve(y[i], k);
            if (vib != 0.0f || sat != 0.0f) {
                float rgb[3], s;
                for (i = 0; i < 4; ++i) my += 0.25f * adjust_clamp(y[i], 0, 1);
                rgb[0] = my + 1.402f * v; rgb[1] = my - 0.344136f * u - 0.714136f * v; rgb[2] = my + 1.772f * u;
                for (i = 0; i < 3; ++i) rgb[i] = adjust_clamp(rgb[i], 0, 1);
                s = adjust_chroma(rgb, my, vib, sat);
                u *= s; v *= s;
            }
            for (i = 0; i < 4; ++i) *yp[i] = to_byte(y[i] * 255.0f);
            up[bx] = to_byte(u * 255.0f + 128.0f); vp[bx] = to_byte(v * 255.0f + 128.0f);
        }
    }
    return NULL;
}

/* The small copy the haze map is made from: about 512 pixels wide, each the
 * mean of its square of the frame. */
static int small_map(const ir_yuv_t *f, int haze, haze_map_t *m)
{
    const int s = ((f->w + 511) / 512 + 1) / 2 > 0 ? ((f->w + 511) / 512 + 1) / 2 : 1;   /* in 2x2 blocks */
    const int cw = f->w / 2, w = cw / s, h = f->h / 2 / s;
    float *rgb;
    int x, y, i, j, rc;
    if (w < 4 || h < 4) return -1;
    rgb = malloc((size_t)w * h * 3 * sizeof(float));
    if (!rgb) return -2;
    for (y = 0; y < h; ++y) for (x = 0; x < w; ++x) {
        long sy = 0, su = 0, sv = 0;
        const float n = 1.0f / (s * s);
        float Y, U, V, *o = rgb + 3 * ((size_t)y * w + x);
        for (j = 0; j < s; ++j) for (i = 0; i < s; ++i) {
            const size_t c = (size_t)(y * s + j) * cw + x * s + i;
            sy += f->y[(size_t)(y * s + j) * 2 * f->w + (x * s + i) * 2];
            su += f->u[c]; sv += f->v[c];
        }
        Y = sy * n / 255.0f; U = (su * n - 128.0f) / 255.0f; V = (sv * n - 128.0f) / 255.0f;
        o[0] = adjust_clamp(Y + 1.402f * V, 0, 1);
        o[1] = adjust_clamp(Y - 0.344136f * U - 0.714136f * V, 0, 1);
        o[2] = adjust_clamp(Y + 1.772f * U, 0, 1);
    }
    rc = haze_build(rgb, w, h, k_lum, haze, m);
    free(rgb);
    return rc ? -2 : 0;
}

int adjust_apply_yuv(const adjust_t *a, ir_yuv_t *f, float *haze_t_out)
{
    haze_map_t m;
    job_t jobs[8];
    pthread_t th[8];
    int started[8] = { 0 }, k, rc;
    const long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    int n = ncpu < 1 ? 1 : ncpu > 8 ? 8 : (int)ncpu;
    memset(&m, 0, sizeof m);
    if (haze_t_out) *haze_t_out = 1.0f;
    if (!a || !f || !f->y || !f->u || !f->v || f->w < 16 || f->h < 16 || (f->w & 1) || (f->h & 1)) return -1;
    if (!adjust_active(a)) return 0;
    if (a->haze > 0) {
        if ((rc = small_map(f, a->haze, &m))) return rc;
        if (haze_t_out) *haze_t_out = m.mean_t;
    }
    if (n > f->h / 2) n = f->h / 2;
    for (k = 0; k < n; ++k) {
        jobs[k].a = a; jobs[k].hz = a->haze > 0 ? &m : NULL; jobs[k].f = f;
        jobs[k].by0 = (int)((long)f->h / 2 * k / n); jobs[k].by1 = (int)((long)f->h / 2 * (k + 1) / n);
    }
    for (k = 1; k < n; ++k) started[k] = pthread_create(&th[k], NULL, band, &jobs[k]) == 0;
    band(&jobs[0]);
    for (k = 1; k < n; ++k) if (started[k]) pthread_join(th[k], NULL); else band(&jobs[k]);
    haze_free(&m);
    return 0;
}
