/* rolapoid.c -- see rolapoid.h. */
#define _POSIX_C_SOURCE 200809L
#include "rolapoid.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* What a new rolapoid.conf holds. Its values are the defaults: the one place
 * they are written (rolapoid_defaults reads them here). */
static const char k_text[] =
    "# rolapoid.conf -- the Rolapoid filter of RAWfish-ir.\n"
    "#\n"
    "# Read again at each photo: change a value, save, take the photo again; the\n"
    "# app can stay open. The viewfinder follows when the filter's slider moves,\n"
    "# when it is turned on, or when the app comes back to the front.\n"
    "# Values go from 0 to 100 unless said otherwise. One that is missing or not\n"
    "# understood takes its default. RAWfish-ir never changes this file; delete\n"
    "# it to get the default one back.\n"
    "\n"
    "# --- the picture ---\n"
    "blue_blacks = 50         # how blue the blacks are\n"
    "milky_blacks = 50        # how light they are; 0: deep blacks\n"
    "yellow_whites = 35       # the whites' yellowing (the picture's, never the card's)\n"
    "colours = 72             # 100: the photo's own colours; 0: black and white\n"
    "contrast = 50\n"
    "softness = 50            # the lens's blur (photo only)\n"
    "glow = 40                # the light around the lights (photo only)\n"
    "dark_corners = 45\n"
    "unevenness = 50          # clouds, paler edges, a fine mottle (photo only)\n"
    "\n"
    "# --- its surface, a clear film (photo only) ---\n"
    "reflections = 50         # the light on the film, where it has buckled a little; 0: none\n"
    "scratches = 50           # how much they show, best in the dark tones; which ones, chance says; 0: none\n"
    "folds = 12               # how many photos in 100 have a fold across a corner; 0: never\n"
    "\n"
    "# --- the card ---\n"
    "# Its colour, given to a real card's paper, another one for each photo. To\n"
    "# use your own, put their scans in the folder rolapoid/ beside this file\n"
    "# (docs/FILTERS.md): they keep their colour.\n"
    "frame_colour = #DDD9CD\n"
    "dark_edge = 50           # the line, the shadow and the light around the picture, never the same; 0: none\n"
    "\n"
    "# --- from one photo to the next ---\n"
    "variation = 10           # how far the values above may move, in %; 0: never\n"
    "\n"
    "# --- the file ---\n"
    "size = 2000              # the picture's side in pixels, without the card: 800 to 3000\n";

/* The names in the file, where each goes and what it may be. */
static const struct { const char *name; size_t at; int lo, hi; } k_keys[] = {
    { "blue_blacks",   offsetof(rolapoid_set_t, blue_blacks),   0, 100 },
    { "milky_blacks",  offsetof(rolapoid_set_t, milky_blacks),  0, 100 },
    { "yellow_whites", offsetof(rolapoid_set_t, yellow_whites), 0, 100 },
    { "colours",       offsetof(rolapoid_set_t, colours),       0, 100 },
    { "contrast",      offsetof(rolapoid_set_t, contrast),      0, 100 },
    { "softness",      offsetof(rolapoid_set_t, softness),      0, 100 },
    { "glow",          offsetof(rolapoid_set_t, glow),          0, 100 },
    { "dark_corners",  offsetof(rolapoid_set_t, dark_corners),  0, 100 },
    { "unevenness",    offsetof(rolapoid_set_t, unevenness),    0, 100 },
    { "dark_edge",     offsetof(rolapoid_set_t, dark_edge),     0, 100 },
    { "reflections",   offsetof(rolapoid_set_t, reflections),   0, 100 },
    { "scratches",     offsetof(rolapoid_set_t, scratches),     0, 100 },
    { "folds",         offsetof(rolapoid_set_t, folds),         0, 100 },
    { "variation",     offsetof(rolapoid_set_t, variation),     0, 100 },
    { "size",          offsetof(rolapoid_set_t, size),          800, 3000 },
};
#define N_KEYS (sizeof k_keys / sizeof k_keys[0])

/* One value for one name: 0, or -1 (no such name, or not a value for it). */
static int set_one(rolapoid_set_t *s, const char *name, const char *value)
{
    size_t k;
    char *end;
    if (!strcmp(name, "frame_colour")) {
        unsigned long v;
        if (value[0] != '#' || strspn(value + 1, "0123456789abcdefABCDEF") != 6 || value[7]) return -1;
        v = strtoul(value + 1, NULL, 16);
        s->frame[0] = (float)((v >> 16) & 255) / 255.0f;
        s->frame[1] = (float)((v >> 8) & 255) / 255.0f;
        s->frame[2] = (float)(v & 255) / 255.0f;
        return 0;
    }
    for (k = 0; k < N_KEYS; ++k) {
        long v;
        int whole;
        if (strcmp(name, k_keys[k].name)) continue;
        errno = 0;
        v = strtol(value, &end, 10);
        if (end == value || *end || errno || v < k_keys[k].lo || v > k_keys[k].hi) return -1;
        whole = (int)v;
        memcpy((char *)s + k_keys[k].at, &whole, sizeof whole);
        return 0;
    }
    return -1;
}

/* The text's lines into s, over what it holds. */
static int read_text(const char *p, rolapoid_set_t *s, char *bad, size_t n)
{
    int wrong = 0;
    if (bad && n) bad[0] = '\0';
    while (*p) {
        const size_t len = strcspn(p, "\r\n");
        char line[200], *name, *value, *q;
        const size_t l = len < sizeof line - 1 ? len : sizeof line - 1;
        memcpy(line, p, l); line[l] = '\0';
        p += len;
        p += strspn(p, "\r\n");
        name = line + strspn(line, " \t");
        if (!*name || *name == '#' || *name == ';' || *name == '[') continue;   /* a [section] does no harm */
        value = strchr(name, '=');
        if (value) {
            *value++ = '\0';
            value += strspn(value, " \t");
            value[strcspn(value, " \t")] = '\0';     /* a comment after the value */
        }
        for (q = name + strlen(name); q > name && isspace((unsigned char)q[-1]); --q) q[-1] = '\0';
        if (value && set_one(s, name, value) == 0) continue;
        ++wrong;
        if (bad && strlen(bad) + strlen(name) + 3 < n) { if (bad[0]) strcat(bad, ", "); strcat(bad, name); }
    }
    return wrong;
}

void rolapoid_defaults(rolapoid_set_t *s) { memset(s, 0, sizeof *s); read_text(k_text, s, NULL, 0); }
int rolapoid_parse(const char *text, rolapoid_set_t *s, char *bad, size_t n)
{
    rolapoid_defaults(s);
    return read_text(text, s, bad, n);
}

int rolapoid_load(const char *path, rolapoid_set_t *s, char *bad, size_t n)
{
    char text[16384];
    size_t len;
    FILE *f = fopen(path, "rb");
    const int why = f ? 0 : errno;
    if (bad && n) bad[0] = '\0';
    if (!f) {
        rolapoid_defaults(s);
        if (why != ENOENT) return -1;
        /* "x": never over a file made meanwhile (the app and the command
         * line may both find it missing) */
        f = fopen(path, "wbx");
        if (!f) return errno == EEXIST ? 0 : -1;
        len = fwrite(k_text, 1, sizeof k_text - 1, f);
        if (fclose(f) || len != sizeof k_text - 1) { remove(path); return -1; }
        return 0;
    }
    len = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[len] = '\0';
    return rolapoid_parse(text, s, bad, n);
}

int rolapoid_path(char *buf, size_t n, int frames)
{
    const char *home = getenv("HOME");
    int len;
    if (!home || !home[0]) return -1;
    len = snprintf(buf, n, "%s/.config/com.rawfish/rawfish-ir/%s", home, frames ? "rolapoid" : "rolapoid.conf");
    return len < 0 || (size_t)len >= n ? -1 : 0;
}

/* --- the colours ---------------------------------------------------------
 * The figures were set by eye on photos of the Jolla Phone 2, against what
 * is said of old instant prints: no true black, a blue cast in the shadows,
 * whites turned cream to yellow, pale colours. */
void rolapoid_tone(const rolapoid_set_t *s, rolapoid_tone_t *t)
{
    static const float k_lo[3] = { -0.012f, 0.022f, 0.085f }, k_shade[3] = { -0.018f, 0.002f, 0.030f };
    static const float k_hi[3] = { 0.965f, 0.945f, 0.865f }, k_yellow[3] = { 0.005f, 0.030f, 0.130f };
    static const float k_gamma[3] = { 1.0f, 0.96f, 0.92f };
    const float blue = 0.023f * (float)s->blue_blacks, milk = 0.022f * (float)s->milky_blacks, yellow = 0.02f * (float)s->yellow_whites;
    int k;
    t->keep = (float)s->colours / 100.0f;
    t->slope = fmaxf(0.088f * (float)s->contrast, 0.5f);
    t->foot = 1.0f / (1.0f + expf(0.5f * t->slope));
    t->corner = (float)s->dark_corners / 100.0f;
    for (k = 0; k < 3; ++k) {
        t->lo[k] = 0.075f * milk + blue * k_lo[k];
        t->hi[k] = k_hi[k] - yellow * k_yellow[k];
        t->gamma[k] = k_gamma[k];
        t->shade[k] = blue * k_shade[k];
    }
}

void rolapoid_colour(const rolapoid_tone_t *t, const float in[3], float d2, const float glow[3], float out[3])
{
    const float dim = 1.0f - t->corner * powf(d2, 1.2f);
    float c[3], y, dark;
    int k;
    for (k = 0; k < 3; ++k) {                    /* in light: the glow, the corners */
        const float v = in[k] < 0.0f ? 0.0f : in[k] > 1.0f ? 1.0f : in[k];
        float l = (powf(v, 2.2f) + (glow ? glow[k] : 0.0f)) * dim;
        c[k] = powf(l < 0.0f ? 0.0f : l > 1.2f ? 1.2f : l, 1.0f / 2.2f);
    }
    y = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
    dark = 1.0f - 2.0f * y;
    dark = dark > 0.0f ? dark * sqrtf(dark) : 0.0f;
    for (k = 0; k < 3; ++k) {
        float v = y + (c[k] - y) * t->keep;
        v = v < 0.0f ? 0.0f : v > 1.1f ? 1.1f : v;
        v = (1.0f / (1.0f + expf(-t->slope * (v - 0.5f))) - t->foot) / (1.0f - 2.0f * t->foot);
        v = v > 0.0f ? powf(v, t->gamma[k]) : 0.0f;
        v = t->lo[k] + (t->hi[k] - t->lo[k]) * v + t->shade[k] * dark;
        out[k] = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
    }
}
