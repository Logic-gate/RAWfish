/* rolapoid.h -- the Rolapoid filter (docs/FILTERS.md): our JPG as an old
 * instant photo, square, in its pale card, wider at the bottom.
 *
 *  - Its colours: blacks that are never black, but milky and blue; whites
 *    gone cream; muted colours; the corners darker. One pixel at a time:
 *    rolapoid_colour, which the interface's GPU repeats in the viewfinder
 *    (app/rawfish-ir-preview.cpp, kLookGlsl, rolapoidApply).
 *  - In the photo only (rolapoid_photo.c): a soft lens, a glow around the
 *    lights, a development a little uneven, the card, and the clear film over
 *    it all: its reflections, its scratches, a fold (rolapoid_surface.h).
 *
 * Its settings are the user's, in a file of their own, rolapoid.conf, beside
 * rawfish-ir.conf: read again at each photo, so that a value can be tried
 * without starting the app again. The file is never rewritten once there: its
 * comments and its order are the user's. Missing, it is made with the default
 * values and what each one does.
 *
 * Plain C, shared by the command line and the app; host test
 * sailfish/tests/rolapoid_test.c. */
#ifndef INDRAW_ROLAPOID_H
#define INDRAW_ROLAPOID_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The settings, 0..100 each unless said otherwise. */
typedef struct {
    int blue_blacks;            /* how blue the blacks are                    */
    int milky_blacks;           /* how light they are, 0: deep                */
    int yellow_whites;          /* the whites' yellowing, on the picture only */
    int colours;                /* the colours' strength, 100: the photo's own */
    int contrast;
    int softness;               /* the lens's blur (photo)                    */
    int glow;                   /* the light around the lights (photo)        */
    int dark_corners;
    int unevenness;             /* clouds, paler edges, mottle (photo)        */
    int dark_edge;              /* the dark line between the picture and its card */
    int reflections;            /* the film's, where it has buckled (photo)   */
    int scratches;              /* the film's (photo)                         */
    int folds;                  /* how many photos in 100 have a fold (photo) */
    float frame[3];             /* the card's colour, 0..1 (frame_colour=#RRGGBB) */
    int variation;              /* how far a photo's values may be from these, in % of them */
    int size;                   /* the picture's side in pixels, without the card: 800..3000 */
} rolapoid_set_t;

/* The settings' default values. */
void rolapoid_defaults(rolapoid_set_t *s);
/* The settings a text gives (rolapoid.conf's): "name = value" lines; a line
 * starting with # or ; is a comment, as is what follows a value after a
 * space. A value missing or not usable keeps its default. Returns how many
 * lines could not be used; the first ones' names, or their beginning, go to
 * bad (n bytes, comma-separated). */
int rolapoid_parse(const char *text, rolapoid_set_t *s, char *bad, size_t n);
/* The file's settings. Missing, it is made (its folder must exist). Returns as
 * rolapoid_parse; -1: it can be neither read nor made (the defaults then). */
int rolapoid_load(const char *path, rolapoid_set_t *s, char *bad, size_t n);
/* The path of rolapoid.conf (frames 0) or of the folder of the user's own
 * cards (frames 1), in ~/.config/com.rawfish/rawfish-ir (the app's configDir).
 * 0; -1: no home, or too long for buf. */
int rolapoid_path(char *buf, size_t n, int frames);

/* What the settings make of a colour, ready for a pixel. */
typedef struct {
    float keep;                 /* the share of the colours kept              */
    float slope, foot;          /* the contrast: an S curve, and what it leaves at 0 */
    float corner;               /* the light the corners lose                 */
    float lo[3], hi[3];         /* what black and white become                */
    float gamma[3];
    float shade[3];             /* added to the dark tones, gone at mid grey  */
} rolapoid_tone_t;
void rolapoid_tone(const rolapoid_set_t *s, rolapoid_tone_t *t);
/* A colour (0..1, gamma-encoded) at d2, the square of its distance from the
 * picture's middle (1 in the corners); glow: linear light added to it (NULL:
 * none). out may be in. */
void rolapoid_colour(const rolapoid_tone_t *t, const float in[3], float d2, const float glow[3], float out[3]);

#ifdef __cplusplus
}
#endif
#endif
