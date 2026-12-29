# (AI generated)
# Lens shading (vignetting): measured, modelled, written into the DNG

## What was measured (Jolla Phone 2, October 2026)

Flat fields through a diffuser, RAW (RAWfish-ir 0.47.32), manual focus at known
lens positions, a 12 x 16 grid (edge-anchored), the gain that makes each
point equal to a 6 % patch at the centre. Repeatability between frames of a
position: better than 0.5 %.

**Daylight** (23 Oct, ISO 100, 1/100 s, 3 DNG per position) -- the HAL's lens
value is LENS_FOCUS_DISTANCE, the lens POSITION (its scale: infinity = 2.27):

| HAL lens value (focus) | gain needed, corners (green) | colour in the corners R/G, B/G | the HAL's map, corners | what the HAL's map leaves |
|---|---|---|---|---|
| 2.27 (infinity) | 4.31 | 1.13, 0.98 | 2.71 | 0.63 |
| 2.37 (5 m) | 4.28 | 1.14, 0.98 | 2.71 | 0.63 |
| 2.85 (2 m) | 4.24 | 1.14, 0.98 | 2.71 | 0.64 |
| 4.56 (0.5 m) | 4.10 | 1.14, 0.98 | 2.71 | 0.66 |
| 7.80 (0.25 m) | 3.85 | 1.14, 0.98 | 2.71 | 0.70 |
| 15.18 (0.10 m) | 3.37 | 1.15, 0.97 | 2.71 | 0.81 |

**Tungsten** (22 Oct, ISO 200, 1/25 s, 4 DNG per position): the same
luminance shape within 5 % (4.42 at infinity, 3.49 at 0.10 m), but red in
the corners 23-25 % above green; the HAL's map 2.44, constant, its red 1.10.

Conclusions:
- the LUMINANCE falloff depends on the lens position (22 % less gain at the
  closest focus than at infinity; almost none from infinity to 5 m), hardly
  on the light;
- the COLOUR shading depends on the light (red +13 % in daylight, +23 %
  under tungsten), hardly on the focus;
- the HAL's map follows the light, never the lens position, and corrects
  only part of the falloff (corners left at 55-81 % of the centre) and,
  under tungsten, part of the red.

### The light: six flat fields (29 Dec 2026)

An opal plate on the lens, two photos per light, the phone turned by 180 degrees in
between (both give the same within 0.2 %). The red the edges need over the centre's
(R/G, mean from half the diagonal to the corners), and what each file leaves
(+ : edges too red, so a greenish centre; - : a reddish one):

| light | temperature the engine sees | red needed | left by daylight + filament (until patch 0797) | left by daylight + LED (since) |
|---|---|---|---|---|
| sun | 4622 K | 18 % | -2 % | -4 % |
| shade | 4992 K | 16 % | -1 % | -2 % |
| daylight behind a window | 5148 K | 11 % | +3 % | +3 % |
| warm LED | 3582 K | 10 % | +11 % | 0 |
| cool LED | 4476 K | 9 % | +7 % | +3 % |
| filament bulb | 3797 K | 23 % | -2 % | -10 % |

So the red does not follow the colour temperature: it is strong under the sun and a
filament, weak under an LED or behind a window. (Probably the infrared, which the
first two have; not verified.) A warm LED and a filament bulb read the same
temperature within the spread of the estimate, and nothing measured here tells them
apart for certain: the shipped file had the filament bulb's colour, twice too strong
under an LED, and gave HDR photos a green centre there. It now has the LED's, the
lamp most rooms have. **Under a filament or halogen bulb the centre stays about
10 % too red**; a calibration of your own under that bulb corrects it, at the LEDs'
expense.

**The sun** (patch 0801). It reads as a cool LED does and needs twice its red, but it
is brighter: EV100 11.5 to 13, against 10 for that lamp held against the plate and 6
to 9 for the other lights above. A scene both bright (nothing at EV 10.5, in full from
12) and of the sun's temperature (4300 to 4800 K, nothing under 4000 or from 5000 on)
is taken for sunlit (`android/sunlight.h`), and the map's `"sun"` entry blended in, in
proportion. What it leaves on the two plates it was measured on: under 0.5 %; on two
others of the same day, 2 % at most (4 and 3 % before). Six sunlit scenes of 27 Dec read 4590 to 4800 K at EV 11.2 to
13.1; no RAW of one was there to check the result on. The brightness is the
viewfinder's while its exposure is automatic; with one set by hand it is unknown and
the sun's entry is not used.

**Our ordinary JPG** starts from the camera's own correction, which leaves another
rest: on the same twelve photos (`jpgColourFix=0`), a centre 10 to 13 % too red in
daylight and 17 % under the filament bulb, but none under the two LEDs, whose edges
are 5 to 9 % too red instead. The fix (`jpg_colour_fix`, below) removed the same red
everywhere, hence a green centre under an LED. Since patch 0799 it goes by the
light (`light=3600,5000`). Its edges over its centre (R/G, the most over the picture),
computed with `colourfix.c` on the same photos (the sun with `sun=100`, patch 0801):

| light | not corrected | until patch 0799 | since |
|---|---|---|---|
| sun | -14 % | -6 % | -5 % on one photo, +4 % on the other (-8 % without `sun=`) |
| shade | -11 % | +2 % | +2 % |
| daylight behind a window | -12 % | 2 % | 2 % |
| warm LED | +6 % | +16 % | +5 % |
| cool LED | -6 % | +10 % | +7 % |
| filament bulb | -16 % | -21 % | -22 % |

(A daylight series taken with RAWfish on 30 Sept gave other values -- 3.50
in the corners, red BELOW green -- for a reason not established: its lens
position is unknown (the AF had failed on the diffuser) and RAWfish shot in
the HDR scene mode. Not used.)

## The model and the file

`device-profiles/lens-shading/shading_<maker>-<model>_cam<ID>_<W>x<H>.json`,
named after the phone (ro.product.manufacturer / ro.product.model) so that
users of the same model can exchange it; the engine also ships one per known
phone (`/usr/share/rawfish-ir/lens-shading/`, the JP2's built from the
daylight series above and an LED one); the user's file wins. Contents (see `android/shading.h`):

- `luminance`: a green gain grid per lens position, keyed by the HAL's own
  lens value (`hal_diopters`) -- not a real distance, so no focus
  calibration is needed and it is the same for every phone of the model;
- `colour`: per light, keyed by its colour temperature as the engine
  estimates it from the HAL's neutral, the user's own warmth and tint left out
  (patch 0797), the factors for R, G and B relative
  to the daylight luminance at infinity. An entry with `"sun": 1` (at most one) is
  not matched by temperature alone but used in sunlit scenes ("The light", above);
  the shipped JP2 file has one, the assistant writes none.

For each DNG the engine reads the photo's lens value and the HAL's neutral
(its colour temperature), interpolates the luminance linearly in lens value
and the colour in mireds, multiplies them, clamps to [1, max gain], applies
the pivot and strength, and writes the result as the DNG's GainMap instead
of the HAL's. Without a file: the HAL's map, as before. The override's
`shading` key: `measured` (default), `hal`, `none`. Nothing is baked into the
pixels: the developer applies the map.

## The user's dosing (rawfish-ir.conf)

From Ric9k's RAWfish calibration script: `shadingPivot` (0..100, default 50;
0 only brightens the edges, 100 only darkens towards the darkest corner --
darktable clips values pushed above white, so a pivot keeps bright edges
from clipping; raise the exposure in darktable), `shadingStrength` (0..100,
100), `shadingMaxGain` (1..8, 5).

## Building a calibration (android/shading_build.h)

`shading_build.h` turns flat-field DNGs into the file above, the way the
on-phone assistant does (and a PC can): `shading_read_dng()` samples a
DNG's four CFA planes on the R x C grid (edge-anchored, a window half a
cell, a 6 % centre reference), turning levels into gains and flagging
clipping and an uneven (left/right) field; `shading_build_assemble()`
averages the captures of each lens position (luminance, green) and each
light (colour, plane / green), laying them out as a `shading_cal_t`;
`shading_write_file()` serialises it. Tested
(`android/tests/shading_build_test.c`, run by check-host.sh) by writing
synthetic flats with the real `dng_write()`, reading them back, assembling
and round-tripping through `shading.h` -- which also checks the DNG
writer's pixels and GainMap.

## The capture command (0.47.38-0.47.45)

`shading calibrate full lens=D1,D2,...` measures the luminance at the
given HAL lens values and the colour under this light; `shading calibrate light`
adds a light to the existing file (colour only, one position). The light is
filed under the temperature the camera sees, the mean of the captures (patch
0797; until then the assistant's nominal one, "daylight 5500 K", at which no
photo was looked up); `cct=K` imposes another. The command
settles the exposure first (centre near 500 DN, not clipped, starting at
ISO 400 / 1/33 s and scaling time then ISO) and uses that one pair for every
frame; refuses a clipped or too-dark frame, one whose inner corners fall
below 8 % of the centre, a frame whose centre strays more than 5 % from the
first frame of its lens position, or a position whose first frame strays
more than 15 % from the previous position's (shading_level_check: the
frames of a position agree within 0.5 %, the falloff moves the centre 3-7 %
per step); emits `cal_exposure`, `cal_progress done= total=` and `cal_done ok=
path=|why=`. A full calibration moves any existing file into previous/ with
a timestamp first; adding a light edits in place. Validated on the JP2
(24 Oct 2026): a full on-phone run matches the hand-built 23 Oct reference
within 1-2 % in luminance and colour.

Bugs found on the way, all covered by tests now: the CLI's focus mode
number for 'rawD' (8, not 9: the lens never moved); the event channel not
attached in run mode (no progress in a terminal); BlackLevel read as an
inline value when the engine stores four SHORTs at an offset (a black of
570: every corner "too dark"); the colour factors carrying the light's
white balance (normalised to the centre now).

## The assistant (ui 156)

Which camera (0.3.8): the map corrects DNG files only, so only a camera
that gives RAW can be calibrated; on the JP2 that is camera 0 alone. The
caps list which cameras give RAW (`raw_cams`, from every camera's
characteristics). With one, the assistant switches to it by itself and names
it ("Camera 0: the only camera of this phone that gives RAW"); with several,
step 1 offers a choice; with none, it says so and measures nothing. Each map
is named after its camera and RAW size and serves that camera only.

Settings > RAWfish-ir > "Calibrate the lens shading" sets a request; at its
next start the camera page pushes `ShadingAssistant.qml` over itself (the
engine keeps running and the page drives it). Step 1 prepares (what is
needed; full calibration or add a light; the light itself is not asked for,
the camera sees its temperature) and insists that nothing but the lens must
move during the whole measurement. Step 2 runs the command: six lens
positions spread over the HAL's range (0 = infinity to the closest the
caps report), three captures each, a progress bar and the settled
exposure. Step 3 shows the written path or the reason, and returns to the
camera, restarting the engine so the new file is loaded.

## The map's points (patch 0725)

The camera's map is coarse (16 x 12 points on the JP2) and raw developers
join its points by straight lines; so did our HDR development. On a smooth,
dim wall the bends at the points showed as a grid. The map written in the
DNG, and the one we develop with, now have four times more points each way,
on smooth curves through the camera's own (`android/mapsmooth.h`; about 44 KB
in the DNG). The DNGs taken before keep their grid.

## Our JPG's colour shading and vignetting (scripts/jpg-shading-measure.py)

The camera corrects its own lens shading in what it streams (the HAL's
map); what it leaves, if anything, shows in our JPG as a colour drift
across a uniform surface -- a magenta halo in the middle, say. The script
measures it, on a PC, from photos taken with RAWfish-ir (its JPG, every
filter off, the lens correction off, `jpgColourFix=0`) of a surface the same colour
everywhere and evenly lit (a well-lit white sheet filling the frame, or
tracing paper over the lens facing the light), one illuminant per photo:

    scripts/jpg-shading-measure.py --json jp2-26mm.json --png jp2-26mm.png daylight.jpg tungsten.jpg

For each photo: the picture in a grid of cells (16 x 12 by default), each
cell's mean colour made linear, as R/G and B/G (the colour alone: the
brightness falling towards the edges does not count) over their medians;
a radial profile in ten rings from the centre to the corners, with the
light in each (% of the centre ring's: the vignetting); the drift
as CIELAB a* (green-magenta, > 0 magenta) and b* (blue-yellow) against
the median colour at the same lightness (about 1 is visible side by side,
2-3 at a glance); cells near clipping or too dark left out and counted.
--json writes the maps and the profile with the photo's make, model and
size; --png a picture of the drift, ten times exaggerated over a grey.

The ring profile's R/G and light columns are what a device profile's
`jpg_colour_fix` takes (`red=`, `vig=`; `docs/DEVICE-PROFILES.md`); with
several photos the script prints their average, ready to paste. Our JPGs
are then corrected by it (`jpgColourFix` in `rawfish-ir.conf`, on by
default), separately from the DNG's shading above. For `vig=`, use only
photos where the light reaches the lens evenly (a diffuser or an opal
plate held on it): a wall's own lighting adds to the fall.

On the JP2's 26 mm (29 Nov 2026; a grey diffuser in daylight and in
lamplight, a white wall, an opal plexiglass, all without the fix): the
centre +11 to +19 % red (it changes from one photo to the next), gone by
half the radius, the edges -2 to -3 %; the light falls to 57 % of the
centre's in the corners. The blue's drift changed with the light (bluer
corners in daylight), so it is not corrected. In dark scenes the cast is
about three times stronger, the camera's tone curve being steep there (a dim
wall, 26 Dec 2026: the centre 74 % redder than the edges). The profile
removes 80 % of it in the light tones and 3.5 times that in the dark ones
(`strength=80 dark=350`), and evens out half the fall of the light, halfway in EV (the
centre -0.2 EV, the corners +0.2 EV, as the DNG map's pivot).

A slow colour gradient such as this correction's shows up in rings if it
is rounded to whole levels or stored coarsely: the correction is dithered
(`sailfish/colourfix.c`), and our JPEG keeps the colour's slowest
variations at the finest step (`sailfish/yuvjpeg.c`; at quality 95 their
steps were 2 to 5).
