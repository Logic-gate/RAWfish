/* Host test of android/hdrrender.h and demosaic.h, the HDR photo's
 * development. Synthetic scenes, seen through a colour filter with a white
 * balance and a lens shading; checks that
 *   - the full colours come close to the truth, and much closer than a plain
 *     average of the neighbours, for the four colour filter layouts;
 *   - a grey stays grey, whatever its brightness, shading and layout, and a
 *     clipped highlight comes out white, not pink;
 *   - the tone curve always rises, and its inverse is its inverse;
 *   - a bright window and a dark room are both seen, the window's detail
 *     kept where the viewfinder's exposure would show white;
 *   - an ordinary scene keeps its brightness; the look's values act;
 *   - the zoom's part is the same picture; no seam between the tiles; the
 *     result does not depend on the number of threads;
 *   - the adjustments act, noise near black does no harm, bad arguments are
 *     refused.
 * gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -O2 -I android \
 *     android/tests/hdrrender_test.c -lpthread -lm */
#include "hdrrender.h"
#include "mapsmooth.h"

#include <stdio.h>

#define W_ 512
#define H_ 384
#define BLACK 1024.0
#define WHITE 65472.0
#define WB_R 2.0
#define WB_B 1.6

static int fails;
#define CHECK(c, msg) do { if (c) printf("ok    %s\n", msg); else { printf("FAIL  %s\n", msg); ++fails; } } while (0)

static float scene[W_ * H_ * 3];          /* the light, balanced: 1 = the viewfinder's white */
static uint16_t raw[W_ * H_];
static uint8_t Y[W_ * H_], U[W_ * H_ / 4], V[W_ * H_ / 4], Y2[W_ * H_], U2[W_ * H_ / 4], V2[W_ * H_ / 4];
static float shade[5 * 7 * 4];

static unsigned seed = 7;
static double rnd(void) { seed = seed * 1103515245u + 12345u; return ((seed >> 16) & 32767) / 32767.0 - 0.5; }

/* What the sensor records, `stops` under the viewfinder. */
static void shoot(hdrr_in_t *in, int cfa, double stops, int shaded, double noise)
{
    int x, y, k, col[4];
    memset(in, 0, sizeof *in);
    in->px = raw; in->w = in->cw = W_; in->h = in->ch = H_; in->white = WHITE; in->cfa = cfa; in->stops = stops;
    for (k = 0; k < 4; ++k) in->black[k] = BLACK;
    in->look = (hdrr_look_t)HDRR_LOOK_DEFAULT;
    in->wb_r = WB_R; in->wb_b = WB_B; in->m[0] = in->m[4] = in->m[8] = 1; in->threads = 2;
    if (shaded) { in->shade = shade; in->sr = 5; in->sc = 7; }
    for (y = 0; y < 5; ++y) for (x = 0; x < 7; ++x) for (k = 0; k < 4; ++k)
        shade[(y * 7 + x) * 4 + k] = 1.0f + (float)(((x - 3) * (x - 3) + (y - 2) * (y - 2)) * (0.06 + 0.01 * k));
    hdrr_cfa(cfa, col);
    for (y = 0; y < H_; ++y) for (x = 0; x < W_; ++x) {
        const int c = col[((y & 1) << 1) | (x & 1)];
        double v = scene[(y * W_ + x) * 3 + c] * exp2(-stops) / (c == 0 ? WB_R : c == 2 ? WB_B : 1.0);
        if (shaded) v /= hdrr_shade(in, c, (float)x, (float)y);
        v = BLACK + (v + noise * rnd()) * (WHITE - BLACK);
        raw[y * W_ + x] = (uint16_t)(v < 0 ? 0 : v > WHITE ? WHITE : v + 0.5);
    }
}
static void flat(float r, float g, float b)
{
    int i;
    for (i = 0; i < W_ * H_; ++i) { scene[3 * i] = r; scene[3 * i + 1] = g; scene[3 * i + 2] = b; }
}
static double mean(const uint8_t *p, int w, int x0, int y0, int x1, int y1)
{
    double s = 0;
    int x, y;
    for (y = y0; y < y1; ++y) for (x = x0; x < x1; ++x) s += p[y * w + x];
    return s / ((x1 - x0) * (double)(y1 - y0));
}
/* A light developed alone, no tone mapping: 0..255. */
static double plain(double v) { return 255 * adjust_curve((float)hdrr_camera(hdrr_tone(v)), 0.15f); }
static int worst(const uint8_t *p, int n, int v)
{
    int i, m = 0;
    for (i = 0; i < n; ++i) if (abs(p[i] - v) > m) m = abs(p[i] - v);
    return m;
}

/* Rings of colour whose detail gets finer outwards: hard for a demosaic. */
static void rings(void)
{
    int x, y;
    for (y = 0; y < H_; ++y) for (x = 0; x < W_; ++x) {
        const double dx = x - W_ / 2, dy = y - H_ / 2, r2 = dx * dx + dy * dy, a = 0.25 + 0.2 * cos(r2 / 260.0), t = atan2(dy, dx);
        float *s = scene + (y * W_ + x) * 3;
        s[0] = (float)(a * (1 + 0.4 * cos(t))); s[1] = (float)a; s[2] = (float)(a * (1 - 0.4 * cos(t)));
    }
}
static double demosaic_error(int cfa, int plain)
{
    static float mos[W_ * H_], rgb[W_ * H_ * 3], work[W_ * H_ * 5];
    int x, y, k, i, j, col[4];
    double e = 0, n = 0;
    hdrr_cfa(cfa, col);
    for (y = 0; y < H_; ++y) for (x = 0; x < W_; ++x)
        mos[y * W_ + x] = dm_encode(scene[(y * W_ + x) * 3 + col[((y & 1) << 1) | (x & 1)]]);
    if (!plain) dm_tile(mos, W_, H_, col, rgb, work);
    for (y = DM_MARGIN; y < H_ - DM_MARGIN; ++y) for (x = DM_MARGIN; x < W_ - DM_MARGIN; ++x) for (k = 0; k < 3; ++k) {
        double v, d;
        if (plain) {                      /* the mean of that colour's photosites around */
            double s = 0, m = 0;
            for (j = -1; j <= 1; ++j) for (i = -1; i <= 1; ++i)
                if (col[(((y + j) & 1) << 1) | ((x + i) & 1)] == k) { s += dm_decode(mos[(y + j) * W_ + x + i]); m += 1; }
            v = s / m;
        } else v = dm_decode(rgb[(y * W_ + x) * 3 + k]);
        d = v - scene[(y * W_ + x) * 3 + k];
        e += d * d; n += 1;
    }
    return sqrt(e / n);
}

int main(void)
{
    hdrr_in_t in;
    hdrr_report_t rep;
    static const char *const cn[4] = { "RGGB", "GRBG", "GBRG", "BGGR" };
    char msg[160];
    int c, i, x, y, ok, rc;
    double a, b;

    rings();
    for (c = 0; c < 4; ++c) {
        a = demosaic_error(c, 0); b = demosaic_error(c, 1);
        snprintf(msg, sizeof msg, "demosaic, %s: error %.4f, a third at most of a plain average's (%.4f)", cn[c], a, b);
        CHECK(a * 3 < b, msg);
    }

    ok = 1;
    for (a = 0, b = -1; a < 16; a += 0.003) { const double t = hdrr_tone(a); if (t <= b && t < 0.99999) ok = 0; if (t < 0.99 && fabs(hdrr_untone(t) - a) > 1e-3 * (a + 0.01)) ok = 0; b = t; }
    CHECK(ok, "the tone curve always rises, and its inverse is its inverse");
    {
        static hdrr_curve_t cv;
        hdrr_curve_make(&cv, 0);
        for (ok = 1, a = 0; a < 16; a += 0.0007) if (fabs(hdrr_curve(&cv, (float)a) - hdrr_tone(a)) > 1e-3) ok = 0;
        CHECK(ok, "its table is the curve, to 0.001");
        for (ok = 1, b = -1, a = 0; a <= 1; a += 0.0007) {
            const float t = hdrr_cam_read(cv.cam, (float)a);
            if (t <= b || fabs(t - hdrr_camera(a)) > 1e-3 || fabs(hdrr_uncam(cv.cam, t) - a) > 1e-3) ok = 0;
            b = t;
        }
        {   /* look.blacks */
            static hdrr_curve_t cb;
            int up = 1;
            hdrr_curve_make(&cb, 100);
            for (b = -1, a = 0; a <= 1; a += 0.0007) { const float t = hdrr_cam_read(cb.cam, (float)a); if (t <= b || t < hdrr_cam_read(cv.cam, (float)a) - 1e-6) up = 0; b = t; }
            CHECK(up && fabs(255 * hdrr_cam_read(cb.cam, 30 / 255.0f) - 30) < 1 && fabs(hdrr_cam_read(cb.cam, 0.7f) - hdrr_cam_read(cv.cam, 0.7f)) < 1e-4,
                  "the blacks given back: always rising, 30 stays 30, the light tones as they were");
        }
        CHECK(ok && fabs(255 * hdrr_camera(50 / 255.0) - 15) < 3, "the camera's shadows: always rising, 50 comes out near 15, and back");
    }

    for (ok = 1, c = 0; c < 4; ++c) for (a = 0.02; a < 5; a *= 2.4) {
        flat((float)a, (float)a, (float)a);
        shoot(&in, c, 2.5, 1, 0);
        rc = hdrr_render(&in, Y, U, V, &rep);
        if (rc || worst(U, W_ * H_ / 4, 128) > 1 || worst(V, W_ * H_ / 4, 128) > 1 || worst(Y, W_ * H_, Y[W_ * H_ / 2]) > 2) ok = 0;
    }
    CHECK(ok, "a grey stays grey and even: four layouts, dark to bright, the lens shading corrected");

    flat(9.0f, 9.0f, 9.0f);                    /* over what the sensor holds */
    shoot(&in, 0, 2.0, 0, 0);
    rc = hdrr_render(&in, Y, U, V, &rep);
    CHECK(!rc && worst(U, W_ * H_ / 4, 128) <= 1 && worst(V, W_ * H_ / 4, 128) <= 1 && Y[1000] > 200, "a clipped highlight: white, not pink");

    /* An ordinary scene: the brightness the viewfinder shows, about. */
    for (y = 0; y < H_; ++y) for (x = 0; x < W_; ++x) for (i = 0; i < 3; ++i)
        scene[(y * W_ + x) * 3 + i] = (float)(0.18 * exp2(1.2 * sin(x / 40.0) * cos(y / 33.0)));
    shoot(&in, 1, 0.0, 0, 0);
    rc = hdrr_render(&in, Y, U, V, &rep);
    a = mean(Y, W_, 0, 0, W_, H_); b = plain(0.18);
    snprintf(msg, sizeof msg, "an ordinary scene keeps its brightness (%.0f, a plain development %.0f)", a, b);
    CHECK(!rc && fabs(a - b) < 25, msg);

    /* A dark room and a window 5 stops brighter, with detail in both. */
    for (y = 0; y < H_; ++y) for (x = 0; x < W_; ++x) {
        const int win = x > 180 && x < 360 && y > 100 && y < 290;
        const double d = ((x / 6 + y / 6) & 1) ? 1.0 : 0.6, v = (win ? 5.0 : 0.09) * d;
        for (i = 0; i < 3; ++i) scene[(y * W_ + x) * 3 + i] = (float)v;
    }
    shoot(&in, 3, 3.0, 0, 0);
    rc = hdrr_render(&in, Y, U, V, &rep);
    {
        double hi = 0, lo = 0; int nh = 0, nl = 0;
        for (y = 130; y < 260; ++y) for (x = 210; x < 330; ++x) if (x % 6 == 3 && y % 6 == 3) { if ((x / 6 + y / 6) & 1) { hi += Y[y * W_ + x]; ++nh; } else { lo += Y[y * W_ + x]; ++nl; } }
        hi /= nh; lo /= nl;
        a = plain(5.0) - plain(3.0);
        snprintf(msg, sizeof msg, "the window: its detail is %.0f levels, %.0f without tone mapping", hi - lo, a);
        CHECK(!rc && hi - lo > 15 && hi - lo > 4 * a && hi < 253, msg);
        a = mean(Y, W_, 20, 20, 140, 360); b = 0.5 * (plain(0.09) + plain(0.054));
        snprintf(msg, sizeof msg, "the room: lighter than without (%.0f, %.0f), still darker than the window", a, b);
        CHECK(a > b + 5 && a < mean(Y, W_, 210, 130, 330, 260), msg);
    }
    {   /* the shading map made finer: through its own points, and on a smooth
         * bowl the straight lines between the new points near the true one */
        float bowl[12 * 16 * 4], *fine;
        int r_ = 12, c_ = 16, i_, j_, k_;
        double e0 = 0, e1 = 0;
#define BOWL(v, u) (1.0 + 2.5 * ((u) * (u) + (v) * (v)))
        for (i_ = 0; i_ < 12; ++i_) for (j_ = 0; j_ < 16; ++j_) for (k_ = 0; k_ < 4; ++k_)
            bowl[(i_ * 16 + j_) * 4 + k_] = (float)BOWL(i_ / 11.0 - 0.5, j_ / 15.0 - 0.5);
        fine = mapsmooth(bowl, &r_, &c_);
        CHECK(fine && r_ == 45 && c_ == 61 && fine[(4 * 61 + 8) * 4] == bowl[(1 * 16 + 2) * 4], "the shading map: 4 times finer, through its points");
        if (fine) {
            for (j_ = 8; j_ < 52; ++j_) {                     /* halfway between two points, a middle row */
                const double u = (j_ + 0.5) / 60 - 0.5, uo = (j_ / 4 + 0.5) / 15 - 0.5, v = 20 / 44.0 - 0.5;
                e1 = fmax(e1, fabs((fine[(20 * 61 + j_) * 4] + fine[(20 * 61 + j_ + 1) * 4]) / 2 - BOWL(v, u)));
                e0 = fmax(e0, fabs((bowl[(5 * 16 + j_ / 4) * 4] + bowl[(5 * 16 + j_ / 4 + 1) * 4]) / 2 - BOWL(5 / 11.0 - 0.5, uo)));
            }
            snprintf(msg, sizeof msg, "between the points: %.5f off, %.5f before", e1, e0);
            CHECK(e1 < e0 / 8, msg);
        }
        free(fine);
        r_ = 65; CHECK(!mapsmooth(bowl, &r_, &c_) && r_ == 65, "a fine map: left alone");
    }
    {   /* the look: the shadows' value opens the room, the contrast darkens its dark squares */
        const double room = mean(Y, W_, 20, 20, 140, 360);
        in.look.shadows = 100;
        rc = hdrr_render(&in, Y2, U2, V2, &rep);
        a = mean(Y2, W_, 20, 20, 140, 360);
        in.look.shadows = 0;
        rc |= hdrr_render(&in, Y2, U2, V2, &rep);
        b = mean(Y2, W_, 20, 20, 140, 360);
        snprintf(msg, sizeof msg, "the look's shadows: 0, 50, 100 give %.0f, %.0f, %.0f in the room", b, room, a);
        CHECK(!rc && b + 3 < room && room + 3 < a, msg);
        in.look.shadows = 50; in.look.contrast = 100;
        rc = hdrr_render(&in, Y2, U2, V2, &rep);
        CHECK(!rc && mean(Y2, W_, 20, 20, 140, 360) < room - 3, "the look's contrast: a dark room darker");
        in.look.contrast = 15; in.look.highlights = 0;
        rc = hdrr_render(&in, Y2, U2, V2, &rep);
        CHECK(!rc && mean(Y2, W_, 210, 130, 330, 260) > mean(Y, W_, 210, 130, 330, 260) + 20 && rep.cut == 0, "the highlights at 0: the window left bright");
        in.look.highlights = 100;
        rc = hdrr_render(&in, Y2, U2, V2, &rep);
    }
    CHECK(rep.range_stops > 1.8 && rep.range_stops < 2.8 && rep.lift > 0 && rep.cut < -1, "the report: range, lightening, darkening");

    /* Threads: the same picture. */
    memcpy(Y2, Y, sizeof Y); memcpy(U2, U, sizeof U); memcpy(V2, V, sizeof V);
    in.threads = 7;
    rc = hdrr_render(&in, Y, U, V, &rep);
    CHECK(!rc && !memcmp(Y, Y2, sizeof Y) && !memcmp(U, U2, sizeof U) && !memcmp(V, V2, sizeof V), "the same picture from two threads and from seven");

    {   /* a bar between two bright panes, as lit as the wall: as bright as it in
         * the photo (an exposure fusion darkened it with the panes) */
        static uint8_t Yb[W_ * H_], Ub[W_ * H_ / 4], Vb[W_ * H_ / 4];
        hdrr_report_t rb;
        double bar, wall;
        for (y = 0; y < H_; ++y) for (x = 0; x < W_; ++x) {
            const int win = x > 140 && x < 380 && y > 60 && y < 330 && !(x > 250 && x < 270);
            for (i = 0; i < 3; ++i) scene[(y * W_ + x) * 3 + i] = win ? 6.0f : 0.15f;
        }
        shoot(&in, 3, 3.0, 0, 0);
        rc = hdrr_render(&in, Yb, Ub, Vb, &rb);
        bar = mean(Yb, W_, 256, 150, 264, 250); wall = mean(Yb, W_, 20, 150, 60, 250);
        snprintf(msg, sizeof msg, "a bar between two bright panes: %.0f, the same wall far from them %.0f", bar, wall);
        CHECK(!rc && fabs(bar - wall) < 0.12 * wall, msg);
        in.look.relief = 0;
        rc = hdrr_render(&in, Yb, Ub, Vb, &rb);
        bar = mean(Yb, W_, 256, 150, 264, 250); wall = mean(Yb, W_, 20, 150, 60, 250);
        CHECK(!rc && fabs(bar - wall) < 1, "relief 0: the very same");
    }

    {   /* look.open: the shadows rise, the blacks stay, and only where dark parts cover enough */
        static uint8_t Yo[W_ * H_], Uo[W_ * H_ / 4], Vo[W_ * H_ / 4];
        hdrr_report_t ro;
        double g0, g1, k0, k1;
        for (ok = 1, b = -1, a = 0; a <= 1; a += 0.001) { const double t = hdrr_open((float)a, 2 * HDRR_OPEN_MOST); if (t <= b) ok = 0; b = t; }
        CHECK(ok && hdrr_open(5 / 255.0f, 2 * HDRR_OPEN_MOST) * 255 < 9 && hdrr_open(0.2857f, 2 * HDRR_OPEN_MOST) * 255 > 150, "twice over: still rising, further");
        for (ok = 1, b = -1, a = 0; a <= 1; a += 0.001) { const double t = hdrr_open((float)a, HDRR_OPEN_MOST); if (t <= b || t < a - 1e-6) ok = 0; b = t; }
        CHECK(ok && hdrr_open(5 / 255.0f, HDRR_OPEN_MOST) * 255 < 7 && hdrr_open(0.2857f, HDRR_OPEN_MOST) * 255 > 130, "the shadows' curve: always rising, 5 stays under 7, 73 comes out over 130");
        for (y = 0; y < H_; ++y) for (x = 0; x < W_; ++x) for (i = 0; i < 3; ++i) scene[(y * W_ + x) * 3 + i] = x < 380 ? (y < 60 ? 0.004f : 0.05f) : 0.5f;
        shoot(&in, 0, 1.0, 0, 0);
        in.look.shadows = in.look.highlights = in.look.relief = 0;
        rc = hdrr_render(&in, Yo, Uo, Vo, &ro);
        g0 = mean(Yo, W_, 40, 120, 340, 360); k0 = mean(Yo, W_, 40, 10, 340, 40);
        in.look.open = 50;
        rc |= hdrr_render(&in, Yo, Uo, Vo, &ro);
        g1 = mean(Yo, W_, 40, 120, 340, 360); k1 = mean(Yo, W_, 40, 10, 340, 40);
        snprintf(msg, sizeof msg, "a dark picture (%.0f %%): its shadows %.0f to %.0f, its blacks %.0f to %.0f", 100 * ro.dark, g0, g1, k0, k1);
        CHECK(!rc && ro.dark > 0.7 && ro.dark < 0.8 && g1 > g0 + 10 && k1 < k0 + 2, msg);
        for (y = 0; y < H_; ++y) for (x = 0; x < W_; ++x) for (i = 0; i < 3; ++i) scene[(y * W_ + x) * 3 + i] = x < 120 ? 0.05f : 0.5f;
        shoot(&in, 0, 1.0, 0, 0);
        in.look.shadows = in.look.highlights = in.look.relief = 0; in.look.open = 100;
        rc = hdrr_render(&in, Yo, Uo, Vo, &ro);
        g1 = mean(Yo, W_, 20, 120, 90, 360);
        CHECK(!rc && ro.dark < 0.3 && fabs(g1 - g0) < 1, "less than a third dark: left as it is");
    }
    {   /* look.local: a texture stronger, the two surfaces' means and the edge between them where they were */
        static uint8_t Yo[W_ * H_], Yl[W_ * H_], Uo[W_ * H_ / 4], Vo[W_ * H_ / 4];
        hdrr_report_t ro;
        double t0, t1, m0, m1, n0, n1;
        for (y = 0; y < H_; ++y) for (x = 0; x < W_; ++x) for (i = 0; i < 3; ++i)
            scene[(y * W_ + x) * 3 + i] = (float)((x < 256 ? 0.08 : 0.4) * (1 + 0.1 * sin(x / 3.0) * sin(y / 3.0)));
        shoot(&in, 0, 1.0, 0, 0);
        in.look.shadows = in.look.highlights = in.look.relief = 0;
        rc = hdrr_render(&in, Yo, Uo, Vo, &ro);
        in.look.local = 50;
        rc |= hdrr_render(&in, Yl, Uo, Vo, &ro);
        m0 = mean(Yo, W_, 60, 60, 200, 320); m1 = mean(Yl, W_, 60, 60, 200, 320);
        n0 = mean(Yo, W_, 310, 60, 450, 320); n1 = mean(Yl, W_, 310, 60, 450, 320);
        for (t0 = t1 = 0, y = 60; y < 320; ++y) for (x = 60; x < 200; ++x) { t0 += fabs(Yo[y * W_ + x] - m0); t1 += fabs(Yl[y * W_ + x] - m1); }
        snprintf(msg, sizeof msg, "the surfaces' own contrast: x %.2f; their means %.1f to %.1f, %.1f to %.1f", t1 / t0, m0, m1, n0, n1);
        CHECK(!rc && t1 > 1.4 * t0 && fabs(m1 - m0) < 2 && fabs(n1 - n0) < 2, msg);
        a = mean(Yl, W_, 262, 60, 270, 320); b = mean(Yo, W_, 262, 60, 270, 320);
        CHECK(fabs(a - b) < 4, "and no rim along the edge between them");
    }

    /* Seams: a smooth ramp, the steps across the tiles' borders as elsewhere. */
    for (y = 0; y < H_; ++y) for (x = 0; x < W_; ++x) { float *s = scene + (y * W_ + x) * 3; s[0] = 0.1f + 0.4f * x / W_; s[1] = 0.1f + 0.3f * y / H_; s[2] = 0.2f; }
    shoot(&in, 2, 1.0, 1, 0);
    rc = hdrr_render(&in, Y, U, V, &rep);
    for (ok = !rc, y = 0; y < H_; ++y) for (x = HDRR_TILE; x < W_; x += HDRR_TILE) if (abs(Y[y * W_ + x] - Y[y * W_ + x - 1]) > 2) ok = 0;
    for (y = HDRR_TILE; y < H_; y += HDRR_TILE) for (x = 0; x < W_; ++x) if (abs(Y[y * W_ + x] - Y[(y - 1) * W_ + x]) > 2) ok = 0;
    CHECK(ok, "no seam between the tiles");
    a = mean(V, W_ / 2, 200, 80, 240, 100); b = mean(V, W_ / 2, 10, 80, 50, 100);
    CHECK(a > 135 && b < 126, "the colours on the right side: red where the red is");

    /* The zoom's part: the same detail at the same place. */
    rings();
    shoot(&in, 0, 1.0, 0, 0);
    rc = hdrr_render(&in, Y, U, V, &rep);
    in.cx = 100; in.cy = 60; in.cw = 256; in.ch = 192;
    rc |= hdrr_render(&in, Y2, U2, V2, &rep);
    {
        double sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0, n = 256.0 * 192;
        for (y = 0; y < 192; ++y) for (x = 0; x < 256; ++x) {
            const double p = Y[(y + 60) * W_ + x + 100], q = Y2[y * 256 + x];
            sa += p; sb += q; saa += p * p; sbb += q * q; sab += p * q;
        }
        a = (n * sab - sa * sb) / sqrt((n * saa - sa * sa) * (n * sbb - sb * sb));
        CHECK(!rc && a > 0.995, "a part developed alone: the same picture there");
    }

    /* The adjustments. */
    rings();
    shoot(&in, 0, 1.0, 0, 0);
    in.adj.saturation = -100;
    rc = hdrr_render(&in, Y, U, V, &rep);
    CHECK(!rc && worst(U, W_ * H_ / 4, 128) <= 1 && worst(V, W_ * H_ / 4, 128) <= 1, "saturation -100: black and white");
    for (i = 0; i < W_ * H_ * 3; ++i) scene[i] = scene[i] * 0.4f + 0.35f;       /* a veil */
    shoot(&in, 0, 1.0, 0, 0);
    rc = hdrr_render(&in, Y2, U2, V2, &rep);
    in.adj.haze = 100; in.adj.contrast = 20;
    rc |= hdrr_render(&in, Y, U, V, &rep);
    snprintf(msg, sizeof msg, "a veil removed: darker (%.0f, %.0f before), its light let through seen (%.2f)", mean(Y, W_, 0, 0, W_, H_), mean(Y2, W_, 0, 0, W_, H_), rep.haze_t);
    CHECK(!rc && mean(Y, W_, 0, 0, W_, H_) < mean(Y2, W_, 0, 0, W_, H_) - 20 && rep.haze_t < 0.8f, msg);

    flat(0, 0, 0);
    shoot(&in, 0, 3.0, 1, 0.002);
    rc = hdrr_render(&in, Y, U, V, &rep);
    a = mean(Y, W_, 0, 0, W_, H_);
    snprintf(msg, sizeof msg, "the noise of a black: still dark (%.0f)", a);
    CHECK(!rc && a < 40, msg);

    shoot(&in, 0, 1.0, 0, 0);
    ok = hdrr_render(NULL, Y, U, V, &rep) == -1 && hdrr_render(&in, NULL, U, V, &rep) == -1;
    in.cx = 1; ok &= hdrr_render(&in, Y, U, V, &rep) == -1; in.cx = 0;
    in.cx = 2; ok &= hdrr_render(&in, Y, U, V, &rep) == -1; in.cx = 0;
    in.white = 10; ok &= hdrr_render(&in, Y, U, V, &rep) == -1; in.white = WHITE;
    in.look.colour = 101; ok &= hdrr_render(&in, Y, U, V, &rep) == -1; in.look.colour = 30;
    in.shade = shade; in.sr = 1; in.sc = 7; ok &= hdrr_render(&in, Y, U, V, &rep) == -1;
    CHECK(ok, "bad arguments refused");

    printf(fails ? "hdrrender: %d FAILED\n" : "hdrrender: all OK\n", fails);
    return fails != 0;
}
