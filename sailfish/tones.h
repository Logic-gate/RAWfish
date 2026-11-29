/* tones.h -- the filter's toning and split toning (docs/FILTERS.md;
 * patch 0589), applied right after the colour table:
 *
 *  - Toning ("virage"): the picture in black and white, then toned as a
 *    print in a toner bath -- a duotone: black, the toner's colour at the
 *    mid grey, white. The toner chosen among TONES_KINDS: sepia (the brown
 *    of an old print, a sulphide toner; its own effect until patch 0611),
 *    selenium, blue, copper, green, platinum. Each mid colour has a
 *    luminance of about 0.5, so that the picture's tones stay where they
 *    were.
 *  - Split toning: the picture kept in colour, its shadows pushed towards
 *    one hue and its light parts towards another, a pair chosen among
 *    SPLITS_KINDS (teal-orange, blue-yellow, purple-gold, green-magenta).
 *    The push changes the hue, not the luminance (each hue's own grey
 *    taken away), most in the mid tones (4 l (1 - l)), nothing in pure
 *    black or white; from shadow hue to light hue between l 0.15 and 0.85.
 *
 * Each at a strength 0..1 (mixed with the picture). The interface's GPU
 * draws the same with the same formulas (app/rawfish-ir-preview.cpp,
 * kLutGlsl: toneApply, splitApply), the colours given by these functions.
 * Plain C (C11); checked by sailfish/tests/tones_test.c. */
#ifndef INDRAW_TONES_H
#define INDRAW_TONES_H

#ifdef __cplusplus
extern "C" {
#endif

#define TONES_KINDS 6
#define SPLITS_KINDS 4

/* The toners' names ("sepia", "selenium", ...), and a name's index (-1: unknown). */
const char *tones_name(int kind);
int tones_find(const char *name);
/* The split pairs' names ("teal-orange", ...), and a name's index. */
const char *splits_name(int kind);
int splits_find(const char *name);

/* The mid grey's colour of toner `kind`. */
void tones_mid(int kind, float mid[3]);
/* The split pair `kind`'s pushes (each hue less its own grey): shadows, lights. */
void tones_split_pushes(int kind, float shadow[3], float light[3]);

/* One colour (0..1) through a duotone of mid colour `mid`, or a split
 * toning of pushes `shadow` and `light`, at strength s (0..1). out may be in. */
void tones_duotone(const float mid[3], float s, const float in[3], float out[3]);
void tones_split(const float shadow[3], const float light[3], float s, const float in[3], float out[3]);

#ifdef __cplusplus
}
#endif
#endif
