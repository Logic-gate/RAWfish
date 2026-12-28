/* The DNG read back (dngread.h): what dng_write wrote comes back the same; a
 * file cut anywhere, or changed, is refused or read, never read outside; the
 * gains dosed for the RAW developers made full again; the look a description says. */
#include "../dngread.h"
#include "../exifwrite.h"
#include <unistd.h>

static int fails;
#define CHECK(c, what) do { if (c) printf("  %s: OK\n", what); else { printf("  %s: FAILED (%s)\n", what, #c); fails = 1; } } while (0)

int main(void)
{
    enum { W = 128, H = 96, GC = 5, GR = 4 };
    static uint16_t px[W * H];
    float gains[GC * GR * 4], full[GC * GR * 4], lo = 9, err = 0;
    char path[] = "/tmp/dngread-XXXXXX", text[300];
    dng_params_t p;
    dng_file_t d;
    int i, k, cfa, ok, fd = mkstemp(path);
    long size;
    double v;
    FILE *f;
    if (fd < 0) return 1;
    close(fd);
    for (i = 0; i < W * H; ++i) px[i] = (uint16_t)(i * 37);
    /* gains like a lens's: 1 in the middle, dosed as shading_compose does (balance 50, strength 80) */
    for (i = 0; i < GC * GR; ++i) for (k = 0; k < 4; ++k) {
        const double x = i % GC - 2, y = i / GC - 2;
        full[4 * i + k] = (float)(1 + 0.12 * (x * x + y * y) * (k == 0 ? 1.1 : 1));
    }
    for (i = 0, v = 0; i < 4 * GC * GR; ++i) if (full[i] > v) v = full[i];
    for (i = 0; i < 4 * GC * GR; ++i) gains[i] = (float)(1 + 0.8 * (full[i] / sqrt(v) - 1));
    for (cfa = 0; cfa < 4; ++cfa) {
        memset(&p, 0, sizeof p);
        p.pixels = px; p.width = W; p.height = H; p.cfa = cfa; p.white = 1023; p.black = 64;
        p.have_black4 = 1; for (i = 0; i < 4; ++i) p.black4[i] = 60 + i;
        p.color1.have = p.forward2.have = 1;
        for (i = 0; i < 9; ++i) { p.color1.num[i] = 100 * i - 300; p.color1.den[i] = 1000; p.forward2.num[i] = i; p.forward2.den[i] = 7; }
        p.illuminant1 = 21; p.illuminant2 = 17;
        p.have_neutral = 1; for (i = 0; i < 3; ++i) { p.neutral_num[i] = 500 + i; p.neutral_den[i] = 1000; }
        p.exposure_ns = 20000000; p.iso = 163; p.focal_mm = 5.6; p.aperture = 1.8; p.orientation = 6;
        p.shading.have = 1; p.shading.cols = GC; p.shading.rows = GR; p.shading.cfa = cfa; p.shading.gains = gains;
        p.have_baseline_exposure = 1; p.baseline_exposure = 2.5;
        p.description = "an HDR photo"; p.make = "Jolla"; p.model = "JP2"; p.software = "t"; p.datetime = "2026:12:28 10:11:12";
        if (dng_write(path, &p) || dng_read(path, &d)) { CHECK(0, "written and read"); return 1; }
        ok = d.p.width == W && d.p.height == H && d.p.cfa == cfa && d.p.white == 1023 && d.p.have_black4 && d.p.black4[3] == 63 && !memcmp(d.px, px, sizeof px)
             && d.p.color1.have && !d.p.color2.have && d.p.color1.num[2] == -100 && d.p.forward2.den[8] == 7 && d.p.illuminant2 == 17
             && d.p.have_neutral && d.p.neutral_num[2] == 502 && d.p.exposure_ns == 20000000 && d.p.iso == 163 && fabs(d.p.focal_mm - 5.6) < 1e-6
             && d.p.orientation == 6 && fabs(d.p.baseline_exposure - 2.5) < 1e-6 && !strcmp(d.description, "an HDR photo") && !strcmp(d.model, "JP2")
             && !strcmp(d.datetime, "2026:12:28 10:11:12") && d.p.shading.have;
        snprintf(text, sizeof text, "mosaic %d: pixels, levels, colours, white, Exif, texts as written", cfa);
        CHECK(ok, text);
        if (!ok || !d.gains) return 1;
        /* the finer map written passes by our points at its corners */
        i = 4 * (d.p.shading.cols * d.p.shading.rows - 1);
        CHECK(fabs(d.gains[0] - gains[0]) < 1e-4 && fabs(d.gains[i + 3] - gains[4 * (GC * GR - 1) + 3]) < 1e-4, "and the gains, each colour in its place");
        dng_gains_full(d.gains, d.p.shading.cols * d.p.shading.rows, 0.8);
        for (k = 0, lo = 9; k < i + 4; ++k) if (d.gains[k] < lo) lo = d.gains[k];
        err = fabsf(d.gains[0] - full[0]) + fabsf(d.gains[i] - full[4 * (GC * GR - 1)]);
        CHECK(fabs(lo - 1) < 1e-4 && err < 0.05, "made full again");
        dng_file_free(&d);
    }
    /* cut and changed files: under the sanitizers, a read outside would stop here */
    f = fopen(path, "rb"); fseek(f, 0, SEEK_END); size = ftell(f); rewind(f);
    {
        uint8_t *b = malloc((size_t)size), *c = malloc((size_t)size);
        unsigned seed = 1;
        int refused = 0, tried = 0;
        if (!b || !c || fread(b, 1, (size_t)size, f) != (size_t)size) return 1;
        fclose(f);
        for (i = 0; i < 300; ++i) {
            const long head = size - W * H * 2, cut = i < 60 ? size * i / 60 : size;
            memcpy(c, b, (size_t)size);
            if (i >= 60) for (k = 0; k < 3; ++k) { seed = seed * 1103515245u + 12345u; c[(seed >> 8) % (unsigned)head] = (uint8_t)(seed >> 24); }
            f = fopen(path, "wb"); fwrite(c, 1, (size_t)cut, f); fclose(f);
            ++tried;
            if (dng_read(path, &d)) ++refused; else dng_file_free(&d);
        }
        snprintf(text, sizeof text, "%d files cut or changed: %d refused, none read outside", tried, refused);
        CHECK(refused >= 60, text);
        free(b); free(c);
    }
    {
        const char *s = "RAWfish-ir HDR JPG ...; HDR look: exposure -0.7, highlights 20, shadows 120, blacks 35, texture 0, warmth -12, haze 5, local contrast 40 (contrast 15, colour 30, tint +3)";
        CHECK(look_value(s, "exposure", &v) && fabs(v + 0.7) < 1e-9 && look_value(s, "local contrast", &v) && v == 40 && look_value(s, "tint", &v) && v == 3
              && look_value("one; look: exposure +0.0 (contrast 15, x", "exposure", &v) && look_value(s, "(contrast", &v) && v == 15 && !look_value("a plain photo; contrast 5", "(contrast", &v), "the look a description says");
    }
    {
        int t[5] = { 1, 1, 1, 1, 1 };
        CHECK(tone_values("x; HDR look: shadows 3, y; shadows: luminosity +20 contrast -5 warmth +7 tint +0 saturation -10; whites: luminosity", "shadows", t)
              && t[0] == 20 && t[1] == -5 && t[2] == 7 && t[4] == -10 && !tone_values("x; look: ; whites: luminosity 3", "whites", t) && t[0] == 20, "a tone's settings");
    }
    {   /* what its JPG says: a JPEG of nothing but a size, given our Exif */
        static const uint8_t j[] = { 0xff, 0xd8, 0xff, 0xc0, 0, 11, 8, 0x04, 0x00, 0x05, 0x56, 1, 1, 0x11, 0, 0xff, 0xda, 0, 2, 0xff, 0xd9 };
        exif_info_t ex;
        dng_text_t t;
        memset(&ex, 0, sizeof ex);
        ex.description = "a photo; HDR look: exposure +0.0"; ex.exposure_ns = 8000000; ex.iso = 320; ex.digital_zoom = 2.5; ex.orientation = 6; ex.focal_eq_mm = 26;
        CHECK(exif_write_jpeg(path, j, sizeof j, &ex) == 0 && jpg_text(path, &t) == 0 && t.w == 1366 && t.h == 1024 && fabs(t.zoom - 2.5) < 1e-6 && t.iso == 320
              && t.focal_eq == 26 && llabs(t.exposure_ns - 8000000) < 1000 && t.orientation == 6 && !strcmp(t.description, ex.description), "a JPG's size, zoom, exposure and description");
        CHECK(dng_read(path, &d) == -1, "a JPG is not a DNG");
        {   /* a long one, filters and all, is not cut before its look */
            char lng[1300];
            memset(lng, 'x', 1200); strcpy(lng + 1200, "; HDR look: exposure +0.0, tint +3)");
            ex.description = lng;
            CHECK(exif_write_jpeg(path, j, sizeof j, &ex) == 0 && jpg_text(path, &t) == 0 && look_value(t.description, "tint", &v) && v == 3, "a long description is kept whole");
        }
    }
    unlink(path);
    printf(fails ? "dngread: FAILED\n" : "dngread: our DNGs read back as they were written (OK)\n");
    return fails;
}
