/*
 * ctl_shoot.h -- what a press of the shutter becomes, in the controller
 * (docs/ARCHITECTURE.md, step 6). Pure: the request, the exposure and focus
 * states in, the engine's capture lines out (one to CTL_SHOOT_MAX_LINES).
 *
 * Rules (from the page's shoot(), ui 128):
 * - a pair the controller holds (a wheel pinned, or a spot held in
 *   automatic) goes with the photo (exp= iso=), so the photo is exposed as
 *   the viewfinder shows; otherwise the camera's AE decides at the shot;
 * - a manual focus restates its distance (focus=); any other mode keeps the
 *   lens where the live focus put it (no re-scan);
 * - a shutter beyond the single-exposure ceiling, with a pair, is a STACK:
 *   film = the photo-equivalent seconds, the engine adds sub-frames at the
 *   ceiling;
 * - bracket "0" in JPEG is a real burst of bracket_n (3, 5 or 7: one
 *   capture call, back to back); in raw as many shots in turn; bracket N:
 *   three real exposures at
 *   -N, 0, +N stops around the pair (ISO kept), clamped to the single
 *   exposure range; in JPEG with dng (JPG + DNG), the JPEG series first,
 *   then the same series in raw;
 * - JPEG lines carry the quality and the photo's processing modes; raw lines
 *   carry neither;
 * - HDR (hdr=1): one line with the pair the viewfinder shows (the exposure
 *   every frame of it is measured from; android/hdrmerge.h): "hdr" for a DNG
 *   (type raw), "yuv ... hdr=1" for our JPEG (type yuv), the ordinary one
 *   and the HDR one from the same press (dng=1: its merged RAW too), never a
 *   bracket, never a stack (the interface takes a Σ speed to RAW).
 */
#ifndef INDRAW_CTL_SHOOT_H
#define INDRAW_CTL_SHOOT_H

#include "ctl_exposure.h"
#include "ctl_focus.h"

typedef struct {
    char name[64];              /* the file name prefix */
    int raw;                    /* 1 raw, 0 jpeg */
    int hdr;                    /* 1: the HDR photo, from several RAW frames: a DNG (raw), a JPEG of ours (yuv) */
    int yuv;                    /* 1: our JPEG from the YUV stream (frames, colour, median, sharpen) */
    int frames, colour, median, sharpen;     /* frames: 1, 2, 4, 8, or 0: by the ISO (ctl_auto_frames) */
    int frame_noise;            /* this camera's noise, % of the Jolla Phone 2's 26 mm (0: as it) */
    int luma_set, luma;         /* yuv: luma_set 1 = luma (0..3) sent; 0 = none sent, the device profile's default applies */
    int dng;                    /* yuv: a DNG of the same exposure too; a bracket in JPEG: the same series in DNG after it */
    int plain;                  /* yuv: a Rolapoid saved without it too */
    int burst;                  /* hdr: its RAW frames asked at once (burst=1), not one by one */
    int quality;                /* JPEG quality */
    char noise[24], edge[24];   /* the photo's processing modes (jpeg), "" = none */
    int bracket;                /* -1 off, 0 = same exposure (bracket_n frames), 1..3 stops (3 frames) */
    int bracket_n;              /* bracket 0: 3, 5 or 7 frames (others: 3) */
} ctl_shoot_req_t;

/* How many frames our JPG takes at an ISO, by itself: 1 up to 250, 2 up to 600, 4 up to
 * 1250, 8 over that, for a camera of noise 100; one with five times its variance (500)
 * does at 50 what this one does at 250. Measured on 54 of our JPGs, ISO 100 to
 * 3268 (28 Dec 2026): the grain left, in patches of 4 x 4 pixels of plain
 * surfaces, then stays about what 2 frames leave at ISO 500. iso 0, not known: 2. */
int ctl_auto_frames(int iso, int noise);

#define CTL_SHOOT_MAX_LINES 8   /* x7 in JPEG + DNG: the burst, then seven raw shots in turn */
#define CTL_SHOOT_LINE 256

/* Fills lines[] with the engine commands and returns their number (0 if the
 * request is invalid, or if a line would not fit in CTL_SHOOT_LINE: nothing
 * is taken rather than a cut command). shutter_max_ns / exp_min_ns: the
 * camera's limits. */
int ctl_shoot_lines(const ctl_shoot_req_t *req, const ctl_exp_state_t *xs,
                    double shutter_max_ns, double exp_min_ns,
                    const ctl_focus_state_t *fs, char lines[CTL_SHOOT_MAX_LINES][CTL_SHOOT_LINE]);

#endif
