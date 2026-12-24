# Filters

A filter gives our JPG a look -- a film, a Super 8, a bleach bypass -- just
before it is compressed. Built in steps on a branch (patches 0571-0601),
in main since patch 0603; this page says what exists.

| What | Patch |
|---|---|
| the colour table (LUT) on our JPG | 0571 |
| the filters' panel (a swipe from the right, icons and a strength slider) and its swipe handle | 0578 |
| the LUT in the viewfinder (the interface's GPU) | 0579 |
| effects: bleach bypass, vignette | 0581 |
| effects: film grain, soft focus | 0583 |
| a Super 8 film | 0584 |
| light leaks (procedural) | 0586 |
| toning (sepia among its toners since 0611), split toning | 0589 |
| the film grain as a film's, its size chosen | 0611 |
| example tables shipped | 0601 |
| the adjustments: haze removal, contrast, vibrance, saturation | 0671 |
| a Rolapoid: an old instant photo, square, in its card | 0695 |

What a filter touches: **our JPG only** (type jpg, the frames from the
camera's YUV stream). Not the camera's own JPEG (brackets, the camera's
JPG), never a DNG.

## The colour table (LUT)

A LUT (3D lookup table) maps every colour to another. It holds any global
colour edit -- curves, levels, saturation, colour balance, a channel mix, a
toning -- whatever program made it, and nothing else: an edit that depends
on the neighbouring pixels (blur, sharpening, grain, vignette, a brush or a
mask) cannot be in a LUT; some of those are the filter's own effects
(below).

### Where the files go

```
~/.config/com.rawfish/rawfish-ir/luts/
```

(made by the app at its first start with this version). Two formats:

- **`.cube`** (Adobe / IRIDAS, text): what most programs export
  (Affinity Photo: File > Export LUT; DaVinci Resolve; Photoshop: File >
  Export > Color Lookup Tables; Lightroom with a plugin). 3D tables of 2 to
  65 points a side; `DOMAIN_MIN` / `DOMAIN_MAX` and Resolve's
  `LUT_3D_INPUT_RANGE` are read. A 1D LUT (`LUT_1D_SIZE`) is refused.
- **Hald CLUT `.png`**: an image of every colour, edited in the program,
  exported. Levels 2 to 16 (level 8: 512 x 512 pixels, 64 colours a side);
  above level 8 the table is reduced to 64 a side. darktable's script
  exportLUT writes one per style.

### The examples shipped (patch 0601)

Three Hald CLUTs come with the app and are copied into `luts/` at its
first start after the update (each once: one you delete does not come
back; `luts/.examples` lists those already offered): `desaturate.png`
(black and white), `oversaturate.png` (colours stronger) and
`hald-identity-8-lut_neutral.png` (changes nothing: the neutral table to
start your own from, below). Shipped in
`/usr/share/rawfish-ir/examples/luts/` (source: `app/examples/luts/`).

### Making one in GIMP (or any editor without a LUT export)

1. Take a neutral Hald CLUT (`hald-identity-8-lut_neutral.png`, in
   `luts/` already; or ImageMagick's `convert hald:8 hald-identity-8.png`:
   512 x 512).
2. Open a photo of yours and paste the Hald beside it **in the same layer**
   (enlarge the canvas): every edit then acts on both alike, and the photo
   shows what it does.
3. Use only colour tools (Colors menu: curves, levels, hue-saturation,
   colour balance, channel mixer...). No blur, sharpening, noise or
   vignette: they mix neighbouring pixels and spoil the table.
4. Crop to the Hald exactly (Image > Canvas Size with its offset; never
   scale), export as **PNG, 8 bits, RGB**, the built-in sRGB profile kept.

On a PC, to try it: `convert photo.jpg my-look.png -hald-clut out.jpg`
(ImageMagick 7: `magick`).

### Choosing it: the filters' panel

A swipe from right to left **that starts inside the image** (one from the
screen's very edge is the system's) pulls the panel in from the right; it
follows the finger and opens past a fifth. Until it has been opened once,
an arrow at the right of the image shows the way, with "swipe" and
"filters" in turn (`filtersDiscovered` in `rawfish-ir.conf`; 0 brings it
back).

It has two positions (patch 0580):
- **open**: at its left the strength slider, then the effects as small
  squares -- the adjustments **Haze removal**, **Contrast**, **Vibrance**,
  **Saturation**, then **Colour**, **Toning**, **Split**, **Bleach**,
  **Vignette**, **Grain**, **Soft**, **Super 8**, **Rolapoid**, **Leaks**, a dot on those
  that are on -- and the chosen effect's choices: for Colour, "none" and the
  files of the folder, read again each time it opens; for Toning, the
  toners; for Split, the pairs of hues; for the others, what they do. While it is open the image under it takes no touch (no focus point
  set by mistake) and the gallery's swipe is off;
- **the slider alone**: a thin vertical slider at the image's right edge,
  on a transparent background, the chosen effect's strength (its value
  above, the effect's name below). The image is in view and the camera
  works as usual.

A swipe to the right **anywhere on the panel** -- a square, a name, the
slider, the empty parts -- pushes it back, following the finger: from open
to the slider alone, from the slider to closed; with the slider alone, a
swipe to the right on the image hides it too (the gallery's swipe waits
until it is closed). A swipe to the left (on the
slider, or on the image) brings it out again. A tap outside the open panel
leaves the slider alone.

**On and off** (patches 0585, 0623): a tap on a square that is not the
chosen one makes it the chosen one (its slider shown) and turns its effect
on at its level if it was off, never off -- so an effect that is on can be
reached again to change its level; a tap on the chosen square turns its
effect off, or on again. Moving the slider turns the chosen effect on;
choosing a table turns Colour on, "none" off. The dot marks the effects that are on.
Each start of the app begins with **every effect off**, their levels kept
(the table chosen, the strengths: `rawfish-ir.conf`); the on/off state is
not kept. The slider: up and down set the strength, 0 to
100 % by 5 (a tap sets it where it touches); for Contrast, Vibrance and
Saturation, −100 to +100, a notch marking 0 in the middle; the viewfinder follows as it
moves, the photo's is sent when the finger lifts. A line says when the type
in force is not our JPG (raw, a bracket): the filter then does
nothing. Kept in `rawfish-ir.conf`, `[filters]`: `filterLut` (the file's
name; "" none) and `filterLutStrength` (0..100, default 100). Nothing
floats: only the list of tables scrolls, up and down, stopped at its ends.

The menu's provisional Filter column (patch 0571) is gone.

The app checks the file and writes it again as a `.cube` in its cache
(`~/.cache/com.rawfish/rawfish-ir/lut-current.cube`; a Hald converted), which
it gives the CLI. A file that is gone or unreadable: no filter, the reason
said in the viewfinder and in the log.

**The effects shown** (patch 0613): `[filters]` `filterShown` lists the
squares the panel shows, by key, comma-separated, in any order (the panel
keeps its own): `haze`, `contrast`, `vibrance`, `saturation`, `lut` (Colour), `tone`, `split`, `bleach`, `vignette`,
`grain`, `soft`, `super8`, `rolapoid`, `leaks`; all by default. One left out is not
shown and stays off (whatever its level), so that effects one does not
use are out of the way. Read at the app's start.

**The dot** (patch 0601): while some effect of the filter is applied (a
table chosen, or an effect on with a level, the Super 8 film and the
Rolapoid even at 0 %),
a small dot in the highlight colour sits at the image's top-right corner,
so that a filter left on is not forgotten. Only when the filters apply
(our JPG); it takes no touch.

### In the photo

- Applied **last**, after the merge, the noise filters, the lens fix and the
  sharpening, on the frame as it is compressed: the look is the photo's
  final colour.
- Each pixel goes to RGB (JFIF, full range: what our JPG is), takes the
  table's change at its colour (trilinear interpolation), at the strength,
  and comes back; the colour planes (4:2:0) average their four pixels. An
  identity table changes nothing, even on colours outside the RGB cube.
- About 0.2 s for 12.6 Mpx on two PC cores (measured; on the phone, with
  more but slower cores, not measured).
- The photo's description (ImageDescription, UserComment, XMP) ends with
  `; filter "NAME" at 100 %`, the Exif Software tag with `, filter`. With the
  detailed log, the file name carries `_lut-NAME` (letters, digits and
  dashes) after the other settings.

## Haze removal, contrast, vibrance, saturation (patch 0671)

Four adjustments of the picture itself, chosen in the panel like the
effects (on and off by a tap, their levels kept in `rawfish-ir.conf`
`[filters]`: `filterHaze`, `filterContrast`, `filterVibrance`,
`filterSaturation`), but **not laid over the finished picture**: they are
applied as early as our JPG allows, on the merged and denoised frame, right
after the colour shading fix and before the lens fix, the sharpening, the
colour table and the effects (`android/adjust.h`, `sailfish/adjust.c`).
Earlier would do harm: haze removal and contrast amplify the noise that is
still there, saturation the colour cast not yet corrected.

- **Haze removal** (0 to 100 %): removes the veil of mist, distance or a window. The
  method is He, Sun and Tang's "dark channel" (CVPR 2009): in a clear
  picture nearly every small area holds something dark in some colour; where
  nothing is dark, the lightness that remains is haze, and it is taken away,
  following the edges of the picture (guided filter). A clear picture hardly
  changes. A strong setting darkens the picture a little and makes the noise
  of a far, dim background show more.
- **Contrast** (−100 to +100): an S curve on the brightness only; black,
  middle grey and white stay where they are, the colours keep their strength.
- **Vibrance** (−100 to +100): makes the pale colours stronger (or weaker),
  the strong ones much less, and skin half as much.
- **Saturation** (−100 to +100): all the colours alike; −100 is black and
  white, +100 doubles them.

Vibrance and saturation stop where a colour would leave the picture's range,
so that a bright flower keeps its hue and its detail.

**The viewfinder** draws contrast, vibrance and saturation as the photo has
them (checked on a PC: about 1 level of 255 apart). Its **haze removal is
approximate**: the photo works out the veil over the whole picture, the
viewfinder only around each point. It shows the right direction and about
the right strength; the photo is cleaner, without the slight halos.

In the photo's description: `; haze removal 40 %; contrast +20; vibrance +30`.
The reply of the `yuv` command carries `"adjust":{...}`, with `haze_t`, the
share of the light the haze let through (1: no haze).

## Bleach bypass and vignette (patch 0581)

Two effects with a strength each, 0 (off) to 100 %, chosen in the panel
like the table's (`rawfish-ir.conf` `[filters]`: `filterBleach`,
`filterVignette`). Applied after the table, in the same pass
(`sailfish/looks.c`): each pixel converted once.

- **Bleach bypass**: the film process that skips the bleach, the silver
  left with the colour. Each colour is blended with its own luminance --
  multiplied below a mid grey, screened above, a soft switch between 0.45
  and 0.55 (NVIDIA's shader library formula) -- which mutes the colours and
  hardens the contrast. A grey of 0.3 becomes 0.18, one of 0.8 becomes 0.92,
  at 100 %.
- **Vignette**: the picture darker towards its edges. d, the distance from
  the centre in the picture's proportions (0 at the centre, 1 in the
  corners), nothing up to 0.4, then smoothly down to 1 - 0.8 x the strength
  in the corners (0.2 of the brightness at 100 %).

In the photo's description: `; bleach bypass 40 %; vignette 30 %`; with the
detailed log, in its name: `_bb40_vig30`. The viewfinder draws the same,
the same formulas on the GPU (checked against `looks.c` on a PC: within
1.9/255, with and without a table). The vignette follows the frame, not the
loupe: in the loupe it shows what the photo has at that place.

## Film grain and soft focus (patches 0583, 0611)

`[filters]` `filterGrain`, `filterSoft`, 0 (off) to 100 %.

- **Film grain** (patch 0611; `sailfish/grain.c`): grains as a film has
  them, its size chosen among four steps named as films' speeds
  (`filterGrainSize`: **100** fine, **400** the default, **1600** coarse,
  **3200** a pushed film's). What a real grain is and what is kept of it:
  - *Grains sown at random, of varied sizes, overlapping*: the Boolean
    model of Newson, Delon and Galerne (2017, "A Stochastic Film Grain
    Model for Resolution-Independent Rendering"): small discs dropped at
    random (Poisson), their radii log-normal (they clump into visible
    grains), the film covered where any disc falls, softened by the
    emulsion's light scatter (a Gaussian of a texel). No grid, no single
    frequency: not a "digital" noise. Drawn once into a tile of 1024 x 1024 texels that wraps around,
    half covered, made zero on average and of standard deviation 1.
  - *The size follows the film's speed*: a step is a mean grain radius in
    picture heights (0.0003, 0.0006, 0.0011, 0.0018: on a 35 mm frame 24 mm
    high, clumps of some 7 to 45 um), so the grain is the same on the
    viewfinder's frame and on a 12 or 50 Mpx photo. Where a pixel spans
    several grains it shows their average (a mip-map of the tile, levels
    blended): fine grain is faint on a small picture, as it is on film.
  - *More silver, more grain*: almost none in the blacks, the most in the
    mid to light tones (from l 0.02 up to l 0.55, smoothstep), 0.3 of it
    left in the whites (grainy skies).
  - *Colour film*: each layer has its own dye clouds, so a little coloured
    grain (two more readings of the tile, on opposed hues), in proportion
    to the colour's saturation: none on a black and white or toned
    picture.
  - *Nothing finer than the grain*: a film records nothing much finer
    than its grain clumps, so the picture under the grain is blurred by
    about the grain's size, **whatever the strength** (patch 0621): two
    box blurs of 0.6 x the radius, in pixels (half that on the colour
    planes) -- about 2/3 of a detail a grain wide kept, a tenth of one half
    that. At a low strength the picture is as soft, with little grain on
    it.
  - *No repetition*: four readings of the tile, each turned (0, 60, 135,
    210 degrees) and shifted by the seed: no two repeat together.
  The amount: 0.045 x the strength x the weight, at a pixel that shows
  single texels (less where it averages several); the slider's 100 % is
  a strength of 0.5 (`GRAIN_FILTER_MAX`, patch 0619). Applied after the
  light leaks, before the Super 8 film. In the viewfinder it keeps the pattern
  drawn when it was turned on (a new one at each turning on; patch 0599);
  each photo has its own seed. The GPU draws the same tile (8 bits, its
  mip-maps made by the GPU), the same readings and formulas (checked on a
  PC on a 1000 x 750 picture: the same amount and look).
- **Soft focus**: first, before the colour effects, as a lens would: the
  frame blurred by two box blurs of radius width / 250 (16 px on a 4096 px
  photo; half that on the colour planes), mixed in at 0.75 x the strength.
  The viewfinder takes the mean of nine samples (the centre and eight
  around it at 0.7 x width / 250) instead: near enough to judge it. With
  a grain on too, the soft focus comes first and the blur under the grain
  over it, in the photo and in the viewfinder (patch 0621).

In the description: `; grain 400 30 %; soft focus 40 %`; in the name
(detailed log): `_gr400-30_soft40`.

## Super 8 (patch 0584)

`[filters]` `filterSuper8`, 0 to 100 %: one slider for the whole film.
Turned on (its square), the film shows its gate's frame **even at 0 %**,
the rest coming in as the slider goes up (patch 0590; the CLI's
`super8on=1`). Turning it on also sets, in the app, the rest of a Super 8
frame's look (patch 0621): the film grain at "3200" 60 %, the light leaks
at 100 %, the soft focus at 50 % and the vignette at 80 % -- each can be
changed or turned off after. Turned off, the film turns those four off
too, whatever their state before it (patch 0647); their levels are kept
for the next time. The CLI's `fx` turns nothing on by itself.

What a Super 8 film looks like as it runs, made by a simulation, never a
loop (`sailfish/super8.c`); in the viewfinder held still on one moment,
a new one at each turning on, unless animated (the default on the
Jolla Phone 2; "Frozen or animated" below):

- its colour: a fifth less saturated, the blacks lifted (0.06), warm (red
  up, blue down);
- a flicker of the brightness (a slow wander and a quick tremble, within
  ±12 %);
- no grain of its own (patch 0621): the Grain effect, set to "3200" at
  60 % when the film is turned on, gives it;
- scratches, nine in ten dark, one in ten light (patch 0588) -- the dark
  ones brown, the light ones beige, each scratch its own shade (patch
  0590). A scratch runs along the film, so it is **never partial**: it
  covers the whole height as seen, except while its start or its end
  passes -- the film running upwards as seen, its start comes in from the
  bottom and climbs to the top, the whole height shows for a few frames,
  drifting, then its end climbs out at the top, both at about a tenth of
  the height a frame; never fading (patches 0591, 0593; in about half the
  frames); always vertical as the picture is seen: with the phone turned
  a quarter they run along the frame's width, and "up" follows the turn
  (patches 0587, 0591, 0592). "Up" is the photo's: its Exif orientation,
  from the camera's mounting and the phone's physical rotation (gravity),
  in quarter turns -- in the viewfinder too, so the scratches and the hair
  turn with the phone even with the screen locked in portrait (patch
  0592; the item's `photoRotation`, computed by the QML as the engine's
  photo_orientation_deg);
- now and then specks of dust, for one frame;
- now and then a hair caught in the gate, for one to three seconds: its
  root always at an edge of the picture (any of the four, away from the
  corners), reaching towards the picture's centre (within ±20°), an eighth
  to a quarter of the height long (patch 0593: half patch 0590's); it quivers -- its angle swings
  fast and unevenly (±0.1 rad), its root shakes -- bent and a little wavy
  (two small waves of unrelated lengths, each changing at its own pace;
  the bend and the waves a third of the way back from patch 0590's
  towards patch 0588's, in patch 0593); in its last 12 frames it is carried off **upwards as seen**,
  faster and faster, out of the picture, as the scratches leave (patches
  0587, 0588, 0590, 0591);
- the gate's black frame with rounded corners, its edge soft and uneven
  (two scales of noise, about ±0.003 of the height; patch 0590), the
  unevenness slowly crawling (where the noise is read drifts at random)
  and the whole frame wandering smoothly (patches 0587, 0588, 0590);
- in the viewfinder, the picture weaving slightly up and down as seen.

The burns of patch 0584 (a white-hot patch growing from an edge) were taken
out in patch 0588.

A small simulation makes the frames one after the other, each from the one
before (a scratch lasts, a hair trembles) and from chance. The viewfinder
runs it to a moment when the film is turned on and holds it there, or,
animated, steps it at each camera frame (patch 0599). **The photo shows the frame the viewfinder
showed when the shutter was pressed** (patch 0588): before each press the
app sends the engine the seed its simulation started from and the frames
it stepped since (`fx moment s8=SEED:STEPS`), and the engine runs the same
simulation as far (`super8_replay`; a thousandth of a second for an hour
of viewfinder). The scratches, dust, hair, flicker and gate are the same;
the grain, random at every frame, is not, nor the weave (viewfinder only).
Without the app (a typed `yuv`), a photo takes a moment chosen by chance:
the simulation run from a random seed for one to thirty seconds of film. Applied last, after the other effects. In the
description: `; Super 8 60 %`; in the name (detailed log): `_s8-60`.

The GPU draws the same frame with the same formulas (checked on a PC: the
same scratches, dust, hair and frame; the grain and the gate's unevenness
from another noise, the same kind).

## Rolapoid (patch 0695)

`[filters]` `filterRolapoid`, 0 to 100 % (100 by default). The photo as an
old instant one found in a drawer: square, in its pale card, wider at the
bottom. At 0 % (the filter on), the plain square in its card; the rest
comes in with the slider.

**The camera.** Turned on from a back camera, it goes to the wide one (the
JP2's 18 mm), not zoomed: the square keeps only the middle of the frame. Nothing changes from the front camera, on a
phone without a back camera under 22 mm, or while a photo is being made; a
wide camera has to have been opened once to be known. The camera and the
zoom can be changed after. Turned off, it brings back the camera and the zoom
of before (once the photo being made is done), unless another camera was
chosen meanwhile.

**What the photo becomes.** The square is the middle of the picture, the
whole of its short side. Its JPG is the card and the picture in it, 2228 x
2708 pixels with the default size, upright whatever way the phone was held
(the wide edge is always at the bottom). The whole picture is not kept; with
JPG + DNG, the DNG is as always. Applied last, over any other effect.

**Its look** (`sailfish/rolapoid.c`, `rolapoid_photo.c`):

- blacks that are never black: milky, and blue;
- whites gone cream, a little yellow -- those of the picture only: the card
  keeps its own colour, a creamy grey;
- muted colours, a contrast in S;
- darker corners;
- a soft lens (a Gaussian blur) and a glow around the lights;
- a development a little uneven: wide clouds of colour, paler edges, a fine
  mottle;
- its card a real one's paper, relief and dust, one of nine, turned over one
  time in two;
- the card's real cut around the picture: nibbled, its corners a little round,
  the plastic's fine light rim; between it and the picture a dark line of
  about a tenth of a millimetre, another width and strength on each side;
- the light from one corner, another for each photo: the two sides towards it
  throw a soft shadow on the picture, whose end is now and then a curve (the
  plastic is not flat); the two sides across catch the light where the
  plastic swells up to the picture;
- its surface, a clear film that has lived (`rolapoid_surface.h`, patch 0715):
  where it has buckled a little it reflects the light, in soft streaks, wide
  or narrow, uneven along their length but always straight: a film bends one
  way at a time; rarely, a small oval bump. Fine scratches, short and slightly
  curved, several side by side, light, but dark within a reflection. On a few
  photos, a fold that cuts a corner, across the card and the picture;
- no two alike: each photo moves these values a little, by chance.

It and the Super 8 film each have their frame, so one turned on turns the
other off. The other effects add up with it.

**Its settings: `rolapoid.conf`**, a file of its own beside
`rawfish-ir.conf`:

```
~/.config/com.rawfish/rawfish-ir/rolapoid.conf
```

Made, with a comment on each value, the first time the filter is turned on;
never changed by RAWfish-ir after that, a new version included (a setting a
newer version brings has its default, and can be added by hand). **Read again at each photo**: change
a value, save, take the photo again, the app open. The viewfinder follows
when the slider moves, when the filter is turned on, or when the app comes
back to the front.

| Setting | Default | What |
|---|---|---|
| `blue_blacks` | 50 | how blue the blacks are |
| `milky_blacks` | 50 | how light they are; 0: deep |
| `yellow_whites` | 35 | the yellowing of the picture's whites |
| `colours` | 72 | 100: the photo's own; 0: black and white |
| `contrast` | 50 | |
| `softness` | 50 | the lens's blur (photo only) |
| `glow` | 40 | the light around the lights (photo only) |
| `dark_corners` | 45 | |
| `unevenness` | 50 | clouds, paler edges, mottle (photo only) |
| `reflections` | 50 | the light on the film, where it has buckled (photo only); 0: none |
| `scratches` | 50 | the film's (photo only); 0: none |
| `folds` | 12 | how many photos in 100 have a fold across a corner (photo only); 0: never. Never with one's own cards, left as they are |
| `frame_colour` | `#DDD9CD` | the card's colour, given to a real card's paper |
| `dark_edge` | 50 | the dark line around the picture, the card's shadow on it, the light on the card's swell; another for each photo; 0: none |
| `variation` | 20 | how far a photo's values may be from these, in % of them (half that for the colours and the contrast); 0: all alike |
| `size` | 2000 | the picture's side in pixels, without the card, 800 to 3000; never more than the photo has |

0 to 100 where nothing else is said. A value missing or not understood takes
its default, and the log says which (`# rolapoid:`). Delete the file to get
the default one back.

**The cards.** Those shipped (`/usr/share/rawfish-ir/rolapoid/`) are the
paper alone of nine scans of instant photos (`CREDITS.md`), the picture taken
out, brought to one shape and to grey, the paper's relief made three times
stronger, its shading never darker towards the picture (that would lift the
picture off the card); each has beside it its outline, `card-N.rim`, measured
on the scan every tenth of a millimetre; `frame_colour` colours them. Without
them, the card is that plain colour.

**One's own cards.** Scans put in the folder `rolapoid/`, beside the file, are
used instead, as they are: one, by chance, for each photo. Each is a
`.jpg` of the whole card, upright, cropped to its edges (88 x 107 mm; the
scan is brought to that shape); the photo covers the picture it has, 79 mm
wide, 6.2 mm from the top. 1100 x 1340 pixels or more. Only scans one has the
right to use. A file that cannot be read is said in the log, and the photo
takes a shipped card.

**The viewfinder** shows the card whole, upright as the photo will be, the
picture in it in its colours (checked on a PC against the photo's: within 1
level of 255 on average). The phone held flat, the card stands across the
image and is smaller. A card and an edge are drawn by chance each time the
filter is turned on: the photo draws its own. A touch on the card does
nothing; the focus loupe shows the image without it. The softness, the glow,
the uneven development, the film's reflections, scratches and folds, and each
photo's own differences are only in the photo.

In the description: `; Rolapoid 80 %`; in the name (detailed log):
`_rola80`. The reply of the `yuv` command carries `"rolapoid":{...}`, with
the size and the card used.

## Light leaks (patch 0586)

`[filters]` `filterLeaks`, 0 (off) to 100 %. Light that got into an old
camera's body and fogged the film, made procedurally (`sailfish/leaks.c`):
up to two warm glows (orange, red, amber, rose), each an ellipse centred
just outside an edge of the picture, added in "screen" mode (never darker,
never past white). They drift slowly along their edge and breathe (their
light rising and falling over two to six seconds), last three to ten
seconds, fade out, and others come in elsewhere; now and then only one. In
the viewfinder they are held on one moment, a new one at each turning on,
or move with `filterAnimate=1` (patch 0599); **the photo shows them as the viewfinder did at
the shutter** (`fx moment lk=SEED:STEPS`, `leaks_replay`; patch 0588), as
for the Super 8 film. Applied after the vignette, before the grain. In the
description: `; light leaks 50 %`; in the name (detailed log): `_leak50`.

## Frozen or animated (patch 0599)

The moving effects -- the grain, the Super 8 film, the light leaks -- are
**frozen** in the viewfinder by default, except on the Jolla Phone 2 while the
Super 8 film is on (see below): each shows one moment, drawn when
it is turned on (from off: its square, or its slider up from 0), and holds
it; turned off and on again, it draws a new one. The film and the leaks
are run at once from a fresh seed for 30 to 900 frames (one to thirty
seconds of film, as a photo's chance moment) and held there; the grain
keeps the pattern drawn. `[filters]` `filterAnimate=1` animates them
instead: a new frame of each at every camera frame, as before (a new start
at every turning on too); `filterAnimate=0` freezes them always.

`filterAnimate=default` (patch 0701) leaves it to the phone: the device
profile's `"film_animate": 1`, set on the Jolla Phone 2 only, animates them
while the Super 8 film is on -- the film, and the grain and the leaks it
brings; without the film they are frozen. On another phone: frozen.

Either way the photo shows what the viewfinder shows (`fx moment`, patch
0588: the seed and the frames run). One difference, frozen: the film is
run with the phone's orientation at the moment it was turned on, the
photo's replay with the orientation at the shutter, so a hair or a
scratch on its way out could sit a little differently if the phone was
turned in between. The grain, random in the photo, is never the
viewfinder's pattern.

## Toning and split toning (patch 0589)

Two effects applied right after the colour table, in this order, before
the bleach bypass and the rest (so the leaks and the Super 8 film's
scratches stay in colour over them; `sailfish/tones.c`):

- **Toning** ("virage"; `[filters]` `filterTone`, 0..100 %, and
  `filterToner`): the picture in black and white, toned as a print in a
  toner bath. A duotone: each pixel's luminance l (0.299 R + 0.587 G +
  0.114 B) mapped from black through the toner's colour at the mid grey to
  white, then mixed with the picture at the strength. The toner, chosen in
  the panel: **sepia** (the brown of an old print, a sulphide toner, 0.66
  0.47 0.30; the first and the default; its own effect until patch 0611),
  selenium (a cool purple-brown, 0.56 0.47 0.50), blue (cyanotype, 0.28
  0.53 0.80), copper (red-brown, 0.75 0.42 0.33), green (0.42 0.56 0.40),
  platinum (a warm, faint neutral, 0.55 0.50 0.43). Each colour's
  luminance is about 0.5: the picture's tones stay where they were.
- **Split toning** (`filterSplit`, 0..100 %, and `filterPair`): the picture
  kept in colour, its shadows pushed towards one hue and its light parts
  towards another, a pair chosen in the panel: teal-orange, blue-yellow,
  purple-gold, green-magenta. The push is each hue less its own grey (the
  hue changes, not the luminance), 0.6 x the strength x 4 l (1 - l) (most
  in the mid tones, nothing in pure black or white), going from the
  shadows' hue to the lights' between l 0.15 and 0.85 (smoothstep).

In the description: `; toning sepia 60 %`, `; split toning teal-orange
50 %`; in the name (detailed log): `_tone-sepia60`,
`_split-teal-orange50`. The GPU draws them with the
same formulas (`duotone`, `splitApply` in `kLutGlsl`; checked on a PC:
within 0.6/255 on average, 3/255 at the 99th percentile).

### In the viewfinder

The viewfinder shows the table as the photo will get it: the same table,
the same strength, drawn by the interface's GPU on every frame (the camera's
buffer as it is, the YUV frame, or an RGB one), the focus magnifier too.
Only when the photo will get it: our JPG; not raw or a bracket. The
strength slider is followed as it moves; the photo's is sent when the
finger lifts.

OpenGL ES 2 has no 3D texture: the table's blue slices (N x N each) are laid
side by side in one 2D texture (8 x 8 slices of 64: 512 x 512 pixels); the
shader reads the two slices around a colour's blue, the GPU interpolating
red and green within each, and mixes them: the CLI's trilinear
interpolation. Checked against the CLI's lut3d_sample on a PC (Mesa, OpenGL
and OpenGL ES): within 1.3/255 for tables of 2, 17, 64 and 65 points. Code:
`LutTexture`, `kLutGlsl` and the `*LutMaterial` of
`app/rawfish-ir-preview.cpp`; `setViewLut`, `setViewTable`.

### The CLI

```
fx [bleach=0..100] [vignette=0..100] [grain=0..100] [soft=0..100] [super8=0..100] [leaks=0..100]   the effects (0: off), kept until changed
fx super8on=0|1   the Super 8 film on even at 0 %: its gate's frame (patch 0590)
fx [tone=0..100] [toner=sepia|selenium|blue|copper|green|platinum] [grainsize=100|400|1600|3200]
   [split=0..100] [pair=teal-orange|blue-yellow|purple-gold|green-magenta]   (patches 0589, 0611; with the others on one line)
fx [haze=0..100] [contrast=-100..100] [vibrance=-100..100] [saturation=-100..100]   the adjustments (patch 0671)
fx [rolapoid=0..100] [rolapoidon=0|1]   the Rolapoid; rolapoidon=1: on even at 0 % (the Super 8 film is then not drawn)
fx off | fx status
fx moment [s8=SEED:STEPS] [lk=SEED:STEPS]   the next press's photos take the viewfinder's frame (patch 0588)
lut file=PATH.cube [strength=0..100] [name=NAME]   the table, kept until changed
lut strength=N                                      the strength alone
lut off                                             no table
lut status                                          {"lut":true,"name":...,"size":...,"strength":...}
```

`name=` is percent-encoded (`%20` for a space); without it, the file's name.
A file that cannot be read leaves the table in force as it was, and says
why. The reply of each `yuv` photo carries `"lut":{"name":...,"strength":...,"ms":...}`.

Code: `sailfish/lut3d.c` (the tables, shared with the app), `sailfish/looks.c`
(the effects in one pass), `sailfish/super8.c` (the Super 8 film, shared with
the app), `sailfish/leaks.c` (the light leaks, shared with the app), `sailfish/rolapoid.c`
(the Rolapoid's settings and colours, shared with the app), `sailfish/rolapoid_photo.c`
(its photo), `cmd_lut`, `cmd_fx` and `cmd_yuv` in
`sailfish/rawfish-ir.c`; the app's `lutFiles` / `prepareLut`
(`app/rawfish-ir-preview.cpp`), the menu's `lutCommand`,
`setFilterLut`, `setLutStrength` (`app/qml/SettingsMenu.qml`) and the panel
(`app/qml/FiltersPanel.qml`). Tests: `sailfish/tests/lut3d_test.c`, `sailfish/tests/looks_test.c`,
`sailfish/tests/super8_test.c`, `sailfish/tests/leaks_test.c`,
`sailfish/tests/rolapoid_test.c`.
