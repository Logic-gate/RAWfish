# Develop: what each slider does

The formulas are those of [darktable](https://www.darktable.org) 4.6, written again here
(darktable is under the GPL, RAWfish-ir under the BSD licence: no code is copied). The code:
`android/devtone.h` (a pixel by itself), `android/hdrrender.h` (the RAW), `android/adjust.h` (the haze),
`android/devfinish.h` (what looks at a pixel's neighbours).

`x` is a light, red, green or blue: 0 is black, 1 the viewfinder's white; an HDR photo
goes well over 1. In the order they are applied:

| Slider | darktable's module | What it does |
|---|---|---|
| Temperature, Tint | white balance | `red x r`, `green x v`, `blue x b`: at 100 red against blue x 3.3, green 18 % less |
| Exposure | exposure | `x 2^EV` |
| the zones | exposure, white balance, color balance rgb, with a mask | below |
| Saturation | color balance rgb, global chroma | the distance to grey, times 1 + s; the luminance and the hue kept |
| Contrast | sigmoid | `x^c / (x^c + k)`, middle grey kept, the hue preserved. c: 1.5 at 0, 3 at 100, 0.75 at -100. It never reaches white: a bright sky comes nearer to it, and stays seen |
| Haze removal | none: the Filters' own (`docs/FILTERS.md`) | `(x - A) / t + A` on the picture as shown: A the veil's colour, t the light it lets through, from the darkest of the colours around (He, Sun, Tang, 2009). It darkens the picture a little |
| Local contrast | local contrast (local Laplacian) | the differences smaller than half the scale made stronger, an edge left alone. 100: detail 1 |
| Sharpness | sharpen (unsharp mask) | what a pixel has more than the blur around it is added again. Radius 2, threshold 0.5. 100: amount 2 |

## The starting values

Exposure +0.3, Contrast 10, Temperature -6, Tint -11, Saturation 9, Local contrast 16, Sharpness 29,
the rest 0: the author's choice on the Jolla Phone 2, on his HDR photos, 28 Dec 2026.
`[develop]` in `rawfish-ir.conf` changes them.

They are only a start. Each Save made on an HDR DNG goes into the look of the HDR photos to
come (`sailfish/devvalues.h`), slider by slider:

    (3 x the starting value + the sum of the values saved) / (3 + how many Saves)

All of them but Exposure, which stays at its starting value: it depends on the scene, not on the taste.

With one Save it moves by a quarter of the way, with 3 by half, with 27 by nine tenths. An HDR DNG opened
for the first time starts from it too, one saved before from its own last values.

## The five zones

The zones are those of the photo **before the Exposure slider**: a window brought down by it is still
moved by Whites, even when it now looks grey. (With Exposure at 0, they are what you see.)

A pixel belongs to a zone by its own brightness, as the picture would show it at that
contrast (0 to 255), never by its place: no halo, no soft patch.

| | Blacks | Shadows | Mids | Highlights | Whites |
|---|---|---|---|---|---|
| all of the slider | 0 - 10 | 30 - 60 | 96 - 146 | 182 - 211 | 239 - 255 |
| none of it | over 30 | under 10, over 96 | under 60, over 182 | under 146, over 239 | under 211 |
| shared with the neighbours | 25 % | 24 % | 21 % | 26 % | 23 % |

Between the two, a straight ramp; the five add up to 1 everywhere, up to the brightest light.

- **Luminosity**: `x 2^EV`, 2 stops at 100. Pushed far, it takes its neighbours along (below).
- **Contrast**: `(Y / m)^c`, m the middle of the zone: its lighter tones lighter, its darker ones darker.
- **Temperature**, **Tint**, **Saturation**, **Sharpness**: as above; Saturation and
  Sharpness add to Global's.

### The tones stay in order

A black never ends lighter than a shadow, nor a white darker than a highlight. Two neighbours can only
be pulled apart by as much as the ramp between them can carry; past that, the slider being moved
**pushes the next zone's**, which pushes the one after it. In the sliders' points, at three Contrasts:

| the most over the next zone | -100 | 0 | 100 |
|---|---|---|---|
| Blacks over Shadows | 56 | 36 | 24 |
| Shadows over Mids | 48 | 29 | 18 |
| Mids over Highlights | 46 | 27 | 16 |
| Highlights over Whites | 79 | 49 | 22 |

With all the others at 0, Shadows at +100 thus brings Mids to +71 and Highlights to +44; Whites at -100
brings Highlights to -51 and Mids to -24. At its end a slider works more and more like Exposure: the
price of its full strength. The other way round (blacks darker, whites lighter) nothing is pushed.

- The pushed sliders really move: a dot marks their tabs, and Save keeps them. The last one touched wins.
- Going back without lifting the finger, or with the volume keys, lets them come back; once the finger is
  lifted, they stay. **Reset** brings all of them back.
- Numbers that were not set with the sliders (`[develop]`, an older Save, the mean of several, a Contrast
  raised afterwards) are brought within those limits too: the sliders move by themselves, when the photo
  opens or as Contrast rises, a dot on each tab concerned, so that they say what the picture has. Of two
  neighbours too far apart, the one further from 0 gives way more. An HDR photo made without Develop is
  held in the same way by the engine.

darktable does not do this. The zones' own Contrast is not held.

## How near to darktable

Compared with darktable-cli 4.6.1 itself on the same colours and pictures (28 Dec 2026), in
levels of 255:

- Contrast: 0.2 on average; Saturation: 0.2 to 0.35 for ordinary colours. Very strong
  colours made stronger still can differ: darktable then also brings them back into its working
  space's limits.
- Sharpness: the same, but for the rounding (0.1 on average, 0.5 at most).
- Local contrast: 0.3 on average at 25, 0.8 at 100. A large photo is worked on at half its size.
- Haze removal: not darktable's, on purpose. Its module works on the RAW's own light and stops at
  a "distance" taken from the brightest veiled place: with a window or a sky at the
  sensor's limit, its effect was exactly nothing (one of the author's rooms, 28 Dec 2026), and without
  that stop the window took false colours. On the picture as shown, neither happens.

`android/tests/devtone_test.c` keeps darktable's own results and checks ours against them.
