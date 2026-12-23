# (AI generated)
# The HDR photo: what it computes, and why

TYPE **HDR** takes several RAW frames at one press and writes **one DNG**
with more range and less noise than a single RAW: highlights that a normal
photo burns, and shadows that a normal photo leaves noisy. The engine's
command is `hdr NAME [exp=SEC iso=N]` (`ENGINE.md`); the merge is
`android/hdrmerge.h`, tested on a PC by `android/tests/hdrmerge_test.c`.

## The method: Google's "HDR+ with Bracketing"

Google's Pixel phones merge bursts of RAW frames. The first version, HDR+
(Hasinoff et al., "Burst photography for high dynamic range and low-light
imaging on mobile cameras", SIGGRAPH Asia 2016), takes frames that are all
the same, all **under-exposed** so that the highlights do not clip, and
merges them: averaging N frames divides the noise by sqrt(N), which brings
the shadows back. Its limit: to clean the shadows of a frame k stops too
dark, it needs 4^k frames (Google's own example: 144 short frames to match
one exposure 12 times longer).

"HDR+ with Bracketing" (Google Research blog, 23 April 2021; Pixel 4a 5G
and 5) adds **one long frame** to the short ones: the long frame is clean in
the shadows, the short ones keep the highlights. What Google publishes:

- 5 short frames (taken by the viewfinder before the press) and 1 long
  frame after it;
- the reference is a short frame, chosen to avoid clipped highlights and
  motion blur; every other frame is aligned on it;
- a merge that decides pixel by pixel whether a frame should be merged
  ("similar to the one used for Super Res Zoom": Wronski et al., 2019),
  handling the long frame's clipped highlights, its blur and its different
  noise;
- no formula, no ratio between the long and the short exposures, no
  exposure values.

So RAWfish-ir follows what is published and fills the rest with HDR+ 2016
and its own choices, listed below.

## What RAWfish-ir does

At the press (the controller's `hdr` line carries the exposure the
viewfinder shows, automatic or manual):

1. **A metering frame**, 3 stops under that exposure. HDR+ compresses the
   range 8 times at most, i.e. 3 stops: that is the furthest the short
   frames go.
2. **The short frames' exposure**: the metering frame's brightest 0.1 %
   (of each 2x2 quad's brightest colour) is placed at 90 % of the white.
   Between the viewfinder's exposure (nothing to protect) and 3 stops
   under it (still clipped 3 stops under: 3 stops). Google chooses this
   from about 4 500 example scenes; we have none.
3. **Five short frames** at that exposure, each at most 100 ms (HDR+'s
   limit for hand-held frames), at the lowest ISO that allows.
4. **One long frame** at the viewfinder's exposure, at the short frames'
   ISO, at most the single-exposure ceiling (1/2 s on the JP2), the ISO
   raised beyond. When the short frames are within a quarter of a stop of
   the viewfinder, a long frame would add nothing: six short frames.
5. **The reference**: the sharpest of the first three short frames (HDR+'s
   rule; the sharpness is the mean gradient of the grey image).
6. **Alignment**, as HDR+: each frame turned into a grey image where every
   2x2 Bayer quad is averaged (half the size), a four-level pyramid (scales
   2, 4, 4), tiles searched from the coarsest level down, each tile trying
   the shift of the coarse tile under it and of its two nearest neighbours
   (at a moving edge one of them is right). The shifts are whole quads
   (two pixels): the mosaic's colours stay where they are, nothing is
   resampled. The long frame's clipped highlights are clipped in both grey
   images before its search, so that they do not pull it.
7. **The merge**, pixel by pixel, in the mosaic. For each pixel and each
   frame: the mean of the pixel's colour over its 3x3 same-colour
   neighbours, in the reference and in the frame (shifted), compared with
   the difference their noise alone would make (from the noise model,
   below). Within 4 standard deviations the frame is taken, fully when it
   agrees, less as it strays: weight (1 - d^2 / (4 s)^2)^2; beyond 4 (one
   chance in 15 000 from the noise alone) it is a real difference (a
   movement, a blur, a badly aligned tile) and the frame is left out
   there. Each frame taken counts by the inverse of its noise: the long
   frame, brought to the short frames' scale, has r to r^2 times less
   noise variance (r its exposure over theirs: 8 for 3 stops), so it
   carries the shadows. Where the long frame reaches 90 % of its
   white it is left out: the highlights come from the short frames alone.
8. **The DNG**: the merged mosaic at the short frames' scale, in 16 bits
   (the levels and pixels multiplied by the largest whole factor that fits,
   as a Σ stack), the metadata of the first short frame (colour matrices,
   white balance, lens shading), `ExposureTime` and ISO of the short
   frames, `BaselineExposure` = the stops between the short frames and the
   viewfinder's exposure, `ImageDescription` = the frames taken. No
   `NoiseProfile`: the merge's noise changes from pixel to pixel (the long
   frame's shadows, the short frames' highlights, a frame left out where
   something moved), which the tag's one model cannot describe. The
   gallery's preview is brightened by `BaselineExposure` and its highlights
   folded in by the preview's tone curve.

The viewfinder runs again as soon as the frames are taken (the event
`hdr_captured`); the merge follows.

### Why a hard limit at 4 sigmas, and not HDR+'s Wiener weight

HDR+ 2016 weights a frame by c s^2 / (d^2 + c s^2) (c = 8), which never
reaches 0. With frames of equal noise that is fine. With the long frame,
which counts tens of times more than a short one, a moved or blurred
detail 10 sigmas away still got a weight of a few percent, times tens:
it came into the photo (seen in the host test). A hard limit leaves such a
detail out entirely; within it, a difference is undetectable anyway.

### The noise model

Each frame's own `SENSOR_NOISE_PROFILE` from Camera2: variance = S x + O,
x the signal in [0, 1] of the frame's range. Camera2 gives one (S, O) per
colour; the order of the colours is not the same on every HAL and they
differ little, so they are averaged. A camera that gives none: the model
is measured on the difference between the reference and the first other
short frame, aligned (the median absolute difference in 16 bands of
signal, a line fitted through them), then scaled to each frame's ISO (S
with the gain, O with its square).

## What the host test shows

`android/tests/hdrmerge_test.c`: a synthetic scene (dark textured shadows,
a bright window, a lamp at 90 % of the short frames' white), five short
frames and one 3 stops longer, each shifted by a known amount, with
sensor-like noise, and an object that appears in one frame only.

| | one short frame | the merge |
|---|---|---|
| shadows, error (rms, % of white) | 0.28 | 0.064 (4.3 times less) |
| highlights, error (rms) | 1.1 | 0.51 (2.2 times less: sqrt(5)) |
| highlights, bias | -- | 0.000 |
| the moving object | -- | no ghost |

Every frame is found where it was shifted, to the pixel; without the
camera's model, the noise measured is within 7 % of the true one. Run
with the address, undefined-behaviour and thread checkers
(`scripts/check-host.sh`).

Not measured yet: the time and memory on the phone. Memory: six frames of
the RAW's size (25 MB each on the JP2's 12.5 MP, 40 MB on the XA2's
20 MP) and the output (one more), the grey images on top during the
alignment.

## Limits

- **The frames are taken after the press**, one after the other, each with
  the camera driver's delay between frames (Google takes the short ones
  from the viewfinder, before the press). Something that moves between
  them is left out of the merge where it differs, not merged: hold still
  until `hdr_captured`.
- **A blurred long frame**: in the deepest shadows the noise is large and
  a slight blur of the long frame passes the test there (it is within the
  noise). Hand-held at long exposures, the shadows can be a little softer
  than the highlights.
- **A periodic pattern** (a grid, a fence) can be aligned on the wrong
  period, as with any block matching; the merge then leaves the frame out
  where it differs.
- **One DNG, no JPG**: the tone mapping is the developer's (darktable's
  filmic or sigmoid, for example).
- **BaselineExposure**: a developer that reads it opens the photo at the
  viewfinder's brightness. One that ignores it shows it darker by that many
  stops: the photo's description gives the value, to add with the exposure
  slider.

## References

- S. W. Hasinoff, D. Sharlet, R. Geiss, A. Adams, J. T. Barron, F. Kainz,
  J. Chen, M. Levoy, "Burst photography for high dynamic range and
  low-light imaging on mobile cameras", ACM TOG 35(6), SIGGRAPH Asia 2016.
- M. Ernst, B. Wronski, "HDR+ with Bracketing on Pixel Phones", Google
  Research blog, 23 April 2021.
- B. Wronski et al., "Handheld Multi-Frame Super-Resolution", ACM TOG
  38(4), SIGGRAPH 2019 (the per-pixel robustness Google's 2021 merge is
  said to resemble).
