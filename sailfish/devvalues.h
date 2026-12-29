/* devvalues.h -- what Develop's Saves teach: develop-values.txt, read back.
 *
 * Each Save in Develop adds one line to it (devv_line): the 38 numbers of the
 * sliders, whether the DNG was an HDR one, the JPG's name. Read for two things:
 *
 *   - the look of the next HDR photo (devv_mean): the mean of all the Saves made on HDR
 *     DNGs. The starting look, [develop] in rawfish-ir.conf, counts in it as
 *     DEVV_START photos: with no Save it is the look; one Save moves it by a
 *     quarter, not all the way; it fades as the Saves add up. An ordinary
 *     DNG's Saves are left out, its picture calls for other values. The exposure
 *     is not learned (patch 0791): it answers the scene more than the taste, and
 *     one dark room developed lighter made the photos of a sunny yard pale;
 *   - a DNG opened again (devv_last): the values of its own last Save.
 *
 * The file is the user's: lines cut, changed or added by hand are read if they make
 * sense, else skipped; no file, no Save. Plain C; host test tests/devvalues_test.c. */
#ifndef RAWFISH_DEVVALUES_H
#define RAWFISH_DEVVALUES_H
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../android/devtone.h"

#define DEVV_START 3             /* the starting look counts as this many photos */

/* One Save: v, the numbers as "hdrlook" has them (the exposure in tenths, written in EV);
 * what follows the "|" is for the reader, but its first word and the name at the end. */
static void devv_line(FILE *f, const int v[DEVT_N], int hdr, double range, double shutter, int iso, const char *name)
{
    int i;
    fprintf(f, "%.1f ", v[DEVT_EXPOSURE] / 10.0);
    for (i = 1; i < DEVT_N; ++i) fprintf(f, "%s%d ", i >= DEVT_GLOBALS && (i - DEVT_GLOBALS) % DEVT_Z_VALUES == 0 ? " " : "", v[i]);
    fprintf(f, "| %s %.1f %.6f %d %s\n", hdr ? "HDR" : "photo", range, shutter, iso, name);
}

/* The same read back: 1, or 0 for a line that is not one (a comment, a number missing or
 * out of its limits). name: the last word, cut to n. */
static int devv_read(const char *s, int v[DEVT_N], int *hdr, char *name, size_t n)
{
    char kind[8];
    const char *w;
    size_t len;
    int i, lo, hi;
    for (i = 0; i < DEVT_N; ++i) {
        char *end;
        const double x = strtod(s, &end) * (i == DEVT_EXPOSURE ? 10 : 1);
        if (end == s || (*end != ' ' && *end != '\t')) return 0;
        devt_limits(i, &lo, &hi);
        if (!(x >= lo - 0.01 && x <= hi + 0.01)) return 0;       /* (a NaN too) */
        v[i] = (int)lround(x);
        s = end;
    }
    if (sscanf(s, " | %7s", kind) != 1) return 0;
    *hdr = !strcmp(kind, "HDR");
    len = strcspn(s, "\r\n");
    while (len && s[len - 1] == ' ') --len;
    for (w = s + len; w > s && w[-1] != ' '; ) --w;
    len -= (size_t)(w - s);
    if (len >= n) len = n - 1;
    memcpy(name, w, len);
    name[len] = '\0';
    return 1;
}

/* Is name a JPG that Develop made of the photo base: "base_dev.jpg", "base_dev-2.jpg"...? */
static int devv_of(const char *name, const char *base)
{
    const size_t n = strlen(base);
    if (!n || strncmp(name, base, n) || strncmp(name + n, "_dev", 4)) return 0;
    name += n + 4;
    if (*name == '-') name += 1 + strspn(name + 1, "0123456789");
    return !strcmp(name, ".jpg");
}

/* The mean, in out, with start's exposure; start: the starting look. How many Saves are in it. */
static int devv_mean(FILE *f, const int start[DEVT_N], int out[DEVT_N])
{
    double sum[DEVT_N];
    char line[600], name[300];
    int v[DEVT_N], i, hdr, n = 0;
    for (i = 0; i < DEVT_N; ++i) sum[i] = (double)DEVV_START * start[i];
    while (f && fgets(line, sizeof line, f)) {
        if (!devv_read(line, v, &hdr, name, sizeof name) || !hdr) continue;
        for (i = 0; i < DEVT_N; ++i) sum[i] += v[i];
        ++n;
    }
    for (i = 0; i < DEVT_N; ++i) out[i] = i == DEVT_EXPOSURE ? start[i] : (int)lround(sum[i] / (DEVV_START + n));
    return n;
}

/* The photo base's last Save, in out: 1, or 0 when it has none (out untouched). */
static int devv_last(FILE *f, const char *base, int out[DEVT_N])
{
    char line[600], name[300];
    int v[DEVT_N], hdr, found = 0;
    while (f && fgets(line, sizeof line, f))
        if (devv_read(line, v, &hdr, name, sizeof name) && devv_of(name, base)) { memcpy(out, v, sizeof v); found = 1; }
    return found;
}
#endif
