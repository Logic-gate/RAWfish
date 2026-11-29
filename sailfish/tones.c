/* tones.c -- see tones.h. */
#include "tones.h"

#include <string.h>

static const char *const tone_names[TONES_KINDS] = { "selenium", "blue", "copper", "green", "platinum" };
/* the mid grey's colour of each toner (luminance about 0.5) */
static const float tone_mid[TONES_KINDS][3] = {
    { 0.56f, 0.47f, 0.50f },   /* selenium: a cool purple-brown */
    { 0.28f, 0.53f, 0.80f },   /* blue: an iron (cyanotype) blue */
    { 0.75f, 0.42f, 0.33f },   /* copper: a red-brown */
    { 0.42f, 0.56f, 0.40f },   /* green */
    { 0.55f, 0.50f, 0.43f },   /* platinum: a warm, faint neutral */
};
static const float sepia_mid[3] = { 0.66f, 0.47f, 0.30f };
static const char *const split_names[SPLITS_KINDS] = { "teal-orange", "blue-yellow", "purple-gold", "green-magenta" };
/* each pair's hues: shadows, lights */
static const float split_hues[SPLITS_KINDS][2][3] = {
    { { 0.10f, 0.45f, 0.55f }, { 0.90f, 0.55f, 0.25f } },
    { { 0.20f, 0.30f, 0.80f }, { 0.90f, 0.80f, 0.30f } },
    { { 0.50f, 0.20f, 0.70f }, { 0.85f, 0.70f, 0.30f } },
    { { 0.20f, 0.60f, 0.35f }, { 0.85f, 0.45f, 0.70f } },
};

static float luma(const float c[3]) { return 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2]; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

const char *tones_name(int kind) { return kind >= 0 && kind < TONES_KINDS ? tone_names[kind] : ""; }
int tones_find(const char *name)
{
    int i;
    for (i = 0; name && i < TONES_KINDS; ++i) if (!strcmp(name, tone_names[i])) return i;
    return -1;
}
const char *splits_name(int kind) { return kind >= 0 && kind < SPLITS_KINDS ? split_names[kind] : ""; }
int splits_find(const char *name)
{
    int i;
    for (i = 0; name && i < SPLITS_KINDS; ++i) if (!strcmp(name, split_names[i])) return i;
    return -1;
}

void tones_sepia(float mid[3]) { memcpy(mid, sepia_mid, sizeof sepia_mid); }
void tones_mid(int kind, float mid[3])
{
    if (kind < 0 || kind >= TONES_KINDS) kind = 0;
    memcpy(mid, tone_mid[kind], sizeof tone_mid[kind]);
}
void tones_split_pushes(int kind, float shadow[3], float light[3])
{
    int k;
    float ls, ll;
    if (kind < 0 || kind >= SPLITS_KINDS) kind = 0;
    ls = luma(split_hues[kind][0]); ll = luma(split_hues[kind][1]);
    for (k = 0; k < 3; ++k) { shadow[k] = split_hues[kind][0][k] - ls; light[k] = split_hues[kind][1][k] - ll; }
}

void tones_duotone(const float mid[3], float s, const float in[3], float out[3])
{
    float c[3] = { clampf(in[0], 0, 1), clampf(in[1], 0, 1), clampf(in[2], 0, 1) };
    const float l = luma(c);
    int k;
    for (k = 0; k < 3; ++k) {
        const float m = l < 0.5f ? mid[k] * 2.0f * l : mid[k] + (1.0f - mid[k]) * (2.0f * l - 1.0f);
        out[k] = c[k] + s * (m - c[k]);
    }
}

void tones_split(const float shadow[3], const float light[3], float s, const float in[3], float out[3])
{
    float c[3] = { clampf(in[0], 0, 1), clampf(in[1], 0, 1), clampf(in[2], 0, 1) };
    const float l = luma(c), f = 4.0f * l * (1.0f - l);
    float t = clampf((l - 0.15f) / 0.7f, 0.0f, 1.0f), w;
    int k;
    w = t * t * (3.0f - 2.0f * t);
    for (k = 0; k < 3; ++k) out[k] = c[k] + s * 0.6f * f * (shadow[k] + w * (light[k] - shadow[k]));
}
