/* rolapoid_photo.h -- our JPG's frame made into a Rolapoid: the square in the
 * middle of the frame, its colours (rolapoid.h) and what the viewfinder only
 * leaves out -- the soft lens, the glow, the uneven development --, laid in
 * its card, a thin dark line around it. The new frame is upright: the card's wide edge is at the bottom
 * whatever way the phone was held. */
#ifndef INDRAW_ROLAPOID_PHOTO_H
#define INDRAW_ROLAPOID_PHOTO_H
#include "../android/yuvframe.h"
#include "rolapoid.h"

/* The new frame in out (its planes malloc'd: free y, u, v), from in, which
 * stays as it is.
 * strength: 0..100, 0 the plain square in its card.
 * seed: chance -- the photo's differences from another, the card taken.
 * frames: a folder of cards scanned by the user (.jpg), one taken by chance
 *   for each photo; NULL, missing or empty: one of the shipped ones.
 * shipped: the folder of those (android/data/rolapoid: paper alone, in grey,
 *   to which the card's colour is given); NULL, missing or empty: the card is
 *   a plain colour.
 * card (n bytes): the file taken, "" for the plain one; why (m bytes): why a
 *   file could not be used, "" else.
 * 0; -1: a frame it cannot take; -2: memory. */
int rolapoid_photo(const rolapoid_set_t *set, int strength, uint32_t seed, const char *frames, const char *shipped,
                   const ir_yuv_t *in, ir_yuv_t *out, char *card, size_t n, char *why, size_t m);
#endif
