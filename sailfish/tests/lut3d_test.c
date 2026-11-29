/* lut3d_test.c -- host test of sailfish/lut3d.c (check-host.sh): the .cube
 * reader and its refusals, the Hald CLUT (at its own size and resampled),
 * the .cube writer read back (also under a French locale, whose decimal
 * comma must not leak into the file), and the photo: an identity table
 * changes nothing, an inverting one inverts, the strength mixes. */
#define _POSIX_C_SOURCE 200809L
#include "lut3d.h"

#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failed;
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); failed = 1; } } while (0)

/* A table of n points a side, the identity (out = in) or its inverse. */
static char *cube_text(int n, int invert, const char *head)
{
    size_t cap = 256 + (size_t)n * n * n * 40, len = 0;
    char *t = malloc(cap);
    int r, g, b;
    len += (size_t)snprintf(t + len, cap - len, "%sLUT_3D_SIZE %d\n", head, n);
    for (b = 0; b < n; ++b) for (g = 0; g < n; ++g) for (r = 0; r < n; ++r) {
        double vr = (double)r / (n - 1), vg = (double)g / (n - 1), vb = (double)b / (n - 1);
        if (invert) { vr = 1 - vr; vg = 1 - vg; vb = 1 - vb; }
        len += (size_t)snprintf(t + len, cap - len, "%.6f %.6f %.6f\n", vr, vg, vb);
    }
    return t;
}

static void frame_alloc(ir_yuv_t *f, int w, int h)
{
    memset(f, 0, sizeof *f);
    f->w = w; f->h = h;
    f->y = malloc((size_t)w * h); f->u = malloc((size_t)w * h / 4); f->v = malloc((size_t)w * h / 4);
}
static void frame_free(ir_yuv_t *f) { free(f->y); free(f->u); free(f->v); }

int main(void)
{
    char err[200];
    lut3d_t l;
    int cases = 0;

    /* --- .cube: a small identity with the usual header lines ---------- */
    {
        char *t = cube_text(5, 0, "# a comment\nTITLE \"Identity five\"\nDOMAIN_MIN 0 0 0\nDOMAIN_MAX 1 1 1\n\n");
        float o[3];
        int rc = lut3d_parse_cube(t, strlen(t), &l, err, sizeof err);
        CHECK(rc == 0, "identity 5 refused: %s", err);
        if (rc == 0) {
            CHECK(l.n == 5, "n %d", l.n);
            CHECK(!strcmp(l.title, "Identity five"), "title '%s'", l.title);
            lut3d_sample(&l, 0.3f, 0.6f, 0.9f, o);
            CHECK(fabsf(o[0] - 0.3f) < 1e-5f && fabsf(o[1] - 0.6f) < 1e-5f && fabsf(o[2] - 0.9f) < 1e-5f,
                  "identity sample %f %f %f", o[0], o[1], o[2]);
            lut3d_sample(&l, -1.0f, 2.0f, 1.0f, o);   /* clamped to the cube */
            CHECK(fabsf(o[0]) < 1e-6f && fabsf(o[1] - 1.0f) < 1e-6f && fabsf(o[2] - 1.0f) < 1e-6f, "clamp %f %f %f", o[0], o[1], o[2]);
            lut3d_free(&l);
        }
        free(t);
        cases++;
    }
    /* a domain of 0..255: values rescaled */
    {
        const char *t = "LUT_3D_SIZE 2\nDOMAIN_MIN 0 0 0\nDOMAIN_MAX 255 255 255\n"
                        "0 0 0\n255 0 0\n0 255 0\n255 255 0\n0 0 255\n255 0 255\n0 255 255\n255 255 255\n";
        int rc = lut3d_parse_cube(t, strlen(t), &l, err, sizeof err);
        CHECK(rc == 0, "domain 255 refused: %s", err);
        if (!rc) { CHECK(fabsf(l.rgb[3] - 1.0f) < 1e-6f, "domain rescale %f", l.rgb[3]); lut3d_free(&l); }
        cases++;
    }
    /* refusals */
    {
        static const char *bad[] = {
            "LUT_1D_SIZE 4\n0 0 0\n",                                  /* 1D */
            "LUT_3D_SIZE 1\n0 0 0\n",                                  /* too small */
            "LUT_3D_SIZE 66\n",                                        /* too large */
            "0 0 0\nLUT_3D_SIZE 2\n",                                  /* data first */
            "LUT_3D_SIZE 2\n0 0 0\n1 0 0\n",                           /* short */
            "LUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n1 1 1\n",   /* one too many */
            "LUT_3D_SIZE 2\n0 0\n",                                    /* two numbers */
            "TITLE \"nothing\"\n",                                     /* no size */
            "LUT_3D_SIZE 2\nDOMAIN_MIN 1 1 1\nDOMAIN_MAX 0 0 0\n",      /* empty domain */
        };
        size_t k;
        for (k = 0; k < sizeof bad / sizeof bad[0]; ++k) {
            int rc = lut3d_parse_cube(bad[k], strlen(bad[k]), &l, err, sizeof err);
            CHECK(rc == -1 && l.rgb == NULL, "bad cube %zu accepted", k);
            cases++;
        }
    }

    /* --- Hald CLUT: level 2 (its own size) and level 9 (resampled) ----- */
    {
        int levels[2] = { 2, 9 }, li;
        for (li = 0; li < 2; ++li) {
            int L = levels[li], side = L * L * L, hn = L * L, i;
            uint8_t *img = malloc((size_t)side * side * 3);
            float o[3];
            for (i = 0; i < side * side; ++i) {          /* the identity Hald */
                int r = i % hn, g = (i / hn) % hn, b = i / (hn * hn);
                img[i * 3] = (uint8_t)lround(r * 255.0 / (hn - 1));
                img[i * 3 + 1] = (uint8_t)lround(g * 255.0 / (hn - 1));
                img[i * 3 + 2] = (uint8_t)lround(b * 255.0 / (hn - 1));
            }
            CHECK(lut3d_from_hald(img, side, side, side * 3, &l, err, sizeof err) == 0, "hald %d refused: %s", L, err);
            if (l.rgb) {
                CHECK(l.n == (hn <= LUT3D_MAX ? hn : 64), "hald %d: n %d", L, l.n);
                lut3d_sample(&l, 0.25f, 0.5f, 0.75f, o);
                CHECK(fabsf(o[0] - 0.25f) < 0.01f && fabsf(o[1] - 0.5f) < 0.01f && fabsf(o[2] - 0.75f) < 0.01f,
                      "hald %d sample %f %f %f", L, o[0], o[1], o[2]);
                lut3d_free(&l);
            }
            free(img);
            cases++;
        }
        {
            uint8_t px[100 * 3] = { 0 };
            CHECK(lut3d_from_hald(px, 10, 10, 30, &l, err, sizeof err) == -1, "10x10 accepted as a Hald");
            CHECK(lut3d_from_hald(px, 8, 4, 24, &l, err, sizeof err) == -1, "8x4 accepted as a Hald");
            cases += 2;
        }
    }

    /* --- the writer, read back; then the same under a French locale, if
     * the system has one: its decimal comma must reach neither the file
     * written nor the reading (the app runs under the phone's locale) ---- */
    {
        int pass;
        for (pass = 0; pass < 2; ++pass) {
            char path[] = "/tmp/lut3d-test-XXXXXX";
            int fd = mkstemp(path);
            char *t = cube_text(9, 1, "");           /* written in the C locale */
            lut3d_t back;
            CHECK(fd >= 0, "mkstemp");
            if (fd >= 0) close(fd);
            CHECK(lut3d_parse_cube(t, strlen(t), &l, err, sizeof err) == 0, "parse for write: %s", err);
            if (pass == 1 && !setlocale(LC_NUMERIC, "fr_FR.UTF-8") && !setlocale(LC_NUMERIC, "fr_FR.utf8")) {
                printf("lut3d: no French locale here, the locale pass skipped\n");
                lut3d_free(&l); unlink(path); free(t);
                break;
            }
            if (l.rgb) {
                CHECK(lut3d_write_cube(&l, path, "Inverse \"nine\"") == 0, "write");
                CHECK(lut3d_load_cube(path, &back, err, sizeof err) == 0, "read back (pass %d): %s", pass, err);
                if (back.rgb) {
                    long i, n3 = 9L * 9 * 9 * 3;
                    float worst = 0;
                    for (i = 0; i < n3; ++i) worst = fmaxf(worst, fabsf(back.rgb[i] - l.rgb[i]));
                    CHECK(worst < 2e-6f, "read back differs by %g (pass %d)", worst, pass);
                    CHECK(!strcmp(back.title, "Inverse nine"), "title back '%s'", back.title);
                    lut3d_free(&back);
                }
                lut3d_free(&l);
            }
            setlocale(LC_NUMERIC, "C");
            unlink(path);
            free(t);
            cases++;
        }
    }

    /* --- the photo ------------------------------------------------------- */
    {
        ir_yuv_t f, ref;
        int w = 64, h = 48, i, worst = 0;
        char *ti = cube_text(17, 0, ""), *tv = cube_text(17, 1, "");
        lut3d_t id, inv;
        CHECK(lut3d_parse_cube(ti, strlen(ti), &id, err, sizeof err) == 0, "identity 17: %s", err);
        CHECK(lut3d_parse_cube(tv, strlen(tv), &inv, err, sizeof err) == 0, "inverse 17: %s", err);
        frame_alloc(&f, w, h); frame_alloc(&ref, w, h);
        srand(7);
        for (i = 0; i < w * h; ++i) f.y[i] = (uint8_t)(rand() & 255);
        for (i = 0; i < w * h / 4; ++i) { f.u[i] = (uint8_t)(rand() & 255); f.v[i] = (uint8_t)(rand() & 255); }
        memcpy(ref.y, f.y, (size_t)w * h); memcpy(ref.u, f.u, (size_t)w * h / 4); memcpy(ref.v, f.v, (size_t)w * h / 4);
        /* an identity table changes nothing, even on colours outside RGB */
        CHECK(lut3d_apply_yuv(&id, 100, &f) == 0, "apply identity");
        for (i = 0; i < w * h; ++i) worst = abs(f.y[i] - ref.y[i]) > worst ? abs(f.y[i] - ref.y[i]) : worst;
        for (i = 0; i < w * h / 4; ++i) {
            worst = abs(f.u[i] - ref.u[i]) > worst ? abs(f.u[i] - ref.u[i]) : worst;
            worst = abs(f.v[i] - ref.v[i]) > worst ? abs(f.v[i] - ref.v[i]) : worst;
        }
        CHECK(worst == 0, "identity changed a value by %d", worst);
        cases++;
        /* strength 0: nothing */
        CHECK(lut3d_apply_yuv(&inv, 0, &f) == 0 && !memcmp(f.y, ref.y, (size_t)w * h), "strength 0 changed the frame");
        cases++;
        /* grey 50 inverted: 205 at 100 %, half way (128) at 50 % */
        memset(f.y, 50, (size_t)w * h); memset(f.u, 128, (size_t)w * h / 4); memset(f.v, 128, (size_t)w * h / 4);
        lut3d_apply_yuv(&inv, 100, &f);
        CHECK(f.y[0] == 205 && f.y[w * h - 1] == 205 && f.u[0] == 128 && f.v[0] == 128, "inverse: Y %d U %d V %d", f.y[0], f.u[0], f.v[0]);
        memset(f.y, 50, (size_t)w * h);
        lut3d_apply_yuv(&inv, 50, &f);
        CHECK(abs(f.y[0] - 128) <= 1, "inverse at 50 %%: Y %d", f.y[0]);
        cases += 2;
        /* bad frames refused */
        {
            ir_yuv_t odd = f;
            odd.w = 63;
            CHECK(lut3d_apply_yuv(&id, 100, &odd) == -1, "odd width accepted");
            CHECK(lut3d_apply_yuv(NULL, 100, &f) == -1, "no table accepted");
            cases += 2;
        }
        frame_free(&f); frame_free(&ref);
        lut3d_free(&id); lut3d_free(&inv);
        free(ti); free(tv);
    }

    if (failed) { printf("lut3d: FAILED\n"); return 1; }
    printf("lut3d: OK (%d cases)\n", cases);
    return 0;
}
