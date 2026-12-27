/* rolapoid_test.c -- host test of sailfish/rolapoid.c and rolapoid_photo.c
 * (check-host.sh): the settings file read, made, never overwritten; the
 * colours (blue milky blacks, cream whites, always rising); the photo: its
 * card, its size, upright whatever the phone's turn, the plain square at 0 %,
 * the same again from the same seed; a scanned card, a file that is not one. */
#define _POSIX_C_SOURCE 200809L
#include "../rolapoid_photo.h"
#pragma GCC diagnostic ignored "-Wunused-function"      /* the header is all static */
#include "../rolapoid_surface.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <jpeglib.h>

static int fails;
#define CHECK(c, msg) do { if (c) printf("ok    %s\n", msg); else { printf("FAIL  %s\n", msg); ++fails; } } while (0)

static ir_yuv_t frame(int w, int h, int turn)            /* a mark (red) in its top left, blue-grey elsewhere */
{
    ir_yuv_t f;
    int x, y;
    memset(&f, 0, sizeof f);
    f.w = w; f.h = h; f.orientation_deg = turn; f.iso = 100;
    f.y = malloc((size_t)w * h); f.u = malloc((size_t)w * h / 4); f.v = malloc((size_t)w * h / 4);
    for (y = 0; y < h; ++y) for (x = 0; x < w; ++x) f.y[y * w + x] = (uint8_t)(60 + 120 * x / w);
    memset(f.u, 134, (size_t)w * h / 4);
    for (y = 0; y < h / 2; ++y) for (x = 0; x < w / 2; ++x)
        f.v[y * (w / 2) + x] = x > (w - h) / 4 && x < (w - h) / 4 + h / 8 && y < h / 8 ? 220 : 124;
    return f;
}
static void drop(ir_yuv_t *f) { free(f->y); free(f->u); free(f->v); memset(f, 0, sizeof *f); }
/* The corner of the picture (0 top left, 1 top right, 2 bottom right, 3
 * bottom left) that has the red mark. */
static int mark(const ir_yuv_t *f, int left, int top, int side)
{
    int k, best = -1, most = 170;
    for (k = 0; k < 4; ++k) {
        const int x = (left + (k == 1 || k == 2 ? side * 15 / 16 : side / 16)) / 2, y = (top + (k >= 2 ? side * 15 / 16 : side / 16)) / 2;
        const int v = f->v[y * (f->w / 2) + x];
        if (v > most) { most = v; best = k; }
    }
    return best;
}
static void write_jpeg(const char *path, int w, int h, int r, int g, int b)
{
    struct jpeg_compress_struct c;
    struct jpeg_error_mgr e;
    uint8_t *row = malloc((size_t)w * 3);
    FILE *f = fopen(path, "wb");
    int x;
    for (x = 0; x < w; ++x) { row[3 * x] = (uint8_t)r; row[3 * x + 1] = (uint8_t)g; row[3 * x + 2] = (uint8_t)b; }
    c.err = jpeg_std_error(&e);
    jpeg_create_compress(&c);
    jpeg_stdio_dest(&c, f);
    c.image_width = (JDIMENSION)w; c.image_height = (JDIMENSION)h; c.input_components = 3; c.in_color_space = JCS_RGB;
    jpeg_set_defaults(&c); jpeg_set_quality(&c, 95, TRUE); jpeg_start_compress(&c, TRUE);
    while (c.next_scanline < c.image_height) { JSAMPROW p = row; jpeg_write_scanlines(&c, &p, 1); }
    jpeg_finish_compress(&c); jpeg_destroy_compress(&c);
    fclose(f); free(row);
}

int main(void)
{
    char dir[] = "/tmp/rolapoid-test-XXXXXX", path[600], cards[300], card[200], why[300], bad[200];
    rolapoid_set_t s, d;
    rolapoid_tone_t t;
    ir_yuv_t in, a, b;
    float c[3], o[3], last;
    int k, i, ok, rc, left, top;

    /* the settings */
    rolapoid_defaults(&d);
    CHECK(d.blue_blacks == 50 && d.yellow_whites == 35 && d.colours == 72 && d.reflections == 50 && d.scratches == 50 && d.folds == 12 && d.variation == 10 && d.size == 2000
          && fabsf(d.frame[0] - 221 / 255.0f) < 1e-6f && fabsf(d.frame[2] - 205 / 255.0f) < 1e-6f, "the defaults, from the file's own text");
    rc = rolapoid_parse("# a comment\n[picture]\n  blue_blacks=80   # bluer\r\ncontrast = 0\nframe_colour=#102030\nsize = 1200", &s, bad, sizeof bad);
    CHECK(rc == 0 && !bad[0] && s.blue_blacks == 80 && s.contrast == 0 && s.size == 1200 && s.milky_blacks == 50
          && fabsf(s.frame[1] - 32 / 255.0f) < 1e-6f, "values read, comments and sections passed over, the missing ones at their default");
    rc = rolapoid_parse("glow = 101\nsoftness = lots\nblues = 3\nsize = 100\nframe_colour = red\nnothing\ncolours =\nunevenness = 7", &s, bad, sizeof bad);
    CHECK(rc == 7 && s.glow == d.glow && s.softness == d.softness && s.size == d.size && s.colours == d.colours && s.unevenness == 7
          && strstr(bad, "glow") && strstr(bad, "blues"), "what cannot be used is said, and keeps its default");
    if (!mkdtemp(dir)) return 1;
    snprintf(path, sizeof path, "%s/rolapoid.conf", dir);
    ok = rolapoid_load(path, &s, bad, sizeof bad) == 0 && !memcmp(&s, &d, sizeof s) && access(path, R_OK) == 0;
    ok &= rolapoid_load(path, &s, bad, sizeof bad) == 0 && !memcmp(&s, &d, sizeof s);
    CHECK(ok, "a missing file is made, and reads back as the defaults");
    { FILE *f = fopen(path, "w"); fputs("glow = 3\n", f); fclose(f); }
    ok = rolapoid_load(path, &s, bad, sizeof bad) == 0 && s.glow == 3;
    { struct stat st; ok &= stat(path, &st) == 0 && st.st_size == 9; }
    CHECK(ok, "the user's file is read and left as it is");
    CHECK(rolapoid_load("/nowhere/at/all.conf", &s, bad, sizeof bad) == -1 && !memcmp(&s, &d, sizeof s), "no folder: the defaults, and it is said");
    setenv("HOME", "/home/x", 1);
    ok = rolapoid_path(why, sizeof why, 0) == 0 && !strcmp(why, "/home/x/.config/com.rawfish/rawfish-ir/rolapoid.conf");
    ok &= rolapoid_path(why, sizeof why, 1) == 0 && !strcmp(why, "/home/x/.config/com.rawfish/rawfish-ir/rolapoid") && rolapoid_path(why, 10, 0) == -1;
    CHECK(ok, "its place, and the cards'");

    /* the colours */
    rolapoid_tone(&d, &t);
    c[0] = c[1] = c[2] = 0; rolapoid_colour(&t, c, 0, NULL, o);
    CHECK(o[2] > o[1] + 0.05f && o[1] > o[0] && o[0] > 0.02f && o[2] < 0.35f, "black: milky and blue");
    c[0] = c[1] = c[2] = 1; rolapoid_colour(&t, c, 0, NULL, o);
    CHECK(o[0] > o[1] && o[1] > o[2] + 0.05f && o[2] > 0.6f, "white: cream");
    for (ok = 1, last = -1, i = 0; i <= 200; ++i) {
        c[0] = c[1] = c[2] = (float)i / 200; rolapoid_colour(&t, c, 0, NULL, o);
        if (o[1] < last || o[1] > 1) ok = 0;
        last = o[1];
    }
    CHECK(ok, "the tones always rise");
    c[0] = c[1] = c[2] = 0.6f; rolapoid_colour(&t, c, 0, NULL, o); last = o[1]; rolapoid_colour(&t, c, 1, NULL, o);
    CHECK(o[1] < last - 0.05f, "the corners darker");
    for (ok = 1, k = 0; k < 2; ++k) {                      /* all at 0, all at 100: nothing out of range */
        rolapoid_parse(k ? "blue_blacks=100\nmilky_blacks=100\nyellow_whites=100\ncolours=100\ncontrast=100\ndark_corners=100"
                         : "blue_blacks=0\nmilky_blacks=0\nyellow_whites=0\ncolours=0\ncontrast=0\ndark_corners=0", &s, NULL, 0);
        rolapoid_tone(&s, &t);
        for (i = 0; i < 27; ++i) {
            c[0] = (float)(i % 3) / 2; c[1] = (float)(i / 3 % 3) / 2; c[2] = (float)(i / 9) / 2;
            rolapoid_colour(&t, c, (float)(i % 5) / 4, NULL, o);
            if (!(o[0] >= 0 && o[0] <= 1 && o[1] >= 0 && o[1] <= 1 && o[2] >= 0 && o[2] <= 1)) ok = 0;
        }
    }
    CHECK(ok, "the settings at their ends stay in range");

    /* the photo */
    s = d; s.size = 800;
    in = frame(1200, 900, 0);
    rc = rolapoid_photo(&s, 0, 5, NULL, NULL, &in, &a, card, sizeof card, why, sizeof why);
    left = (a.w - 800) / 2; top = 62;
    CHECK(rc == 0 && a.w == 892 && a.h == 1084 && a.orientation_deg == 0 && a.iso == 100 && !card[0] && !why[0], "its size: the picture and its card");
    CHECK(abs(a.y[2 * a.w + 2] - 217) <= 1 && abs(a.y[(a.h - 3) * a.w + a.w / 2] - 217) <= 1 && a.u[0] < 128, "the card's colour, down to the wide edge");
    /* at 0 %: the frame's own values, the square in its middle */
    ok = 1;
    for (i = 100; i < 700; i += 50) {
        const double want = 60 + 120 * (150 + (i + 0.5) * 900 / 800) / 1200;
        if (fabs(a.y[(top + 400) * a.w + left + i] - want) > 2) ok = 0;
    }
    CHECK(ok, "0 %: the plain square, the frame's middle");
    drop(&a);
    for (ok = 1, k = 0; k < 4; ++k) {                      /* turned: the mark goes round, the card stays upright */
        ir_yuv_t q = frame(1200, 900, 90 * k);
        rc = rolapoid_photo(&s, 0, 5, NULL, NULL, &q, &a, card, sizeof card, why, sizeof why);
        if (rc || a.w != 892 || a.h != 1084 || mark(&a, left, top, 800) != k) ok = 0;
        drop(&a); drop(&q);
    }
    CHECK(ok, "upright for each of the phone's four turns");
    rc = rolapoid_photo(&s, 100, 5, NULL, NULL, &in, &a, card, sizeof card, why, sizeof why)
         | rolapoid_photo(&s, 100, 5, NULL, NULL, &in, &b, card, sizeof card, why, sizeof why);
    CHECK(!rc && !memcmp(a.y, b.y, (size_t)a.w * a.h) && !memcmp(a.u, b.u, (size_t)a.w * a.h / 4), "the same seed: the same photo");
    drop(&b);
    rc = rolapoid_photo(&s, 100, 6, NULL, NULL, &in, &b, card, sizeof card, why, sizeof why);
    CHECK(!rc && memcmp(a.y, b.y, (size_t)a.w * a.h) && a.y[5] == b.y[5], "another seed: another photo, the same card");
    drop(&a); drop(&b);
    s.size = 3000;
    rc = rolapoid_photo(&s, 100, 6, NULL, NULL, &in, &a, card, sizeof card, why, sizeof why);
    CHECK(!rc && a.w - 2 * ((a.w - 900) / 2) == 900, "a small photo is not enlarged");
    drop(&a);
    s.size = 800;
    /* the user's own cards */
    snprintf(cards, sizeof cards, "%s/rolapoid", dir);
    mkdir(cards, 0755);
    snprintf(path, sizeof path, "%s/notes.txt", cards); { FILE *f = fopen(path, "w"); fputs("x", f); fclose(f); }
    rc = rolapoid_photo(&s, 50, 6, cards, NULL, &in, &a, card, sizeof card, why, sizeof why);
    CHECK(!rc && !card[0] && !why[0], "a folder without a scan: the plain card");
    drop(&a); remove(path);
    snprintf(path, sizeof path, "%s/green.JPG", cards); write_jpeg(path, 440, 535, 40, 200, 60);
    rc = rolapoid_photo(&s, 50, 6, cards, NULL, &in, &a, card, sizeof card, why, sizeof why);
    CHECK(!rc && !strcmp(card, "green.JPG") && !why[0] && abs(a.y[2 * a.w + 2] - 136) <= 3 && a.v[1] < 100, "a scanned card is used");
    drop(&a); remove(path);
    snprintf(path, sizeof path, "%s/broken.jpg", cards); { FILE *f = fopen(path, "w"); fputs("not a picture", f); fclose(f); }
    rc = rolapoid_photo(&s, 50, 6, cards, NULL, &in, &a, card, sizeof card, why, sizeof why);
    CHECK(!rc && !card[0] && strstr(why, "broken.jpg") && abs(a.y[2 * a.w + 2] - 217) <= 1, "a file that is no JPEG: said, and the plain card");
    drop(&a); remove(path); rmdir(cards);
    /* the shipped cards: grey, given the card's colour; the user's come first */
    mkdir(cards, 0755);
    snprintf(path, sizeof path, "%s/grey.jpg", cards); write_jpeg(path, 440, 535, 220, 220, 220);
    rc = rolapoid_photo(&s, 50, 6, NULL, cards, &in, &a, card, sizeof card, why, sizeof why);
    CHECK(!rc && !strcmp(card, "grey.jpg") && !why[0] && abs(a.y[2 * a.w + 2] - 217) <= 2 && a.u[0] < 127, "a shipped card takes the card's colour");
    drop(&a);
    rc = rolapoid_photo(&s, 50, 6, cards, cards, &in, &a, card, sizeof card, why, sizeof why);
    CHECK(!rc && abs(a.y[2 * a.w + 2] - 220) <= 2 && abs(a.u[0] - 128) <= 1, "the user's own come first, and keep their colour");
    drop(&a); remove(path); rmdir(cards);
    /* the dark edge: there, never the same, gone at 0, only at the edge */
    {
        double sum[4], mean = 0;
        ir_yuv_t p;
        s.dark_edge = 0;
        rc = rolapoid_photo(&s, 0, 7, NULL, NULL, &in, &p, card, sizeof card, why, sizeof why);
        s.dark_edge = 50;
        for (ok = !rc, k = 0; k < 4; ++k) {
            sum[k] = 0;
            rc = rolapoid_photo(&s, 0, 7 + (uint32_t)k, NULL, NULL, &in, &a, card, sizeof card, why, sizeof why);
            if (rc) { ok = 0; continue; }
            for (i = 100; i < 700; ++i) sum[k] += p.y[(top + i) * p.w + left + 1] - a.y[(top + i) * a.w + left + 1];
            for (i = 100; i < 700; ++i) if (abs(p.y[(top + i) * p.w + left + 110] - a.y[(top + i) * a.w + left + 110]) > 1) ok = 0;
            sum[k] /= 600; mean += sum[k] / 4;
            drop(&a);
        }
        CHECK(ok && mean > 5 && fabs(sum[0] - sum[1]) > 1 && fabs(sum[1] - sum[2]) > 1, "a dark edge, another for each photo, at the edge alone");
        drop(&p);
    }
    /* the surface: each part alone, at 0 nothing; the fold on the card too */
    {
        ir_yuv_t p;
        s.variation = 0; s.reflections = s.scratches = s.folds = 0;
        rc = rolapoid_photo(&s, 100, 9, NULL, NULL, &in, &p, card, sizeof card, why, sizeof why);
        for (ok = !rc, k = 0; k < 3; ++k) {
            int inside = 0, outside = 0, worst = 0;
            s.reflections = k == 0 ? 100 : 0; s.scratches = k == 1 ? 100 : 0; s.folds = k == 2 ? 100 : 0;
            rc = rolapoid_photo(&s, 100, 9, NULL, NULL, &in, &a, card, sizeof card, why, sizeof why);
            if (rc) { ok = 0; continue; }
            for (i = 0; i < a.w * a.h; ++i) {
                const int x = i % a.w - left, y = i / a.w - top, q = abs(a.y[i] - p.y[i]);
                if (q <= 1) continue;
                if (x > 4 && y > 4 && x < 795 && y < 795) ++inside; else if (x < -4 || y < -4 || x > 804 || y > 804) ++outside;
                if (q > worst) worst = q;
            }
            if (!inside || (k < 2 ? outside : !outside) || worst < 4 || worst > 180) ok = 0;
            drop(&a);
        }
        CHECK(ok, "the film: reflections and scratches on the picture alone, a fold across the card too");
        drop(&p);
        for (ok = 1, k = 0; k < 400; ++k) {               /* drawn at any place, nothing out of its map (the sanitizers watch) */
            static film_t film; static uint8_t map[64 * 64 + 1]; uint32_t seed = 77u + (uint32_t)k; fold_t fold;
            film_draw(&film, &seed); if (k < 40) film_map(&film, 0, FILM + 1);
            for (i = 0; i < (FILM + 1) * (FILM + 1); i += 101) if (!(film.veil[i] >= 0 && film.veil[i] <= 1)) ok = 0;
            memset(map, 0, sizeof map); scratches_draw(map, 64, 0.8f, film.angle, &seed); if (map[64 * 64]) ok = 0;
            fold_draw(&fold, &seed);
            for (i = 0; i < 200; ++i) { float q[3] = { 0, 128, 255 }; fold_at(&fold, (float)(i % 20) / 19, (float)(i / 20) / 8, i & 1, 1, q); if (!(q[0] >= 0 && q[2] >= 0 && q[2] < 300)) ok = 0; }
        }
        CHECK(ok, "whatever chance gives, in range");
        {   /* the scratches: some photos without any, never too many (share of the picture they cover) */
            static uint8_t map[500 * 500];
            int none = 0, n = 200; double worst = 0, mean = 0;
            for (k = 0; k < n; ++k) {
                uint32_t seed = 9001u + 7919u * (uint32_t)k; double ink = 0;
                memset(map, 0, sizeof map); scratches_draw(map, 500, 500.0f / 79.0f, 0.7f, &seed);
                for (i = 0; i < 500 * 500; ++i) ink += map[i];
                ink /= 255.0 * 500 * 500; mean += ink / n; if (ink > worst) worst = ink; none += ink == 0;
            }
            printf("  scratches: %d photos in %d without any, %.4f covered on average, %.4f at most\n", none, n, mean, worst);
            CHECK(none >= 5 && none <= 30 && mean > 0.0002 && mean < 0.002 && worst < 0.01, "the scratches: a few kinds a photo, now and then none");
        }
        rolapoid_defaults(&s); s.size = 800;
    }
    snprintf(path, sizeof path, "%s/rolapoid.conf", dir); remove(path); rmdir(dir);
    b = in; b.w = 63;
    CHECK(rolapoid_photo(&s, 50, 6, NULL, NULL, &b, &a, card, sizeof card, why, sizeof why) == -1
          && rolapoid_photo(NULL, 50, 6, NULL, NULL, &in, &a, card, sizeof card, why, sizeof why) == -1, "bad arguments refused");
    drop(&in);
    printf(fails ? "rolapoid: %d FAILED\n" : "rolapoid: all OK\n", fails);
    return fails != 0;
}
