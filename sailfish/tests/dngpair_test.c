/* Host test of dngpair.h (check-host.sh): a DNG written by the real dng_write
 * gets its JPG's description and name; its pixels stay; its preview follows. */
#include "../dngpair.h"
#include "../../android/dngwrite.h"
#include <stdlib.h>
#include <sys/stat.h>

static int fails;
#define CHECK(c, msg) do { if (c) printf("  ok: %s\n", msg); else { ++fails; printf("  FAIL: %s\n", msg); } } while (0)

static uint8_t *slurp(const char *p, long *n)
{
    FILE *f = fopen(p, "rb"); uint8_t *b;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); *n = ftell(f); rewind(f);
    b = malloc((size_t)*n + 1);
    if (fread(b, 1, (size_t)*n, f) != (size_t)*n) { free(b); b = NULL; }
    fclose(f);
    return b;
}
static void touch(const char *p) { FILE *f = fopen(p, "w"); if (f) fclose(f); }

int main(void)
{
    char dir[] = "/tmp/dngpairXXXXXX", a[200], b[300], pa[300], pb[400], text[600];
    static uint16_t px[64 * 48];
    dng_params_t p;
    uint8_t *was, *now;
    long n0 = 0, n1 = 0, k, diff = 0;
    int i;
    if (!mkdtemp(dir)) return 1;
    for (i = 0; i < 64 * 48; ++i) px[i] = (uint16_t)(i * 7);
    memset(&p, 0, sizeof p);
    p.pixels = px; p.width = 64; p.height = 48; p.black = 64; p.white = 1023; p.description = "RAWfish-ir JPG + DNG";
    snprintf(a, sizeof a, "%s/photo_20261227_101112.dng", dir);
    if (dng_write(a, &p)) { printf("  FAIL: dng_write\n"); return 1; }
    was = slurp(a, &n0);
    memset(text, 'x', sizeof text); memcpy(text, "RAWfish-ir JPG from YUV", 23); text[sizeof text - 1] = 0;
    CHECK(dng_describe(a, text) == 0, "a description replaced by a longer one");
    now = slurp(a, &n1);
    for (k = 0; k < n0; ++k) diff += was[k] != now[k];
    CHECK(n1 >= n0 + (long)sizeof text && diff > 0 && diff <= 8 && !strcmp((char *)now + n1 - sizeof text, text), "the file otherwise untouched: only the tag's 8 bytes, the text at the end");
    CHECK(dng_describe(a, "a second text") == 0, "and again");
    snprintf(b, sizeof b, "%s/not.dng", dir); touch(b);
    CHECK(dng_describe(b, text) == -1, "not a DNG: refused");
    CHECK(dng_describe("/nowhere/x.dng", text) > 0, "no file: an errno");
    CHECK(dng_pair_name(a, "/other/photo_tiles4_iso100_20261227_101112.jpg", b, sizeof b) == 0 && !strncmp(b, dir, strlen(dir))
          && !strcmp(b + strlen(dir), "/photo_tiles4_iso100_20261227_101112.dng"), "the JPG's name, in the DNG's folder");
    CHECK(dng_pair_name(a, "x.png", pb, sizeof pb) == -1 && dng_pair_name(a, "/o/abc.jpg", pb, 8) == -1, "not a JPG, too long: refused");
    snprintf(pa, sizeof pa, "%s/.previews", dir); mkdir(pa, 0755);
    snprintf(pa, sizeof pa, "%s/.previews/photo_20261227_101112_vf.jpg", dir); touch(pa);
    snprintf(pb, sizeof pb, "%s/.previews/photo_tiles4_iso100_20261227_101112_vf.jpg", dir);
    CHECK(dng_rename(a, b, 100) == 0 && access(a, F_OK) && !access(b, F_OK) && access(pa, F_OK) && !access(pb, F_OK), "renamed, its preview with it");
    touch(a);
    CHECK(dng_rename(b, a, 0) == EEXIST && !access(b, F_OK), "never over another file");
    snprintf(text, sizeof text, "rm -rf %s", dir);
    if (system(text)) printf("  (%s left)\n", dir);
    free(was); free(now);
    printf(fails ? "dngpair: FAILED\n" : "dngpair: the DNG named and described as its JPG (OK)\n");
    return fails != 0;
}
