# Develop: what each slider does

The formulas are those of [darktable](https://www.darktable.org) 4.6, written again here
(darktable is under the GPL, RAWfish-ir under the BSD licence: no code is copied). The code:
`android/devtone.h` (a pixel by itself), `android/hdrrender.h` (the RAW, the haze),
`android/devfinish.h` (what looks at a pixel's neighbours).

`x` is a light, red, green or blue: 0 is black, 1 the viewfinder's white; an HDR photo
goes well over 1. In the order they are applied:

| Slider | darktable's module | What it does |
|---|---|---|
| Temperature, Tint | white balance | `red x r`, `green x v`, `blue x b`: at 100 red against blue x 3.3, green 18 % less |
| Haze removal | haze removal | `(x - A) / t + A`: A the veil's colour, t the light it lets through, from the darkest of the colours around. 100: strength 1; distance 0.2. It darkens the picture |
| Exposure | exposure | `x 2^EV` |
| the zones | exposure, white balance, color balance rgb, with a mask | below |
| Saturation | color balance rgb, global chroma | the distance to grey, times 1 + s; the luminance and the hue kept |
| Contrast | sigmoid | `x^c / (x^c + k)`, middle grey kept, the hue preserved. c: 1.5 at 0, 3 at 100, 0.75 at -100. It never reaches white: a bright sky comes nearer to it, and stays seen |
| Local contrast | local contrast (local Laplacian) | the differences smaller than half the scale made stronger, an edge left alone. 100: detail 1 |
| Sharpness | sharpen (unsharp mask) | what a pixel has more than the blur around it is added again. Radius 2, threshold 0.5. 100: amount 2 |

## The starting values

Exposure +0.3, Contrast 10, Temperature 5, Tint 5, Saturation -5, Local contrast 20, the rest 0:
the look of the HDR photos too. Chosen so that they come out about as with
RAWfish-ir's own tone mapping of before, with the settings its author used (four DNGs, two of
them HDR, 28 Dec 2026: 1 to 6 levels of 255 apart on average). The differences: the sky is
whiter, less blue, and a dark red floor less red. On the two ordinary DNGs they are as near
to RAWfish-ir's own JPG as the values that came nearest to it. `[develop]` in
`rawfish-ir.conf` changes them.

## The five zones

A pixel belongs to a zone by its own brightness, as the picture would show it at that
contrast (0 to 255), never by its place: no halo, no soft patch.

| | Blacks | Shadows | Mids | Highlights | Whites |
|---|---|---|---|---|---|
| all of the slider | 0 - 25 | 45 - 70 | 95 - 150 | 180 - 215 | 238 - 255 |
| none of it | over 45 | under 25, over 95 | under 70, over 180 | under 150, over 238 | under 215 |
| shared with the neighbours | 14 % | 24 % | 17 % | 22 % | 20 % |

Between the two, a straight ramp; the five add up to 1 everywhere, up to the brightest light.

- **Luminosity**: `x 2^EV`, 2 stops at 100.
- **Contrast**: `(Y / m)^c`, m the middle of the zone: its lighter tones lighter, its darker ones darker.
- **Temperature**, **Tint**, **Saturation**, **Sharpness**: as above; Saturation and
  Sharpness add to Global's.

Nothing holds back an extreme setting: a zone darkened past the next one turns their tones round.

## How near to darktable

Compared with darktable-cli 4.6.1 itself on the same colours and pictures (28 Dec 2026), in
levels of 255:

- Contrast: 0.2 on average; Saturation: 0.2 to 0.35 for ordinary colours. Very strong
  colours made stronger still can differ: darktable then also brings them back into its working
  space's limits.
- Sharpness: the same, but for the rounding (0.1 on average, 0.5 at most).
- Local contrast: 0.3 on average at 25, 0.8 at 100. A large photo is worked on at half its size.
- Haze removal: near, not the same. darktable 4.6 keeps, for old edits, a fault in how it finds the
  haziest places, mended in its later versions; ours has it mended.

`android/tests/devtone_test.c` keeps darktable's own results and checks ours against them.
