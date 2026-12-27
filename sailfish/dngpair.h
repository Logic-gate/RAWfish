/* dngpair.h -- the DNG saved with one of our JPGs made to match it. The engine
 * writes the DNG while the JPG is still being computed, so what the JPG's
 * name (detailed log) and description will say is not known yet: both are
 * given to the DNG afterwards, here. Its pixels are not read nor moved.
 * Host test: tests/dngpair_test.c. */
#ifndef INDRAW_DNGPAIR_H
#define INDRAW_DNGPAIR_H
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* Replaces the DNG's ImageDescription (TIFF tag 270 of its first directory,
 * little-endian as we write it). The new text goes at the end of the file, then
 * the tag is pointed to it: cut short in between, the file stays valid, with its
 * former text. 0, an errno, or -1: not a file with this tag. */
static int dng_describe(const char *path, const char *text)
{
    FILE *f = fopen(path, "r+b");
    uint8_t h[8], e[12], v[8];
    const uint32_t n = (uint32_t)strlen(text) + 1;       /* the NUL is part of it */
    uint32_t at;
    long end, found = 0;
    int k, count, rc = -1;
#define DNG_U32(p) ((uint32_t)(p)[0] | (uint32_t)(p)[1] << 8 | (uint32_t)(p)[2] << 16 | (uint32_t)(p)[3] << 24)
    if (!f) return errno;
    if (n < 6) goto done;                                /* (4 bytes or less would sit in the tag itself) */
    if (fread(h, 1, 8, f) != 8 || memcmp(h, "II*\0", 4)) goto done;
    at = DNG_U32(h + 4);
    if (fseek(f, (long)at, SEEK_SET) || fread(h, 1, 2, f) != 2) goto done;
    count = h[0] | h[1] << 8;
    for (k = 0; k < count && !found; ++k) {
        if (fread(e, 1, 12, f) != 12) goto done;
        if ((e[0] | e[1] << 8) == 270 && (e[2] | e[3] << 8) == 2) found = (long)at + 2 + 12L * k;
    }
    if (!found) goto done;
    rc = EIO;
    if (fseek(f, 0, SEEK_END) || (end = ftell(f)) < 0) goto done;
    if (end & 1) { if (fputc(0, f) == EOF) goto done; ++end; }      /* TIFF: values start at an even place */
    if (fwrite(text, 1, n, f) != n || fflush(f)) goto done;
    for (k = 0; k < 4; ++k) { v[k] = (uint8_t)(n >> 8 * k); v[4 + k] = (uint8_t)((uint32_t)end >> 8 * k); }
    if (fseek(f, found + 4, SEEK_SET) || fwrite(v, 1, 8, f) != 8) goto done;
    rc = 0;
done:
    if (fclose(f) && !rc) rc = EIO;
    return rc;
#undef DNG_U32
}

/* The name of the DNG that goes with the JPG jpg: dng's folder, the JPG's
 * name. 0, or -1 (too long, or no ".jpg"). */
static int dng_pair_name(const char *dng, const char *jpg, char *buf, size_t n)
{
    const char *d = strrchr(dng, '/'), *j = strrchr(jpg, '/');
    const size_t dir = d ? (size_t)(d + 1 - dng) : 0;
    size_t len;
    int k;
    j = j ? j + 1 : jpg;
    len = strlen(j);
    if (len < 5 || strcmp(j + len - 4, ".jpg")) return -1;
    k = snprintf(buf, n, "%.*s%.*s.dng", (int)dir, dng, (int)(len - 4), j);
    return k < 0 || (size_t)k >= n ? -1 : 0;
}

/* "<folder>/.previews/NAME_vf.EXT", the preview of a DNG. */
static int dng_preview_name(const char *dng, const char *ext, char *buf, size_t n)
{
    const char *d = strrchr(dng, '/');
    const size_t dir = d ? (size_t)(d + 1 - dng) : 0, len = strlen(dng);
    int k;
    if (len < dir + 5) return -1;
    k = snprintf(buf, n, "%.*s.previews/%.*s_vf.%s", (int)dir, dng, (int)(len - dir - 4), dng + dir, ext);
    return k < 0 || (size_t)k >= n ? -1 : 0;
}

/* Renames a DNG and its preview. The preview first: the gallery lists the DNG
 * and then finds its picture there. The app turns the engine's NAME_vf.ppm into
 * NAME_vf.jpg by itself: waited for, wait_ms at most (without the app, the .ppm
 * is what there is). 0 or an errno (the DNG keeps its name). */
static int dng_rename(const char *from, const char *to, int wait_ms)
{
    char a[1300], b[1300];
    const struct timespec nap = { 0, 20 * 1000000L };
    int e;
    if (!strcmp(from, to)) return 0;
    if (access(to, F_OK) == 0) return EEXIST;            /* never over another photo */
    if (dng_preview_name(from, "ppm", a, sizeof a) == 0)
        for (; wait_ms > 0 && access(a, F_OK) == 0; wait_ms -= 20) nanosleep(&nap, NULL);
    for (e = 0; e < 2; ++e) {
        const char *ext = e ? "ppm" : "jpg";
        if (dng_preview_name(from, ext, a, sizeof a) == 0 && dng_preview_name(to, ext, b, sizeof b) == 0 && access(a, F_OK) == 0) (void)!rename(a, b);
    }
    return rename(from, to) ? errno : 0;
}
#endif
