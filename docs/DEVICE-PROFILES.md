# Device profiles (AI generated)

RAWfish-ir must run on more than the reference phone (Jolla Phone 2), so anything
that varies between devices lives in data, not in the code. The data is split
by **nature**, not by device -- this is the key difference from RAWfish, where a
single per-device "profile" mixes sensor facts, corrections and UI preferences,
so changing phone loses your UI choices and you can no longer tell what a value
means. RAWfish-ir keeps three natures strictly apart:

## 1. What the HAL claims  (read-only, per device)

A snapshot of the sensor's declared capabilities, written by `rawfish-ir-cli probe` to
`generated-hal.json`. RAWfish-ir generates it and never edits it. It is reference
only: camera ids, sizes, ranges, modes, and the grouped controls (scenes,
effects) the device lists.

## 2. Corrections to those capabilities  (per device)

`override-hal.json` holds **only** corrections to sensor capabilities: fixing
what the HAL mis-declares, or adding facts found by testing (e.g. the real
long-exposure ceiling, which the HAL over-states). Every entry is **atomic** --
one named sensor parameter, one correction -- so you always know exactly what
changed. It never contains UI preferences. Field names follow RAWfish where the
concept is the same (e.g. `observed_shutter_max_ns`), so its author can read it.

Format (hand-written, or started by the probe; the CLI reads it; a commented
reference, `override-hal.example.jsonc`, lies next to it):

```json
{
  "cameras": [
    {
      "camera_id": "0",
      "overrides": {
        "observed_shutter_max_ns": 500000000
      }
    }
  ]
}
```

Corrections wired today (both optional, per camera):
- `observed_shutter_max_ns`: the real single-exposure ceiling, found by testing,
  which replaces the built-in 1/2 s stacking sub-frame maximum. On the JP2 the
  HAL claims 16 s but applies ~1/2 s, so a JP2 profile sets `500000000`.
  Measured on 21 November 2026 (`docs/measurements/jp2-shutter-ceiling.csv`):
  linear up to 0.575 s, then twice as bright from 0.6 s (a hidden gain),
  then a wrap near 0.68 s, while `applied` always repeats the request. So
  1/2 s keeps a margin below the jump.
- `observed_iso_max`: the highest ISO a manual exposure may ask for, when
  testing showed the camera takes more than its declared range (the JP2's
  18 mm declares 2400; its own AE reaches 15537). The ISO wheel goes that
  far. Each photo's report gives the ISO requested and the ISO applied:
  if they differ, the camera did not follow and the key should go.
- `observed_exposure_max_ns`: the longest single exposure a manual request
  may ask for, when testing showed the camera takes more than its declared
  range (the JP2's 18 mm declares 0.1 s). It raises the declared maximum;
  `observed_shutter_max_ns` still caps the wheel before stacking. Checked
  the same way: the exposure requested against the one applied.
- `touch_focus_off`: 1 for a camera whose autofocus our searches cannot
  drive (the JP2's 18 mm: one-way search that passes the sharp position).
  No search is started on it, whoever asks: a touch focuses nothing and
  says so, the FOCUS button goes to manual from the distance shown, the
  volume keys move the lens; automatic is the camera's own focus. The hold
  still meters.
- `focus_max_diopters`: the lens' real closest stop in HAL units, when it
  stops before the declared one (the JP2's 18 mm declares 20, stops near 9).
  The manual range ends there.
- `focus_step_percent`: the volume keys' manual steps above about 1 D as a
  share of the value (the JP2's 18 mm: 8, 0 to 9 D in 48 presses). Absent:
  the constant 0.05 D steps.
- `min_frame_ns`: the minimum frame duration for manual exposure (the floor a
  manual shutter is clamped to). Default is 1/30 s (`33333333`); set this if the
  device accepts shorter or needs longer.

A third, richer correction is the **focus calibration table**: `LENS_FOCUS_DISTANCE`
is often uncalibrated (the JP2 reports `uncalibrated`), so a requested distance does
not match reality -- on the JP2, infinity is reached near `focus=0.5m`, not `inf`.
The table maps a real distance to the HAL diopter that actually reaches it; the engine
interpolates in diopters (optics is linear there), extrapolates beyond the ends, and
clamps to the lens's physical range. Measure it by shooting `scripts/focus-calib.sh`
at known distances and picking the sharpest frame. Each user can refine it for their
own device.

```json
{
  "cameras": [
    {
      "camera_id": "0",
      "overrides": {
        "observed_shutter_max_ns": 500000000,
        "min_frame_ns": 33333333,
        "peak_edge": 40,
        "peak_width": 2,
        "zebra_jpeg": 250,
        "zebra_raw": 992
      },
      "focus_calibration": [
        { "real_m": null, "hal_diopters": 2.000 },
        { "real_m": 5.0,  "hal_diopters": 2.299 },
        { "real_m": 2.0,  "hal_diopters": 2.597 },
        { "real_m": 1.0,  "hal_diopters": 3.497 },
        { "real_m": 0.5,  "hal_diopters": 4.808 },
        { "real_m": 0.25, "hal_diopters": 6.494 },
        { "real_m": 0.1,  "hal_diopters": 14.085 }
      ]
    }
  ]
}
```

Each entry is one measured point: `real_m` is the real distance in metres a target
was sharp at (`null` = infinity), and `hal_diopters` is the HAL's lens value
that was sharpest for it. The values above are the JP2's approximate starting
table. Without a table, manual distances use the uncalibrated 1:1 mapping and
the tool warns in the log.

A shipped profile can carry a `focus_calibration` table per camera (the
JP2's measured one ships for its camera 0): the engine reads it first,
then the user's override-hal.json, then the assistant's
focus-calibration.json, a later source replacing a distance it also has
and adding the others. Each camera needs its own table: the JP2's 18 mm
camera focuses too and has none yet. The deck shows the manual distance
in red on a camera without a table.

### Calibrating the focus yourself, the simple way

You do not need to know any diopter. The idea: let the autofocus find the
sharp lens position for a target at a distance you know, and record that
position as "this is what D metres means on this lens".

1. Put a contrasted target (a page of text, a ruler) at a measured distance,
   say 0.5 m from the lens. A tape measure is all the equipment there is.
2. In the app, with the focus button on **once**, tap the target. Wait for
   the circle to become **solid** (sharp).
3. Pull the menu down and, in the **Focus cal.** column (shown when "Focus
   calibration in the camera menu" is on in Settings > Apps > RAWfish-ir), tap
   **0.5m**, then tap it again while it blinks red (the second tap confirms:
   a stray touch never overwrites a point). The
   engine records the lens value it has at that moment for 0.5 m, in
   `focus-calibration.json` next to the override file, and applies it at once.
4. Repeat for the other distances you care about (0.25 m, 1 m, 2 m, 5 m, and
   `∞` on something far away). Three or four points are enough; the manual
   focus wheel then interpolates between them. One point alone already
   shifts the whole scale by a constant; with two or more, straight lines in
   diopters between the points, extended past the end ones, so every
   distance is covered. The closest entry, **0.08m**, is below what the
   autofocus reaches on the JP2's camera 0 (about 9 cm): there, focus by
   hand (manual focus, volume keys) until the target is sharp, then record.
   Without it, the distances under 10 cm are extrapolated.
5. A wrong point is replaced by recording the same distance again; **clear**
   forgets the assistant's points (those in `override-hal.json` stay).

Points in `focus-calibration.json` override the same distances in
`override-hal.json`; the merged table is what the engine uses. The command
line equivalent is `calib D` (or `calib inf`, `calib clear`) on the running
engine's stdin. The old sweep method (`scripts/focus-calib.sh`, shooting a
series of DNGs around each distance and judging sharpness) is still there for
the demanding.

`rawfish-ir-cli probe` writes a starter `override-hal.json` when there is none: one
block per camera the phone has, every field the engine reads with its
built-in default, and next to the fields that correct a HAL claim the HAL's
own value as a reference (`_hal_exposure_max_ns`, `_hal_min_frame_ns`; keys
starting with `_` are never read). It is deliberately not a copy of
`generated-hal.json`: the two files hold different things (what the HAL
claims, what you measured), and copied claims would silently mask the real
ones after a system update. Delete a field or a camera block to go back to
the defaults.

The engine checks the file at every camera open and writes its findings to the
log (`~/.cache/com.rawfish/rawfish-ir/rawfish-ir.log`, lines starting with `#`):
an unknown key (a typo such as `peak_egde`) is reported and ignored; a value
outside its range (e.g. `peak_edge` 1..255, `observed_shutter_max_ns`
1 ms..60 s) is reported and the default kept; unbalanced braces or quotes make
the whole file ignored, so a half-edited file never applies half its values;
a camera without a block is reported (defaults for it).

**A commented reference.** The app writes `override-hal.example.jsonc`
next to `override-hal.json` at each start: every key with what it does,
its values and limits, as `//` comments. It is a reference only: with the
comments it is not valid JSON and the engine never reads it. Copy the lines
you need into your own file, without the comments: the real file stays
plain values.

**Where the files come from.** `override-hal.json` (with a starter block
per camera, the HAL's claims as `_hal_` references) and
`generated-hal.json` are written by the probe: Settings > Apps > RAWfish-ir >
"Create the device profile files" (run at the next start of the app), or
`rawfish-ir-cli probe` in a terminal. The starter is written only when no
override-hal.json exists, so deleting it and running the probe gives it
back; the app's normal start does not. Its values are those in force when
it is written: the shipped device profile's where it has the key, else the
built-in default (the user's file is read first, so a built-in default
written there would hide a measured value of the profile: until patch
0641, the XA2's longest shutter, 0.61 s, fell back to 1/2 s). It holds no
`jpg_colour_fix`: add the key by hand to change it (the whole description,
every word, as it replaces the profile's).

**Shipped device profiles (0.47.57).** RAWfish-ir ships one profile per camera
module in `/usr/share/rawfish-ir/device-profiles/` (source:
`android/data/device-profiles/`), the same format as `override-hal.json` plus:
- `"match": { "make": "Sony", "models": [...], "raw": [W, H] }`: the phone is
  matched by make and model (any case); if no model matches, by make and the
  camera's RAW size -- one camera module, several model names;
- `"notch": true | false`: the screen's top cutout, for the interface (else
  it guesses from the screen's proportions);
- per camera, `"shading_file"`: the lens-shading calibration's file name for
  every variant of the module (looked for after the name built from this
  phone's make and model);
- per camera, `"distortion_file"`: the same for the lens distortion profile
  (`docs/LENS-DISTORTION.md`): one file for every model name of the module,
  e.g. `"distortion_sony-xperia-xa2_cam0.json"`. Not needed when the module
  has one model name (the JP2's: the name built from the phone is found).
Every key is read from the user's `override-hal.json` first, then from the
shipped profile, then the built-in default: the user's file only needs what
differs. The log says which profile was matched ('# device profile: ...').
check-host.sh validates the shipped profiles (JSON, match block, known keys).

**What the probe reports (0.47.53).** Besides the sizes, ranges and modes,
`generated-hal.json` now gives, per camera: `hardware_level` (legacy /
limited / full / 3), `capabilities` (manual_sensor, manual_post_processing,
raw, read_sensor_settings, burst_capture...), `request_keys` (the standard
controls a request may carry, named: control.afMode, sensor.exposureTime,
noiseReduction.mode...) and `result_keys` (what a capture result reports).
These three say what the HAL will take and tell back, and are the starting
point of a port: a control absent from request_keys is ignored or refused.

**Lens shading (vignetting).** A measured calibration per phone model and
camera, `shading_<maker>-<model>_cam<ID>_<W>x<H>.json`, in
`device-profiles/lens-shading/` (or shipped with the engine in
`/usr/share/rawfish-ir/lens-shading/`; the JP2's is):
each DNG then gets a gain map for its own lens position and light instead of
the HAL's partial one. The camera block's `shading` key: `measured`
(default), `hal`, `none`. Measurements, model and file: `docs/LENS-SHADING.md`.

**Vendor (chipset) request keys.** A camera block may carry a
`vendor_request` list: keys outside the Camera2 standard (the ones
`generated-hal.json` lists as `vendor_request_keys`, by hex id) to set on
the requests at open. Each entry: `tag` (hex id, `0x8000xxxx`), `type`
(`u8`, `i32`, `float` or `i64` -- the key's type, from the chipset's
documentation), `value`, and `on` (`preview`: the viewfinder requests;
`photo`: the capture requests; `all`). The engine applies them without
interpreting them, and the log says whether the NDK accepted each one (a
key the camera service has not published is refused). Accepted is not
applied: a moment later the log adds what the preview RESULTS report for
each key ("# vendor_request in the results"): the value sent means the HAL
echoes it; another value, or "absent", means it ignores or overrides it.
`generated-hal.json` lists `session_keys` (keys read only when the session
is configured: setting them per request may do nothing) and `vendor_chars`
(the values of the vendor characteristics, e.g. `available3dnrmodes`).
What was tried, with numbers and conclusions (3DNR, MFNR on the JP2):
`docs/VENDOR-TESTS.md`, which also gives the override line to keep the
MFNR in auto. Such keys belong to
one chipset: they live here, never in the code. Example, the first thing
to try on the JP2's viewfinder "maze" (ROADMAP.md), MediaTek's temporal
noise reduction switch:

```json
"vendor_request": [ { "tag": "0x80010000", "type": "i32", "value": 0, "on": "preview" } ]
```

Both files can also be created from the phone: the "Create the device profile
files" button of Settings > Apps > RAWfish-ir asks the app to run `probe` at its
next start. The override is applied right after the camera opens; the tool
prints what it applied. Field reference for the generated file:
`docs/GENERATED-HAL.md`.

```json
{
  "cameras": [
    {
      "camera_id": "0",
      "overrides": {
        "observed_shutter_max_ns": 500000000,
        "min_frame_ns": 33333333
      }
    }
  ]
}
```

### Limiting the streams: a stopgap for a camera driver that dies

Some ports' camera drivers accept the full combination of streams the app
asks for (JPEG at its largest size + viewfinder + RAW) and then die at the
first frame (the Xperia 10 III, until its profile got `"fps_max"`: the RAW
stream killed it in the binned sensor mode; JPEG alone worked).
Two keys in a camera's `overrides` limit what is asked:

- `"raw_stream": false` -- no RAW stream for this camera (the app behaves
  as with a camera without RAW: JPEG only);
- `"jpeg_max": "WxH"` -- the largest JPEG asked for; `max` becomes it, and
  the menu offers no larger size.

They are a **stopgap**, not a setting: the log says at each open that the
streams are limited, and the app shows it for a few seconds at each start.
Please report such a phone (the forum thread, or an issue), so that the
cause can be looked for and a shipped profile written.

- `"streams": "exclusive"` -- the driver takes a JPEG stream or a RAW
  stream, not both in one session: the app opens the session for the chosen
  image type (JPEG + viewfinder, or RAW + viewfinder without JPEG) and
  reopens it when the type changes; if the RAW session dies at its first
  frame, the app falls back to JPEG and says so. `"both"` is the default.

- `"fps_max": N` -- the highest AE frame rate any request (and the session)
  asks: the listed range with the highest maximum at most N. For a HAL that
  picks a binned sensor mode when the range reaches past the full-size mode's
  rate (the Xperia 10 III: its templates ask 15-120 fps, and a "4032x3016"
  RAW held a 2016x1136 image; at 15-30 the sensor runs full size). The
  open's reply gives the range used (`"limits":{..."fps":[15,30]}`).
  Whatever the cause, a RAW frame the HAL filled only in part (an eighth
  of its rows or more never written) is said in the photo's reply:
  `"damaged":"N of M rows unwritten"` (a stack: `"damaged_frames":N`).

- Our JPG's processing by default on this camera (0.3.11, patch 0551):
  what "default" means for it in `rawfish-ir.conf` (its section
  `[camera_N]`) and the value the menu's green ring marks, while the user has
  not chosen one for this camera. Each key absent, or not one of its
  values, is the app's own default (in brackets):
  - `"jpg_merge_frames": 0 | 1 | 2 | 4 | 8` -- the frames merged into one photo (0:
    "auto", by the ISO; 1: no merge) (0);
  - `"jpg_colour_nr": 0..5` -- the colour noise filter (2);
  - `"jpg_moire": 0..4` -- the false-colour filter (0);
  - `"jpg_luma_nr": 0..3` -- the luminance noise filter (0): 1..3
    average, after the merge, the neighbours that differ by less than 1,
    1.5 or 2.2 times the noise measured. The Xperia 10 III's profile sets
    2 on its four cameras: its small pixels are read one by one, and its
    JPGs were grainy at ISO 1000 even from 4 frames. (`"luma_nr"`, its
    name until 0.3.11-550, is still read.)
  - `"jpg_sharpen": 0..5` -- the sharpening (3).
  The log says the defaults in force at each start ("jpg defaults for
  camera N").
- `"lens_fix_default": 0 | 1` (0.3.11, patch 0563): the menu's Lens fix on
  (1) or off (0, also when absent) on this camera while the user has not
  chosen for it (`lensFix=default` in its `[camera_N]`;
  `docs/LENS-DISTORTION.md`). 1 on the JP2's 18 mm.
- `"film_animate": 0 | 1` (patch 0701): 1, the Super 8 film moves in the
  viewfinder by default (`filtersAnimated=default`; docs/FILTERS.md); 0 or
  absent, it is frozen on a moment. 1 on the Jolla Phone 2's three cameras.
- `"photo_white_in_camera": 0 | 1` (patch 0677): 1, our JPG's white (the
  user's warmth and tint, below) is asked of the camera itself; 0 or
  absent, the finished picture is corrected and the camera's requests are
  not touched. 1 on the Jolla Phone 2's three cameras only: it has not
  been tried on another phone. To try it, put it in your own
  `override-hal.json` and read `white_by` in the log.
- `"hdr_warmth_less": 0-50` (patch 0721) and `"hdr_tint_less": 0-50` (patch
  0725): how much less warmth and less magenta tint the HDR photo takes
  than the others, its JPG and its DNG; default 0. It is made from the
  RAW, whose lens shading is evened out in colour too; the camera does not do
  that to its own pictures, and its automatic white suits them. 19 and 3 on
  the JP2's 26 mm, measured on two of our JPGs and the DNGs of the same shots
  (26 Dec 2026).
- `"photo_white_effect": 100-300` (patch 0685): with `photo_white_in_camera`,
  how strong that white comes out in the picture, in % (a power of its
  gains; default 100). The camera applies it before its own colour matrix,
  which makes a cast stronger. The viewfinder draws the white that strong,
  and so does the correction of a photo the camera did not do. 185 on the
  JP2's rear cameras: a warmth of +18 % came out as +36 % red/blue and one of
  +40 % as +88 % on the 26 mm (same scenes, 23 and 24 Dec 2026); the 18 mm
  was measured on the tint only; the front camera was not measured and has
  none.
- `"jpg_colour_fix": "red=R1,R2,... strength=S dark=D light=A,B sun=N warmth=W tint=T vig=V1,V2,... vignette=G pivot=P array=WxH"`
  (0.3.11, patches 0617-0629): the colour shading and vignetting fix of
  our JPG on this camera, applied while `jpgColourFix=1` in
  `rawfish-ir.conf` (`[jpeg]`, the default; the CLI's
  `colourfix on|off`). Its words, separated by spaces:
  - `red=`: the red cast measured on our JPG of a flat grey field (R/G, %
    over the median), on rings at (i + 0.5) / n of the half-diagonal,
    centre first, 2 to 32 values, as `scripts/jpg-shading-measure.py`
    prints them (`docs/LENS-SHADING.md`);
  - `strength=`: the part of the cast removed, 0..100 (default 100);
  - `dark=` (patch 0727): how much stronger the cast is in the dark tones
    than in the light ones, in %, 100..500 (default 100: the same): the
    camera's tone curve is steep there. In full up to 30 % of the scale,
    gone at 55 %;
  - `light=` (patch 0799): two colour temperatures A,B in K. The cast is
    removed in full under a light of B or more, not at all at A or less, in
    proportion (in mireds) in between; default: in full whatever the light.
    The light is what the automatic white sees, without the user's warmth and
    tint. Why: LED lamps do not give the JP2's red centre
    (`docs/LENS-SHADING.md`, "The light");
  - `sun=` (patch 0801): the strength in a sunlit scene, 0..100, in place of
    `strength=` and `light=`, in proportion to the sun's share
    (`android/sunlight.h`: bright, and of the sun's temperature; none with an
    exposure set by hand). Default: the sun as any light;
  - `warmth=`: the whole picture's red/blue ratio changed by -50..50 %
    (default 0): +W multiplies it by 1 + W/100, -W divides it by the
    same (-30 undoes +30); red and blue take its square root each;
  - `tint=` (patch 0643): the whole picture's green changed by -50..50 %
    (default 0): + magenta (green divided by 1 + T/100), - green
    (multiplied by 1 + |T|/100);
  - `vig=`: the light measured on the same rings, % of the centre's;
  - `vignette=`: the part of its fall evened out, 0..100, in EV (default
    100);
  - `pivot=`: where the light is kept, as the DNG map's `shadingPivot`:
    0 the centre (the rest brightened), 100 the darkest place (the rest
    darkened: no noise lifted, nothing pushed to clipping), 50 halfway in
    EV (default);
  - `array=`: the active array the photo's field is given in, so that a
    zoomed or 16:9 photo is corrected where its pixels were on the sensor
    (absent: the photo is taken as the whole array).

  The rings are joined by a smooth curve (straight segments bend at each
  ring, and a bend shows as a ring on a smooth wall); the factors are
  gains on linear light, given to each level of the finished picture with
  the strength the tone curve calls for (patch 0677, `tone_dose` in
  `android/photowhite.h`: more in the shadows, less in the light tones,
  none at white, so that clipped highlights stay white); the change is
  dithered by under a level before it is rounded (rounded as it is, it
  steps along circles). Applied
  after the merge and the noise filters, before the lens fix. The
  viewfinder is drawn with the same correction (the CLI's `colourfix`
  event), so that it shows what the photo will; the camera's JPEG is not
  touched. A description that cannot be read is logged and nothing is
  corrected.

  `warmth=` and `tint=` are only the camera's **default white**: the
  user's own, set for each camera on the Settings page (Settings > Apps >
  RAWfish-ir; the CLI's `colourfix base W T`), replace them. The white
  (the user's, else the profile's) applies whatever `jpgColourFix` says,
  also on a camera without a `jpg_colour_fix`; it goes into the DNG too,
  as its as-shot white (`AsShotNeutral` divided by its gains on linear
  light; the pixels unchanged), so that a developer opens the DNG as warm
  as our JPG.

  Where the white is applied (patch 0677). With
  `photo_white_in_camera`, for the photo, by the camera
  itself, before its tone curve, where a white balance belongs: the
  photo's own requests carry the automatic white's last gains and matrix,
  the gains times the user's (and times the warmth and tint buttons' or a
  measured white's, when one is in force). Gains under 1 are not asked
  for (clipped lights would turn magenta): all are raised together and the
  photo is exposed that much less. The viewfinder's requests do not have
  it, so its automatic white keeps following the light; it is shown there
  by the interface. A camera may not follow a request's own white, or only
  from some frame on: each frame is compared with the viewfinder's last
  image, and one without the white gets it from the correction above
  instead. The same when nothing was asked of the camera: a flash set to
  on or automatic (its light is not the viewfinder's), no automatic white
  settled yet, no manual white offered, or two photos in a row that did
  not take it. The `yuv` reply tells which: `white_by` (`camera`,
  `camera, some frames afterwards`, `afterwards`, `none`) and, from the
  engine, `white` with the gains `asked` and the share of the white seen
  in each frame (`taken`: about 1 taken, about 0 not, `null` cannot tell).

  The JP2's 26 mm has one, measured on four flat fields taken without the
  fix (a grey diffuser in daylight and in lamplight, a white wall, an opal
  plexiglass; 29 Nov 2026): the red centre removed (`strength=80 dark=350`; `strength=50` alone until
  patch 0727 left most of it in dark scenes), the
  picture warmed and a little magenta added (`warmth=20 tint=2`:
  red x1.10, blue x0.91, green / 1.02; the warmth chosen by eye under a
  warm lamp, 23 Dec 2026, `warmth=18` until patch 0717; `tint=4` until patch 0687: a white wall came out
  magenta in daylight indoors; `warmth=26 tint=2` until patch 0683), and half the vignetting evened out
  (`vignette=50 pivot=50`: the light falls to 57 % in the corners, so the
  centre is darkened by 0.2 EV and the corners brightened by 0.2 EV).
  The 18 mm has a white only (`warmth=-4 tint=2`), so that the two cameras
  match: without a white, neutral places of the same scene came out redder
  against blue, usually by a third to a half, on the 18 mm, under warm lamps and
  outdoors alike (nine daylight pairs and seven lamps, 23 and 24 Dec 2026;
  a 4000 K LED showed no gap). What remains varies with the scene, each
  camera's automatic white deciding on its own.

The shipped profile of the Xperia 10 III used `"streams": "exclusive"` on
both cameras until 0.3.9-495: the driver's deaths came from the binned
sensor mode, and `"fps_max": 30` alone now lets it take every stream (its
`_why` records what was tested); nothing to write on that phone.

### The cameras offered, and their order

- `"hidden": true` in a camera's `overrides` -- the app does not offer
  this camera (its camera button skips it); the CLI can still open it. For
  a camera that opens no session of ours (the Xperia 10 III's logical
  multi-cameras).
- `"camera_order": ["2", "0", "3", "1"]` at the top level -- the order the
  camera button goes through them: the ids listed first, in that order,
  then any other. The button cycles the back cameras by a tap and reaches
  the front one by a long press, each in this order.

Only ids the HAL lists count, so one profile serves a phone whose list
changes. The log says the list in force (`cameras offered (device
profile ...)`); without either key, the HAL's list as before.

The Xperia 10 III lists two cameras (0 main, 1 front) unless its three
back cameras are enabled: `multiCameraEnable=TRUE` in
`/vendor/etc/camera/camxoverridesettings.txt`, then the camera provider
restarted (or a reboot), as root (Jolla's help article:
https://docs.sailfishos.org/Support/Help_Articles/Camera/#multiple-cameras-of-xperia-10-iii):

    sed -i 's/^multiCameraEnable=.*/multiCameraEnable=TRUE/' /vendor/etc/camera/camxoverridesettings.txt
    killall /vendor/bin/hw/android.hardware.camera.provider@2.4-service_64

(FALSE to go back). It then lists seven: 0 main (27 mm), 1 front,
2 ultra-wide (16 mm), 3 telephoto (54 mm), 4 to 6 logical. Its profile
gives 2 and 3 `"fps_max": 30` (at 90 fps the ultra-wide's driver dies,
as the main one did), hides 4 to 6 and offers 16, 27, 54 mm, then the
front camera.

`rawfish-ir-cli streamtest ID` finds which combinations the camera survives
(five opens, a few seconds each, the last one RAW + viewfinder without JPEG;
the camera service is given up to 20 s to come back after a failure, and a
test it could not run is reported as untested) and ends with the override
lines to use, if any.

## 3. UI / UX preferences  (device-independent)

Menus, toggles, display choices. These belong to the Qt app, in its own file,
and are **never** mixed with sensor data. Changing phone must not change your UI
preferences, and changing UI preferences must not touch the hardware data. The
app keeps them in `~/.config/com.rawfish/rawfish-ir/rawfish-ir.conf` (and a few in dconf,
from its Settings page; `rawfish-ir.conf.readme` describes every key); the CLI
tool has no UI.

## Everything asked of the HAL is atomic

RAWfish-ir never drives a *grouped* control that reconfigures several things at once:
no scene mode, no effect, no global "auto" that overrides the atomic settings.
On open, every request is set to `CONTROL_MODE = AUTO` with `SCENE_MODE =
DISABLED` and `EFFECT_MODE = OFF`, so a scene or effect can never silently change
noise, edge, colour or exposure behind our back. Only atomic controls (noise
reduction, edge, white balance, exposure, ISO, focus) are driven and reported,
so every test says exactly what was applied. Scenes and effects are *listed* by
`caps`/`probe`; the app shows the scenes only if its Settings page asks
(off by default), and never uses the effects.

## Location

Following the Sailjail sandbox (which whitelists
`$HOME/.local/share/<OrganizationName>/<ApplicationName>` and sets
`XDG_DATA_HOME` inside the jail), the files live in:

    $XDG_DATA_HOME/com.rawfish/rawfish-ir/device-profiles/      (inside the sandbox)
    $HOME/.local/share/com.rawfish/rawfish-ir/device-profiles/  (fallback)

In a developer's build (`-DIR_DEV_ENV`) `INDRAW_PROFILE_DIR` overrides both;
the distributed binaries do not read it. The CLI tool reads
`XDG_DATA_HOME` first, which is what Qt's `QStandardPaths::AppLocalDataLocation`
resolves to, so the CLI and the app agree on the path.
