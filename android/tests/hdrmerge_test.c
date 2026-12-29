/* Host test of android/hdrmerge.h, the HDR photo's merge: a synthetic scene
 * of wide range photographed as five short frames and one long, each
 * shifted by a known amount, with noise as a sensor makes it (Poisson-
 * Gaussian), and an object that moves in one frame. Checks that
 *   - each frame is found where it was shifted (to the pixel);
 *   - the shadows come out much cleaner than the reference frame alone
 *     (the long frame carries them);
 *   - the highlights, which clip in the long frame, are kept from the
 *     short frames, without a bias, and cleaner than one frame;
 *   - the moving object leaves no ghost;
 *   - without the camera's noise model, the one measured is close to the
 *     true one, and the result as good;
 *   - in a dark or even place, whose tiles hold only noise, the frames are
 *     put where the hand went, and what moves by itself where it went;
 *   - bad arguments are refused.
 * gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -O2 -I android \
 *     android/tests/hdrmerge_test.c -lpthread -lm */
#include "hdrmerge.h"

#include <stdio.h>

#define W_ 512
#define H_ 384
#define WHITE 1023.0
#define BLACK 64.0
#define NS 5                       /* short frames */
#define GAIN_LONG 8.0              /* the long frame: 3 stops more */
#define NOISE_S 2e-4
#define NOISE_O 4e-6

static int fails;
#define CHECK(c, msg) do { if (c) printf("ok    %s\n", msg); else { printf("FAIL  %s\n", msg); ++fails; } } while (0)

static uint64_t rng = 88172645463325252ull;
static double urand(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (rng >> 11) * (1.0 / 9007199254740992.0); }
static double nrand(void) { double u = urand(), v = urand(); if (u < 1e-12) u = 1e-12; return sqrt(-2 * log(u)) * cos(2 * M_PI * v); }

/* The scene's light at (x, y), at the short frames' scale (1 = their white):
 * a dark gradient with a natural-looking texture (value noise at three
 * scales, not periodic: a periodic pattern can be aligned on any period),
 * a bright window and a brighter lamp. */
static float *scene;
#define SW (W_ + 64)
#define SH (H_ + 64)
static double grid[3][64][64];
static double value_noise(int x, int y)
{
    static const int cell[3] = { 48, 12, 3 };
    static const double amp[3] = { 0.5, 0.35, 0.15 };
    double s = 0;
    int k;
    for (k = 0; k < 3; ++k) {
        const double fx = (double)x / cell[k], fy = (double)y / cell[k];
        const int ix = (int)fx, iy = (int)fy;
        const double ax = fx - ix, ay = fy - iy;
        const double v = grid[k][iy % 64][ix % 64] * (1 - ax) * (1 - ay) + grid[k][iy % 64][(ix + 1) % 64] * ax * (1 - ay)
                       + grid[k][(iy + 1) % 64][ix % 64] * (1 - ax) * ay + grid[k][(iy + 1) % 64][(ix + 1) % 64] * ax * ay;
        s += amp[k] * v;
    }
    return s;                                    /* 0 .. 1 */
}
static void make_scene(void)
{
    int x, y, k;
    for (k = 0; k < 3; ++k) for (y = 0; y < 64; ++y) for (x = 0; x < 64; ++x) grid[k][y][x] = urand();
    scene = malloc(sizeof(float) * SW * SH);
    for (y = 0; y < SH; ++y)
        for (x = 0; x < SW; ++x) {
            double L = (0.002 + 0.05 * x / SW) * (0.4 + 1.2 * value_noise(x, y));   /* the shadows */
            if (x > SW / 2 && x < SW / 2 + 140 && y > 60 && y < 200) L = 0.3 + 0.6 * value_noise(x + 999, y);   /* the window */
            if ((x - 120) * (x - 120) + (y - 280) * (y - 280) < 900) L = 0.9;   /* the lamp */
            scene[y * SW + x] = (float)L;
        }
}
static double scene_at(int x, int y) { return scene[(y + 32) * SW + (x + 32)]; }

/* Frame k: scene(p - s), gain g, a moving square if `ghost`. */
static uint16_t *shoot(int sx, int sy, double g, int ghost)
{
    uint16_t *p = malloc(sizeof(uint16_t) * W_ * H_);
    int x, y;
    for (y = 0; y < H_; ++y)
        for (x = 0; x < W_; ++x) {
            double L = scene_at(x - sx, y - sy), v, var;
            if (ghost && x >= 300 && x < 360 && y >= 250 && y < 310) L += 0.4;   /* something passed */
            v = L * g;
            if (v > 1) v = 1;
            var = NOISE_S * v + NOISE_O;
            v += sqrt(var) * nrand();
            v = BLACK + v * (WHITE - BLACK);
            if (v < 0) v = 0;
            if (v > WHITE) v = WHITE;
            p[y * W_ + x] = (uint16_t)(v + 0.5);
        }
    return p;
}

static const int shift[NS + 1][2] = { { 0, 0 }, { 4, -6 }, { 10, 2 }, { -8, 6 }, { 2, 2 }, { 6, -4 } };

/* Errors of an image (the merged output, or a frame alone) against the
 * truth seen from the reference, in three regions. */
typedef struct { double shadow_rmse, high_rmse, high_bias, ghost_bias; } errs_t;
static errs_t measure(const uint16_t *img, double scale, double gain, int rx, int ry)
{
    errs_t e = { 0, 0, 0, 0 };
    long ns = 0, nh = 0, ng = 0;
    int x, y;
    for (y = 8; y < H_ - 8; ++y)
        for (x = 8; x < W_ - 8; ++x) {
            const double t = scene_at(x - rx, y - ry);
            const double v = (img[y * W_ + x] / scale - BLACK) / (WHITE - BLACK) / gain;
            const double d = v - (t > 1 ? 1 : t);
            if (x >= 300 && x < 360 && y >= 250 && y < 310) { e.ghost_bias += d; ++ng; continue; }
            if (t < 0.03) { e.shadow_rmse += d * d; ++ns; }
            else if (t > 0.2 && t < 0.95) { e.high_rmse += d * d; e.high_bias += d; ++nh; }
        }
    e.shadow_rmse = sqrt(e.shadow_rmse / ns);
    e.high_rmse = sqrt(e.high_rmse / nh);
    e.high_bias /= nh;
    e.ghost_bias /= ng;
    return e;
}

static int run(int camera_noise, const char *what)
{
    hdr_in_t in;
    hdr_report_t rep;
    uint16_t *fr[NS + 1], *out = malloc(sizeof(uint16_t) * W_ * H_);
    int i, k, rc, ok_shift = 1;
    char msg[160];
    errs_t eo, er;
    memset(&in, 0, sizeof in);
    in.w = W_; in.h = H_; in.white = WHITE; in.n = NS + 1; in.out_scale = 64;
    for (k = 0; k < 4; ++k) in.out_black[k] = BLACK;
    for (i = 0; i <= NS; ++i) {
        const int is_long = i == NS;
        fr[i] = shoot(shift[i][0], shift[i][1], is_long ? GAIN_LONG : 1.0, i == 4);   /* frame 4: the moving object */
        in.f[i].px = fr[i];
        for (k = 0; k < 4; ++k) {
            in.f[i].black[k] = BLACK;
            in.f[i].noise_s[k] = NOISE_S; in.f[i].noise_o[k] = camera_noise == 2 ? 0 : NOISE_O;   /* 2: as the JP2 says it */
        }
        in.f[i].gain = is_long ? GAIN_LONG : 1.0;
        in.f[i].iso = 100;
        in.f[i].have_noise = camera_noise;
        in.f[i].is_long = is_long;
    }
    rc = hdr_merge(&in, out, &rep);
    snprintf(msg, sizeof msg, "%s: merged (ref %d, align %.0f ms, merge %.0f ms)", what, rep.ref, rep.ms_align, rep.ms_merge);
    CHECK(rc == 0, msg);
    if (rc) return 1;
    CHECK(rep.ref >= 0 && rep.ref < 3, "the reference is one of the first three short frames");
    for (i = 0; i <= NS; ++i) {
        const int ex = shift[i][0] - shift[rep.ref][0], ey = shift[i][1] - shift[rep.ref][1];
        if (i == rep.ref) continue;
        if (rep.dx[i] != ex || rep.dy[i] != ey) {
            printf("      frame %d: found %d,%d, shifted %d,%d\n", i, rep.dx[i], rep.dy[i], ex, ey);
            ok_shift = 0;
        }
    }
    snprintf(msg, sizeof msg, "%s: every frame found where it was shifted", what);
    CHECK(ok_shift, msg);
    eo = measure(out, 64.0, 1.0, shift[rep.ref][0], shift[rep.ref][1]);
    er = measure(fr[rep.ref], 1.0, 1.0, shift[rep.ref][0], shift[rep.ref][1]);
    printf("      shadows rmse %.5f (one frame %.5f); highlights rmse %.5f (one frame %.5f), bias %+.5f; ghost bias %+.4f\n",
           eo.shadow_rmse, er.shadow_rmse, eo.high_rmse, er.high_rmse, eo.high_bias, eo.ghost_bias);
    printf("      weights:");
    for (i = 0; i <= NS; ++i) printf(" %.0f%%", rep.used_pct[i]);
    printf("\n");
    snprintf(msg, sizeof msg, "%s: shadows at least 2.5 times cleaner than one frame (the long frame)", what);
    CHECK(eo.shadow_rmse * 2.5 < er.shadow_rmse, msg);
    snprintf(msg, sizeof msg, "%s: highlights cleaner than one frame, no bias", what);
    CHECK(eo.high_rmse < er.high_rmse * 0.8 && fabs(eo.high_bias) < 0.004, msg);
    snprintf(msg, sizeof msg, "%s: the moving object leaves no ghost", what);
    CHECK(fabs(eo.ghost_bias) < 0.02, msg);
    if (!camera_noise) {
        snprintf(msg, sizeof msg, "measured noise model s=%.2e o=%.2e close to the true one (%.0e, %.0e)", rep.noise_s, rep.noise_o, NOISE_S, NOISE_O);
        CHECK(rep.noise_measured && rep.noise_s > NOISE_S / 2 && rep.noise_s < NOISE_S * 2 &&
              rep.noise_o > NOISE_O / 3 && rep.noise_o < NOISE_O * 3, msg);
    }
    if (camera_noise == 2) {
        const double want = sqrt(NOISE_O) * (WHITE - BLACK);
        snprintf(msg, sizeof msg, "a camera that says no read noise: %.2f steps measured, %.2f there", rep.read_noise, want);
        CHECK(rep.read_noise > want / 1.5 && rep.read_noise < want * 1.5, msg);
    } else CHECK(rep.read_noise == 0, "the camera's own read noise is not touched");
    for (i = 0; i <= NS; ++i) free(fr[i]);
    free(out);
    return 0;
}

/* A photo as those of 29 December 2026: detail in two bright corners, and between them a wall
 * and a dark place with nothing to go by, the hand moved and turned a little; in the
 * middle of the wall a thing that moved by itself. How many tiles are put more than 2
 * grey pixels from the truth, by the search alone, then once settled. */
static double corner(double x, double y)
{
    if ((x < 330 && y < 250) || (x > 860 && y > 640)) return 60 + 25 * sin(x / 9) * sin(y / 11) + 15 * sin((x + 1.7 * y) / 23);
    return x > 600 ? 0.8 + 0.4 * x / 1024 : 6 + 4 * x / 1024;
}
static double thing(double x, double y) { return 30 + 12 * sin(x / 5) * sin(y / 6) + 8 * sin((x - 1.3 * y) / 13); }
static void test_settle(void)
{
    enum { W = 1024, H = 768 };
    const double turn = 0.003, sx = 7, sy = -5;
    uint16_t *px[2];
    hdr_in_t in;
    hdr_pyr_t p[2];
    hdr_field_t f;
    int i, k, x, y, astray[2] = { 0, 0 }, own = 0, all = 0;
    char msg[200];
    memset(&in, 0, sizeof in);
    in.w = W; in.h = H; in.n = 2; in.white = WHITE;
    for (i = 0; i < 2; ++i) {
        px[i] = malloc((size_t)W * H * sizeof **px);
        if (!px[i]) exit(1);
        for (y = 0; y < H; ++y)
            for (x = 0; x < W; ++x) {
                double v = i ? corner(x - sx - turn * (y - H / 2), y - sy + turn * (x - W / 2)) : corner(x, y);
                if (x >= 416 + 20 * i && x < 544 + 20 * i && y >= 448 + 12 * i && y < 576 + 12 * i) v = thing(x - 20 * i, y - 12 * i);
                v += BLACK + sqrt(0.057 * v + 0.18) * nrand();                      /* the Jolla Phone 2's noise at ISO 100, in steps */
                px[i][y * W + x] = (uint16_t)(v < 0 ? 0 : v + 0.5);
            }
        in.f[i].px = px[i]; in.f[i].gain = 1;
        for (k = 0; k < 4; ++k) in.f[i].black[k] = BLACK;
        if (hdr_pyr_build(&in, &in.f[i], 0, 2, &p[i])) exit(1);
    }
    if (hdr_align(&p[0], &p[1], 2, &f)) exit(1);
    for (k = 0; k < 2; ++k) {
        if (k && hdr_settle(&p[0], &p[1], 2, &f)) exit(1);
        for (all = own = i = 0; i < f.tw * f.th; ++i) {
            const int cx = 32 * (i % f.tw) + 16, cy = 32 * (i / f.tw) + 16;
            const double tx = (sx + turn * (cy - H / 2)) / 2, ty = (sy - turn * (cx - W / 2)) / 2;
            if (cx > 416 && cx < 544 && cy > 448 && cy < 576) { own += f.dx[i] == 10 && f.dy[i] == 6; continue; }
            if (cx > 370 && cx < 600 && cy > 400 && cy < 620) continue;             /* its edges */
            ++all; astray[k] += hypot(f.dx[i] - tx, f.dy[i] - ty) > 2;
        }
    }
    snprintf(msg, sizeof msg, "tiles with only noise: %d of %d astray by the search, %d once settled", astray[0], all, astray[1]);
    CHECK(astray[0] > all / 5 && astray[1] * 100 <= all, msg);
    snprintf(msg, sizeof msg, "what moved by itself keeps its own shift: %d of 16 tiles", own);
    CHECK(own == 16, msg);
    for (i = 0; i < 2; ++i) { hdr_pyr_free(&p[i]); free(px[i]); }
    free(f.dx); free(f.dy);
}

int main(void)
{
    hdr_in_t in;
    hdr_report_t rep;
    uint16_t px[4];
    make_scene();
    run(1, "camera noise model");
    run(0, "measured noise model");
    run(2, "no read noise given");
    test_settle();
    memset(&in, 0, sizeof in);
    CHECK(hdr_merge(&in, px, &rep) == -1, "no frames: refused");
    in.w = 63; in.h = 64; in.n = 2; in.white = WHITE;
    CHECK(hdr_merge(&in, px, &rep) == -1, "an odd or too small size: refused");
    free(scene);
    printf("%s\n", fails ? "hdrmerge: FAILED" : "hdrmerge: all OK");
    return fails != 0;
}
