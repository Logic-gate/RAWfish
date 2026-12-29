# Changelog (AI generated)

Since 0.1.0 one version covers the library and the packages
(`rawfish-ir-version.h`, the spec); before it, the versions were the
engine's, with the app's and its "ui NN" badge alongside. Patch numbers
refer to the patch series the changes were delivered as (kept outside the
repository). Newest first.

## Known issues (as of 0.3.13)
- At high ISO the viewfinder can show a fine "maze" pattern. Not the
  MediaTek 3DNR (tested 21 October 2026: the setting is applied and
  changes nothing visible, docs/VENDOR-TESTS.md); the viewfinder's own
  noise reduction is the next candidate. Photos are not affected.
- The Xperia XA2 runs indRAW as a proof of concept (32-bit, 16:9
  sensor); RAW and Σ work there (tried 24 Nov 2026).

## 0.3.13 (beta) — HDR and Develop, each camera's white, the Rolapoid, 40 translations (patches 0636–0809)
- **Traditional Chinese** (patch 0809), for Taiwan and Hong Kong, which showed English: every language of Sailfish OS 5.2
  now has its text. Written by an AI from the simplified Chinese, with Taiwan's words; corrections are welcome.
- A review of everything since 0.3.12 (patch 0807). Phones that cannot take the ordinary JPG with the HDR photo
  (the XA2): TYPE says HDR, and no longer HDR + JPG. Develop: closed without a Save, it no longer moves the gallery
  to a photo taken just before it was opened. The user guide, the engine's reference and rawfish-ir.conf.readme
  brought up to date (TYPE's jpg+dng, the red centre by the light, what 0.3.13 resets).
- **HDR** (patches 0785, 0805): on or off, the six RAW frames always asked of the camera in one burst, no more
  one by one, so as to hold still for less time. A camera that does not give them is not asked again until it is reopened: they are then taken one by
  one, as before. HDR is no longer in simple mode.
- The menu always opens on its left end, Mode first, and no longer where it was left.
- **Gallery** (patch 0803): the app no longer freezes after each photo when its folder holds thousands of them
  (12 s for a user who saved to `~/Pictures/Camera`). The folder is read in the background, by the names alone,
  at the start and when the gallery opens; a new, deleted or renamed photo changes one line of the list
  (`docs/UI-NOTES.md`). The same photos are shown, in the same order. The package no longer needs Qt's
  folderlistmodel.
- **In the sun** (patch 0801): less red left in the centre of ordinary JPGs, HDR photos and DNGs (Jolla Phone 2,
  26 mm). The sun has the colour temperature of a cool LED but needs twice the correction; it is now told by its
  brightness (`android/sunlight.h`, `docs/LENS-SHADING.md`). Not with an exposure set by hand. In a DNG it is
  the gain map that changes, not the pixels, as before.
- **Ordinary JPG** (patch 0799): less of a green centre under LED lamps (Jolla Phone 2, 26 mm). The red centre
  it is corrected for comes with daylight, not with LEDs: the correction now follows the light, none under
  3600 K, in full from 5000 K, in the photo and in the viewfinder (`light=` in `jpg_colour_fix`,
  `docs/DEVICE-PROFILES.md`). In sunlight a little more red stays in the centre (8 % at most instead of 6).
- **Lens shading** (patch 0797): no more green centre in HDR photos and DNGs taken under LED lamps (Jolla
  Phone 2, 26 mm). The shipped map took them for filament bulbs, which need twice as much red at the edges;
  it now has an LED's measure. Under a real filament or halogen bulb the centre is about 10 % too red instead
  (`docs/LENS-SHADING.md`).
- The lens shading assistant no longer asks for the kind of light: it files the light under the temperature
  the camera sees, the one photos are matched by. The nominal ones it wrote before were off by up to 1000 K.
  The user's warmth and tint no longer weigh in the choice of a photo's map.
- Zebra and focus peaking are off at the start (patch 0795), to spare the battery; their buttons are where they
  were. To have them on again: Settings > Apps > RAWfish-ir. If they still come on, that page had kept them on:
  switch them off there.
- **Develop** (patch 0793): the viewfinder sleeps while a photo is open there, and wakes when it is closed.
  Its sensor, its light meter and its aids ran on behind the page and warmed the phone for nothing.
- HDR (patch 0791): the exposure is no longer learned from Develop's Saves, everything else still is. It
  depends on the scene: a dark room developed lighter made the next photos in the sun too light. It stays
  at `developExposure` of `[develop]`.
- HDR (patch 0789): no more cut edges nor small squares of another tone in the dark and even places of a
  photo taken by hand. A part of the picture with nothing but noise to go by was put at random by the
  alignment; it now follows the hand, as the parts with detail tell it. Patch 0783 had made this fault show.
  Fewer coloured specks along the edges too: a frame is taken or left for the four colours together.
- **39 languages** (patch 0787), the app, its Settings page and its launcher comment: those of Sailfish OS 5.2.
  English stays the default. Written by an AI, French apart: native readers'
  corrections are welcome (docs/TRANSLATING.md).
- HDR (patch 0783): cleaner deep shadows, no longer too dark: on two scenes of the JP2, 30 to 40 % less
  noise there. The camera says its sensor has no read noise, so the merge took that noise for movement
  and left the good frames out; it is now measured on the photo itself. The rest of the photo is the same.
- **Develop** (patch 0781): a zone's Luminosity no longer turns the tones round. Pushed far, Blacks made a
  black lighter than a shadow, Whites a white darker than a highlight; it now pushes the next zones'
  sliders, which come back with it until the finger is lifted. A photo opened with values further apart
  than that, or a raised Contrast, moves them too; a dot marks each tab concerned.
- **Develop** (patch 0781): the zones are those of the photo before Exposure. A window brought down by it
  still answers Whites, which had nothing left to act on.
- Screenshot (patch 0779): its flash covers the whole screen, so it shows in Develop and in the gallery too;
  it was on the viewfinder only.
- **Develop** (patch 0775): Haze removal acts on every photo. With a window or a sky at the sensor's
  limit it did nothing at all. It is now the one of the Filters panel, on the developed picture; so is
  the Filters' haze on the HDR photos.
- HDR (patch 0773): one press gives our ordinary JPG too, as without HDR, taken just before the six
  RAW frames; then the HDR JPG, `hdr` in its name, and in advanced mode its DNG. Frames and Sharpen
  are the ordinary JPG's again. The XA2 cannot take both: the HDR photo alone, as before.
- **The HDR photos learn your taste** (patch 0773): their JPG is developed with the mean of all
  you saved in Develop on HDR DNGs. The starting values count in it as three photos and fade
  as you go on. A line of `develop-values.txt` deleted is a Save forgotten; the file deleted, all is.
- Starting values (patch 0773): colder and sharper, exposure +0.3, contrast 10, temperature -6, tint -11,
  saturation 9, local contrast 16, sharpness 29 (new key `developSharpness`; the zones' keys take a
  sixth number, their sharpness). The menu's Sharpen column does not act on the HDR JPG: its look has its own.
- **Develop** (patch 0773): a DNG opened again starts from the values it was last saved with; the volume
  keys move the slider last touched (both together: a screenshot, as elsewhere); a small wheel
  turns while the picture is being made.
- **Develop** (patch 0773): Reset, and a double tap for one slider, go back to the starting values
  (`[develop]`); closed and opened again, the DNG has its last Save's. Compare: our ordinary JPG of the
  same shot, the starting values, the picture of now. The
  Blacks stop at 30 of 255 (45 before) and leave the shadows alone; the zones share a little
  more with their neighbours, 21 to 26 % (14 to 24 % before).
- Gallery (patch 0773): the preview of a DNG just taken could stay black, an HDR one above all: the
  gallery was not told that the DNG takes its JPG's name once that one is written.
- "HDR" on the shutter button is 20 % larger (patch 0773).
- The gallery says what each capture is, over it: YUV JPG, HDR DNG, JPG from HDR DNG... **Develop**
  is on the DNGs alone, as a Sailfish button (patch 0771).
- **Frames: auto** (patch 0771), the new default: our JPG merges 1, 2, 4 or 8 frames by the
  ISO, more on a noisy camera (measured on 54 of our JPGs; the JP2's 18 mm has five times the
  26 mm's noise at the same ISO: `jpg_frame_noise` in its profile).
- HDR (patch 0771): the JPG is developed from the six merged RAW frames, on every phone, with
  Develop's starting values (`[develop]` in rawfish-ir.conf); it was our ordinary JPG, taken before
  them. In advanced mode the merged RAW is kept as a DNG, and TYPE is greyed and says
  HDR + JPG; in simple mode, the JPG alone. The Frames column
  is greyed: HDR has its own six frames. "HDR" is written on the shutter button, in the theme's colour,
  no more in the viewfinder nor in the histogram, whose right bar stays faint.
- **Develop** rebuilt on darktable's formulas (patch 0771; docs/DEVELOP.md, checked against darktable
  itself): one known curve instead of our own tone mapping, which also brings back the sky.
  - Global: Exposure, Contrast, Temperature, Tint, Saturation, Local contrast, Sharpness, Haze removal;
  - Blacks, Shadows, Mids, Highlights, Whites, by each pixel's own brightness: Luminosity, Contrast,
    Temperature, Tint, Saturation, Sharpness. All the lights are covered, pure white too; 14 to 24 % of
    a zone is shared with its neighbours, 63 to 88 % before;
  - gone: Highlights darker, its texture, Blacks lighter, Shadows lighter;
  - a slider answers where it is drawn, and gives its last value at its end;
  - the app left and come back to, Develop is there again, its sliders where they were;
  - it always opens with rawfish-ir.conf's `[develop]`, whose values have new meanings: `developTemperature`
    replaces `developWarmth`; `developDarkerHighlights`, `developTexture`, `developLighterBlacks` and
    `developLighterShadows` are gone; `develop-values.txt` replaces `develop-looks.txt`;
  - the time and the "dark parts" are not shown any more.
- An HDR photo is now our own JPG, as without HDR, with its Frames column and its filters, and
  the merged RAW as a DNG of the same name (patch 0769); with the type DNG, the DNG alone.
  On a phone whose streams are exclusive (the XA2) the JPG is made from the merged frames.
  On a camera without RAW (the JP2's 18 mm) the HDR column is greyed and says why; it was
  hidden.
- **Develop** (patch 0769), new in the gallery, on any photo that has its DNG, HDR or not:
  - the photo is developed again from its DNG, with sliders under it: exposure,
    contrast, warmth, tint, saturation, highlights, local contrast, haze removal, and,
    in five tabs, the blacks, shadows, mids, highlights and whites each by themselves;
  - it opens about as our own JPG would be (measured on two of our JPGs and the DNGs
    of the same shots), or with the values the JPG shown was saved with;
  - **Compare**: the sliders' picture, the one it opened with, the photo's JPG if any;
  - **Save** makes a new JPG, `NAME_dev.jpg`, with the photo's date; the JPG and the DNG are
    not changed. Its values go in its description and in `develop-looks.txt`;
  - rawfish-ir.conf: the section `[develop]`, the values it starts from, as the
    sliders say them, replaces `[hdr]`, whose values are not carried over;
  - command line: `hdrload`, `hdrpreview`, `yuv NAME hdr=again`; `hdrlook` takes up to 36
    numbers.
- Our JPG's description may be 1800 characters long: it was cut at 400 (patch 0769).
- A shutter press made while a photo is being made waits for it, as before, but only
  one (patch 0755): the others are ignored, without vibration. They piled up and
  fired one after the other, with no way to stop them. The dots round TYPE now turn until
  all is written (with a DNG, they stopped as soon as it was, the JPG still to come).
- The Rolapoid's photos differ less in colour from one another (patch 0751):
  `variation` is 10 by default in rolapoid.conf (it was 20).
- The Rolapoid's scratches (patch 0749): fewer, and more varied, after real prints: fine
  short ones, long arcs, a fan, nicks, pits with a tail, hairlines; a few kinds on each
  photo, now and then none.
- The vibrations are 25 % longer by default (patch 0749): 50 ms at the release, 25 ms when
  TYPE changes (`vibrateShutterMs`, `vibrateTypeChangeMs`).
- A DNG with each JPG is chosen with TYPE (patch 0747): **jpg** or **jpg+dng**, kept
  from one start to the next; the switch of the Settings page is gone, your choice
  stays. The DNG alone is no longer a type (a Σ still gives one; so does a phone that
  cannot take both at once). Without RAW, TYPE is greyed, and a tap says "This
  camera can't make DNGs".
- The DNG saved with a JPG has its name and its description (patch 0747): the
  settings in the name (detailed log) were in the JPG's only, and the DNG had no
  description.
- The Rolapoid always goes to the wide camera, and back to the one before (patch
  0747): with a DNG asked for, it stayed where it was. Its photos are JPGs only.
  For comparisons, `rolapoidKeepOriginal=1` in rawfish-ir.conf saves the photo without
  it too.
- The detailed log, which also puts the settings in the photos' names, has one switch:
  the Settings page's (patch 0747). `detailedLog` in rawfish-ir.conf is gone.
- The app opened on a white page (patch 0745; since the keys' new names of 0737):
  two handlers of the interface had kept the former names.
- The launcher icon's shadow is softer and lighter (patch 0743).
- The Rolapoid turns the lens fix off, and back on afterwards if it was on
  (patch 0741).
- The size last chosen in 4:3 and in 16:9 is found again after a restart (patch
  0739): neither was in rawfish-ir.conf's table, so each start dropped them. Now
  `captureSize4_3` and `captureSize16_9`, in `[menu]`.
- rawfish-ir.conf put in order (patch 0737): each key's name says what a larger
  number does (`hdrDarkenHighlights`, `wbWarmer`, `peakingStrength`...), each
  is in the section it belongs to (new: `[jpeg]`), and rawfish-ir.conf.readme
  describes them. Your values follow by themselves at the first start.
  - `peakingStrength` and `zebraStrength`: 100 is the phone's own, more shows
    them more (they were tweaks where negative meant more; the JPG's zebra
    followed its own the wrong way round).
  - Gone from the file, nobody's to set: `awbMode`, `frameLatencyMs`,
    `sizeDefaultApplied`, `hwProbe`, `hwProbeGpuUsage`, `aidsGpu`,
    `jpgYuvFromLargestStream`; the CLI's `hwprobe` with them.
- One merge of the JPG's frames (patch 0737): "classic" is gone, with the Denoise
  column, the CLI's `nr=` and the device profiles' `jpg_method`; Frames is 1
  (no merge), 2, 4 or 8, each part of a frame aligned on its own. The device
  profiles' key is `jpg_merge_frames`.
- The white flash at the photo is one short flash (patch 0737): it faded out, which
  looked like a second one.
- Σ photos (patch 0735): the setting that took 2x or 4x the frames for less noise
  (`stackDenoise`, the CLI's `stk_denoise=`) is gone. For less noise, a longer Σ at
  a lower ISO. The PC scripts still read the files made with it.
- The filters' panel (patch 0733): the Colour filter (tables of yours, `.cube` or
  Hald images) is gone, with the CLI's `lut` and the example files.
  New order: Contrast, Saturation, Vibrance, Grain, Bleach, Vignette, Soft,
  Haze removal, Rolapoid, Toning, Split, Super 8, Leaks; the words of the
  squares all in one small size.
- The vibrance leaves the vivid colours alone (patch 0733): it still pushed
  strong reds, blues, violets and greens. Pale colours change as before.
- With HDR on, the zebra and the right bar of the histogram are faint, and
  "HDR" is written beside it (patch 0731): both show what is white in the
  viewfinder, of which the photo keeps up to 3 stops more.
- The launcher icon (patch 0729): a warmer green, shaded across its diagonal; a
  soft shadow under the sushi roll, which now stands out from it; the
  reflections on its ring and its eye face the same light.
- Our JPG on the JP2's 26 mm: the red centre no longer comes back in dark
  scenes (patch 0727). The camera makes it about three times stronger in the
  dark tones; it was corrected alike in all. The viewfinder follows. A
  device profile describes it with the new word `dark=` of `jpg_colour_fix`.
- The HDR photo, reworked (patch 0725):
  - its white is the one the viewfinder had; it used to follow the window
    during the shot, and the room came out orange;
  - two places equally lit are now treated alike whatever is around them: no
    more window frame darkened by its panes, nor soft patches on the walls;
  - dark parts keep their colour: a wooden floor no longer looks like charcoal;
  - no more grid on smooth, dim surfaces, nor in the DNGs, HDR or not (those
    taken before keep theirs);
  - its settings have their own section, `[hdr]`, in `rawfish-ir.conf`, read
    at each HDR photo (the app can stay open): `hdrLightenShadows`, `hdrContrast`,
    `hdrColourStrength` (30 is now as the camera's), and the new `hdrDarkenHighlights`,
    `hdrKeepTexture`, `hdrWarmer`, `hdrMoreMagenta`.
- The level, pointing down or up: the cross of the plumb mark no longer runs
  out of its circle (or its square) (patch 0723).
- The HDR photo of the JP2's 26 mm is as warm as the others (patch 0721): it was
  redder, mostly at the edges, and now takes 10 less of the camera's warmth
  (10 instead of 20). Its DNG too. While it is taken, the screen says "HDR:
  don't move, sailor!".
- Settings > Apps > RAWfish-ir ends with "About" (patch 0719): the version
  installed, and links to the source code and to the discussion on the forum.
  The README says that Sailfish OS 5.1 or later is needed.
- HDR (patch 0717): a new column of the camera's menu, on the cameras with RAW, in
  simple mode too. One press takes six RAW frames, five short for the bright
  parts and one longer for the dark ones, aligned and merged pixel by pixel,
  what moved being left out; a JPG developed from them, a DNG, or both. Off at
  each start of the app. `hdrLightenShadows`, `hdrContrast` and `hdrColourStrength` in
  rawfish-ir.conf set the JPG's look, `hdrShowInMenu=0` hides the column (an earlier
  build of 0.3.13 wrote that 0 itself: set it to 1 by hand). Tried on the
  Jolla Phone 2; not yet on the Xperia XA2.
- The JP2's 26 mm defaults to a warmth of +20 (patch 0717; it was +18). A phone
  where this camera was already opened keeps its value: "Back to the camera's
  default" on the Settings page takes the new one.
- The Rolapoid's picture lies under a clear film (patch 0715): it has buckled a
  little and reflects the light in soft straight streaks, it is finely
  scratched, and about one photo in eight has a fold across a corner, on the
  card too. Another for each photo; `reflections`, `scratches` and `folds` in
  rolapoid.conf, 0 for none (add them by hand to a file already there). In the
  photo, not in the viewfinder.
- The Rolapoid's cards keep their real cut around the picture (patch 0713): its
  irregular outline, its corners, the plastic's light rim, which the cards had
  lost. The card's shadow on the picture may follow a curve, and the two sides
  across from it swell, lighter towards the picture.
- The Rolapoid's picture looks set in its card (patch 0711): the card throws a
  soft shadow on it along two sides that meet, another corner, strength and
  width for each photo (`dark_edge` sets it with the dark line); and the cards
  whose paper darkened towards the picture, as if it lay on top, are shaded the
  other way.
- Build: the app did not compile in the SDK since patch 0707, a header's folder
  missing in `app/cardplace.h` (patch 0709).
- The Rolapoid's card is seen whole in the viewfinder, upright as in the
  photo, a real paper and its dark edge too (patch 0707): it was a plain colour
  above and below the square. The cards are a little darker, their relief three
  times stronger; `frame_colour` is `#DDD9CD` by default (a rolapoid.conf
  already there keeps its own). The wide camera is no longer zoomed.
- The Rolapoid's card is a real one's paper, with its relief and its dust: one
  of nine, by chance, in the colour `frame_colour` gives (patch 0705; the scans'
  photographers: CREDITS.md). A thin dark line runs between the picture and
  the card, never the same from a photo to the next nor from a side to
  another: `dark_edge` in rolapoid.conf, 50 by default, 0 for none.
- The Rolapoid turned off brings back the camera and the zoom of before it,
  unless another camera was chosen meanwhile (patch 0703).
- On the Jolla Phone 2 the Super 8 film moves in the viewfinder by default,
  with its grain and its light leaks (patch 0701); elsewhere it stays frozen on
  a moment, as before. `filtersAnimated` in rawfish-ir.conf: `default` (this),
  0 always frozen, 1 always animated. The default comes from the device
  profile's `film_animate`. A `filtersAnimated=0` written by an earlier build
  of 0.3.13 is kept: set it to `default` by hand.
- The Rolapoid turned on from a back camera goes to the wide one (the JP2's
  18 mm) (patch 0699); it can be changed after. In the
  filters' panel, "Haze" is now "Haze removal", as what it does.
- Documentation brought up to date after a review of the version (patch 0697):
  the ranges of `wb shift= tint=` (README), the filters' arrow and the name
  of the settings' reference, `rawfish-ir.conf.readme` (user guide), the tint
  button's step (UI notes). Nothing changes in the app.
- A new filter, Rolapoid (patch 0695): the photo as an old instant one, square,
  in its card, with blue milky blacks, cream whites, a soft lens and a
  development a little uneven, never twice the same. In the viewfinder: the
  square and its colours. Its settings are in a file of their own,
  `rolapoid.conf`, read again at each photo; one's own scanned cards can take
  the place of the plain one (docs/FILTERS.md). It and the Super 8 film turn
  each other off.
- Settings: "Back to the camera's default" takes the camera's current default,
  and the sliders follow what the app changed, even when the page stayed open
  while the app ran (patch 0691). It kept the values read when it was opened.
- What 0 means on a camera's warmth and tint sliders (Settings) can be moved
  by hand in rawfish-ir.conf (patch 0689): `whiteBaseWarmer` and `whiteBaseMoreMagenta`
  in its [camera_N], added to the sliders, 0 by default.
- The JP2's two rear cameras default to a tint of +2 (patch 0687): +4 turned a
  white wall magenta in daylight indoors.
- On the Jolla Phone 2's rear cameras the viewfinder shows each camera's white
  (Settings) as strong as the photo gets it (patch 0685): it drew about half of
  it, so that the photo came out warmer (a third more red against blue at
  +40). The photo is unchanged, except one the camera did not apply the white
  to (the flash), now corrected as strongly as the others. The device
  profile's `photo_white_effect`.
- The JP2's two rear cameras get matching default whites (patch 0683): warmth
  +18 and tint +4 for the 26 mm (it was +26 and +2), -4 and +4 for the 18 mm
  (it had none). Settings shows them on the sliders; at 0 and 0 the picture
  has the camera's own white. "Back to the camera's default" takes them on a
  phone where the cameras were already opened.
- At start, the previous white balance (measured, or the + and - buttons'
  warmth and tint) now stays, unless one taps the system's countdown "Tap to
  cancel the previous white balance", which brings the automatic one back (patch 0683). It went,
  unless one tapped a button to keep it.
- The warmth and tint buttons go further again (patch 0683): red/blue x7 or /7,
  as before the steps in percent (it was x2), and green x4 or /4. Holding one
  makes its value run, faster and faster. The tint's step is 1 % by default.
- The JP2's 26 mm defaults to warmth +26 and tint +2 (patch 0681; it was
  +30 and 0). A phone where this camera was already opened keeps its value:
  "Back to the camera's default" on the Settings page takes the new one.
- Changing camera puts the zoom back to 1x (patch 0679): it was carried to the
  other lens.
- On the Jolla Phone 2, each camera's white (Settings page) is now applied by
  the camera itself on our JPG (patch 0677). It was put on the finished
  picture, one factor per colour at every level: a coloured veil in the
  light tones, too little correction in the shadows. The photo's own
  requests now carry the automatic white's gains times the user's, before
  the tone curve, as a raw developer does; the warmth and tint buttons and a
  measured white multiply with it. The viewfinder's automatic white keeps running. Each frame is
  checked against the viewfinder's image: a camera that does not follow (or
  a photo with the flash) gets the white afterwards as before, but each
  level with the strength the tone curve calls for. The red centre, the
  vignetting and the viewfinder use the same better-dosed correction. The
  `yuv` reply says who did it (`white_by`, `white`). The two rear
  cameras were seen to follow; the front one was not measured.
  On the other phones, where it has not
  been tried, the camera is asked for nothing (the device profile's
  `photo_white_in_camera`) and only the better-dosed correction is new.
- Each camera's white on the Settings page (patch 0675): reported as not
  applied. The sliders now save while they move as well as when released,
  and push the value to the disk at once; the app reads it from a freshly
  opened settings file at each open of the camera, and logs what it read
  and when it was last edited ("# camera white: ..."). "Back to the
  camera's default" also moves sliders already touched.
- Haze removal, contrast, vibrance and saturation (patch 0671): four
  adjustments first in the filters' panel, on every JPG of ours. They are
  not laid over the finished picture as the filters are: they come right
  after the noise filters and the colour shading fix, before the lens fix,
  the sharpening, the table and the effects. Haze removal (0..100) by the
  dark channel method (He et al., 2009) and a guided filter; contrast
  (-100..100) on the brightness alone; vibrance and saturation (-100..100)
  stop where a colour would leave the picture's range. The slider of these
  three has 0 in the middle. The viewfinder shows them, the haze removal
  approximately (said in its note). Conf: [filters] filterHazeRemoval,
  filterContrast, filterVibrance, filterSaturation; `fx haze= contrast=
  vibrance= saturation=`; android/adjust.h, sailfish/adjust.c, tested by
  sailfish/tests/adjust_test.c. filtersShown goes back to its default (all)
  at the first start of 0.3.13, since the list of before would hide them.
- A JPG size larger than the RAW (the JP2's 50 MP, which the RAW stream
  cannot give) is no longer replaced by 12.5 MP after a visit to RAW
  (patch 0665): RAW runs at the RAW's size meanwhile and jpg comes back
  at the size chosen.
- A review of 0636–0665 (patch 0667): on the Settings page, "Back to the
  camera's default" now shows the camera's default warmth and tint (the
  app keeps the device profile's at each open of the camera): the sliders
  showed 0, and moving one before the camera opened again saved 0 over
  the default. Comments and texts tidied.
- snap is gone from TYPE (patch 0661): the light photo for utility shots
  (our processing at its defaults, about 2048 px wide; the camera's small
  JPEG where our image is not possible) is no longer offered, nor its
  rawfish-ir.conf key snapSize (dropped from the file at the next start).
  The app starts in jpg as before. TYPE now cycles DNG and jpg in
  advanced mode; where only jpg is possible (simple mode, a camera
  without RAW) the TYPE button is not shown. The engine's yuv option
  light=1 and the jpeg option label= went with it.
- The version 0.3.13 (patch 0659), the release of the builds that followed
  0.3.12 (0.3.12-637 to 0.3.12-657, each installed as 0.3.12-NNN). As at
  every new version, the app's first start sets the earlier configuration
  and device-profile files aside (~/.config/com.rawfish/rawfish-ir/backup-...);
  your settings are carried into the new rawfish-ir.conf, except our JPG's
  processing of each camera, which starts again at the new defaults, and
  the warmth shift and the warmth and tint buttons' steps, whose meaning
  changed (patch 0657).
- At the first start of 0.3.13 (a new version), the settings whose
  meaning changed in it take their new default instead of the user's old
  value, every other setting being carried as usual (patch 0657): the
  warmth shift (wbWarmer, now % of the red/blue ratio, was steps of 5 %),
  wbWarmthButtonStep (1 meant 5 %, now 1 %; default 2) and wbTintButtonStep
  (default 2, was 5). The log names them. app/conftable.h
  k_conf_reset_at_version, tied to the version (a later one carries them
  again). docs/USER-GUIDE.md "a new version".
- Each camera's white from the Settings page was never applied (patch
  0655): the engine told the app the camera's default ("wbbase") at the
  camera's open, before the app reads its stream, so the app never
  answered with the user's white. It is now told again with every
  "colourfix on|off", which the app sends at each start. Until then our
  JPG had the device profile's warmth (30 on the JP2's 26 mm), the DNG
  too, but no setting of the page.
- The cover (the app's tile on the home screen) shows the last JPG taken;
  it showed the oldest in the folder (its list was sorted the wrong way)
  (patch 0653).
- A new launcher icon (patch 0651): a sushi roll seen as a lens, on a
  green leaf in the Sailfish template's shape. Its art is kept at full
  size (app/icons/rawfish-ir-source.png) and scripts/launcher-icons.py
  makes the four sizes from it; scripts/make-icon.py, which drew the
  old one, is removed.
- Focus: changing camera always goes back to automatic focus (patch
  0649). A manual focus stayed manual, at 1 m on the new lens (its
  distance was not carried), and one left on the way through the selfie
  came back on the next camera. docs/USER-GUIDE.md "Focus".
- Filters: turning the Super 8 film off turns off with it the grain, the
  light leaks, the soft focus and the vignette, whatever their state
  before the film; their levels are kept (patch 0647). docs/FILTERS.md.
- Settings > Apps > RAWfish-ir (patch 0645): "White balance per camera",
  a folding block for each camera the app has opened, with its warmth
  and tint (-50..50 % by steps of 2) on top of the automatic white
  balance; seeded from the device profile's default at the camera's first
  open (JP2 26 mm: warmth +30), "Back to the camera's default" to take
  it again; applied at each camera open and when the app comes back to
  the front (dconf /apps/rawfish-ir/wb). "Zebra at start" and "Focus
  peaking at start", on by default, in simple and advanced mode alike
  (rawfish-ir.conf's zebraOn and peakingOn, the last state in advanced
  mode, are gone). The warmth and tint buttons step by 2 % (were 5 % and
  5 %): the warmth is now counted in % of the red/blue ratio (wbWarmer
  -100..100, wbWarmthButtonStep 1..10, default 2; wbTintButtonStep default 2;
  the engine's "wb shift=S" in %), and a negative step undoes a positive
  one. The start banner reads "Tap here to keep the previous WB".
  docs/USER-GUIDE.md, docs/UI-NOTES.md, docs/ENGINE.md.
- Each camera's white, in the engine (patch 0643): a warmth and a tint
  (-50..50 % each) on top of the camera's automatic white balance, which
  keeps running. The device profile's `warmth=` (and the new `tint=`)
  are the camera's default; the user's own (`colourfix base W T`, sent by
  the app from the Settings page, patch 0645) replace them. Applied to our
  JPG and the viewfinder whatever jpgColourFix says (the shading fix is
  the only part it switches), and now to the DNG too, as its as-shot
  white (AsShotNeutral divided by the gains; the pixels unchanged), so
  that a developer opens it as warm as our JPG. A negative warmth now
  undoes the positive one (-30 divides the red/blue ratio by 1.3). The
  JP2's 26 mm defaults to warmth 30 (red/blue +30 %; it was 11). At each
  camera open the engine tells the app the default ("wbbase").
  docs/DEVICE-PROFILES.md, docs/ENGINE.md.
- The starter override-hal.json (Settings > Apps > RAWfish-ir > "Create
  the device profile files", or rawfish-ir-cli probe) wrote the built-in
  defaults; read before the shipped device profile, they hid its measured
  values: on the XA2 the longest shutter fell back from 0.61 s to 1/2 s.
  It now writes the values in force, the profile's where it has one
  (patch 0641). An override-hal.json written before keeps its values:
  delete it and create the files again, or correct the key by hand.
  docs/DEVICE-PROFILES.md.
- The level, for shooting straight down or up (patch 0637): a second mark
  shows the point straight below the phone (a cross in a circle) or
  straight above it (a cross in a square), from the accelerometer's
  gravity vector at the image's scale; the lens points plumb when it sits
  on the centre cross (yellow per arm, green within 1°). Near plumb the
  readout gives the angle left (↓/↑ x.x°) instead of H and V. The
  horizon cross now moves the right way with the tilt: up when the back
  camera points down (it moved down), the other way for a selfie camera.
  docs/USER-GUIDE.md "The level", docs/UI-NOTES.md "Level" (patch 0639
  completes the docs: the button table, UI-NOTES, the ROADMAP's checks).

## 0.3.12 (beta) — filters (patches 0559–0635)
- The version 0.3.12 (patch 0635), the release of the builds that followed
  0.3.11 (0.3.11-559 to 0.3.11-633, each installed as 0.3.11-NNN; the
  last one published was 0.3.11-565). As at every new version, the app's
  first start sets the earlier configuration and device-profile files
  aside (~/.config/com.rawfish/rawfish-ir/backup-...); your settings are
  carried into the new rawfish-ir.conf, except our JPG's processing of
  each camera, which starts again at the new defaults.
- Filters: the panel's descriptions of the effects shortened (patch 0633).
- Our JPG on the JP2's 26 mm: the colour shading and vignetting fix. The
  camera leaves a red centre (+11 to +19 % red, fading out by half the
  radius), slightly green edges, and corners at 57 % of the centre's
  light. Half the red cast is removed, the whole picture is warmed by
  about 10 % to match the 18 mm better, and half the vignetting is
  evened out, the centre darkened by 0.2 EV and the corners brightened
  by 0.2 EV (as the DNG map's pivot). The viewfinder shows the same; the
  camera's JPEG and the DNG are not touched. Measured on four flat fields
  (a diffuser in daylight and in lamplight, a wall, a plexiglass). A
  device profile's `jpg_colour_fix` describes it per camera
  (docs/DEVICE-PROFILES.md); `[shooting]` `jpgColourFix=0` turns it off
  (the CLI's `colourfix on|off`). Our JPEGs keep slow colour changes
  more finely, so that such a gradient makes no rings (about 3 % larger
  files). The detailed log gives each photo's white balance (`awb`: the
  camera's gains, colour temperature and tint) (patches 0617, 0625, 0627,
  0629, 0631).
- Filters: a tap on a square that is not the chosen one chooses it (its
  slider shown) and turns it on if it was off, but never off: a second
  tap turns it off (patch 0623).
- Filters: turning the Super 8 film on sets the rest of its look -- the
  grain (3200, 60 %), the light leaks (100 %), the soft focus (50 %) and
  the vignette (80 %) -- each to change or turn off after; the film has
  no grain of its own (patches 0607, 0619, 0621).
- Filters: the film grain made as a film's -- grains sown at random, of
  varied sizes, faint in the blacks, a little coloured on a coloured
  picture -- its size chosen as a film's speed (100, 400, 1600, 3200
  pushed; `filterGrainSize`). The picture under it is softened by about
  the grain's size, whatever its strength, so no detail finer than the
  grain shows. The slider's 100 % is a moderate grain. With the soft
  focus on too, the viewfinder now shows both, as the photo does (patches
  0611, 0619, 0621).
- Filters: the sepia is one of the toning's toners (the first, by
  default), no longer its own square (`filterSepia` gone; the CLI's
  `toner=sepia`) (patch 0611).
- For maintainers: `scripts/jpg-shading-measure.py` measures the colour
  drift and the fall of the light left in our JPG across a uniform
  surface, from flat-field photos, as maps and a radial profile, and
  prints the words a device profile's `jpg_colour_fix` takes
  (docs/LENS-SHADING.md) (patches 0615, 0631).
- Filters: `[filters]` `filterShown` chooses the effects the panel shows
  (all by default); one left out stays off (patch 0613).
- docs/FILTERS.md says what exists, no more what may come: the list of
  steps without its open ones (patch 0605).
- Filters (patch 0603; built on a branch, patches 0571-0601;
  docs/FILTERS.md): looks for our JPG, shown in the viewfinder as the
  photo will get them. A swipe from right to left inside the image pulls
  in the filters' panel: small squares for the effects, a tap turning one
  on or off, and a vertical strength slider (a swipe to the right leaves
  only the slider at the image's edge, another closes it). The effects:
  a colour table of yours (`.cube` or Hald CLUT `.png` files in
  ~/.config/com.rawfish/rawfish-ir/luts/; three examples are put there:
  desaturate, oversaturate and a neutral Hald to start one's own from),
  toning (sepia, selenium, blue, copper, green, platinum), split toning
  (four pairs of hues), bleach bypass, vignette, film grain, soft focus, a
  Super 8 film (its colours, flicker, grain, scratches, dust, a hair, the
  gate's frame; vertical as the photo is held) and light leaks. The
  grain, the Super 8 film and the leaks are held still in the viewfinder,
  a new moment each time they are turned on, and the photo shows what the
  viewfinder showed. A small dot at the image's top-right corner while a
  filter is on. The effects start off at each start of the app, their
  levels kept; the photo's description (and, with the detailed log, its
  file name) names them. Only our JPG: not snap, the camera's JPEG or a
  DNG. The CLI: `lut` and `fx` commands (-h).
- Lens fix: measured lens profiles for the Xperia XA2's two cameras and
  the Xperia 10 II's four, with a new device profile for the 10 II (its
  models, camera order, no notch); the JP2's 18 mm measured again (33
  photos, 3.8 px RMS). By Matko Jun (GitHub PR #44, patch 0595). The Lens
  fix column now shows on those phones, off by default.
- Menu: the settings band reopens where it was left (while the app runs),
  no longer on its left end (patch 0575).
- Texts: a long name at the top of the menu (the value under the finger)
  no longer runs off the screen: it wraps, on up to three lines, and gets
  smaller if need be. The same for the lines said over the viewfinder
  (notices, the touch rule, the camera's start or error, the white
  balance, storage, RAW failed, device profile, Σ): wrapped within the
  image (patch 0573).
- Menu: the settings band moves only sideways and stops at its ends (it
  floated under the finger, every way and past its ends); a swipe up on
  it, on a button too, still closes the menu. The menu's peek at the start
  (it came down a little and went back up) is replaced by swipe handles:
  an arrow at the top of the image for the menu, one at the left for the
  gallery, each with "swipe" and its name in turn, until it has been used
  once (`menuDiscovered`, `galleryDiscovered`) (patch 0569).
- Focus: held for every series, whatever the speed: our JPG of several
  frames, the camera's burst and the bracket x3 / x5 / x7 in jpg (until now
  only from 1/4 s). The continuous autofocus could move the lens between
  the frames (an 8-frame JPG at 1/33 s on the JP2). The camera's burst now
  takes the viewfinder's focus, as our JPG does. Docs: how long a JPG of
  several frames takes at 50 Mpx (patch 0567).
- Docs: the roadmap's notes on the branches trimmed (patch 0565).
- Lens fix: kept per camera (its `[camera_N]` section, `lensFix`), on by
  default on the JP2's 18 mm and off on its other cameras (the device
  profile's `lens_fix_default`; the menu's green ring). A new version keeps
  it. Its two icons in the menu no longer stay blank now and then (patch
  0563).
- The lens distortion fix, by Matko Jun (GitHub PR #43, patch 0561).
  Straight lines stay straight (docs/LENS-DISTORTION.md): a new column of
  the pull-down menu, "Lens fix" (on by default on the JP2's 18 mm, off
  elsewhere: patch 0563 above), corrects the lens distortion in the
  viewfinder and in every JPG, with the camera's measured lens profile. It
  shows most on the JP2's 18 mm, whose edges and corners bend strongly;
  the 26 mm and the front camera bend less. Measured: the
  JP2's three cameras, the Xperia XA2's two and the Xperia 10 II's four
  (with a new device profile for the 10 II); on a camera without a
  profile nothing is corrected, and the menu says so; on a phone with
  none (the Xperia 10 III today) the column is not shown. DNGs are never
  touched. The picture is cropped by 1 to 3 % (no empty corners), the
  viewfinder showing exactly what the photo will; a touch on the corrected
  viewfinder focuses where the finger is.
- How each photo is corrected: our JPG after the merge and the noise
  filters, before the sharpening, compressed once (its Exif Software says
  "lens corrected"); the camera's JPEG (bursts, brackets, the camera's JPG)
  decoded after it was written, corrected and compressed again, its Exif
  kept and a new thumbnail made -- the gallery sees the file once it is
  final. In a series (a bracket, JPG + DNG above all) the camera's JPEGs
  are corrected after the last shot, so the shots stay as close together
  as without the fix; a JPEG the driver turned upright is corrected as it
  is (the remap turned along, no rotated copies: some five times faster
  on 50 MP). The viewfinder is drawn corrected by the GPU (a grid of 32 x 24
  cells, the zebra, the peaking and the magnifier along), with the zero
  copy kept.
- One profile per camera serves every format and size (4:3, 16:9, 12 and
  50 MP, the viewfinder at any zoom): distortion_<maker>-<model>_cam<ID>.json,
  shipped in /usr/share/rawfish-ir/lens-distortion/, a user's own in
  device-profiles/lens-distortion/; a device profile may name one file for
  every model name of a camera module ("distortion_file", as
  "shading_file").
- For maintainers: `scripts/lens-calibrate.py` measures a camera from
  photos of a printed chessboard (OpenCV, on a PC) and writes its profile,
  with the error of the fit and how precisely the corners were found;
  docs/LENS-CALIBRATION.md says how, step by step. `rawfish-ir-cli lensfix
  PROFILE IN.jpg OUT.jpg [rot=..]` corrects a JPEG without a camera, on the
  phone or a PC. The CLI takes `--lensfix on|off|FILE` and the `lensfix`
  command.
- A session that fails to start (e.g. a RAW size the camera does not list)
  ends the engine at once, with no thread left running: the stdin watcher
  now starts only once the camera is open. Such a failed start with --log
  was seen to crash on the way out (exit 139; patch 0559).

## 0.3.11 (beta) — a lighter viewfinder (patches 0431–0557)
- The version 0.3.11 (patch 0557), the release of the builds that followed
  0.3.10-520, the last one published: 0.3.10-524 to 0.3.10-555, listed
  below (each was installed as 0.3.10-NNN). As at every
  new version, the app's first start sets the earlier configuration and
  device-profile files aside (~/.config/com.rawfish/rawfish-ir/backup-...);
  your settings are carried into the new rawfish-ir.conf, except our JPG's
  processing of each camera, which starts again at the new defaults.
- New JPG defaults, judged on the phone (patch 0555; device profiles): the
  JP2's 26 mm and every camera of the Xperia 10 III take 2 frames merged by
  tiles, colour NR 3, no moiré filter, Luma NR 2 and sharpen 2; the JP2's
  18 mm 4 frames merged by tiles (classic until now), colour NR 2, Luma NR 2,
  sharpen 3; the JP2's front camera and the Xperia XA2 (slow to merge by
  tiles) the app's own (classic of one frame, colour NR 2, sharpen 3).
  A new version applies its own: our JPG's processing of each camera (the
  [camera_N] sections of rawfish-ir.conf: denoise, frames, colour NR,
  moiré, Luma NR, sharpen) is not carried into the new version's file but
  starts again at "default" (the log says how many went back); every other
  setting is carried, as before. A build of the same version (a patch)
  keeps them all.
- Tests of 26 Nov 2026 (patch 0553):
  - with "JPG +DNG" (Settings: a DNG with each JPG) a bracket gives the
    camera's JPEG series, then the same series again as DNGs; it gave the
    JPEGs alone. Two series one after the other, not each shot as both: our
    own JPG of each shot would have spaced the shots by its processing,
    about 1 s each (an estimate; in the logs a HAL burst x7 took 0.7 to
    0.9 s in all);
  - the tile merge's "Per frame" (each frame 1/2 or 1/4 of the pose, the ISO
    raised to match) is removed, everywhere: the menu column, the
    `jpgTileSplit` key of each `[camera_N]` (dropped from rawfish-ir.conf at
    the next start), the device profiles' `jpg_tile_split`, the command
    line's `split=`, the engine's. At the sensor's highest ISO the ISO could
    not be raised: the Xperia 10 III's telephoto at ISO 1159, its maximum
    1163, gave frames 2 and 4 times dark (log of 26 Nov 2026, 17:43); and it
    gained nothing measured. The caps' `jpg_default=` has seven fields;
  - a burst (the camera's JPEG burst, our JPG of several frames) and a stack
    wait for the focus first, as a single photo does: a manual distance or
    a held lens until the lens is settled there, a continuous focus caught
    searching until its search ends (focusScanWait). They started at once:
    on the Xperia 10 III a bracket x7 taken just after the camera started
    ran while the lens went to 0.19 m ("moved 5.032 during the photo");
  - the wait for a manual distance before a photo is 2 s at most (1.2 s);
    a lens already in place costs nothing;
  - the detailed log traces the exposure: an `ae trace` line at each change
    of the HAL's pair (more than 3 %) or of its AE state, of the pair the
    wheels show, or of the viewfinder's mean (more than 5 %), with the
    time and the light the pair takes in, in stops -- for the JP2's 18 mm,
    whose exposure and wheels pump (as in Jolla Camera): whether it is the
    HAL's AE, our wheels, or the image;
  - the JP2's 18 mm's JPG defaults (its device profile): classic, 4 frames,
    colour NR 2, moiré off, Luma NR 2, sharpen 3;
  - TYPE says DNG for the RAW, "JPG +DNG" with a DNG with each JPG;
  - the bracket of three shots at the same exposure is "0x3" in
    rawfish-ir.conf, as 0x5 and 0x7 (it was "0"; an old 0 is read as 0x3);
  - rawfish-ir.conf.example is now rawfish-ir.conf.readme (the .example
    removed at the start): it cannot be used as a settings file, so it is
    plain text to read -- no ';' before every line, an empty line before
    each key;
  - the log's "N value(s) carried" for a new rawfish-ir.conf counts only the
    values the old file had (a camera's key absent there, at its default,
    was counted too).
- Our JPG's processing is kept per camera, and rawfish-ir.conf is sorted
  into sections (patch 0551).
  - Per camera: the denoise method, the frames merged (classic and
    tiles), the pose per frame, Colour NR, Moiré, Luma NR and Sharpen. A
    choice made in the menu on one camera stays on that camera; each
    camera starts from its own defaults, its device profile's (new
    per-camera keys `jpg_method`, `jpg_frames`, `jpg_tile_frames`,
    `jpg_tile_split`, `jpg_colour_nr`, `jpg_moire`, `jpg_luma_nr` --
    `luma_nr` renamed -- and `jpg_sharpen`), else the app's (classic, 1
    frame, 2, 0, 0, 3), marked by the menu's green rings. snap takes the
    camera's defaults (it took the app's). The caps line gives them
    (`jpg_default=`, instead of `luma_nr=`), the log says them at each start.
  - rawfish-ir.conf in sections: [menu], [shooting], [viewfinder],
    [white_balance], [lens_shading], [kept], [advanced], [internal], and one
    [camera_N] per camera with its eight JPG keys ("default", or a choice),
    written the first time the camera is used. The file is written by the
    app in alphabetical order, without comments, as before.
  - Every key is written down once, in the app (app/conftable.h): its
    section, its default, the values it takes, its text. The app no longer
    reads any file to know them: rawfish-ir.conf.example is written from
    that table at each start, a reference for the user that nothing reads
    (it is no longer in the package; the device profile's example still
    is). It says that its values are the defaults and that the real file is
    in alphabetical order.
  - A new version carries your settings: the earlier rawfish-ir.conf still
    goes to the backup folder, but its values are copied into the new file
    (a key the version no longer has is left out, a value it no longer
    allows takes its default; the log says how many were carried). Until
    now a new version started from the defaults.
  - A file of before the sections is copied to a backup folder
    (backup-before-sections-<date>/) and rebuilt from that copy, every
    value kept; its one-for-all JPG keys become each camera's choice,
    whatever their value ("auto", the luma's word until now, becomes
    "default"). At each start, a key the table does not have, or one in
    another section than its own, is dropped.
  - check-host.sh: a host test of the table (every default passes its own
    check, the example reads back as the table) and a check that every key
    the interface uses is in it.
- Review of the patches since early November (patch 0549):
  - our JPG of 8 frames takes the menu's white balance on all of its
    frames: it was written into the first four burst requests only, so on
    the Xperia 10 III (which applies each request's own settings) frames 5
    to 8 kept the automatic white;
  - our JPG taken with the flash says in its Exif whether the flash fired
    (it said "not fired" since the flash was given to our JPG, 0.3.8);
  - with split=2|4 (nr=tiles), a frame whose time had to be clamped to the
    sensor's range keeps its brightness (its ISO came from the photo's,
    not the frame's: 2 or 4 times dark);
  - a focus point removed is removed from our JPG's request too (it kept
    the old point's zone);
  - a DNG asked with a JPG whose burst was refused before the capture is
    no longer written with the next JPG;
  - the "check" histograms of the detailed log are read under the lock
    their threads write them with;
  - the Settings page and the user guide describe the switches as they
    are (the JPG processing columns, the DNG with each JPG, the detailed
    log, the reset; the scenes and viewfinder-processing switches, gone,
    are no longer listed); comments tidied.
- A photo not saved is said on the screen (patch 0547): a red box in
  the middle, "Photo NOT saved: storage full" when the memory is full,
  otherwise "Photo NOT saved" and the engine's reason; at the top a line
  when less than 300 MB are left where the photos go. A failed photo was
  seen only in the log. The JPG's write error now says its reason
  (ENOSPC: "No space left on device").
- The white flash of our JPG of several frames comes when the sensor has
  taken the last frame, not once the frames are copied: about 1 s sooner
  with 8 frames on the JP2 (0.3 s of exposures, 0.9 s of copies).
- A touch on a point while a focus search still runs works: the engine
  now cancels the search and waits for the HAL to show it ended (at most
  0.4 s) before starting the new one. Both sent at once, the JP2's HAL
  started the second search and never ended it, eight times out of eight
  (log of 25 Nov 2026).
- The first photo of a session no longer says "lens NOT SETTLED" in the
  log when no distance was waited for (0542).
- A fluid viewfinder at 1/4 s and 1/2 s, and at most 1/15 s chosen by the
  app (patch 0545). A speed set by hand from 1/4 s is now previewed as a
  Σ is: one frame of the same exposure (time x ISO), 1/10 s by default
  (`sigmaPreviewFps`), the ISO raised to match -- 1/4 s at ISO 100 shows
  as 1/10 s at ISO 250. It used to show the real time, 2 to 4 frames a
  second. The same look, a little more noise in the viewfinder only; the
  photo keeps the wheels' pair, and in speed priority the free ISO is
  worked out through the same rule as for a Σ. Faster speeds are shown as
  before. And in ISO priority the speed the app chooses goes no longer
  than 1/15 s: in the dark (a pocket, a hand or a sleeve over the lens,
  the phone face down) it went to 1/2 s, the viewfinder then at 2 frames
  a second and slow to come back when the light returned. Longer speeds
  are set on the wheel.
- The focus can no longer move during a long exposure, and a manual
  distance waits for the lens properly (patch 0542). From 1/4 s, for
  a burst of such frames and for every Σ, a continuous autofocus is
  held at the lens position of the release, on the viewfinder and on the
  photo, then given back: on the JP2 a 30 s RAW in continuous AF could
  have its lens moved by the viewfinder's AF (log of 24 Nov 2026). The
  wait for a manual distance now asks the lens to be stationary, at the
  same position on two results in a row and within 0.05 of the target in
  the HAL's units; it was 0.5, on the JP2 the whole way from infinity to
  about 1.8 m, so a lens stopping short could pass at close range. Not
  settled within 1.2 s, the photo is taken as before, and the log says so.
  Each photo now writes two "lens" lines in the log: where the lens is,
  whether it moves, and how far it went during the photo.
- The log line "exposure carried to camera N" names only what is given
  back on the new camera (patch 0539): an automatic ISO or speed is
  logged as "auto", no longer as the camera's minimum ISO or "speed 0 ns",
  which looked as if a manual value had been carried. Nothing else changes.
- The Xperia 10 III's JPGs get the luminance filter at level 2 by default
  (patch 0537), 1.5 times the noise: level 1 left too much grain at ISO
  1000 on the phone. Its device profile's luma_nr goes from 1 to 2; a
  level picked in the menu stays.
- A luminance noise filter for our JPG (patch 0535), the menu's "Luma NR"
  (0 off, 1..3) in the JPG processing columns, rawfish-ir.conf
  jpgLumaNoiseFilter (auto = the camera's default). Until now the grain was
  only reduced by merging frames, never smoothed, to keep the detail: that
  was enough on the JP2 (its 12.5 MP binned by the 50 MP sensor), not on the
  Xperia 10 III, whose JPGs were grainy at ISO 1000 even from 4 frames. The
  filter runs after the merge, on the grain that is left, and before the
  sharpening: each pixel is averaged with its 5x5 neighbours that differ
  from it by less than 1, 1.5 or 2.2 times the noise measured on the frame,
  so that edges and textures stronger than the grain keep their pixels (not
  the cameras' "watercolour"). Default from the device profile ("luma_nr"):
  1 on the 10 III's four cameras, 0 elsewhere, so the JP2's and the XA2's
  JPGs do not change. Its level is in the Exif and XMP description and, with
  the detailed log, in the file name (_luma1); the photo's reply gives the
  noise it measured and its time.
- Σ with a bracket chosen no longer restarts the camera over and over
  (patch 0533; Xperia 10 III, log of 24 Nov 2026). Choosing a Σ speed
  sets the type to raw, which restarts the engine; a fresh engine shows
  its own automatic exposure for its first moments, so Σ looked
  unselected, the type went back to jpg, and with a bracket chosen jpg and
  raw have different streams (since patch 0529): another restart, Σ again,
  and so on every two seconds. Whether Σ is chosen is now read, until the
  new engine has taken the user's exposure back, from the values kept from
  the engine before. Without a bracket jpg and raw share one session, which
  is why the JP2 and the XA2 did not show it.
- The camera comes back after a bracket on the Xperia 10 III (patch 0531;
  log of 24 Nov 2026). Closing a session that held the camera's JPEG
  stream (a bracket, the HAL JPG) takes its camera driver up to 1.1 s, and
  for up to 6 s after it the camera service lists no camera: the next
  engine failed at once ("unknown camera id"), the app's three restarts
  went by within those seconds, and the viewfinder stayed on "engine
  stopped" until a camera change; on the way our JPG had fallen back to
  the camera's (two failed starts with our YUV). The engine now waits, before
  opening, until the camera is listed again (at most 10 s, checked every
  250 ms; the log says how long), and stops waiting as soon as the app
  writes to it or goes away. A camera listed at once costs one lookup: the
  JP2 and the XA2 open as before.
- A bracket in JPG opens on the Xperia XA2, and the camera button no
  longer goes to a camera that is not there (patch 0529; log of 24 Nov
  2026). A bracket asked the camera for its JPEG stream beside our YUV and
  the RAW, four streams with the viewfinder, which the XA2's camera
  refuses: the engine failed twice, then our JPG fell back to the camera's
  until the next camera change. A bracket now takes the camera's JPEG in
  place of our YUV (it never used the YUV: a bracket's photos are the
  camera's JPEGs), three streams as for the camera's JPG; the JP2's
  brackets are the same photos. And while no session had opened, the
  camera button guessed the ids 0, 1, 2 and went to a camera 2 the XA2
  does not have; it now takes the list the last session gave (kept in
  rawfish-ir.conf, knownCameras and knownFacing), or 0 and 1 before any.
- The img_transport branch is now main (patch 0528). Its work since 0.3.9
  comes in, listed below with that branch's patch numbers: the viewfinder
  without copies (the camera's buffers drawn by the GPU as they are; any
  failure falls back to the YUV pipe, and rawfish-ir.conf
  `viewfinderZeroCopy=0` turns it off), the viewfinder's YUV converted on
  the GPU, the zebra and the peaking drawn by the GPU, the tile denoise for
  hand-held JPGs, brackets of five and seven frames, the photo's settings
  in its Exif and XMP, the display kept on while the viewfinder is used,
  and the figures for comparisons in the log (statsLog). Everything main
  had since (up to its patch 0524) was already in the branch. Tried on the
  JP2, the Xperia 10 III and the Xperia XA2 (the viewfinder without copies
  works on the three).
- Command line: `raw ... vres=KEY,...` (patch 0470), a diagnosis. The
  reply gives the photo result's own values for up to 8 chipset keys that
  only a result carries, such as the gain the sensor really applied: to
  learn whether the JP2's frames from 0.6 s are twice as bright by a
  hidden gain (docs/measurements/jp2-shutter-ceiling.csv).
- Black icons, and now text in white blocks, after the app was in the
  background (patch 0462). The scene graph can lose its GL context there
  and make a new one; the zero-copy imports kept their texture names from
  the old one, and the next engine restart deleted those names -- by then
  Qt's own textures in the new context (the icon atlas, the glyph cache).
  The imports now belong to their context: dropped with it, and only
  forgotten (never deleted) when another context is current. The YUV
  planes' and the aid maps' textures likewise. 0459's unbinding of the
  camera buffer after its draw is taken out again: it was not the cause.
- The photos with the detailed log on are seen again (patch 0454): 0446
  put the settings at the end of the file name, after the milliseconds,
  and the app's gallery and cover look for names ending in `_<ms>.jpg`:
  the photos were on the disk and in no gallery. The settings now follow
  the prefix: `photo_tiles4-half_1-48s_iso2920_col2_moire0_sharp3_20261115_175005_717.jpg`.
- The tile merge aligns by tiles (patch 0453): "Denoise: tiles" now does
  what it says. Each frame is cut into tiles of 64 pixels (128 on an
  enlarged 50 MP frame), each aligned on its own around the frame's
  global shift -- reduced 4 times (8) within +-4 steps, then down a
  pyramid to full size; a tile with too little detail, or no clearly
  better match than the global shift, keeps it, and a 3x3 median removes
  a stray tile. The shift is interpolated between tile centres and
  rounded per pixel (no seams, no resampling blur); the classic merge's
  rejection of what moved follows. On frames turned 0.4-0.8 degrees (3-7
  pixels at the corners) the corner's error against the clean scene goes
  from 6.3 (classic: worse than one frame, 4.7, the corners blurred in)
  to 2.6, the middle from 3.1 to 2.6; frames only shifted give the
  classic image exactly. Cost on a 2-core host, 12.5 MP: 4 frames +0.34 s
  aligning and +0.14 s merging (8 frames +1.1 s and +0.4 s). The report
  gives each frame's share of tiles moved (`tiles_moved_pct`).
- The photo's settings written out (patch 0446). Our JPGs carry a
  sentence -- "4 frames of 1/48 s at ISO 4428 (each 1/2 of the pose),
  merged by tiles; colour NR 2, moire 0, sharpen 3" -- in ImageDescription,
  UserComment and an XMP dc:description, which desktop viewers show (the
  Sailfish Gallery shows none of them, nor the ISO: checked, the indexer
  has `nmm:isoSpeed`, the Gallery's details do not list it). ExposureMode
  says auto unless the pair was set by hand (a burst set "manual" on
  every frame). With the detailed log on, the file name carries the
  settings too: `photo_tiles4-half_1-48s_iso4428_col2_moire0_sharp3_..._717.jpg`,
  the only free text the Gallery shows.
- Two denoise methods for our JPG, chosen in the menu (patch 0445): a
  Denoise column, classic or tiles, shows the chosen method's columns.
  Classic: 1, 2, 4 or now 8 frames. Tiles: 2, 4 or 8 frames and the pose
  per frame (1, 1/2, 1/4: each frame shorter, the ISO raised to match).
  In this patch the tile method still merges as the classic one (the tile
  alignment came in 0453); the split and the 8 frames work already. The
  engine: a YUV burst of up to 8 frames, `indraw_set_yuv_split`, the copy
  time in the report (`ms.copy`, `ms.copy_max`). The CLI: `yuv n=1..8
  nr=classic|tiles split=1|2|4`, the method and split in the report and
  the Exif Software line. The controller: `sh ... frames=1|2|4|8 nr=tiles
  split=N`. Settings keys `jpgNrMethod`, `jpgTileFrames`, `jpgTileSplit`;
  `jpgFrames` takes 8. docs/ROADMAP.md: the noisy Σ at a low ISO, to
  measure.
- The same-exposure bracket in five or seven frames as well as three
  (patch 0444). The Bracket column offers x3, x5 and x7: in JPEG one
  burst of 3, 5 or 7 frames (the engine took up to 8 already), in raw as
  many shots in turn. The interface sends `bracket=0 bracket_n=5|7` (an
  older interface: three, as before); the ±N EV bracket stays three
  exposures. Settings key `bracket`: "0x5", "0x7" added.
- The display stays on while the viewfinder is used (patch 0443): it
  went to sleep after the system's delay with the viewfinder running (only
  a Σ kept it on). Now kept on until 5 minutes without a touch --
  rawfish-ir.conf `screenOnMinutes` (0-60, 0 = the system's delay;
  applied when the file is saved). docs/ROADMAP.md: the measurements of
  0441 and 0442, and the branches: `main` stays as released for now,
  `img_transport` (with `zero_copy` merged into it) is the development
  branch.
- Branch `zero_copy`: with zero copy, the zebra and the peaking are drawn
  by the GPU straight from the engine's values (patch 0442): the two maps
  go up as small textures when they change and a shader draws the
  stripes and the marks -- the app no longer builds and uploads an image
  each time (~20 points of CPU at 15 a second, measured). The same
  picture as before, pixel for pixel; the RAW zebra keeps the former way.
  rawfish-ir.conf `aidsGpu=0` brings the former way back, to compare
  (applied when the file is saved).
- Branch `zero_copy`: the peaking's maps faster in the engine (patch
  0441). Measured with 0440, a set of the aids' maps took ~14 ms on the
  phone whatever the copy: the work itself. The Laplacian is now worked
  out a few rows at a time (they stay in the cache) in loops the
  compiler turns into vector code: 2.4 times faster on a desktop with
  the NDK's compiler, the same values (checked against the interface's
  arithmetic, every cell). docs/ROADMAP.md: 0440's measurements
  (`aidsEvery=2`: app + engine 75 % against 111 % for the YUV pipe, the
  battery -20 %; kept as the default).
- Branch `zero_copy`: the aids with zero copy, lighter (patch 0440).
  Measured with 0439, both aids cost the engine 31 points of CPU and the
  frame 17 ms of latency: it read the camera's buffer byte by byte, slow
  memory for the CPU. Now it copies the planes in one block per row
  first, sends the frame before working out the aids' maps (the overlay
  follows a few ms later), and works them out on one frame in N:
  rawfish-ir.conf `aidsEvery` (1-4, default 2: 15 a second at 30 fps,
  applied when the file is saved), the app redrawing the overlay at that
  pace. The "viewfinder pace" line gains `aids_ms`, `aids_max_ms` and
  `aids_fps`. Engine command `vf aids N [EVERY]`.
- Branch `zero_copy`: the zebra and the peaking keep the viewfinder in
  zero copy (patch 0439). They used to switch it to the YUV pipe (+18
  points of CPU in the app, +10 in the engine, measured); now the engine
  sends, with each frame, the values the aids compare with their
  thresholds, worked out on the full frame and kept per 2x2 cell (new
  SF2A packet, engine command `vf aids N`): the same decisions, on cells
  of 2x2 pixels -- the peaking and the zebra a little blockier, never
  more or less sensitive. Only the maps of the aids switched on are sent
  (~0.3 MB a frame each). An engine without them: the YUV pipe, as
  before. rawfish-ir.conf is now read 300 ms after the last change: kate
  saving over sshfs empties the file first, and that empty file was read
  as the defaults (viewfinderZeroCopy=1) for a moment. docs/ROADMAP.md:
  the zero-copy measurements (CPU -44 % in the app, -41 % in the engine
  at the same frame rate) and the larger viewfinder put later.
- Figures for comparisons in the log (patch 0438): rawfish-ir.conf
  `statsLog=N` writes a "# stats" line every N seconds with the
  viewfinder's mode and frame rate, the CPU (100 % = one core, as top),
  RSS, peak RSS and threads of the app and of the engine, the system's
  CPU, and the battery's current, voltage and charge when readable
  (app/procstats.cpp). `statsLog`, `viewfinderZeroCopy` and
  `viewfinderYuv` now apply as soon as rawfish-ir.conf is saved, without
  restarting the camera; the log says "# conf changed: ..." at that
  moment, so one run can compare two settings.
- Branch `zero_copy`: the viewfinder without copies (patch 0437). The
  engine sends, for each viewfinder frame, only the id of the camera
  buffer it is in (new SF2H packet, 16 bytes); each buffer's gralloc handle
  goes once over a unix socket (`vf hwb PATH`, the app's cache folder
  hwframes.sock), the app imports it with libhybris as an external texture
  and the GPU draws it as it is (app/hwframes.cpp). The app gives each
  buffer back once a newer picture is drawn (or skipped); the engine keeps
  two of the reader's buffers free and takes back the oldest one held if
  the app is late ("forced" in the "viewfinder pace" log line, with
  "buffers=" and "held="). The viewfinder's buffers go from 4 to 6,
  rawfish-ir.conf `vfBuffers` (4-10). The zebra and the peaking need the
  pixels: while either is on, the YUV pipe serves the viewfinder. Any
  failure (the engine's or the app's import, logged "# zero copy: ...")
  falls back to the YUV pipe for that engine. `viewfinderZeroCopy=0` turns
  it off. Not run on the phone yet.
- Branch `zero_copy`: a probe for a viewfinder without copies (patch
  0436). rawfish-ir.conf `hwProbe=N` has the engine send the gralloc
  handles of its next N viewfinder buffers to the app (new engine command
  `hwprobe PATH N`, a unix socket in the app's cache folder), which tries
  to import each with libhybris, draw it off screen and read it back,
  reporting each step in the log and saving the first picture that came
  through (app/hwprobe.cpp). `hwProbeGpuUsage=1` allocates the viewfinder's
  buffers for GPU sampling too. Off by default; the viewfinder is
  unchanged. docs/ROADMAP.md (viewfinder transport, step 2) says how to
  read the result. Not run on the phone yet.
- A YUV viewfinder no longer keeps the RGB buffer its first frames (sent
  as RGB, before the app asks for YUV) allocated: the engine held 1.8 MB
  more in YUV than in RGB (VmRSS 50.7-51.2 MB against 48.8-49.4); now
  about 1.9 MB less. docs/ROADMAP.md: the measurement of the YUV
  viewfinder restated (its CPU gain was not confirmed, the first figure
  mixed two frame rates), and the branch `img_transport` noted as waiting
  to be merged.
- Installing a new patch build no longer resets the app: its first start
  set the settings (rawfish-ir.conf, simple.json), the device-profile
  overrides and the measured lens-shading maps aside whenever the package's
  version-release changed, and since the RPMs carry their patch number as
  the release (0.3.9-433.beta, patch 0425) that was every build -- the app
  came back in simple mode, with its defaults, after each install. Now
  only a new version (0.3.9 -> 0.3.10) does it, as intended. The files set
  aside by the earlier builds are still in
  ~/.config/com.rawfish/rawfish-ir/backup-*.
- A change of camera, type or size during a capture no longer cuts it:
  the new engine opens the camera only once the one before has ended
  (its "quit" waits behind a bracket, a burst or a DNG being written).
  Started together, the new engine took the camera while the old one's
  RAW bracket ran, and the bracket's last frame was refused (log of
  15 Nov 2026, 08:59:53). An engine still running 10 s after "quit" is
  killed (3 s before: a long bracket could be cut). On a plain change the
  wait is the camera's close, ~150 ms.
- A burst (our JPEG, frames > 1) on the 18 mm in dim light was two stops
  dark: it froze the camera's own exposure (ISO 9125 at 1/17 s) but
  clamped the ISO to the 2400 the camera declares, ignoring the device
  profile's observed_iso_max (16000) that every other manual exposure
  takes (log of 15 Nov 2026, 08:19:23: frames at ISO 2400, photo mean
  0.04 for a viewfinder at 0.19). Camera 0 declares enough for its AE, so
  its bursts were right.
- The zebra and the peaking read the YUV frame where it lies, instead of
  a whole RGB copy of it made on their worker thread (0431): the zebra on
  luminance and the RAW zebra take the Y plane as it is (the Rec.601 luma
  they computed from RGB), the zebra on channels and the peaking (on the
  green, as it was tuned) work out a pixel's colour only where they read
  it. The same marks: identical for the peaking and the zebra on channels,
  0.2-0.3 % of the pixels for the luma zebras (Y against a luma
  recomputed from rounded RGB), on two test frames; 15-30 % less time per
  frame with both aids on (on a PC), and no 3.7 MB copy per frame.
  Measured on the phone with 0431 (rawfish-ir.log, 15 Nov 2026): the
  engine's own time per viewfinder frame fell from 19-20 ms to 12-13 ms
  at 19.5 frames a second (15-16 to 10.5-12 at 24), the latency by about
  5 ms; the frame rate, set by the exposure, unchanged.
- The viewfinder's frames come from the engine as YUV and the phone's GPU
  turns them into colour (a shader in the viewfinder item), instead of the
  engine converting each one to RGB on the camera thread. Through the pipe
  go 1.5 bytes a pixel instead of 3 (1.8 MB a frame instead of 3.7 at
  1280x960, ~55 MB/s instead of ~110 at 30 frames a second), and the app no
  longer converts each frame to 32 bits for its upload: the three planes go
  into textures reused from frame to frame. Nothing changes on the screen
  (the same BT.601 arithmetic; the chroma is now filtered rather than
  doubled). The engine's viewfinder meter samples the YUV frame directly
  (~80 000 pixels at most every 100 ms, the same values); a white pick on
  the viewfinder (cameras without RAW) converts its one frame. The zebra and
  peaking still read RGB: with one of them on, the frame is converted on
  their own worker thread, off the interface's. The app asks for YUV once
  the engine runs ("vf yuv", a new engine command); an older engine keeps
  sending RGB, drawn as before. rawfish-ir.conf `viewfinderYuv=0` keeps
  RGB, to compare the two on the phone. Not measured on the phone yet.
  New frame type SF2Y (docs/ENGINE.md); docs/ARCHITECTURE.md rule 5 and the
  ROADMAP's viewfinder transport updated; android/tests/yuv_test.c checks
  the I420 packing.

## 0.3.10 (beta) — the Xperia 10 III at the sensor's full size, with its three back cameras and our JPEG; one package with everything; a black top band (patches 0448–0516)
- The version 0.3.10 (patch 0516), the release of the builds 0.3.9-448 to
  0.3.9-513 listed below (each was installed as 0.3.9-NNN). As at every
  new version, the app's first start sets the earlier configuration and
  device-profile files aside (~/.config/com.rawfish/rawfish-ir/backup-...).
  The package is now rawfish-ir-all-in-one (rawfish-ir up to 0.3.9-50x):
  installed over the earlier one, it replaces it.
- Photos on the memory card (patch 0524): Settings > Apps > RAWfish-ir has
  a "Storage" choice, the phone's memory or a memory card (as listed by the
  system, with its free space), which moves the JPEG and DNG folders to
  Pictures/RAWfish-ir there; the two folder fields also take a folder on a
  card. The app declares Sailjail's RemovableMedia permission (asked once,
  at the first start). A card that is not mounted when the camera starts
  is not written to (an empty folder left behind would hold the photos in
  the phone's memory-backed /run, lost at the next boot): the photos go to
  ~/Pictures/RAWfish-ir, the log says so, and the gallery shows that folder;
  the card is used again at the next start once it is back.
- The white balance on our JPG (patch 0520): the white balance reaches our JPG: the menu's
  white (a preset, the warmth and tint steps, a measured or carried white)
  was written into the viewfinder's and the HAL JPEG's
  requests, not into those of our JPEG (the YUV photo and the merged 2- or
  4-frame JPG). The JP2's camera applied them anyway; the Xperia 10 III's
  applies each request's own: its JPGs kept the automatic white.
- The interface's badge reads "ui 209" (patch 0519): it had stayed at 208
  since 0.3.9 while the interface changed (the menu's peek at the start,
  the busy dots, the black top band).
- The build 0.3.9-513 (patch 0513): a review before the release: the frame-rate range
  of long exposures can no longer exceed a device profile's "fps_max" (a
  guard: no shipped phone is concerned); comments brought up to date (the
  Xperia 10 III's exclusive streams, a comment out of its place in the
  engine); the README's and a script's package names.
- The build 0.3.9-510 (patch 0510): the top band (zebra, peak, level, AE) is black on
  every phone, in portrait: on screens without a notch (the Xperia XA2 and
  10 III) its four words lay over the top of the image, hard to read on a
  bright scene. The viewfinder starts under the band, and the deck below is
  scaled to what is left (on the XA2, a little smaller than before). The JP2
  and landscape are unchanged.
- The build 0.3.9-507 (patch 0507): the package with the app is named rawfish-ir-all-in-one
  (the file: rawfish-ir-all-in-one-0.3.9-NNN.beta.aarch64.rpm), so that its
  name says it holds everything, next to rawfish-ir-cli-only. Installed over
  rawfish-ir (or the older pair rawfish-ir-cli + rawfish-ir-gui), it
  replaces it, files and all; settings and photos are not touched. To
  remove it: pkcon remove rawfish-ir-all-in-one. To go back to a build from
  before the rename, remove it first.
- The build 0.3.9-504 (patch 0504): docs/DEVICE-PROFILES.md gives the way to
  enable the Xperia 10 III's three back cameras as Jolla's help article does
  (a line in the vendor camera settings, then the camera provider restarted).
- The build 0.3.9-501 (patch 0501): the 35 mm-equivalent focal length (the focal button's "27mm", the
  Exif FocalLengthIn35mmFilm, the hand-held speed limit) is now worked out
  by the sensor's diagonal, as the standard has it, instead of its width:
  about 4 % shorter on a 4:3 sensor (the Xperia 10 III: 16, 28, 52 mm
  instead of 16, 29, 54; Sony says 16, 27, 54) and 5 % longer on a 16:9
  one. All phones are concerned; the HAL's own figure is not used (the 10
  III's telephoto writes 6 mm).
- The build 0.3.9-498 (patch 0498): the Xperia 10 III's ultra-wide and
  telephoto cameras, when its three back cameras are enabled
  (multiCameraEnable=TRUE in the vendor camera settings): capped at 30 fps
  like the others (at 90 fps the ultra-wide's driver died), with whole RAWs
  and our JPEG. The camera button goes through the back cameras by focal
  length (16, 27, 54 mm), the front one by a long press; the HAL's three
  logical multi-cameras, which open no session, are not offered. Two new
  device-profile keys: "hidden" (a camera not offered) and "camera_order";
  the JP2 and the XA2 have neither, nothing changes for them.
- The build 0.3.9-495 (patch 0495): the Xperia 10 III's JPG is RAWfish-ir's
  own (our JPEG, denoised and sharpened as on the other phones) instead of
  the camera's JPEG, and RAW, JPG and snap share one session again (no
  reopening when the type changes; a DNG with each JPG works). Its profile
  drops "streams": "exclusive": the driver deaths it worked around came
  from the binned sensor mode, gone since "fps_max": 30 (0.3.9-489); every
  stream combination now works on both cameras.
- The build 0.3.9-492 (patch 0492): the camera's JPEG gets the camera's
  high-quality noise reduction where it is the JPG (exclusive streams: the
  Xperia 10 III), instead of none: without it the front camera's photos came
  out grainy at ISO 800. rawfish-ir.conf's halJpegNoise has a new default,
  auto: hq there, off everywhere else as before (the JP2 and the XA2 are
  unchanged); an explicit value still applies everywhere. And a RAW frame
  the HAL filled only in part (the 10 III's binned image in a full-size
  buffer, black below) is now said: a DNG's reply carries "damaged":"N of M
  rows unwritten" when an eighth of its rows or more were never written,
  and a stack's reply "damaged_frames":N; the files are written as before.
- The build 0.3.9-489 (patch 0489): the Xperia 10 III's photos at the
  sensor's full size: its HAL ran the sensor in a binned 2016x1136 mode
  (the templates ask 15-120 fps, a session key there), so the "4032x3016"
  DNG held that small image in its first rows and was black below, and the
  camera's JPEG, upscaled from it, came out soft, dull and narrow. A new
  device-profile key, "fps_max", caps the AE frame rate of every request
  and of the session (the highest listed range at most N fps); the 10 III's
  profile sets 30 on both cameras. The open's reply gives the range
  (limits.fps). Other phones: unchanged (no such key in their profiles).
  The log no longer calls an exclusive JPEG session's missing RAW stream a
  stopgap.
- The build 0.3.9-486 (patch 0486): one package with everything, rawfish-ir (the app and its engine), or the
  engine alone, rawfish-ir-cli-only (the command line); one spec builds both
  (rpm/rawfish-ir.spec), they exclude each other and replace the former pair
  rawfish-ir-cli + rawfish-ir-gui. An app installed with an older engine had
  lost every photo (an empty prefix the old engine refused): the two can no
  longer be of different versions. scripts/build-rpm.sh replaces
  build-engine-rpm.sh; the RPMs are all in RPMS/.
- The build 0.3.9-481 (patch 0481): the photos of a bracket and of a
  burst (x3) always carry their milliseconds (NAME_YYYYMMDD_HHMMSS_mmm),
  the first one too: a series is named alike and sorts in order. The
  engine's `jpeg` and `raw` take `ms=1` for it, which the app sends for
  the bracket's three photos; `burst` always does it.
- The build 0.3.9-478 (patch 0478): shorter file names, and photos
  without a prefix. Files are now named NAME_YYYYMMDD_HHMMSS.EXT: the
  milliseconds (_mmm) are added only when another shot already has that
  name (two photos in the same second, a burst), then a counter (-2...)
  in the unlikely case that is taken too. The files of one shot (a JPEG
  and its DNG) always share their name, even when the second is written
  after the first; the bracket's three JPEGs, named before any is
  written, are told apart too. The gallery and the cover read both forms
  (the plain name sorts as the earlier shot of its second). The Settings
  page's prefix may now be empty (its field showed "photo" as a
  placeholder, and an empty prefix was refused): the files are then named
  by the date alone, YYYYMMDD_HHMMSS.EXT. The engine's NAME for it is
  `+` (a NAME cannot be empty; `raw + ...`). A prefix may no longer start
  with `-`: a lone `-` is the engine's "measure only", which saved
  nothing.
- The build 0.3.9-468 (patch 0468), documentation only: a hand-held RAW
  merge (aligned frames, moving parts left out) added to the ROADMAP's
  ideas.
- The build 0.3.9-466 (patch 0466), documentation only: the focus
  calibration steps (USER-GUIDE) still asked for the FOCUS mode "once",
  gone since 0.3.2; a touch on the target now does it.
- The build 0.3.9-465 (patch 0465), documentation only: the JP2's
  single-exposure ceiling measured (docs/measurements/jp2-shutter-ceiling.csv):
  linear up to 0.575 s, twice as bright from 0.6 s, a nearly black frame
  past ~0.68 s, while the HAL reports the exposure asked. The 1/2 s
  ceiling stays. Asking CAPTURE_INTENT_MANUAL, as another JP2 app does,
  changes nothing. docs/PORTING.md now says how to measure the ceiling
  by the image.
- The build 0.3.9-460 (patch 0460): the launcher icon fills its frame as
  the Sailfish template asks (Sailfish-Apps-icon-template: the outline
  from 0.3 to 85.7 px of 86). It had 2 px empty on each side at 86 px (4
  at 172), about 5 % smaller than the system's icons beside it. Same
  shape and art; scripts/launcher-icons.py makes the four sizes.
- The build 0.3.9-457 (patch 0457): the busy dots round the TYPE button
  half as big, and starting at the flash rather than at the press.
- The build 0.3.9-455 (patch 0455): a photo still being computed is no
  longer lost when the engine is restarted, and dots turn round the TYPE
  button while a photo is taken or computed. Switching the type, the
  resolution or the camera asks the old engine to quit; it was killed
  after 3 s, while 4 frames of 50 MP take about 5 s (8 frames, on the
  development branch, about 13 s): the photo was lost. It now has 30 s,
  and the new engine waits for it to close the camera (from 0.3.10's
  patch 0433: started together, the new one took the camera from the old
  one). The dots run from the shot until its file is written, or until
  the old engine has ended after a switch (45 s at most).
- The build 0.3.9-452 (patch 0452): the start's menu peek came at last.
  0448 started it from the engine's caps, which arrive before the first
  frame, when the viewfinder is not running yet -- so it never came. It
  now starts 0.8 s after the first frame.
- The build 0.3.9-450 (patch 0450): the menu in landscape. A column
  taller than the band was cut off at the bottom -- JPEG quality 100,
  white balance twilight, bracket ±3, and Shade not seen at all. A column
  that does not fit now spreads over two (or more) side by side, top to
  bottom then left to right; in portrait nothing changes where everything
  fitted.
- The build 0.3.9-448 (patch 0448): the menu shows itself at the start
  (a user did not know there was one). Until it has been opened once, it
  comes down a quarter of the image a moment after the image appears and
  goes back up, with "Swipe down on the image: settings" on the
  viewfinder. Opening it records `menuDiscovered=1` in rawfish-ir.conf (0
  brings the peek back). The same version, a new build: the settings,
  the focus calibration and the measured shading maps are kept (a new
  version would set them aside).

## 0.3.9 (beta) — the first publication since 0.2.4 (patch 0430)
- A version number of its own for the publication: 0.3.0 to 0.3.8 were
  test builds, never published; their changes, listed below, all reach
  users with this one. Nothing else changes (version, the "ui" badge
  208, this file). As at every new version, the app's first start sets
  the earlier configuration and device-profile files aside
  (~/.config/com.rawfish/rawfish-ir/backup-...).
- This file: the 0.3.8 heading now gives all its patches (0352–0429),
  and a paragraph about the "aestate" log line, left after an unrelated
  entry, is dropped (the automatic aestate was removed in 0.3.8).

## 0.3.8 (beta, test builds only) — vibrations; the release waits for a focus search; 50 MP processed at its scale; the 18 mm's focus; the RAW zebra (patches 0352–0429)
- The RAW zebra no longer flickers: it reads the viewfinder's smoothed
  luma (a pixel's own noise crossed the level frame after frame), its
  levels and the measured shares are eased over frames and measures (an
  exposure change followed within about a tenth of a second of its
  measure), and a striped pixel stays striped until its luma (0-255) falls
  4 below the level. The smoothed luminance is the Rec.601 luma: the green
  alone met white over wide areas and the light stripes vanished. On noisy
  test frames: 1.4 % of the striped pixels change from one frame to the
  next, against 35 %.
- The gallery shows a bracket in the order it was shot: captures are
  sorted by the time in their name (the shutter's, to the millisecond)
  rather than the file's, which the JPEG writer thread did not keep in
  order (log of 14 Nov, 16:42:46).
- The engine can no longer outlive the app: at the end, the camera is
  closed under the controller's lock (a "quit" right after the start met
  the controller's own start-up commands; the close never returned and the
  process stayed, so the launcher took the app as still running and would
  not start it: log of 14 Nov, 15:32), and if the close does not return in
  5 s the engine exits anyway (the system releases the camera).
- Numbered builds: the build scripts set each RPM's Release to the last
  patch applied (`0.3.8-424.beta`), so every build has a file name of its
  own and installs as an update (scripts/with-build-release.sh; the spec is
  put back after the build).
- The focus square becomes a circle around the same zone, showing the
  point magnified twice (the viewfinder's frame and its aids, peaking
  included), drawn by the viewfinder item as a textured disc. It stays
  while the point stands; a touch on it removes it.
- One focus mode. Auto is the camera's continuous focus until a touch or a
  volume key takes it over -- from where the lens is, without a jump to the
  last manual distance (`fc mode manual here`): a touch searches there and
  holds, a key steps from the lens's reading. The FOCUS button shows the
  distance held, and a touch on it hands the focus back to auto. The
  distance stays after a photo. Simple mode, a scene, the automatic flash
  and a fixed-focus camera keep auto as before; the 18 mm takes the keys
  only.
- The DNG quick preview's tone curve keeps more of the highlights: a
  longer shoulder (gain 1.2, knee 0.45), the mid-tones a little darker than
  the camera's JPG; on the test frame 12 % white instead of 31 %.
- The DNG quick preview burns less early: the clipping is read on the
  sensor's values, not after the white balance (which whitened red and blue
  the sensor still held: 2.5 % of a frame on 14 Nov), the clipped channels
  are rebuilt from the others, and a tone curve with a shoulder replaces the
  plain gamma, its mid-tones set on the camera's JPG of the same scene.
- The RAW zebra on two levels: full stripes where the RAW lost two or three
  of red, green and blue, light ones (white only, half opaque) where it
  lost one alone -- mostly the green, the strongest channel, which the
  camera's JPG and a RAW developer rebuild from the two others (photos of
  14 Nov: green alone on 4 % of the frame, near white in the JPG). The
  engine's RAW meter gives that share (`zlost=`) next to `zclip=`.
- A device profile's `session_request` entries are sent with their own
  type (u8, float, i64, double): every one went as i32, the reader taking
  the quotes of the word "type" for its value's (a 0.25 then became 0). No
  shipped profile uses them. A host test now covers the profile readers
  (integer keys, focus calibration, vendor_request, session_request, a
  broken override-hal.json).
- Comments and documents brought up to date: the RAW zebra in
  rawfish-ir.conf (its JPG mode key does not apply to RAW), the view's
  band fractions, the ROADMAP's focus items (the 18 mm closed; the 16:9
  zones fixed by 0407), the known issues' version; header comments for
  the engine's main per-frame and per-request functions; history
  narratives trimmed to the reason they explain. Unused interface code
  removed (the noise and sharpening mode names, a preview path) with its
  seven texts in the translations.
- The command line reads the device profile and the user's
  override-hal.json once per start (each key read both files again, some
  twenty times), with one way of finding a camera's block for every key,
  the focus calibration included. A broken override-hal.json is now also
  left out of the focus calibration, as it already was for every other key.
- A lighter viewfinder in the engine: each frame's RGB is converted into
  one reused buffer (it was a 3.7 MB allocation and release per frame, 30
  times a second); the white balance's temperature is computed only for the
  `ae` lines sent, not for every result. The detailed log's 18 mm
  diagnostics (`halcrop`, `afreg`: the crop and the focus zone the camera
  reported) are removed; their question is answered.
- Faster reactions in the controller. A manual distance (a mode change,
  the return after a failed search, a new session) no longer waits for the
  lens on the controller's thread: up to 1.2 s (about 400 ms seen) during
  which it read no focus state and no command. A photo still waits for its
  own lens. The engine's `ae` line now also comes at once on any change of
  the AF or AE state (a search's lock no longer waits up to two frames,
  and a state lasting one frame is no longer missed). The display window
  (`viewwin`) is sent to the engine only when it changes, not at every
  loupe move.
- The 18 mm's touch experiments are removed from every layer (about 250
  lines): the "continuous then lock" touch (`tap X Y afc`, `aflock`, the
  caps' `touch_af`, the profile key `touch_focus_continuous`, the test key
  focusTouchContinuous) and the "prepared" touch (focusTouchPrepared,
  `aftouch=`). Since `touch_focus_off` that camera takes no search of ours;
  nothing used them. The two test keys are dropped from rawfish-ir.conf.
- A short vibration at the release (the press, or the end of the timer),
  and a very short one at each press of TYPE. The white flash keeps its
  meaning: it comes when the photo is taken and the phone may move. Their
  lengths are in rawfish-ir.conf (hapticShutter 40 ms, hapticType 20 ms; 0
  turns one off). With thanks to IvanV (ProCam) for the idea.
- A photo taken while the continuous autofocus is still searching (just
  after a reframing) waits for the search to end, at most 1 s
  (rawfish-ir.conf focusScanWait; 0 = never): it was taken at once, and
  could be soft. A lens already settled costs nothing; the photo's report
  says how long it waited. (A manual distance was already waited for, up
  to 1.2 s; a touch's search, up to 1.5 s.)
- **Our 50 MP JPG is processed at its own scale.** The JP2's 50 MP is an
  enlargement of its sensor's 12.5 MP reading: its grain and its finest
  real detail span two pixels. Our filters (noise estimates, colour filter,
  false-colour median, sharpening) were made for one-pixel detail and saw
  almost nothing to sharpen there: our 50 MP came out at half the detail
  of our own 12.5 MP. They now look two pixels apart when the photo is
  twice as wide as the sensor's RAW reading. Measured on a real
  unfiltered 50 MP of the JP2 (daylight, ISO 106), against our 12.5 MP
  made from it: the noise measured at scale 2 reads 1.40, the 12.5 MP's
  own figure (0.50 at scale 1: a third); with sharpening 3 the detail is
  1.22 times the 12.5 MP's at scale 2 against 0.74 at scale 1, the grain
  4.4 against 4.1, and no halo shows. At 12.5 MP nothing changes. The
  photo's report gives the scale used.
- **Manual focus, a touch: the lens stays where the camera focused.** The
  distance it found used to be rounded to the 0.05 D step and sent back to
  the lens through the calibration table, which moved the lens away from
  the camera's own focus: a manual photo came out softer than the auto one
  everywhere (seen 11 November: lens found, then set to 2.456 by
  "2.857 m"). Now the lens is held where the camera put it, the distance
  shown is the camera's own reading of it, and the photo keeps the lens
  as it is. The volume keys then move it from the distance shown, as
  before; a search that finds nothing leaves the previous distance; after
  a restart of the camera the distance shown is set again through the
  calibration. Only a real focus is held: a search that ends "locked
  but not focused" (the lens wherever the scan gave up, often infinity)
  keeps the previous distance (the lens goes back there, and the
  FOCUS button shows it), the square turns red and stays red until a
  search locks, the volume keys set a distance or the mode changes, and no
  distance shows under it.
- The focus region of a touch is 6 % of the frame again. It had shrunk to
  5 % with the exposure spot in 0.2.3 (the two shared one size), which was
  not meant. The engine's reply to a touch now gives the focus region as
  well as the exposure's.
- **The focus marker is a square of the focus zone's real size**: 15 % of
  the viewfinder's short side. The zones are sized on what the viewfinder
  shows, so the loupe makes them as many times smaller on the subject as it
  magnifies: the focus (15 %) and the light (5 %) can be aimed precisely.
  It was a circle of a fixed size, unrelated to the zone. The zone has its own size now: it used to take the exposure
  zone's (6 %, then 5 % since 0.2.3); 5 % and 10 % failed too often on
  plain surfaces. (0361 shrank both zones by the square of the zoom or
  loupe, a calculation error: corrected.) Aim so that the subject fills the square. The engine's reply
  to a touch gives the focus zone.
- Changing the focus mode (auto / manual) no longer removes the sun: the
  exposure point belongs to the exposure, and stays.
- Removing the sun gives back the exposure from before it. Until the
  first sun the camera meters as it does by itself; removing a sun now
  writes a real zone over the whole image (weight 1000) and asks the
  camera to meter again at once (an AE precapture); that zone stays until
  the camera restarts. Everything else was tried and failed on the JP2:
  a whole-image zone of weight 0 (metered differently), no zone at all
  (0363: "keep the last one"), the camera's own zone, all zero (0365,
  0367: it went on metering the sun's spot until the phone moved, ~2
  stops too bright after a dark point), and sending the exposure from
  before the sun first (0369: ignored). For a day (0366) the exposure
  metered the displayed image from the start: exact after a sun, but no
  longer the camera's own metering, and every move of the loupe re-sent
  the camera's request (up to 76 times a second). The zone is fixed on
  the whole image: the zoom and the loupe never re-send it.
- Our JPG of 2 or 4 merged frames follows the zoom: it was taken full
  frame (its frames have their own capture requests, which the zoom
  never reached), while its Exif said zoomed.
- A double tap in the loupe closes it (back to the zoom in force). A
  single tap in the loupe now waits 0.3 s before it places the focus
  point, so that a double tap does not move it; outside the loupe a tap
  acts at once, as before.
- Gallery: a picture pinched in and back out to its size no longer
  locks the swipe until a tap (it is zoomed out by itself when back
  within 8 % of the screen).
- The camera button says "Std" (the word "standard" was cut); in
  continuous focus a tap says "Auto: tap to focus disabled. Hold for
  exposure."
- The 18 mm's "continuous then lock" touch is applied: the CLI read its
  profile key before the profile was found, and never found it (0399).
- **The RAW zebra follows the RAW.** It was computed on the 8-bit
  viewfinder like the JPG's, with a level of 253 in any channel standing
  for the RAW: it striped MORE than the JPG's, and places the RAW had not
  clipped (14 Nov: a white wall behind the left pane, its blue at 254 in
  the viewfinder, striped over a third; the DNG held it; only the sky had
  clipped, 5.3 % of the frame). The engine's RAW meter now measures the
  share of what is shown that reaches the RAW zebra level (zebra_raw),
  and the viewfinder's brightest pixels are striped up to that share. On
  the photo of that scene: 5.4 % striped, 86 % of it really clipped in
  the RAW (the old way: 76 %). The jpg zebra is unchanged; zebraTweak
  scales the RAW's striped share.
- The viewfinder's default processing is the camera's high-quality noise
  reduction and sharpening (rawfish-ir.conf viewfinderNoise=hq,
  viewfinderSharpen=hq; they were fast and off). Photos are not concerned
  (their own keys). A rawfish-ir.conf already on the phone keeps the
  values written in it: change them there, or reset the file.
- `check-host.sh` checks the QML: its syntax with Qt 5's qmllint when
  installed, and, always, no JavaScript newer than the phone's Qt 5.6
  (`let`, `const`, `=>`, template strings pass on a PC and fail on the
  phone; `scripts/qmlcheck.py`, comments and strings skipped). The
  GitHub check installs Qt 5's tools, so the translations check runs
  there too.
- A volume key held at an end of the manual focus (infinity, or the
  closest) no longer sends the same distance over and over: the lens is
  already there. Each send re-sent the camera's repeating request (162
  times at the closest stop in the log of 14 Nov). Harmless, but useless.
- The focus calibration column has a closer point, **0.08m**. The JP2's
  camera 0 focuses by hand closer than 10 cm, but its table stopped
  there: below, the distances shown (and the 6.8 cm stop) were
  extrapolated. The autofocus itself stops at about 9 cm (the camera's own
  limit): for this point the focus is set by hand, then recorded.
- **A touch made while a search still runs gets its own focus.** The
  previous search's lock, reported just after the touch, was taken as the
  new one's: the lens was held there and the new search cut short (log
  of 14 Nov, 08:35:17: a lock 175 ms after the touch, from frames still
  carrying the old zone). A touch's search now counts nothing until the
  camera shows it has restarted (its AF "inactive" state, which follows
  our cancel); a camera that never shows it keeps the old rule (300 ms).
- **16:9: a touch focuses where the finger is.** A 16:9 viewfinder on
  the 4:3 sensor shows only its middle band (camera 0: lines 384 to 2688
  of 3072), but the engine placed the zones as if the frame showed the
  whole sensor: near the long edges of the frame the focus zone fell up to
  12.5 % of the sensor's height off the finger, partly outside the picture
  (log of 14 Nov: a touch at 0.11 of the frame, zone over lines 118-578,
  the point touched at line ~645). The square sat under the finger and the
  camera locked on what was beside it, so it looked right. Now the
  touch, the exposure point, the histograms, the loupe's centre and the
  frame's crop all take the band into account (`android/viewfield.h`,
  host test viewfield_test.c). In 4:3 nothing changes; camera 2's 4:3
  stream differs from its sensor by 24 columns each side, now counted too.
- **A focus decided during a photo is no longer lost.** While a photo, a
  burst or a stack runs, the controller's commands wait; only the
  exposure was sent again afterwards. A touch's search that ended during
  the photo (the shutter pressed while it searched) lost its "hold": the
  distance shown was the one found, the lens elsewhere. A search that
  failed lost its return to the manual distance, and a loupe move just
  before the press was lost too. They are now kept and sent when the photo
  is over, in order (host test controller_busy_test.c).
- **The 18 mm: no focus search at all, as meant.** Its touch was turned
  off (0403), but the FOCUS button entering manual still started a search
  in the middle of the frame, with the same unreliable autofocus. The
  controller now starts none on a camera whose profile says
  `touch_focus_off`: the button goes to manual from the distance shown,
  the volume keys move the lens, automatic is the camera's own focus, the
  hold still sets the exposure. Its profile's `touch_focus_continuous`
  (tried before 0403) is gone. The 26 mm is unchanged.
- The FOCUS button entering manual starts its search about 0.35 s
  sooner: the lens used to go first to the manual distance in memory
  (and the search was waited for until it got there, 345 ms in the log of
  14 Nov), then searched from there. It now searches from where the
  automatic focus left it ("fc mode manual search").
- A camera that declares a longest frame shorter than its longest
  exposure (against Camera2's rule) no longer gets a frame shorter than
  the exposure asked: the frame stays the exposure's.
- A cut or malformed caps line (no ISO maximum) now really turns the
  exposure control off, as the log says; it used to stay on and send ISO
  0. The viewfinder's EV100 keeps the measured frame's own light in a Σ
  preview, on purpose (comment and test added).
- The menu's White bal. column is back on auto at each start of the app
  (a preset such as daylight or tungsten no longer carries over). Measured
  whites and the temperature and tint shifts are unchanged.
- **The 18 mm: no focus by touch.** Its autofocus searches one way only,
  from the lens' position towards infinity, and passes the sharp position
  without stopping (its sharpness changes little with distance): a touch
  could not focus it, and often reported a success on a blurred image. A
  touch on it now only says so ("Touch focus not available on this
  camera"); the hold still sets the exposure; the volume keys still move
  the lens. Device profile keys `touch_focus_off` and `focus_max_diopters`
  (its lens stops near 9 while it declares 20: the keys now stop at 9).
- A camera without a focus calibration shows its lens value in diopters
  ("1.50 D") instead of a guessed distance in red.
- On the 18 mm, the volume keys move the manual focus faster in the near
  range: steps of 0.05 D up to 1 D, then about 8 % of the value; 0 to 9 D
  takes 48 presses instead of 180 (device profile key
  `focus_step_percent`). The other cameras keep their 0.05 D steps.
- The log gives, at each start, what the camera says of its zones
  ("# regions:"): how many it takes for the exposure, the white balance
  and the focus, the arrays they are measured in (with distortion
  correction off, Camera2 takes them in the pre-correction array), the
  distortion correction offered and in force, the sensor's orientation
  and how far its lens distances are calibrated. For the 18 mm's touch
  focus; nothing changes in what the camera does.
- Detailed log: the focus zone the camera says it used (its result's AF
  zone), at each change, beside the zone we sent (the touch's reply): the
  18 mm focuses in one part of the viewfinder only, while the zone sent
  matches the touch.
- The 18 mm's focus touch (test key focusTouchContinuous=1, off by
  default): its AUTO search scans only from where the lens is towards
  infinity (trace of 14 Nov: 15 failures of 15 ran down to infinity), so
  from our manual distance near infinity it missed closer subjects. On
  that camera (device profile, touch_focus_continuous) a manual focus touch
  now searches with its continuous autofocus, which finds them, and locks
  where it settles; the lens is held there as before.
- A test key, focusTouchPrepared=1 (off by default): the focus touch in
  manual focus done the way the Camera1 API does it (Jolla Camera focuses
  the 18 mm where our touch fails): the AUTO focus mode first on the
  viewfinder's frames, then one start of the search, instead of switching
  the mode and cancelling and starting at once.
- Detailed log: a focus trace. For 4 s after a focus touch, every change
  of the camera's AF state and lens position, with the time since the
  touch ("af trace +350 ms: state 3 (active scan), lens 1.250"), to see
  what a camera does with a search (the 18 mm fails where Jolla Camera
  focuses).
- Clean-up: a fixed-focus camera (the selfie) no longer receives the kept
  focus point at each start (it stays kept for the next camera with a
  focus); the automatic "aestate" 2.5 s after a sun is removed is gone (its
  check is done; the command stays). Documentation brought in line with
  0.3.8 (the stops above the sun, the new caps and log fields, the flash's
  exception to "atomic settings").
- Each camera keeps its own photo size: a size chosen on one camera was
  forgotten at every camera change (50 MP on camera 0 came back as 12.5
  after a visit to the selfie), and the app started camera 0 with the
  size last saved, often another camera's, then restarted it at its own
  (1.4 s, log of 14 Nov). A size kept by 0.3.7 or earlier goes to camera 0.
- A focus touch in the loupe no longer shows the whole field for one
  frame: the request that starts the search carried the photo's crop, not
  the loupe's. Camera 0 focused anyway; the 18 mm (camera 2) did not even
  move its lens in the loupe (0 of 5, 14 Nov). It now carries the
  viewfinder's own crop.
- Manual focus reaches each camera's closest distance: it stopped at 10
  diopters (10 cm) on every camera, while the JP2's cameras 0 and 2
  declare a lens that goes to 20 (HAL units; camera 0 through its
  calibration table: about 7 cm). The caps give the closest distance in
  the focus's own diopters (min_focus_real).
- A camera without focus (the selfie: fixed lens, closest focus 0): the
  FOCUS button says "fixed" and is greyed, the focus stays automatic; a
  manual focus chosen on another camera comes back on a camera that has
  a focus. Simple mode: the wide camera's name is "Wide". The log's caps
  line gives the YUV stream in force (yuv_stream=WxH/k).
- The selfie camera's viewfinder lags with our JPG: its 3264x2448 photo
  has no YUV stream it can be averaged down from, so a stream of that
  in-between size is opened, which makes the JP2's viewfinder lag (a
  1280x960 stream, tried with jpgYuvStream, did not). The engine now opens
  the camera's largest stream and averages it by 2 (tried on the phone:
  the selfie's viewfinder keeps the other cameras' pace): photos of 3280x2464
  instead of 3264x2448, from the next engine start (a camera switch
  restarts it). The rule takes the largest stream only when it is 2 or 4
  times the photo's size within 2 % (the Resolution menu's own rule):
  checked on the phone's own size lists, of every size of the three
  cameras only the selfie's 3264x2448 changes. jpgYuvFromLargestStream=0
  in rawfish-ir.conf brings the old stream back. The caps line of
  the log gives the stream in force (yuv_stream=WxH/k).
- The flash makes everything automatic: with the flash "on" or "auto"
  (on a camera that has one) the exposure and the focus go automatic,
  their manual controls (ISO, speed, FOCUS) are greyed, and a touch on
  them or on the viewfinder (tap, hold) says "Flash is activated: full
  auto."; switching it on says "Toggling to full auto." when something was
  manual. What was manual comes back when the flash goes off (the ISO and
  speed, the focus mode and its distance); the EV compensation stays
  available; the torch changes nothing; a bracket shows "off", greyed.
  The photos taken with the flash on in manual (13 Nov) had no pre-flash
  and no focus before the flash: nothing to meter.
- The flash fires again with "jpg" and "snap": since our JPG replaced the
  camera's, those photos never armed it. In automatic exposure: pre-flash
  metering, then the flash; with a manual pair, "on" fires one flash and
  "auto" does not fire (no metering to judge by). With "on" or "auto",
  our JPG is one frame (a merge cannot mix flashed and unflashed frames).
- In a manual or priority exposure, the value over the sun (and the
  number over the histogram in full manual) is the stops from a neutral
  grey correctly exposed, with the settings in force: ISO 500 -> 1000
  adds one. It was the scene's absolute EV100, which does not move with
  the settings. "≥ +2.5": the metered area is clipped, at least that
  much; "≤ -4.0": crushed black, at most that much.
- Detailed log: every 2 s, the viewfinder's pace -- frames per second,
  the camera's own delay (a frame's age when it reaches us, from its
  sensor timestamp, where the camera stamps with the boot clock) and the
  time we spend on a frame -- to tell a slow camera from a late one (the
  selfie camera's lag, 13 Nov).
- The lens-shading assistant calibrates a camera that gives RAW (the map
  corrects DNG files only): it opened on whatever camera was running, the
  JP2's front or wide one included, and did not say which. It now names
  the camera, switches by itself to the only one with RAW, offers a choice
  when several have it, and says so when none has. The caps list which
  cameras give RAW (raw_cams).
- A measured white is kept per camera: the gains measured on one camera
  were applied to the others, whose sensors see colours differently (a
  cast; camera 0's white sent to camera 1 in the log of 13 Nov). Each
  camera keeps its own; a camera without one gets the last measured white
  as an offset from its own automatic white ("wb offset R,B": a white
  measured on purpose on a coloured card follows to every camera,
  approximately). A white kept by an earlier version becomes camera 0's.
  Back to automatic drops them all.
- Measuring the white (hold a readout 2 s) works on the cameras without
  RAW (the JP2's front and wide): there it measures on the viewfinder's
  image, undoing the white balance and colour transform the camera
  rendered it with. It failed there ("no RAW stream", 7 tries in the log
  of 13 Nov).
- Switching cameras starts the new camera once: it was started with the
  previous camera's RAW choice, then restarted when its own capabilities
  arrived (0.6 to 1.5 s lost at each switch). RAW is now always asked; the
  engine opens it only where the camera has one.
- Our JPG of 2 or 4 merged frames is merged onto its SHARPEST frame (it
  was always the first, often shaken by the press): a merge is never
  sharper than its reference. Another frame replaces the first only when
  it is clearly sharper (3 %). The report gives the reference ("ref") and
  each frame's sharpness; about 20-40 ms per frame.
- The log keeps only what helps when a user has a problem: each start
  (device, streams, caps, the settings sent), each photo (the press, the
  capture, the report), every error with the command that caused it, the
  diagnostics. Gestures, wheels, focus taps, the sun, the orientation,
  every "ok" reply and the camera's request templates are in the detailed
  log only (Settings > Log). On the logs of 11 and 12 November: 7 % and
  5 % of the lines.
- Menu: new order (mode, flash, timer, grid, format, resolution, quality,
  white balance, bracket, JPG processing, level); the four JPG
  processing columns (frames, colour noise, moiré, sharpening) are framed
  together with their name under them, greyed together; the menu always
  opens on its left end.
- "Write the device profile" (Settings): the camera page shows "Probing
  the camera…" while the probe runs (the screen waits for it, up to 15 s);
  until now it froze without a word.
- Documentation: a power loss right after a photo can, exceptionally,
  leave it cut (no fsync, accepted); porting: check that the white
  balance reaches our JPG on another phone.
- With a stacked shutter (Σ) the bracket shows "off" and is greyed (a
  tap says why): a Σ is one long exposure. The chosen bracket is kept and
  comes back when the shutter leaves Σ, as the type does.
- Robustness (two audits, November 2026): an exposure given as nan, inf
  or beyond 11 days is refused (its conversion was undefined); iso= and
  stk_denoise= must be whole numbers in range ("iso=abc" was taken as 0,
  the camera's AE); a shutter press whose command would not fit is
  refused and said, instead of a cut command; an over-long event line is
  dropped and said, instead of being read cut; caps without an ISO range
  are said (the exposure control stays off); the controller frees what
  it made if it cannot start; a DNG over 4 GiB is refused (32-bit TIFF
  offsets). The controller's diagnostics go to the log ("# ...").
- Detailed log (Settings): the viewfinder's crop as the camera reports
  it, at each change, and in our JPG's report the crop asked for the
  photo and the one the camera used (asked_crop, hal_crop), to tell a
  photo not zoomed as the viewfinder was.

## 0.3.7 (beta) — snap from our own image: TYPE never restarts (patch 0351)
- **snap is now our own light photo**, no longer the camera's JPEG: the
  same full-size image as jpg, averaged down by blocks to about 2048 px
  wide (2048 × 1536, 3 MP, on the JP2), with our processing at its
  defaults (one frame; the processing columns stay greyed in snap) and the
  menu's JPEG quality. jpg, DNG and snap share one session: **TYPE never
  restarts the camera**. Only choosing a bracket in jpg still does (its
  photos are the camera's JPEG), a rare case. Exif Software reads "snap
  from YUV".
- On a phone without our image (separate sessions, the Xperia 10 III),
  snap stays the camera's own small JPEG, as before.

## 0.3.6 (beta) — each version starts clean, earlier files kept aside; the engine starts at the size shown (patch 0350)
- **A newly installed version starts from its own defaults.** At its first
  start it moves the earlier settings and device files (rawfish-ir.conf,
  simple.json, override-hal.json, focus-calibration.json, the measured
  lens-shading maps) to `~/.config/com.rawfish/rawfish-ir/backup-<earlier
  version>-<date>/`, and the log says what moved. Nothing is deleted. The
  photos and the Settings page's choices stay. During the beta this keeps a
  stale key or an old calibration from making one phone behave unlike a
  fresh install.
- **The engine starts at the size the menu shows.** With no size stored,
  it started at its largest (50 MP) and relied on the menu to restart it
  at the default; that step did not run at start (it still waited for a
  change). The engine now understands "default" (the largest of at most
  13 MP, the menu's own rule) and the app asks for it, so the first
  photo is at 12.5 MP without a restart. The menu's own check is deferred
  by a timer instead of Qt.callLater.

## 0.3.5 (beta) — the engine really at 12.5 MP; YUV columns greyed for a bracket (patch 0349)
- **The menu said 12.5 MP while the photos came out at 50.** With no size
  stored (none chosen, or forgotten on a camera change), the engine starts
  on its largest size; the menu then shows the default, and was meant to
  restart the engine at it. That check only ran when the camera's list of
  sizes changed, which a start on the same camera does not do, and it
  compared the default with the stored size rather than with the size the
  engine runs. It now runs at every start of the engine and compares with
  what runs; it restarts once at most for a given size (if the engine
  cannot take it, the log says so and it is left there). The once-per-
  install step of 0.3.4 now writes a line in the log.
- The four columns of RAWfish-ir's own processing (Frames, Colour NR,
  Moiré, Sharpen) are greyed when a bracket is chosen: its three photos are
  the camera's own JPEG. A touch on them says why.

## 0.3.4 (beta) — four frames help again at night; the 12.5 MP default reaches updates; manual ISO and speed of cameras 1 and 2 (patch 0348)
- **Frames 4 did little at 50 megapixels in low light.** There the JP2 gives
  its 50 MP as an enlarged 12.5 MP image: neighbouring pixels share their
  grain, and the noise measured on one frame (a pixel against its
  neighbours) read a third of the real one (1.4 for 4.7). The merge's
  threshold, set from it, refused about two thirds of every later frame
  (38 %, 37 %, 35 % kept in the log). The merge now also measures the noise
  between the first two frames, and uses it when it reveals enlarged grain
  (more than twice the one-frame figure), within three times that figure
  so that movement cannot open the threshold. On the JP2's night frames
  enlarged to 50 MP, 84 to 100 % is kept instead of 32 to 58 %; at 12.5 MP
  nothing changes. Each photo's report gives both noise figures.
- **The 12.5 MP default did not reach those who updated**: earlier versions
  stored their default (the largest size) as if chosen. Once per install, a
  stored size equal to the camera's largest is taken for that old default
  and cleared. To keep 50 MP, choose it again in the menu, once.
- The JP2's profile takes its front camera (1) and its 18 mm (2) to ISO
  16000 and 0.5 s in manual, as tested (they declare 2400 and 0.1 s; their
  own automatic exposure reaches 15537).

## 0.3.3 (beta) — two focus modes; a tested exposure ceiling (patch 0347)
- FOCUS has two positions, **auto** and **manual**. "once" is gone: since a
  touch focuses in manual, it did the same, minus the adjustment. Entering
  manual with the button starts one search in the middle of the frame, and
  the distance found is the one to begin with.
- Device profile: `observed_exposure_max_ns`, per camera, lets a manual
  exposure be longer than the camera declares (the JP2's 18 mm declares
  0.1 s), as `observed_iso_max` does for the ISO. Nothing changes without
  the key; a photo's report tells whether the camera followed.
- Choosing a bracket in jpg says, in the viewfinder, that the three photos
  are taken as the camera's own JPEG.

## 0.3.2 (beta) — the bracket in jpg again; a tested ISO ceiling (patch 0346)
- **The bracket did nothing in jpg since 0.2.0**: one photo came out. Our
  own JPEG is a single photo, and the bracket was sent along with it and
  dropped in silence. A bracket in jpg is taken by the camera's JPEG again
  (x3: a burst; ±1 to ±3 EV: three exposures), as the session already
  prepared for; the controller no longer drops a bracket either. Those
  three files are the camera's rendering, not ours (Exif Software says so).
- Device profile: `observed_iso_max`, per camera, raises the ISO a manual
  exposure may ask for when the camera takes more than it declares (the
  JP2's 18 mm declares 2400; its own automatic exposure reaches 15537).
  Nothing changes without the key. Each photo's report gives the ISO
  requested and the ISO applied, which tells whether the camera followed.

## 0.3.1 (beta) — our JPG saved again; first findings of the test protocol (patch 0345)
- **Our JPG was not saved in 0.3.0, and the engine restarted at each
  attempt.** The JPEG writer, changed in 0.3.0 for a remark of the outside
  review, gave libjpeg the address of a variable that no longer existed
  and returned a buffer libjpeg had freed. The output now lives in a heap
  block for the whole compression. The writer had no test (it was only
  compiled): it has one, on noisy images whose JPEG outgrows libjpeg's
  first buffer, decoded back, under AddressSanitizer; run against the
  0.3.0 writer it fails at once.
- The sun of a held touch did not always appear: a drawing created hidden
  is now repainted each time it is shown.
- The blue ring of the white-balance pick is drawn where the engine
  measures: on the exposure's point (the sun) if there is one, else in the
  middle. It followed the focus circle, which the measure never used.
- A focus calibration the engine refuses (lens values that go down as the
  distance shortens) no longer leaves the camera without any table: the
  profile's own table is used, and the log says why the other was left out.
- The default JPG size is the largest of at most 13 megapixels (12.5 on
  the JP2) instead of the largest; a size already chosen is kept.
- "SNAP" on the viewfinder is 70 % larger.

## 0.3.0 (beta) — the sources renamed, an outside review's remarks (patch 0343)
The first version called a beta: the functions are there and used daily
on the Jolla Phone 2 and the Xperia XA2; it now needs testers, above all
on other phones. Nothing changes in what the app does.
- The packages' files say it: `rawfish-ir-cli-0.3.0-1.beta.<arch>.rpm`
  (the release field; the packages' names and the order of versions are
  unchanged, an update installs over the previous version as before).
- The source files take the project's name: `android/indraw.c` and
  `sailfish/indraw.c` become `rawfish-ir.c`, `indrawpreview.cpp/.h`
  `rawfish-ir-preview.cpp/.h`, `indraw.qml` `rawfish-ir.qml`,
  `indraw_version.h` `rawfish-ir-version.h`. The functions and the C++
  class keep their names (`indraw_*`, `IndrawPreview`): they are the
  library's interface. The translations follow (the QML context is the
  file's name).
- From an outside review: the two developer environment variables
  (another library, another profile folder) exist only in a build made
  with -DIR_DEV_ENV; the app deletes files only inside its two output
  folders and reads JSON only from its configuration folder; the JPEG
  writer's buffer is volatile across setjmp; the existing shading file is
  read under the same 4 MB cap as elsewhere; the CI action is pinned by
  commit. The README's title and the tool's help say RAWfish-ir and
  rawfish-ir-cli.
- Still open from that review (ROADMAP): the two very long files, the
  private Silica import of the gallery's dismiss button.

## 0.2.4 — a review of 0.2: sturdier white balance, sessions and snap (patch 0342)
A reading of everything changed since 0.2.0, on the request to make it
solid. What it found and mended:
- Manual white balance: the camera's neutral is now taken only from an AWB
  that has SETTLED (it says converged, or 12 results after being enabled).
  Just re-enabled, or at a start, its gains were still on their way and
  could be frozen as the base of a shift. A shift kept from the last run
  waits for that neutral instead of failing; a failed request no longer
  leaves the engine believing a shift is in force (which stopped it from
  ever reading the AWB again). Choosing another white-balance mode while
  a shift is in force moves the shift onto the new mode's neutral (it did
  nothing until the shift was back to zero).
- The readouts after a measured white show the steps made from it (they
  stayed at "0%").
- Sessions: one restart when a type changes several things at once (snap:
  the streams and the JPEG size); before, two restarts in a row, or an
  engine left at the previous JPEG size, so that snap could come out at
  the JPG's size.
- snap keeps the RAW stream (the white-balance pick works there); its
  Exif label can no longer stick to a later photo.
- With "Also save a DNG with each JPG", TYPE still reaches snap ("JPG
  +RAW" and snap; RAW alone would be the same DNG without its JPG).
- The held touch read the press position through a Timer's "parent",
  which a Timer does not have: it now names the touch area.
- A focus mode change clears the circle's and the sun's points in the
  controller itself.
- The user guide follows the new rules (touch / hold, snap, the settings
  file, the detailed log); the roadmap drops what is done.

## 0.2.3 — a touch focuses, a hold meters; snap (patches 0332–0340)
- A touch on the viewfinder sets the FOCUS only, in every focus mode
  (continuous: kept on the point; once: one scan, held; manual: one scan,
  the distance found becomes the manual one, to adjust by hand). The
  exposure is no longer touched by it: a tap to focus used to move it,
  often wrongly.
- A press held one second sets the EXPOSURE's point: a sun, a 5 % spot
  there (was 6 %, and 12 % for the RAW meter); in a manual or priority
  exposure, the light there shows above it as an EV. A tap on the sun,
  or the AE button, brings the exposure back to the whole image. The
  focus circle and the sun can stand together.
- TYPE: DNG (RAW), jpg, snap. snap is the camera's own JPEG at a small
  size for utility shots (the largest 4:3 size of at most 5 megapixels,
  2592x1944 on the JP2; rawfish-ir.conf snapSize to choose another),
  noise reduction and sharpening HQ, no DNG, no bracket; the menu greys
  its size and format; Exif Software says "(HAL JPEG, snap)". It replaces
  the HAL JPG type and its useHalJpeg key.
- Simple mode shows TYPE (jpg or snap) and no FOCUS: auto focus at all
  times; FOCAL names the camera (standard, wide, tele, selfie). RAW stays
  an advanced-mode type.
- In auto (continuous) focus, a touch no longer draws a circle: the
  camera chooses where to focus (the HAL ignores a region there); a hold
  still sets the exposure. "once" is the mode where a touch picks the
  point and holds it.
- The sun follows the zoom and the loupe's pans, like the focus circle.
- Settings > Camera menu > "JPG processing in the camera menu": shows
  Frames, Colour NR, Moiré and Sharpen in the advanced menu (the same
  rawfish-ir.conf keys). The "Scenes" switch is gone (not implemented).
- Menu: the four JPG processing columns show their default value with a
  light green ring.
- snap: a large translucent "SNAP" over the top of the viewfinder.
- The output folders set in Settings apply at once (the engine restarts
  with them); the fields are saved when their edit is finished, no
  longer at every keystroke (which created half-typed folders).
- The level is steadier (a stronger filter and a 0.15° dead band).
- The menu's Mode column (simple / advanced) comes first. In snap the
  greyed Resolution column shows snap's own size.
- The bracket column is greyed in snap; the white-balance menu no longer
  offers "0" (the AWB off).
- After each touch or hold, a line in the viewfinder for two seconds:
  "touch: focus · hold: exposure here".

## 0.2.2 — manual white balance made steady; a lighter log (patches 0320–0331)
- The log is lighter: a temperature or tint step sends one command (six
  before), and the separator line written before every command is gone
  (a third of the lines). Settings > Log > "Detailed log" turns the
  checks on without editing rawfish-ir.conf.
- Manual white balance made steady: the base (the camera's neutral) is
  frozen at the first step away from zero and kept until the return to
  zero, and the mode command no longer re-enables the AWB while a shift
  is in force; each step is an exact multiple of the same neutral.
- JPG and RAW share one session (YUV + RAW): switching between them no
  longer restarts the engine. HAL JPG still does.
- White balance: the pick (a 2 s press on a readout) works again in JPG
  (it needs the RAW stream, now in every session). The two readouts
  show two lines at all times, the offset asked ("+10% Tmp", "−5%
  tint") over the value in force, orange/blue for a warmer/cooler
  temperature, magenta/green for the tint; a change is also shown in
  the viewfinder for two seconds.
- The start-up banner "Keep previous manual WB" appears for any manual
  white balance (a measured white, a shift, a preset), not only a
  measured white; the countdown's end puts everything back to automatic.
- rawfish-ir.conf: keys of earlier versions that nothing reads any more
  are dropped at start.

## 0.2.1 — the settings file from the start; the gallery not locked (patches 0299–0319)
- A new install, or "Reset the camera settings", now writes
  ~/.config/com.rawfish/rawfish-ir/rawfish-ir.conf at once, from the
  example: every key at its default, with its comment. Before, the file
  appeared only when a setting was first changed. A file that lacks some
  keys (an older one, or a key a new version adds) gets them at their
  defaults at the start, its own values untouched. The example's comments
  all start with ';' (a '#' line with a quote in it made the settings
  library take the whole file for broken); "format" defaults to empty,
  the sensor's own shape, as the code does.
- TYPE reads "DNG (RAW)", "jpg" or "HAL JPG" on two small lines; with
  "Also save a DNG with each JPG" on, it reads "JPG +RAW", greyed, the
  type being fixed by the setting.
- JPG: the YUV stream is opened at the largest listed size that is a
  whole multiple of the photo's (the full 8192x6144 on the JP2 for a
  4096x3072 photo) and averaged down on copy (a 2x2 binning, less
  noise for free). A mid-size YUV stream made the JP2's viewfinder lag
  by a second; the full size does not. The open report says the stream's
  size and the factor (yuv_size, yuv_down). rawfish-ir.conf keeps a test
  key, jpgYuvStream (jpeg | max | WxH).
- Zebra in JPG: a pixel is striped when it comes out white (its
  luminance reaches the level), no longer when any one channel does; a
  blue sky or a red folder saturated one channel long before they
  looked burnt. RAW keeps the channel test (one channel lost is data
  lost). rawfish-ir.conf: zebraJpegMode = luma | channel.
- Checked with logChecks on the JP2: the histograms shown (viewfinder
  in JPG, RAW meter in RAW) match the photos within one to three bins
  (JPG 4-12 levels of 255, RAW 0.0-0.3 stop), highlights included.
- Zebra and focus peaking are kept across starts in advanced mode
  (rawfish-ir.conf: zebraOn, peakingOn); simple mode starts without
  them.
- A new install opens in simple mode (the mode last used is kept as
  before; "Mode at start" in Settings still forces one).
- The yuv command's report says whether the DNG's gallery preview was
  written (dng.preview_err), to see why a preview is missing.
- JPEG quality in the menu: 20, 40, 60, 80, 90, 95 or 100 (was 80,
  90, 96, 100); default 95.
- The session holds only the streams the type needs (RAW for raw; our
  YUV for jpg, plus RAW when a DNG is asked with it, plus the JPEG one
  for a bracket; the JPEG one for HAL JPG), and reopens when the type
  changes (about a second). Every stream costs the camera driver: with
  JPEG, RAW and a 12-megapixel YUV stream all open, the JP2's viewfinder
  lagged by a second. RAW is offered from the camera's capability, not
  from the session.
- Gallery: a capture that opened "zoomed" by itself locked the strip
  (no swipe back to the camera) until a tap; such a zoom is now undone.

## 0.2.0 — JPG is RAWfish-ir's own JPEG (branch yuv, patches yuv-01–yuv-12)
- TYPE offers RAW and JPG. JPG is now RAWfish-ir's JPEG: the camera's
  image before its own noise reduction and sharpening (a YUV stream at
  the chosen photo size, following the zoom), processed by RAWfish-ir
  (frames merged, colour noise filter, optional false-colour median,
  sharpening above the noise) and compressed with the same Exif. The
  camera's own JPEG is "HAL JPG", offered in TYPE when rawfish-ir.conf
  says useHalJpeg=true. On a phone whose session cannot hold the YUV stream,
  JPG is the camera's JPEG.
- The processing settings are in rawfish-ir.conf only, under explicit
  names (jpgFrames 1, jpgNoiseColourFilter 2, jpgMoireFilter 0, jpgSharpen 3; halJpegNoise
  off, halJpegSharpen hq; viewfinderNoise fast, viewfinderSharpen off;
  stackDenoise 1), described in rawfish-ir.conf.example. The camera
  menu keeps the JPEG quality (default 96). The Settings page's
  "viewfinder processing" switch is gone with its two columns.
- Stacks, brackets and bursts still use the HAL JPEG.
- Settings > Captures > "A DNG with each JPG": each JPG also writes a
  DNG of the same exposure (the RAW16 of the same request), with the
  same file name. With several frames, the DNG is the burst's last
  frame. Not with HAL JPG, on Σ, or with exclusive streams.
- Settings > Camera settings > "Reset the camera settings": at the next
  start, rawfish-ir.conf is set aside as rawfish-ir.conf.bak and every
  camera setting is back to its default.

## 0.1.14 — settings kept when the camera restarts; focus calibration shipped; the focal button (patches 0296–0297)
- Focus calibration: the JP2's measured table (7 points) ships in its
  profile for camera 0; the engine takes a camera's table from the
  shipped profile when the user's files have none (a fresh install no
  longer loses it). The manual distance on the deck is red while the
  camera has no table, white once one is in force.
- Focal button: a tap cycles the back cameras, a long press goes to the
  front camera, a tap from the front returns to the last back camera;
  with one back and one front camera a tap toggles them. The caps line
  now gives each camera's facing.
- Back from the background (a photo opened in another app, the screen
  off) or after a size or type change, the camera came back in automatic
  exposure, with the manual focus at a default distance and no metering
  circle. The manual ISO, speed and EV, the manual distance and the
  circle's point are now given back (the measure at the circle is made
  again). On another camera the exposure mode and the light stay: the
  ISO as it was, the speed scaled by the apertures' ratio; the focus
  mode stays but the distance starts afresh; the circle follows the
  focal lengths' ratio while it stays in the field. The loupe stays
  closed.

## 0.1.13 — JPEG or RAW sessions for drivers that refuse both (patch 0291)
- "streams": "exclusive" in a camera's profile: the session holds the
  stream of the chosen type only, and reopens when the type changes; if
  RAW fails, the app falls back to JPEG and says so.
- The Xperia 10 III profile uses it: RAW (DNG) works again there, as
  ProCam showed it can; JPEG and RAW each in their own session.
- streamtest: a fifth combination (viewfinder + RAW, no JPEG), a longer
  wait for the camera service, and "untested" instead of a false failure.
- Menu: in RAW, the JPEG-only columns (Format, Resolution, Quality,
  Noise, Sharpen) are greyed out; a tap says why. They used to restart
  the engine for a size the DNG never has.

## 0.1.12 — the Xperia 10 III profile no longer catches the 10 II (patch 0290)
- The 10 III profile matched by RAW size as a fallback; the Xperia 10 II
  has the same sensor and would have lost its RAW stream, which works.
  The profile now matches by model only. Other phones are not concerned.

## 0.1.11 — streamtest fixed (patch 0289)
- "rawfish-ir-cli streamtest" reported "no preview frame" on every try:
  it opened the camera without starting what lets Android send frames
  back. Fixed; the app was not concerned.

## 0.1.10 — profile keys to limit the camera's streams (patch 0288)
- "raw_stream": false and "jpeg_max": "WxH" in a camera's overrides, for
  phones whose camera driver refuses the full combination of streams
  (the Xperia 10 III). Documented in override-hal.example.jsonc.
  The app says so at each start: a limited phone is a phone still to
  understand.
- "rawfish-ir-cli streamtest ID": which combinations of streams the
  camera survives, and the override lines to use.
- A shipped profile for the Sony Xperia 10 III: no RAW stream on its two
  cameras (the driver dies with one); JPEG and the viewfinder work. The
  app says so at each start.

## 0.1.9 — Settings page: the text before the button (patch 0286)
- In "Device profile files", the text now comes before its button, as in
  the lens-shading section.

## 0.1.8 — translations: the engine's messages translated again (patch 0285)
- The engine's messages ("engine stopped"...) were left in English.
- Building the app no longer modifies the translation files.

## 0.1.7 — Settings page: one button moved (patch 0284)
- "Create the device profile files" is now at the bottom, next to its
  text.

## 0.1.6 — the app in French; every text can be translated (patch 0283)
- The app follows the phone's language: French is the first translation.
  Every text it shows can now be translated (docs/TRANSLATING.md).

## 0.1.5 (ui 185) — the engine restarts after a fault; a camera switch from RAW no longer asks the front camera for the main one's size (patch 0282)
- An engine that stopped was never restarted, although the app said it
  would try three times: "engine stopped" stayed until a camera switch or
  a new start of the app (a JP2 user's "many engine stopped"). It now
  restarts.
- Switching from the main camera in RAW to a camera without RAW could ask
  the new camera for the main camera's size (50 MP on the JP2), which it
  does not list: the engine refused to open. The size is now settled once
  the new camera's sizes are known; and an engine that dies before it has
  opened is restarted at the camera's largest size.
- The log's "# caps" line gives the focal length, its 35 mm equivalent and
  the RAW size.

## docs — the README's RAWfish link (patch 0281)
- The README's technical part linked "RAWfish" to the forum's home page;
  it points at RAWfish's repository, like the credits above it.

## 0.1.4 (ui 184) — no engine restart at the first switch to RAW (patch 0280)
- On a fresh install the first switch to the RAW type showed "Starting
  camera..." (XA2): the type change always set the photo size, and the
  size still unset meant a restart, although the engine already ran at
  that size. A type change now settles the size like a camera change: it
  restarts only when the size really changes (on the JP2, going from the
  50 MP JPEG size, which RAW does not allow, still needs one).

## docs — dconf keys, a fresh install (patch 0278)
- BUILDING lists the dconf keys and says how to check what a new user gets
  ("Starting from scratch", done on the JP2 on 29 Oct 2026: all fine). The
  carry-over of indRAW's files is gone: nobody but its author ever
  installed indRAW.

## CI — the host checks on every push (patch 0276)
- A GitHub Actions workflow (.github/workflows/check-host.yml) runs
  scripts/check-host.sh on every push and pull request (gcc and clang,
  pinned NDK headers, every host test, the sanitizers, the lock checker).
- scripts/check-host.sh now fails when a host test fails: the tests ran
  piped into "tail -1", which hid their exit status (a FAILED test printed
  FAILED and the check still passed).

## 0.1.3 — the lock contract written and checked; the controller under ThreadSanitizer (patch 0275)
- The engine's threads and locks are written down (android/indraw.c's
  header, docs/ARCHITECTURE.md "Threads and locks") and the checker
  enforces three rules: g.lock never re-taken, the order g.lock -> out_lock,
  the output descriptors only under out_lock (it found one place that
  reset them outside the lock, at setup: fixed). The checker tests itself
  on a bad sample.
- A two-thread stress test of the controller (the event reader against the
  CLI's commands) runs under ThreadSanitizer, and Helgrind when valgrind is
  installed: no report.

## 0.1.2 — packaging and documentation from the October 2026 audits (patch 0274)
- Both packages ship the licence (%license); the duplicate LICENSES/LICENSE
  is gone (the app's build keeps an identical copy, app/LICENSE).
- CREDITS says plainly what RAWfish-ir owes RAWfish: its logic and the
  look of its interface, modelled on it, without copying its code.
- The README's examples work again (file names are prefixes; the engine
  writes DNGs), and it says that the command-line tool is not sandboxed.
- The host check fetches its Android headers at pinned commits and checks
  their SHA-256 (they came from a moving branch).
- References to files that are not in the repository (docs/METHOD.md, the
  patch series) are gone.

## 0.1.1 — bugs from the October 2026 audits (patch 0273)
- The viewfinder's frame reader refuses a header whose size does not add
  up in 64 bits (a 65536 x 65536 header announcing 0 bytes slipped through
  and crashed the app), and no longer makes a short event wait for the
  next frame.
- The engine never writes a frame header larger than any sensor.
- The controller's lock is created once, recursive from its first use.
- A JPEG whose camera Exif had more entries than room says so in its reply
  (exif_hal_dropped) instead of dropping them silently.
- RAW16 and stack sidecars carry the phone's make, model and the photo's
  orientation; scripts/raw16-to-dng.py writes the sensor's own Bayer
  pattern, make, model and orientation (it wrote "Jolla Phone 2", BGGR, no
  rotation for every phone), and a stack shorter than its denoise factor no
  longer gives black and white levels of 0.
- The settings menu's viewfinder Noise / Sharpen columns had kept the ZSL
  entries removed in 0266 (an error at every menu build).

## 0.1.0 — RAWfish-ir: indRAW joins RAWfish as a branch; one version for both packages (patch 0271)
- New names, decided with RAWfish's developer: the project is
  **RAWfish-ir** (the `indraw` branch of RAWfish's repository); on the
  phone it shows as **RAWfish-ir**; the technical name is `rawfish-ir`:
  packages `rawfish-ir-cli` (the engine: library, controller, command
  line; installable alone) and `rawfish-ir-gui` (the interface, which
  requires the cli), binaries `/usr/bin/rawfish-ir` and
  `/usr/bin/rawfish-ir-cli` (`/usr/libexec/rawfish-ir/rawfish-ir-cli`),
  library `librawfish-ir.so`, shipped data under `/usr/share/rawfish-ir/`,
  user data under `~/.local/share/com.rawfish/rawfish-ir/`, settings in
  `~/.config/com.rawfish/rawfish-ir/rawfish-ir.conf`, dconf under
  `/apps/rawfish-ir`, the log `~/.cache/com.rawfish/rawfish-ir/rawfish-ir.log`,
  photos in `~/Pictures/RAWfish-ir/` by default. The Exif and DNG Software
  tag says "RAWfish-ir 0.1.0".
- Installs next to RAWfish 1.x (nothing shared): both can be used on one
  phone. Nothing is carried over from the indRAW packages (they were only
  ever installed by their author).
- The sources keep the engine's development name, indraw (files,
  functions, QML): nothing internal was renamed.
- One version number from now on, shared by the two packages and the
  library, starting at 0.1.0 (a pre-release; 1.0 when it is judged ready
  to distribute). The history below keeps its old numbers.

## 0.47.74 — app 0.20.57 (ui 181) — the burst gap withdrawn (patch 0270)
- The x3 burst's "Gap" (0.47.73) is withdrawn: the JP2's camera ignores
  the frame duration on the burst's frames, the three always came 34-41 ms
  apart whatever the setting. Measured and recorded in the docs; further
  tries are in the roadmap.

## 0.47.73 — app 0.20.56 (ui 180) — a gap between the frames of the x3 burst (patch 0269)
- With Bracket x3 in JPEG, a new "Gap" column spaces the three frames:
  as fast as possible, or 0.1, 0.2, 0.3 or 0.5 s apart. The sensor itself
  spaces them (exact), up to what the camera delivers; a pose longer than
  the gap sets the pace. The burst's reply in the log gives the spacing
  obtained.

## 0.47.72 — a RAW no longer waits a second before it is taken (patch 0268)
- With the RAW meter on (the RAW type), every RAW photo waited a full
  second before its capture: the meter frame in flight was mistaken for
  the photo's and its slot never freed, so the wait ran to its timeout.
  The RAW now flashes as soon as the JPEG does (stacks and the noise
  profile benefit too).

## build — the packages keep their specs' versions after a git tag (patch 0267)
- With a release tag in the history, sfdk renamed both packages after the
  tag (indraw-app-0.47.69+main...), and the app could not find the
  engine version it requires. The build scripts now tell sfdk to keep the
  specs' versions.

## app 0.20.55 (ui 179) — the ZSL noise and sharpening modes leave the menu (patch 0266)
- The zero-shutter-lag modes are no longer offered in the Noise and
  Sharpen columns: they belong to a capture path indRAW does not use, and
  alone mean whatever the HAL decides. The simple mode's photos use the
  minimal noise reduction and high-quality sharpening. A ZSL capture to
  shorten the shutter delay is in the roadmap.

## 0.47.71 — app 0.20.54 (ui 178) — the shutter's 'denoise' field renamed 'denoise_sigma' (patch 0265)
- In the shutter command (and so in the log), 'denoise' becomes
  'denoise_sigma': it is the Σ stack's poses per frame, not a noise
  reduction mode. The old name is still read.

## 0.47.70 — milliseconds in the log (patch 0264)
- The log's times now have milliseconds: a capture's real duration, and
  where the time goes, can be read from it.

## 0.47.69 — DNG thumbnails in the right colours under warm or LED light (patch 0263)
- The gallery's DNG thumbnail used the sensor's daylight colour matrix
  whatever the light: under a 3500 K LED it came out yellow-green while
  darktable showed the scene neutral. It now follows the DNG standard:
  the light's temperature from the white balance, the two matrices
  interpolated at it. New photos only.

## app 0.20.53 (ui 177) — the version badge clear of the rounded corner; the roadmap rewritten (patch 0259)
- The small "ui" badge moves a few millimetres left, out of the screen's
  rounded corner.
- docs/ROADMAP.md reorganised: open items (before a release, features,
  to find out), ideas, decided against, and what is done.

## 0.47.68 — session_request stops at its list's end (patch 0254)
- The session_request reader also counted the entries of a vendor_request
  list that followed it in the file. Harmless so far, fixed.

## 0.47.67 — a scene mode now applies to the photo, not only to the preview (patch 0253)
- Every capture reset the control mode to the template's, wiping the
  scene: the preview was under the scene, the photo never. With the HAL's
  HDR scene the two photos were identical for that reason. Captures keep
  the scene while one is on.

## 0.47.66 — session parameters from the device profile (patch 0252)
- A device profile can hand the HAL keys it reads only when the session
  is configured ("session_request": the JP2's MediaTek HDR mode, EIS...).
  Applied on a HAL that supports session parameters (Android 9 base and
  up); the open reply says whether they were applied. The first use: the
  HAL's built-in HDR.

## app 0.20.52 (ui 176) — a steadier level (patch 0251)
- The level's readings are filtered more (a third of a second to follow)
  and shown through a 0.05° dead band: no more trembling.

## app 0.20.51 (ui 175) — the level can be zeroed (patch 0250)
- Hold the "level" button with the phone upright: that reading becomes
  the zero (phones' sensors are a degree or two off). The settings menu's
  new "Level" column shows "zeroed" and goes back to "factory".

## app 0.20.50 (ui 174) — the level's cross runs edge to edge, the degrees at the bottom (patch 0249)
- The cross's arms are always longer than the screen; "H" and "V" are
  written at the bottom of the image, each in its axis's colour.

## app 0.20.49 (ui 173) — the level as a cross with the degrees (patch 0248)
- The level is a cross: the horizontal arm turns with the roll ("H" degrees
  at its end), the whole cross moves with the pitch ("V" degrees at its
  top), a small fixed cross marks the centre. Yellow per axis, green when
  both are straight.

## app 0.20.48 (ui 172) — a level diagnostic line in the log (patch 0246)
- Two seconds after the level is switched on, the log says whether the
  sensor module loaded and how many readings arrived (the XA2 shows no
  level; this says why).

## 0.47.65 — app 0.20.47 (ui 171) — the XA2's calibration shipped; level colours per axis; the log rotated (patch 0245)
- The Xperia XA2's lens-shading calibration (daylight and LED) ships
  with indRAW, for every XA2 variant.
- The level: the line turns yellow when the roll is level, the centre
  marks when the pitch is, both green when all is straight.
- The engine's log is rotated past 2 MB (two files at most).

## 0.47.64 — the Exif reader hardened for 32-bit phones (patch 0244)
- The reader of the HAL's Exif (0.47.59) checked its offsets in a way a
  32-bit phone could get wrong (an offset near 4 GB wrapping to a small
  one); a 1-byte thumbnail could make it read one byte too far; and a HAL
  with a full Exif directory could silently lose three of our tags. All
  three fixed and tested.

## 0.47.63 — the last review items: keys named in comments are not keys (patch 0243)
- The profile, override and calibration readers no longer mistake a key
  named inside a comment string for the key itself.

## app 0.20.46 (ui 170) — one engine start per camera switch; each format keeps its resolution (patch 0242)
- A camera switch no longer starts the engine twice (the second start
  compared the new camera against the previous one's size).
- Going 4:3 → 16:9 → 4:3 comes back to the resolution chosen in 4:3,
  not to the largest.

## app 0.20.45 (ui 169) — no RAW type or Σ speeds on a camera that has no RAW (patch 0241)
- The JP2's front and wide cameras give no RAW: on them the TYPE button
  stays on jpg, the Σ speeds are not offered, and a RAW type chosen
  before comes back with the main camera. (They answered "session has
  no raw16 stream" to a RAW shot.)
- A '# settle' line in the log says why a camera switch restarted the
  engine a second time, or kept it.

## 0.47.62 — app 0.20.44 (ui 168) — no wait on the interface when the engine stops; a cut reply stays valid JSON (patch 0240)
- Switching camera or going to sleep no longer waits (up to 2 s) for the
  engine to end: it is asked to quit, deleted when it ends, killed after
  3 s if it does not. Only closing the app waits.
- A reply too long for its buffer is replaced by a short error reply that
  says so, instead of a cut body with a flag.

## app 0.20.43 (ui 167) — lighter frame handling; zebra and peaking off the interface thread (patch 0239)
- The frame stream is parsed with a read index (no more moving the whole
  buffer for every packet), and only the newest frame of a batch is
  decoded.
- The zebra and peaking overlay is computed on a worker thread; the
  interface stays fluid with the aids on, the overlay follows at most one
  frame behind.

## 0.47.61 — the preview conversion, bounds per row (patch 0238)
- The YUV to RGB conversion of every preview frame checks its bounds once
  per row and shares the chroma work between pixel pairs. Same pixels
  exactly (tested against the former loop); somewhat less work on the
  camera thread.

## 0.47.60 — Exif: the HAL's values we know better are ours too (patch 0237)
- Seen on the first merged JPEG: the HAL's Orientation 0 (invalid) was
  kept, its DateTimeDigitized was in UTC next to our local time, its APEX
  shutter and aperture values disagreed with our real exposure. Now: an
  invalid Orientation is dropped; DateTimeDigitized, ShutterSpeedValue,
  ApertureValue, MaxApertureValue and ExposureMode (manual or auto) are
  written from what indRAW applied.

## 0.47.59 — the HAL's Exif is kept and completed, not replaced (patch 0236)
- The JPEG's Exif now keeps everything the HAL wrote (its thumbnail, so
  the system gallery no longer decodes the photo; flash, metering, scene
  type, maker note...) and only replaces what indRAW knows better:
  exposure, ISO, focal length, date, make and model, software,
  orientation, white balance. Up to now the HAL's Exif was dropped for
  eleven tags of ours.

## 0.47.58 — robustness from the code review (patch 0235)
- The engine's events never block a camera thread: the controller's pipe
  is non-blocking and larger; a state line that finds it full is dropped,
  an event waits briefly. A busy focus command no longer freezes the
  viewfinder.
- A dead interface no longer kills the engine mid-write (SIGPIPE ignored).
- Writing a DNG no longer makes a second copy of the image (100 MB less).
- Tighter checks in the DNG and Exif writers and in the calibration
  parser; error texts always valid JSON.

## app 0.20.42 (ui 166) — the deck's left and centre columns lower and spread (patch 0234)
- FOCAL, TYPE and FOCUS start lower and spread down to the bottom.
- The histogram sits a little lower; the +, shutter and − rows reach
  closer to the bottom.

## app 0.20.41 (ui 165) — the taller histogram on the JP2 too (patch 0233)
- On the phone the JP2 in 4:3 shows the compact deck (Sailfish's sizes
  are larger than on the test bench), which 0232 did not touch. Its
  histogram is now 30 % taller too, and in both decks the +, shutter and
  − rows spread down to the bottom.

## app 0.20.40 (ui 164) — a taller histogram, the notch words clear of the cutout (patch 0232)
- The words around the notch (peak, level) moved away from its edges.
- In the normal deck (the JP2 in 4:3) the histogram is 30 % taller, and
  the +, shutter and − rows below it come lower and spread to the bottom.

## app 0.20.39 (ui 163) — the shutter wheel goes past 0.5 s where the phone allows (patch 0230)
- The wheel's speeds stopped at 0.5 s (the JP2's ceiling). 0.6 and 0.8 s
  are added; they appear only on a phone whose single exposure reaches
  them (the XA2: 0.6 s). The JP2 is unchanged.

## 0.47.57 — app 0.20.38 (ui 162) — shipped device profiles; the XA2's notes (patch 0229)
- indRAW now ships a device profile per camera module (Jolla Phone 2,
  Sony Xperia XA2), recognised by make and model or by the camera's RAW
  size, so the XA2's variants share one. Your own override-hal.json only
  needs what differs: every key is read from it first, then from the
  shipped profile.
- A profile can say whether the screen has a notch (the interface stops
  guessing) and name the lens-shading calibration for every variant.
- docs/DEVICE-XA2.md gathers what was measured on the XA2.

## app 0.20.37 (ui 161) — the four words evenly spread without a notch (patch 0228)
- Without a notch, zebra / peak / level / AE are spread evenly over the
  width (no empty centre kept for a cutout).

## app 0.20.36 (ui 160) — the words over the viewfinder without a background (patch 0227)
- On a screen without a notch, zebra / peak / level / AE are now just the
  words on the image, without the grey strip.

## app 0.20.35 (ui 159) — full-width viewfinder on the XA2 in 4:3; WB readouts between their buttons (patch 0226)
- On a screen without a notch (the XA2) zebra, peak, level and AE lie over
  the top of the viewfinder, on a translucent strip.
- When the photo leaves too little room, the deck gets compact (shorter
  histogram, tighter rows, smaller left buttons, the ISO wheel a little to
  the right): on the XA2 the 4:3 viewfinder takes the full width.
- The colour temperature and the tint now sit between their + and -
  instead of against the shutter (every phone).

## docs — the questions that found the problems (patch 0225)
- docs/METHOD.md keeps Ric9k's questions and objections that found
  problems faster than the measurements (read the HAL first, compare with
  the system camera, check every request against the preview, ...), as a
  checklist for the next phone. PORTING points to it.

## 0.47.56 — no stray focus/exposure frame after a photo (patch 0224)
- After every photo the engine sent an "AF cancel" request that still had
  its startup settings (continuous AF, lens at infinity, automatic
  exposure). With the focus manual or held and the exposure manual, the
  XA2's lens left for infinity and came back, and photos came out blurred
  at random. That request now carries the viewfinder's focus and exposure,
  and is only sent when there is a scan or precapture to cancel.

## 0.47.55 — a pause before each capture, per device profile (patch 0223)
- "capture_delay_ms" in a camera's "overrides" (1-3000 ms) makes the
  engine pause before every capture, after the focus is set, for a HAL
  whose lens is still moving (the XA2, 500 ms). Absent: no pause, as
  before (the JP2).

## 0.47.54 — diagnosing a lens that moves at the shutter: template report, optional preview template (patch 0222)
- The log now records what the preview, photo and RAW requests carry (AF
  mode, capture intent, focus distance, every vendor key with its type and
  value). Read-only.
- A device profile may ask for the photo and RAW requests to be built from
  the preview template ("still_template": "preview"), to test a HAL whose
  still template refocuses at the shutter (the XA2). Off unless asked:
  nothing changes on the JP2.

## app 0.20.34 (ui 158) — the format defaults to the RAW's shape; the 4:3 list on a 16:9 RAW (patch 0221)
- The default format is now the shape of the camera's RAW (4:3 on the
  JP2, 16:9 on the XA2) instead of 4:3 everywhere: an untouched install
  takes all the sensor gives.
- On the XA2 with the v16 binaries the menu could not leave 16:9: the 4:3
  sizes were judged against the largest size of all (5984x3392) and all
  rejected. Each format's sizes are now judged against the largest of
  their own ratio.

## 0.47.53 — the probe lists what the HAL takes: level, capabilities, request and result keys (patch 0220)
- generated-hal.json / caps now report the hardware level, the declared
  capabilities, and the standard request and result keys by name, so a
  port starts by reading what the HAL accepts instead of guessing.

## 0.47.52 — the probe no longer crashes on the Xperia XA2 (patch 0219)
- `indraw probe` aborted at exit on the XA2 ("corrupted double-linked
  list") after writing its file: it created and deleted the HAL's camera
  manager three times in one process, which this 32-bit HAL does not
  survive. The inspection commands (cameras, caps, probe) now share one
  manager per process. Nothing changes for the camera session.

## 0.47.51 — a capture keeps the preview's focus for real (patch 0218)
- A capture taken with the focus "kept" (the 'once' mode after a tap, a
  locked focus) still asked the HAL for continuous AF: the capture request
  had never received the preview's focus. On the XA2 the HAL refocused at
  the shutter and undid the lock; the JP2's did not show it. The capture
  (JPEG and RAW) now copies the preview's AF mode and lens distance.

## 0.47.50 — app 0.20.33 (ui 157) — Xperia XA2: focus in RAW, the 4:3 format, one restart per camera switch (patch 0217)
- In RAW the focus hunted back and forth without end on the XA2: the RAW
  meter's frames kept asking for continuous AF while the preview was in
  manual or 'once'. The meter now follows the preview's focus.
- On a 16:9 sensor the 4:3 format gave 16:9 (it asked for "max"). Each
  format now takes the largest size of its own ratio; the menu says which
  one has the RAW's shape ("as the RAW": 4:3 on the JP2, 16:9 on the
  XA2, whose HAL gives a 16:9 readout of its 4:3 sensor).
- Switching camera started the engine twice; once now.

## 0.47.49 — DNG thumbnails: clipped highlights white, not pink (patch 0216)
- Since 0.47.36 the gallery's DNG thumbnails showed burnt-out skies and
  lamps in pink: the colour matrix read a saturated pixel (all channels at
  white) as too much red and blue. The thumbnail now applies the white
  balance, clips each channel, then the matrix: saturated is white, the
  rest of the picture unchanged. The DNG itself was never affected.

## 0.47.48 — a tighter light check, within and between lens positions (patch 0215)
- The calibration's light check (0.47.47: 20 % within a lens position) is
  now 5 % within a position -- its frames agree within 0.5 % on a steady
  setup -- and 15 % from one position's first frame to the next one's,
  which catches a light that changes between positions (the falloff only
  moves the centre 3-7 % per step). The reason says which. Host-tested on
  the levels of a real run.

## 0.47.47 — the calibration's light check is made per lens position (patch 0214)
- shading calibrate compared every frame's centre level with the very first
  frame and stopped at 20 %. The centre level can change legitimately with
  the lens position (a run stopped at the first frame of the fifth position,
  lens 16), and each capture's gains are relative to its own centre anyway. The check now compares the frames of one position with the
  first frame of that position, which still catches a light or a framing that
  moves during the measurement.

## 0.47.46 — app 0.20.32 (ui 156) — the lens-shading assistant (patch 0213)
- Settings > indRAW > "Calibrate the lens shading": at indRAW's next
  start an assistant opens over the camera. It explains what is needed
  (a diffuser, an even light, nothing but the lens moving during the
  whole measurement), lets you choose a full calibration or adding the
  present light, runs the measurement with a progress bar, and reports
  the file written or why it failed. The engine reports the outcome as a
  cal_done event; the temporary cal_meter / cal_cap traces are gone.

## 0.47.45 — the calibration's colour factors are shading only (patch 0212)
- shading_build_assemble left the light's white balance in the colour
  grids (R = 2.04, B = 1.43 at the centre). They are now normalised to
  the centre: 1 there, the corners' relative drift only. A full on-phone
  calibration now matches the 23 Oct reference within 1 % in luminance
  and colour. The on-phone capture path is validated end to end.

## 0.47.44 — the calibration reads the DNG's black level correctly (patch 0211)
- shading_read_dng read BlackLevel's tag field as the value, but the
  engine writes it as four SHORTs stored at an OFFSET: the black came out
  as 570 instead of 64, every corner went to zero and a good flat field
  was refused as "too dark". Fixed; the host test now writes BlackLevel
  the engine's way and fails on the old reader.

## 0.47.43 — focus rawD actually moves the lens (patch 0210)
- The CLI's F_RAW was 9 but the engine's IR_FOCUS_RAW is 8, so 'focus
  rawD' sent an unknown mode and the lens never moved (reached_diopters
  stayed 0); this is why the calibration captured the same position every
  time. F_RAW is now 8. (Also: 0.47.42/43 catch up the version that 0208
  and 0209 left at 0.47.41.)

## 0.47.41 — calibration progress/diagnostics visible in a terminal (patch 0208)
- In `run` mode the engine's events (cal_progress, and the temporary
  cal_meter / cal_exposure / cal_cap diagnostics) now go to stdout, so they
  appear in the terminal; before, the event channel was attached only in
  stream mode and the lines were lost. Helps find why a good flat field is
  refused by shading calibrate. No capture behaviour change.

## 0.47.40 — the calibration exposure search reaches the target (patch 0207)
- cal_find_exposure started at the lowest ISO and 1/50 s and capped its
  steps, so on a dim flat field it never reached the mid-range centre and
  the corners were refused as too dark. It now starts at ISO 400 / 1/33 s
  and scales time (to 1/2 s) then ISO (to the maximum) by the measured
  ratio: it settles the exposure in one or two tries.

## 0.47.39 — the calibration capture fixes the exposure and never overwrites (patch 0206)
- shading calibrate now fixes the exposure once (centre mid-range, not
  clipped) and uses it for every frame: the AE was drifting between
  positions and ruined the first real run (centre clipped 59 %, gains to
  the ceiling). It also refuses frames whose corners are too dark to
  measure, and a full calibration moves any existing file to previous/
  with a timestamp instead of overwriting it.

## 0.47.38 — the calibration capture command (patch 0205)
- `shading calibrate full cct=K lens=...` / `light cct=K`: the engine
  captures flat fields (RAW through a diffuser) at the given HAL lens
  values, builds the calibration and writes it to
  device-profiles/lens-shading/, merging a new light into an existing
  file. Guards against clipping, darkness and a changing field; reports
  progress. The on-phone assistant screen comes next.

## 0.47.37 — place the lens by its raw HAL value (patch 0204)
- A new focus mode `focus rawD` (engine IR_FOCUS_RAW) sets
  LENS_FOCUS_DISTANCE to the HAL's own value D, skipping the focus
  calibration: the same lens position on every phone of a model, for the
  lens-shading assistant to walk positions. Normal focus is unchanged.

## 0.47.36 — DNG thumbnails show the vignetting correction and real colour (patch 0203)
- The gallery's DNG thumbnail now applies the DNG's gain map (undosed, so
  not darkened for darktable) and the colour matrix (sensor RGB -> sRGB,
  normalised on the as-shot neutral): corners corrected, colours close to
  darktable, instead of dark corners and flat camera RGB. The coming
  assistant uses this for its before/after preview. JPEG thumbnails
  unchanged.

## 0.47.35 — the calibration builder (host side of the assistant) (patch 0202)
- `android/shading_build.h`: reads flat-field DNGs and builds the
  lens-shading calibration (luminance per lens position, colour per light),
  the host side of the coming on-phone assistant. Pure C, 16 host tests
  that write real DNGs, read them back and round-trip the file -- also
  covering the DNG writer. No change to the app yet.

## 0.47.34 — the shipped lens-shading calibration found by the app (patch 0201)
- The JP2's calibration now lives in /usr/share/indraw/lens-shading/,
  which the app's sandbox shows (it was not found from the app).

## 0.47.33 — app 0.20.31 (ui 155) — measured lens shading in the DNG (patch 0200)
- The HAL's vignetting map corrects about half the falloff, ignores the
  lens position and, under tungsten, part of the red. Flat-field series
  (two lights, seven lens positions) showed the falloff follows the lens
  position and the colour follows the light. A measured calibration per
  phone (shipped for the JP2) now gives each DNG its own map, at its lens
  position and light; pivot, strength and maximum gain in indraw.conf,
  as in Ric9k's RAWfish script. docs/LENS-SHADING.md.

## app 0.20.30 (ui 154) — release housekeeping; the zoom's double tap (patch 0199)
- The zoom's double tap (to the max / back to x1) has its own 0.15 s
  window: two deliberate taps are two steps. Quick taps on the warmth and
  tint buttons no longer lose the second one.
- Docs for the release, after an external audit: the patch series
  described as what it is (a documentary record, not replayable from an
  empty tree; patches/README.md explains the numbering), no more "future
  app" in README and DEVICE-PROFILES, this changelog's order fixed and
  its known issues listed, CREDITS typos; .mailmap gives every commit one
  identity; the app requires engine 0.47.32.

## 0.47.32 — the white flash as soon as the pose is over (patch 0198)
- "captured" (the interface's white flash, "you may move") waited for the
  photo's image: for a JPEG, after its encoding, 0.3-0.4 s after a short
  pose. It now goes at the capture result (the frame is read, before any
  encoding), or at the image should the result come late or never; once.

## app 0.20.29 (ui 153) — zoom by holding (patch 0197)
- Holding the zoom + or - zooms progressively: by proportion (x1 to x2
  as long as x2 to x4), slowly at first, faster the longer the hold. A
  tap now steps by 0.25 (twice as many steps); double tap unchanged.

## 0.47.31 — automatic focus stays inside a zoomed frame (patch 0196)
- Zoomed, the automatic focus used the HAL's default area of the whole
  sensor: it took an object just outside the frame and its sharp zone sat
  low. Only when zoomed and no point is tapped, the focus area is now the
  middle third of the zoomed frame; nothing else changes.

## app 0.20.28 (ui 152) — deleting in the gallery: the neighbour replaces it at once (patch 0195)
- The slide to the older neighbour (ui 151) went the wrong way as well:
  with this right-to-left strip, every move Silica animates by itself
  does. The older neighbour now replaces the deleted capture at once,
  without a slide; the deferred removal is gone.

## app 0.20.27 (ui 151) — the gallery strip's own drag threshold; deletion slides the right way (patch 0194)
- The menu/gallery decision now uses the strip's own drag threshold (~1
  cm): a slanting downward swipe reaches the menu first; a flat one is
  the strip's and the gallery follows the finger again. The code that
  handled sideways drags itself (ui 148-149) is gone.
- Deleting the capture shown: the strip first slides to the older
  neighbour (as a swipe), then the deleted one is removed off screen --
  no more slide in the wrong direction.

## app 0.20.26 (ui 150) — deleting in the gallery stays in place (patch 0193)
- After a deletion the gallery went back to the newest capture: its list
  was cleared and refilled. It is now updated row by row, as Jolla
  Camera's own model does: the next older capture takes the deleted one's
  place, sorting goes on; a new capture shows only if the newest was shown.

## app 0.20.25 (ui 149) — the gallery opens again from the viewfinder (patch 0192)
- 0191 broke the gallery swipe: it handed a clearly sideways drag back to
  the gallery strip mid-gesture, which the strip does not take. The
  viewfinder now slides the strip to the gallery itself (animated) on a
  clearly sideways swipe to the right; the menu's diagonal swipe stays.

## app 0.20.24 (ui 148) — menu or gallery: clearer gestures; the 16:9 bands fixed (patch 0191)
- On the viewfinder, a slanting downward swipe opened the gallery: the
  gallery strip now gets a drag only once it is clearly sideways (~0.7 cm,
  under ~27 deg); a downward drag (~0.5 cm, over ~37 deg) opens the menu.
- The 16:9 format's grey bands hid part of a viewfinder that is already
  16:9 since ui 144; now only when the preview could not take that shape.

## 0.47.30 — app 0.20.23 (ui 147) — code and comments reviewed (patch 0190)
- No behaviour change. Comments brought up to date with the last weeks'
  changes (one page with a gallery/camera strip, a viewfinder at the
  photo's proportions, the 2.1 s white-balance press, the capture's 3A
  waits, the Σ preview); unused leftovers removed (a page alias, two QML
  properties, an unused gallery function, an unused CLI type); the
  gallery's id no longer says "page"; the CLI's afwait help, README,
  USER-GUIDE and ENGINE.md corrected.

## 0.47.29 — no precapture without flash (patch 0189)
- A photo taken while the auto exposure was settling sent a precapture,
  the flash's metering sequence: on the JP2 it outlasts 0.5 s and its state
  lingered, so the next shots each sent another and waited 0.5 s (five in
  a row in a log, ~0.87 s each). Without flash there is no precapture any
  more: the photo waits at most 0.5 s for the continuous exposure to
  settle, after cancelling a lingering precapture. With flash, unchanged.

## 0.47.28 — the 1.5 s wait only for the flash (patch 0188)
- Since 0.47.21 every photo taken while the automatic exposure was still
  settling (just after moving) could wait up to 1.5 s (1.2 s seen). The
  1.5 s wait is now only for a flash shot (its metering needs it) or an
  AF scan asked for; otherwise at most 0.5 s.

## app 0.20.22 (ui 146) — the gallery from the start; the vendor tests written down (patch 0187)
- The gallery said "No captures yet" until a photo was taken: its folders
  were given after its creation. Given at creation now; a file still
  being read no longer aborts the list (retried a moment later).
- docs/VENDOR-TESTS.md: every chipset-key test with numbers (3DNR: echoed,
  no effect, the maze is elsewhere; MFNR: works, small gain, off in good
  light in auto) and the override line to keep the MFNR in auto.

## app 0.20.21 (ui 145) — the deck scales to the screen (patch 0186)
- On a small screen the deck is scaled down as a whole (to 50 % at most)
  so the viewfinder keeps its full width; only beyond that does the
  viewfinder shrink. Black, not white, beside a narrower viewfinder.

## 0.47.27 — app 0.20.20 (ui 144) — any screen, any photo shape (patch 0185)
- The preview takes the photo's proportions (the XA2's 16:9 photos got a
  square preview, stretched), and the viewfinder follows them.
- On short screens the viewfinder shrinks (centred, black at the sides)
  so the deck keeps its minimum height: on the XA2 the shutter row was off
  the screen and the captions overlapped.

## 0.47.26 — crops in active-array coordinates (patch 0184)
- The engine added the active array's offset to its crops and regions;
  Camera2 counts them from the active array's corner. The full-frame crop
  overflowed by the offset: harmless on the JP2, a fatal device error on
  the Xperia XA2 (offset 8,8), whose viewfinder froze after two frames.

## 0.47.25 — 32-bit: float arguments reach the engine right (patch 0183)
- On 32-bit ARM, Android (armeabi-v7a) and Sailfish (armv7hl) pass float
  arguments in different registers: every engine call with a float
  (focus, zoom, loupe, tap, view window, vendor keys...) read garbage, and
  "focus continuous" crashed on the Xperia XA2. The engine's entry points
  now use the hard-float convention on 32-bit ARM.

## build: the app always builds from clean; binaries checked (patch 0182)
- 0181 relied on `sfdk build --clean`, which did not remove the app's
  in-tree objects and binary: the armv7hl package still carried the
  aarch64 binary. The app's spec now deletes them before every build (two
  C++ files: seconds); build-all.sh checks with file(1) that the CLI and
  the app are binaries of the target's architecture, and stops otherwise
  (no check possible = stop). The architecture memory of 0181 is gone.

## build: switching architecture is safe (patch 0181)
- Building for armv7hl after aarch64 packaged the app's stale aarch64
  binary (its in-tree build was not cleaned): the package asked for
  ld-linux-aarch64. build-all.sh remembers the last architecture and
  rebuilds the app from scratch when it changes, then checks that an
  armv7hl package asks for no 64-bit library.

## 0.47.24 — the 32-bit engine package installs (patch 0180)
- The armv7hl engine package required `libhybris-common.so.1()(64bit)`,
  the 64-bit name, and could not be installed (Xperia XA2). The
  dependency now takes the right name per architecture; check-host.sh
  refuses a "(64bit)" dependency outside an `%ifarch aarch64` block.

## 0.47.23 — app 0.20.18 (ui 143) — vendor-key diagnostics; the flash white withdrawn (patch 0179)
- The probe's generated-hal.json gains `session_keys` and `vendor_chars`
  (the values of the vendor characteristics); after applying
  `vendor_request` entries, the log says what the preview results report
  for each key -- to tell "accepted" from "applied".
- The flash's own white (`flash_neutral`) is removed, code and docs: not
  mature enough, not a priority. An override still containing
  flash_neutral is now refused as an unknown key: remove the line.
- The gallery's "n / N" counter sits below the notch.

## app 0.20.17 (ui 142) — gallery and camera in one strip, as Jolla Camera (patch 0178)
- Leaving the gallery was two movements (the strip, then a page
  transition catching up). As in Jolla Camera, the camera page now holds a
  PagedView [ gallery | camera ]; the gallery is a nested PagedView, right
  to left, newest next to the camera: one continuous movement either way.

## app 0.20.16 (ui 141) — commented references; peaking and zebra out of the menu (patch 0177)
- `indraw.conf.example` and `override-hal.example.jsonc`, every key with its
  function, values and limits, installed next to the real files at each
  start (the real files untouched).
- The Peak and Zebra tweak columns left the menu (indraw.conf keeps them).

## 0.47.22 — (the flash's own white: withdrawn in 0.47.23)
- The DNG's AsShotNeutral follows the applied gains whenever the shot's
  AWB is off (kept). The flash white itself was removed in 0.47.23.

## app 0.20.15 (ui 140) — start in manual focus and exposure (patch 0175)
- Settings > indRAW > "Start in manual focus and exposure": the app opens
  with the focus manual at the last distance and both wheels pinned at the
  last ISO and speed (advanced mode; off by default).

## app 0.20.14 (ui 139) — the gallery as in Jolla Camera (patch 0174)
- No more loop: a strip that opens on the newest capture, older ones to the
  left, ending at the oldest; from the newest, a right-to-left swipe returns
  to the camera; "3 / 27" says where you are.

## app 0.20.13 (ui 138) — the menu trimmed (patch 0173)
- Warmth, Tint (now on the deck) and AF wait (the engine's 1.5 s default)
  left the menu, with their code.
- Scenes only when Settings > indRAW > "Scenes in the camera menu (not yet
  implemented)" is on (off by default), then in simple mode too.
- The menu opens on a 20 % swipe (40 % before).

## 0.47.21 — app 0.20.12 (ui 137) — the measured white, refined (patch 0172)
- The press is 2.1 s; the zone being measured is drawn until the measure
  is over.
- At start a measured white is kept only if "Keep previous manual WB" is
  tapped within 6 s (a bar runs out); otherwise automatic again.
- The DNG records the white actually applied (AsShotNeutral from the
  applied gains when the white is manual), and EXIF WhiteBalance says
  manual, in the JPEG and the DNG.
- The capture's 3A wait defaults to 1.5 s (flash metering needs it).

## 0.47.20 — app 0.20.11 (ui 136) — measure the white on a neutral object (patch 0171)
- A 3 s press on the kelvin or tint readout measures the white on the
  circle's spot (or the middle) from the RAW data and keeps it: neutral
  JPEGs whatever the HAL's AWB thinks. The ± steps apply on top; a double
  tap returns to automatic; kept across restarts with a banner (Keep /
  Auto). Engine: `wb pick`, `wb fixed`, event `wbpick`.

## 0.47.19 — the kelvin readout the DNG way (patch 0170)
- The colour temperature beside the shutter used one calibration matrix
  and read 1000-1300 K too low away from daylight. It now interpolates the
  sensor's two matrices in 1/T and solves for the self-consistent
  temperature, as the DNG SDK and darktable do (`android/colortemp.h`,
  tested on PC against five JP2 DNGs).
- UI-NOTES and USER-GUIDE: the HAL's automatic white balance measured --
  it corrects only part of the way (daylight cold, lamps warm).

## 0.47.18 — the red Σ message only at the real limit (patch 0169)
- "too dark to measure" appeared whenever the Σ preview frame was dark, so
  also in manual when the photo itself was just under-exposed (Σ4s at
  ISO 100 in a dim room). It now appears only at the limit: the frame at
  0.5 s and the maximum ISO, its signal still in the noise. Below that,
  a dark frame is a dark photo (the ± number, or the loop, handle it).
- USER-GUIDE: the message's wording, and two words (DN, RAW16). ROADMAP:
  the boosted-preview idea in reserve (blue frame, trust the histogram
  only), with the analog-gain test as its prerequisite.

## 0.47.17 — fix: the camera hung at start (patch 0168)
- 0.47.15 locked g.lock around the colour-temperature update inside a
  block that already holds it; the lock is not reentrant, so the preview
  callback deadlocked at the first frame, and everything else with it
  ("Starting camera..." forever). The extra lock is removed;
  `check-host.sh` now refuses a g.lock taken while held
  (`scripts/lockcheck.awk`).

## 0.47.16 — app 0.20.10 (ui 135) — the Σ viewfinder at a usable rate (patch 0167)
- A Σ preview ran at the 0.5 s ceiling: 2 frames/s at best, so metering
  and focusing crawled. The controller now previews one frame of the same
  exposure as short as a target rate (10/s, `sigmaPreviewFps` in
  indraw.conf), raising the ISO; lengthened only at the maximum ISO; past
  the ceiling the deficit is compensated in the measure. Messages under the
  Σ banner: preview slowed (ISO limit), darker than the photo (histogram too
  dark), too dark to measure. User guide: how and why, and the hardware's
  limits (0.5 s, the sensor as the only meter, the analog gain unverified).

## docs (patch 0166)
- ROADMAP: the lens-shading question -- the HAL's map half-corrects the
  JP2's vignetting (measured), the earlier RAWfish calibration format to
  reuse, and the measurements at several focus distances to make before
  deciding whether to replace the HAL's map, combine with it, or not.

## 0.47.15 — engine audit fixes (patch 0165)
- From an external review of `indraw.c`: the preview-frame save used the
  caller's path buffer after the lock (a timeout could free it) -- the
  engine keeps its own copy; `stream_fd` is protected by one lock
  (`out_lock`) everywhere, so a `stream stop` cannot race a writer; a DNG
  stack now emits `written kind=dng` like any photo; the command-side
  writes of the spot, zoom, loupe, EV and the colour temperature are under
  the lock the readers take; the locks are statically initialised; the
  focus-calibration table is validated (increasing distances, non-
  decreasing lens values) instead of interpolated blindly; a stack aborted
  before its first frame fails instead of taking one; stale "no libm"
  comments corrected; `caps proto=1` versions the protocol; the meter's
  need for a stream is documented.

## 0.47.14 — the histogram covers the displayed window exactly (patch 0164)
- 0.47.13 restricted the raw histogram to the HAL's crop, which on the JP2
  (centre-only cropping) is the whole image once the loupe is off centre.
  The controller now tells the engine the window actually displayed
  (`viewwin`); both meters cover that.

## 0.47.13 — app 0.20.9 (ui 134) — histogram of what is shown, the spot highlighted (patch 0163)
- The raw histogram covers the area the viewfinder shows (zoom, loupe),
  like the jpg one. With a reference circle, both meters add the spot's
  own histogram, drawn as bright outlines over the whole picture's.

## 0.47.12 — app 0.20.8 (ui 133) — fine white balance, kelvin and tint readouts (patch 0162)
- Three + and three − across the centre column, coloured by what they do:
  warmth (orange / blue, 5 % red/blue), zoom (white), tint (magenta /
  green, 5 % green); a tap shows what it added. Beside the shutter, the
  white balance in force in real terms (kelvin, Duv), estimated by the
  engine from the camera's colour gains and the sensor's calibration
  (`cct=` / `duv=` in the `ae` line); a readout is coloured while its shift
  is not zero, a double tap on it resets the shift. Step sizes in
  `indraw.conf` (`fineWarmthStep`, `fineTintStep`).

## 0.47.11 — app 0.20.7 (ui 132) — photos upright on the ground (patch 0161)
- Photos were oriented relative to the phone (the sensor mounting only).
  The app reads the phone's physical rotation from its tilt sensor,
  independent of the screen's orientation lock, and the engine tags each
  JPEG and DNG with the mounting plus that rotation.

## build: 32-bit targets (patch 0160)
- The engine's library is built for the ABI of the sfdk target (arm64-v8a
  for aarch64, armeabi-v7a for armv7hl) and installed in droid-hybris'
  lib64 or lib accordingly; the app spec no longer pins an architecture
  (`BuildArch`), which refused the armv7hl target.

## 0.47.10 — app 0.20.6 (ui 131) (patch 0159)
- The Σ progress no longer showed: the app marked "stacking" when it sent
  the stack command, which the controller now issues. The engine announces
  the start (`stack_start n=`) and the app follows that.
- "jpg yuv" is hidden from the TYPE button until it exists.
- Settings: "Mode at start" (as left / simple / advanced).

## 0.47.9 — app 0.20.5 (ui 130) — clean-up, the architecture complete (patch 0158)
- Step 7 of ARCHITECTURE.md: the interface no longer reads the live AE /
  AF states or the lens position (unused since steps 3-4); the page's
  header describes the split. The controller layer is complete: the
  engine talks to the sensor, the controller behaves, the interface shows.

## 0.47.8 — app 0.20.4 (ui 129) — the shooting decisions in the controller (patch 0157)
- Step 6 of ARCHITECTURE.md: a shutter press is a request (`sh ...`); the
  controller decides the capture lines (held pair, manual distance, stack,
  burst, bracket, JPEG processing), host-tested; the CLI runs them. Same
  behaviour for the user.

## 0.47.7 — app 0.20.3 (ui 128) — the geometry in the controller (patch 0156)
- Step 5 of ARCHITECTURE.md: zoom, loupe, windows, the gesture rule, the
  loupe throttle and the taps' mapping run in the controller (`ctl_view.c`,
  host-tested); commands `vw ...`, event `vwstate`. The page keeps the view
  rotation and the drawing. Same behaviour for the user.

## 0.47.6 — volume-key focus steps without lag (patch 0155)
- Each volume-key step waited for the lens before the next (the engine's
  live focus command waits for a manual distance), so steps piled up: the
  display jumped by groups and ran on after the key was released. The
  controller now updates its state first and sends the distance with
  `nowait`; the engine returns at once.

## 0.47.5 — app 0.20.2 (ui 127) — the focus in the controller (patch 0154)
- Step 4 of ARCHITECTURE.md: the focus behaviour (modes, the tap's search
  and its guards, hold, manual distance and steps, late lock, the exposure
  couplings) runs in the controller (`ctl_focus.c`, host-tested); commands
  `fc ...`, event `fcstate`. The page keeps the geometry and draws the
  circle it is told. Same behaviour for the user.

## app 0.20.1 (ui 126) (patch 0153)
- In the loupe the exposure was held for as long as it was open: the wheels
  looked blocked, AE included. It is held only while a finger moves the
  loupe; still, everything works as outside it.

## 0.47.4 — controller: captures without the lock; vfmeter tagged; vendor keys (patch 0152)
- A photo, a burst or a stack ran under the controller's lock: the engine's
  events (a stack's progress) would have stalled behind it, and the engine's
  event writes with them. Long commands now run with the lock released; the
  controller defers its own engine commands meanwhile and re-applies after.
- `vfmeter` carries the pair its frame was exposed with (from the frame's
  result, by timestamp); the exposure loop's settle check uses it instead of
  the last live values, which could lag by a frame.
- `override-hal.json` gains `vendor_request`: chipset keys (tag, type,
  value, on preview/photo/all) set at open and logged; the engine does not
  interpret them (`indraw_vendor_set`). ROADMAP: the JP2's keys, the 3DNR
  mode (`0x80010000`) first to try on the viewfinder maze.

## 0.47.3 — app 0.20.0 (ui 125) — the exposure in the controller (patch 0151)
- Step 3b of ARCHITECTURE.md: the controller drives the exposure (from
  `caps`, `ae`, `meter`, `vfmeter`; commands `xp ...`; state `xpstate`),
  issuing the engine's exposure / ev / meter lines itself (logged `c> `).
  `ExposureLogic.qml` is a view. Same behaviour as before for the user.

## 0.47.2 — the controller's exposure logic, with tests (patch 0150)
- Step 3a of ARCHITECTURE.md: `sailfish/ctl_exposure.c`, the exposure
  behaviour ported to C as pure logic, and its host test (seven rules on a
  simulated scene with HAL latency), run by `check-host.sh`. Compiled into
  `indraw`, not wired yet: nothing changes on the phone.

## app 0.19.14 (ui 124) (patch 0149)
- Back to focus first: the search runs with the HAL's own AE on (its AF
  relies on its 3A; under an app-imposed pair it was slow and "not sure"),
  the app's spot measure follows the search. Fast and sure again; the
  "light first" order of ui 118-123 is dropped, with its machinery.

## app 0.19.13 (ui 123) (patch 0148)
- A tap was slower than before: the focus search waited for the exact
  exposure. It now starts as soon as the point is within one stop of its
  target (usually at once); the fine corrections follow the search.

## app 0.19.12 (ui 122) (patch 0147)
- The circle went dashed after one second and never turned solid when the
  focus search took longer (dark scenes): the search limit followed the
  photo's "AF wait" setting (300 ms). It is 3 s now, and a lock reported
  after it still counts (lens held, circle solid).

## build fix (patch 0146)
- The NDK link of `libindraw.so` lacked `-lm` (pow() in the new viewfinder
  meter): `build-android.sh` links it; `check-host.sh` now refuses a libm
  call without it.

## 0.47.1 — app 0.19.11 (ui 121) — the viewfinder meter in the engine (patch 0145)
- Step 2 of ARCHITECTURE.md: the engine measures the viewfinder frame it
  sends (mean, clipping, histogram, the tap's spot through the frame's real
  crop) and sends `vfmeter`; the app's item stops measuring. One spot for
  both meters, set by the tap. Nothing changes for the user.

## docs (patch 0144)
- Why the raw histogram sits left of the jpg one with a bigger low bar
  (USER-GUIDE, UI-NOTES).

## app 0.19.10 (ui 120) (patch 0143)
- The camera starts in continuous focus ("auto"), no longer in "once".

## 0.47.0 — the controller layer, step 1 (patch 0142)
- A controller layer in the `indraw` process (`sailfish/controller.c`,
  docs/ARCHITECTURE.md): the engine's state events go to it through a pipe
  (`indraw_set_event_fd`) and it forwards them to the stream (`indraw_emit`,
  in order with the frames). Pass-through for now; the camera's behaviour
  will move there piece by piece. Host test in `check-host.sh`. Nothing
  changes for the interface.

## 0.46.7 — focus window in the loupe (patch 0141)
- The focus region shrank with the loupe like the exposure spot (1.5 % of
  the field at 4x): too little texture for the contrast AF, which locked 2
  taps out of 20 in the loupe (nearly every one outside it). The AF region
  now keeps at least 5 % of the sensor's short side; the exposure spot stays
  as small as the loupe shows.

## 0.46.6 — app 0.19.9 (ui 119) — no exposure after the search starts; raw viewfinder beat (patch 0140)
- The circle still failed to settle at times: the light phase's time limit
  could let a last exposure correction land during the focus search. The
  light phase is now ended for good before the search; a search without an
  outcome shows the circle dashed.
- In raw, the viewfinder beat slightly: the meter's preview frames came with
  the photo crop and no "fcrop". They now carry the preview crop and are
  announced like the others.

## 0.46.5 — app 0.19.8 (ui 118) — light then focus; the spot on the scene (patch 0139)
- A tap: light first (spot measure / loop settles), then the focus search,
  with no exposure change during it; a stale "locked" from the previous tap
  is no longer taken for the result.
- The spot is a box on the scene (12 % of the frame: small in the loupe),
  mapped into each viewfinder frame through its real crop; the RAW meter's
  box follows the loupe too; both sampled densely (about a thousand points).
- The loupe's sharp crop was never sent when the finger lifted (a handler
  read a value not yet updated).

## 0.46.4 — app 0.19.7 (ui 117) — focus first, then light; spot EV; smooth loupe (patch 0138)
- In "once" the circle seldom turned solid: the spot exposure's corrections
  replaced the preview request during the focus search and interrupted it.
  The light is now measured when the search has ended (or after the AF wait).
- Manual and semi-automatic exposure: the circle shows the point's light as
  an absolute EV (ISO 100) above it. The engine's caps line gives the lens
  `aperture`.
- The loupe pan was jerky: the HAL crop changed on every move (each change
  replaces the preview request). During a pinch or a pan the view is now a
  display enlargement; the HAL crops for real detail when the finger lifts.

## 0.46.3 — app 0.19.6 (ui 116) — circle and loupe pan (patch 0137)
- The circle no longer turned solid: it followed the live AF state, which
  goes back to 0 when "focus hold" turns the AF off right after the lock.
  It now shows the outcome of its own search, latched.
- Zoom/unzoom jumps while panning the loupe: the display magnification was
  computed from the crop requested, which the HAL applies a few frames late.
  The engine now sends each frame's real crop ("fcrop"), and the viewfinder
  item maps the requested view window into it.

## docs (patch 0136)
- ARCHITECTURE.md: one term, "interface", made precise as "interface (QML)"
  or "interface (C++ item)" where it matters. ROADMAP.md: the RAWfish merge
  is a "possible shape".

## docs (patch 0135)
- `docs/ARCHITECTURE.md` (proposal): engine (sensor commands and returns),
  a new controller layer in C (the camera's behaviour, testable on a PC),
  the interface (display and gestures); where each function goes, the
  protocol that follows, the migration steps.

## app 0.19.5 (ui 115) — no gallery from the loupe (patch 0134)
- A left-to-right drag in the loupe opened the gallery: our handler ignored
  it, but Silica's own back gesture (to the gallery page) took it. The
  page's back navigation is off while the loupe is open or a stack runs,
  and the loupe's pan cannot be stolen.

## app 0.19.4 (ui 114) — level in every orientation (patch 0133)
- The level's line turned green only in normal portrait: the roll was
  wrapped to -180..180, so a level phone in the three other orientations
  read +-180. A horizon has no direction: the roll is folded to -90..90.

## 0.46.2 — app 0.19.3 (ui 113) — consistency audit (patch 0132)
- A spot held in automatic is now what photos and bursts are taken with
  (they were shot in the HAL's AE, unlike the viewfinder).
- Flash with a held or manual pair: "auto" does not fire (it used to count
  as "on"), "on" fires a single flash.
- Scenes: a tap does not start the spot measure under a scene; a scene
  switched on stops it.
- A (re)started engine clears the circle and the loupe (the new session
  knows neither); simple mode returns to automatic exposure; the landscape
  AE button removes the circle like the portrait one.

## 0.46.1 — app 0.19.2 (ui 112) — loupe pan on centre-only HALs (patch 0131)
- The pan in the loupe did nothing when the HAL only crops around the centre
  (SCALER_CROPPING_TYPE CENTER_ONLY: it re-centres every crop). The engine
  reports `crop_free` in caps; on such a HAL the app keeps the HAL crop just
  wide enough to contain the panned view and pans in the display.
- Docs: the circle never disappears by itself (user guide, notes).

## app 0.19.1 (ui 111) — the circle measures the light again (patch 0130)
- In automatic exposure the exposure was set on the whole frame, not the
  circle: the HAL's AE region + lock (0125) did not work on the JP2 (the
  lock came before the region had acted). The app now measures the spot and
  sets the exposure itself, in at most four corrections, then holds the
  pair until the circle goes. Every circle measures the light (in full
  manual, the +/- indicator reads the spot).

## 0.46.0 — app 0.19.0 (ui 110) — the loupe shows real detail (patch 0129)
- Engine: `loupe FACTOR CX CY` crops the PREVIEW request only (photos, RAW,
  meter keep the photo crop); the zoom now sets the photo crop on photos and
  the zoom+loupe crop on the preview. `tap` takes a point of the viewfinder
  frame and maps it to the sensor (it ignored the zoom before); the region
  is 6 % of the frame, so smaller in the loupe.
- App: one coordinate model (zoom, frame and display windows); the loupe is
  a real crop up to the HAL's maximum, display enlargement beyond; while it
  is open the exposure does not move unless a tap meters a spot in it.
  Pv noise / Pv sharpen renamed Vf noise / Vf sharpen.
- `docs/ROADMAP.md`: the viewfinder maze (temporal noise reduction, a
  hypothesis to verify), viewfinder transport steps, RAW viewfinder set aside,
  merge with RAWfish, measurements to make.

## 0.45.3 — app 0.18.6 — complete Requires (patch 0128)
- App: one Requires per QML import (Silica, Gallery, QtQuick, QtQuick.Window,
  folderlistmodel, QtSensors for the level, Nemo Policy / Configuration /
  KeepAlive).
- Engine: libhybris-common and droidmedia, both loaded with dlopen (rpm could
  not see them); droidmedia only starts the binder thread pool.

## app 0.18.5 (ui 109) (patch 0127)
- The FOCUS mode "circle" is now called "once" (one scan where you tap, then
  held); the reference circle itself keeps its name.

## 0.45.2 — app 0.18.4 (ui 108) — preview processing separate (patch 0126)
- Engine: `preview NOISE EDGE` sets the viewfinder only; photos never inherit
  it (their modes come with each command, else the still-capture template).
  A photo choice (no NR, sharpening) had made high-ISO previews a maze.
- App: Noise / Sharpen are the photos'; new optional columns Pv noise / Pv
  sharpen (Settings > Apps > indRAW > "Preview processing in the camera
  menu"), default fast NR and no sharpening. "Denoise" renamed "Σ denoise".

## 0.45.1 — app 0.18.3 (ui 107) — a tap holds focus and exposure (patch 0125)
- The 0119 "program AE" on the spot is removed: it replaced the preview
  request several times a second, which made the preview jerky and let the
  focus wander after a tap. Now a tap fixes both, once each: when the scan
  has locked the lens is held at its reported position (`focus hold`, AF
  off -- the same rule now freezes the lens for stacks), and when the HAL's
  AE has converged on the point the exposure is held (`aelock on`). Freed
  by a tap on the circle, AE, or a focus-mode change.

## app 0.18.2 (ui 106) (patch 0124)
- The icon at every launcher size (86, 108, 128, 172 px), generated by
  `scripts/make-icon.py` (only 86 px was installed: the launcher kept showing
  the old icon at its own size).
- Flash: the first column of the menu, kept in simple mode.

## icon (patch 0123)
- New app icon: the dark Sailfish-style tile filled with coarse sensor noise,
  crossed by three analog interference lines.

## docs (patch 0122)
- UI-NOTES (menu columns as they are now, status since ui 78), README (meter
  spot, caps fields), ENGINE (tap and the spot meter), USER-GUIDE (exposure
  following the circle) brought up to date.

## 0.45.0 — app 0.18.0 (ui 105) — burst and flash (patch 0121)
- Engine: `burst NAME [n=2..8]`: the frames in ONE capture call, back to
  back at the sensor's pace, one exposure (manual, or the live automatic pair
  frozen), images queued by the JPEG callback and copied out at once, Exif
  per file. The Bracket x3 uses it in JPEG.
- Engine: `flash off|auto|on|torch`: in automatic exposure the flash-aware AE
  modes and a precapture (pre-flash metering, not skipped when a flash may
  fire); with a manual exposure a single flash on the shot's request only;
  torch on the preview. caps reports `flash`. The app has a Flash column
  when the camera has a flash.

## app 0.17.2 (ui 104) (patch 0120)
- Focus cal.: a distance or "clear" is armed by a first tap (blinking red)
  and carried out by a second tap on it within 4 s.
- Bracket: a "x3" value -- three shots in a row at the same exposure,
  queued at once.

## 0.44.6 — app 0.17.1 (ui 103) — spot metering that stays (patch 0119)
- The light measured at the tapped circle used to drift back to the average
  (the HAL drops its AE region): the meters now measure only the spot while
  the circle stays, and in automatic mode the app keeps the exposure on it
  itself (program AE). Removing the circle hands back to the HAL.
- Grid: the menu owns the state; it no longer stays on.
- Level: the horizon line turned the wrong way (roll sign).

## 0.44.5 — app 0.17.0 (ui 102) — level, manual focus from a tap, user guide (patch 0118)
- Engine: the `ae` line carries `focus_real`, the lens position as a real
  distance (the focus calibration inverted); a single calibration point now
  shifts the whole 1:1 scale instead of fixing every distance to one value.
- Manual focus: a tap focuses once on the point, then the distance found
  becomes the manual distance (shown under the circle); the volume keys
  continue from it.
- The "grid" notch button became "level" (horizon line from the
  accelerometer, roll and tilt, green when level); the grid is a menu column.
- `docs/USER-GUIDE.md`: the app screen by screen, the menu, the gallery, the
  Settings page, focus calibration, files.

## docs (patch 0117)
- `docs/ENGINE.md`: the engine's complete command reference -- invocation,
  every stdin command with its options and limits, override fields with
  ranges, exit codes, examples. The CLI's stale header comment (old option
  syntax) now points to it.

## 0.44.4 — override file help (patch 0116)
- `indraw probe` writes the starter `override-hal.json` with one block per
  camera and the HAL's own values beside the fields that correct them
  (`_hal_...`, reference only); not a copy of `generated-hal.json`, on purpose.
- The engine checks the override file at every open: unknown keys and
  out-of-range values are logged and ignored, a structurally broken file is
  ignored as a whole, a camera without a block is reported.

## app 0.16.5 (ui 101) — menu swipe up (patch 0115)
- The upward swipe that should close the settings menu never worked (its
  MouseArea gave the press away). It now closes the menu from anywhere,
  the column band included.

## docs (patch 0114)
- `docs/STACKING.md`: dark frames at 0.5 s, cold and right after a Σ4m: within
  2 % of the 1/100 s readout noise, no thermal offset -- dark current is
  negligible on the JP2 at Σ durations; data and plot in `docs/measurements/`.

## docs (patch 0112)
- `docs/STACKING.md`: the JP2's dark-frame measurement (no dual conversion
  gain; ISO 100-400 at the readout floor) and what it means for Σ shots;
  the plot and data in `docs/measurements/`.

## 0.44.3 — stacking reviewed (patch 0111)
- Formulas checked against the literature and a simulation (`docs/STACKING.md`):
  brightness exact; a stack is a sum, as it must be; its noise is sqrt(n)
  better than one pushed frame and worse than a true long exposure in dim
  light (one read noise per sub-frame -- the 1/2 s ceiling is the limit).
- Each frame's own black level (the HAL's dynamic black) is removed, not n
  times the first one: shadows stay neutral when the black drifts.
- 16-bit headroom: data and DNG levels scaled by 64 on a 10-bit sensor, so the
  fractions from the per-frame blacks and the denoise division are kept.

## app 0.16.4 (ui 100) (patch 0110)
- "Σ stacking: experimental feature" on the viewfinder while a Σ speed is
  selected.

## 0.44.2 — app 0.16.3 (ui 99) — stacks as one long exposure (patch 0109)
- 0.44.1 kept the light of all sub-frames but left the DNG's black and white
  at single-frame values over pixels holding base pedestals and up to base x
  white: lifted, noisy, magenta images. The stack is now written as one long
  exposure: the extra pedestals removed per CFA phase, single-frame black and
  white, highlights clipped at white; noise profile adjusted.
- Gallery: "DNG quick preview" banner on the top edge of the picture, with
  "Deleting this preview deletes the original DNG file."

## build fix (patch 0108)
- `app/rpm/indraw.spec`: the Settings page's two `%files` lines had landed
  in `%install` (the build ran them as commands). `scripts/check-host.sh`
  now refuses a bare path line in any spec's `%install`.

## 0.44.1 — build fix (patch 0107)
- `sailfish/indraw.c` lacked `<unistd.h>` (access, unlink): the build
  engine's strict C11 failed. `scripts/check-host.sh` now compiles the CLI
  with the same flags as the real build, so this cannot slip through again.

## 0.44.1 — app 0.16.2 (ui 98) — stacks really accumulate (patch 0106)
- Stacks divided the sum by the number of frames: every Σ duration came
  out as bright as one 1/2 s sub-frame (only the DNG's white level said
  otherwise). The sum is now kept -- divided only by the denoise factor and
  by the power of two that fits 16 bits, with black/white scaled to match --
  so brightness follows the duration, and the DNG preview shows it.
- A Σ speed forces raw and greys TYPE; the previous type returns after.
- Shutter wheel: the Σ is its own small label and the shot time a tight
  second line, both fitted to the column (the Σ and the end of the brackets
  were cut off).

## app 0.16.1 (ui 97) — fine focus steps, device tuning in Settings (patch 0105)
- Manual focus in 0.05-diopter steps (200 over the range, auto-repeat when
  the key is held) so a calibration point can be placed precisely.
- Settings > Apps > indRAW: "Device tuning" -- a switch showing the Focus
  cal. column, and a button that asks the app to write the device profile
  files (probe) at its next start, with the date once done.

## 0.44.0 — app 0.16.0 (ui 96) — focus calibration assistant, housekeeping (patch 0104)
- "Focus cal." menu column: focus on a target at a known distance, tap the
  distance, the lens value is recorded (`calib D` command,
  `focus-calibration.json` merged over the override file, applied at once).
  No diopters to know.
- `indraw probe` writes a starter `override-hal.json` when there is none;
  `docs/GENERATED-HAL.md` explains every field of the generated file.
- README: the "atomic" principle stated with its two deliberate exceptions
  (the app's own priority loop, scene modes); the former name recorded.
- Author Ric9k in LICENSE, README, CREDITS, specs; scripts reviewed (dark
  analysis script translated to English, the sweep calibration marked as
  the advanced method).

## app 0.15.1 (ui 95) — gestures (patch 0103)
- With the loupe on, one finger pans the window (the swipes being off, the
  finger is free); two fingers are only needed to zoom.
- A swipe interrupted by a second finger (or the system) left the menu
  half-way: `open = false` on an already closed menu moved nothing. The menu
  now always settles through one function. No gallery/menu swipes while the
  loupe is on; a pinch start cancels a swipe in progress.
- Two-finger gestures are classified once per gesture (spread > 15 % =
  zoom about the centre, else centre moved = pan): the per-update 1 % test
  had made pans look like zooms.

## 0.43.0 — app 0.15.0 (ui 93) — DNG previews from the raw, output settings (patch 0102)
- The DNG's NAME_vf.jpg preview is rendered by the engine from the DNG's own
  pixels (half size, as-shot white balance, gamma), via a PPM the app turns
  into the JPEG rotated upright -- a stack's preview now shows the stack's
  exposure, not the last viewfinder frame. Output settings (prefix, JPEG
  and DNG folders) on indRAW's page of the system Settings app (dconf
  `/apps/indraw/output`; engine options `--jpgdir` / `--dngdir`); the
  gallery merges the two folders. `docs/PORTING.md`. Previews live in the hidden
  `.previews/` subfolder (with a `.nomedia` marker): the system gallery never
  shows them as photos;
  share/details/delete in indRAW's gallery act on the DNG itself.
- Gallery: a DNG page without a preview could not bring the overlay back
  (no viewer to tap), so the page could not be left; fixed.

## 0.42.0 — app 0.14.0 (ui 88) — stacking (patch 0101)
- Shutter wheel: Σ positions 1 s .. 8 min (photo-equivalent) with the real
  shot time in brackets, measured per device; the Σ drawn smaller.
- Stacks freeze the lens at its reported position (AF OFF used to send it
  to infinity: the focus changed mid-stack) and no longer scan.
- Progress events, black viewfinder with frames/time left, abort that keeps
  the frames so far (SIGUSR1 or the app's stdin closing); engine kept alive
  through inactivity only while a stack runs. "Denoise" setting (2x/4x
  frames divided out). Frame cap 4096. The screen stays on during a stack
  (Nemo.KeepAlive) and every control but the abort is locked.

## 0.41.0 — app 0.13.0 (ui 87) — robustness review (patches 0097–0099)
- Exif Make/Model are the device's own Android product properties.
- The HAL's JPEG is handled as untrusted bytes (segment lengths bounded);
  AWB gains copied under lock; settings and `simple.json` parsed and clamped;
  engine auto-restart (three tries, growing pause); sandbox permissions
  reduced to Camera, Pictures, MediaIndexing.
- `docs/ROBUSTNESS.md`, `docs/BUILDING.md`, `scripts/build-all.sh`.

## 0.40.x — Exif in the JPEGs (patches 0095–0096)
- The engine writes its own Exif APP1 into the HAL's JPEG: exposure and ISO
  as the HAL reported applying them, focal length and 35 mm equivalent,
  f-number, dates, orientation copied from the HAL's tag, Exif/Flashpix
  versions, colour space; placed after the JFIF segment.
- The app declares MediaIndexing so captures are indexed without delay.

## 0.39.0 — app 0.12.0 (ui 86) — fast shots (patch 0094)
- A photo no longer asks for a new AF scan (the live focus already set the
  lens) and skips the AE precapture when the preview's AE is converged:
  ~0.35 s per shot instead of ~1.7 s. "AF wait" setting for the cases that
  do scan.
- RAW stream always "max"; a camera switch resets the JPEG size: starting
  the front camera or a 16:9 size no longer fails.
- Loupe: zoom about the centre, two-finger pan, the reference circle follows;
  peak line width in the device file; AWB presets reset warmth/tint.
- `docs/UI-NOTES.md` records the EV and white-balance mechanisms vs RAWfish.

## 0.38.0 — app 0.11.0 (ui 85) (patch 0093)
- Peaking by Laplacian (blurred edges no longer light up), 1-pixel red lines.
- Manual white balance as a shift from the HAL's AWB (`wb shift=S tint=T`),
  with a correct return to AWB.
- Simple-mode brightness slider rewritten (own component, -3..+3 EV);
  loupe diagonal; gallery keeps its index across the details page; "off"
  for scene 0; FACE_PRIORITY keeps the atomic controls.

## 0.37.0 — app 0.10.0 (ui 84) (patch 0092)
- Scenes over several columns with names and theme icons; temperature/tint
  columns (replaced in 0.38 by the shift); simple mode defined by
  `~/.config/com.indraw/indraw/simple.json`.
- First Laplacian-free peaking rewrite (superseded).

## 0.36.0 — app 0.9.0 (ui 83) (patch 0091)
- `scene off|N`; caps lists scene modes.
- Camera-switch "engine stopped" fixed (the old engine's exit was taken for
  the new one's); cover; no page dots; simple/advanced mode; scenes with
  greying; peak/zebra tweaks; resolution rules (clean binnings only, no
  size wider than the RAW16 in raw); 16:9 frame; menu gestures (shorter
  swipe, swipe up to close); volume auto-repeat; loupe to 12x; "jpg yuv"
  notice.

## 0.35.0 — app 0.8.x (ui 80–82) (patches 0088–0090)
- Gallery as a Silica page with the system's ImageViewer and GalleryOverlay
  (share, delete, details); the gallery is the root page and the camera an
  attached page, so the inner left-to-right swipe slides it in from the left.
- Reference circle stays until removed; continuous focus follows the point
  (engine `tap` respects the focus mode); focus labels "circle"/"auto"; a sun
  marks light-only taps.
- Settings menu as a band wider than the screen with a position bar.

## 0.34.0 — app 0.7.0 (ui 79) (patch 0087)
- Tap regions on every request with AF cancel/start (only the first tap
  worked); CLI `wb` (had been missing); `probe`/`cameras` without an ID.
- Settings overlay in the Jolla Camera / RAWfish style; gallery close fix.

## 0.33.0 — app 0.6.0 (ui 78) (patch 0086)
- Tap in auto (no AE precapture with the AF trigger); menu on a downward
  drag inside the image; gallery folder created at start, ImageViewer;
  left-handed deck in inverted landscape; screenshot flash; new icon.

## 0.32.0 — app 0.5.x (ui 76–77) (patches 0080–0085)
- `wb MODE`; caps lists JPEG sizes and AWB modes; the per-device aid
  thresholds announced in 0.29 really land (the earlier edit never did).
- Menu: self-timer, resolution, format, quality, white balance, noise,
  sharpening, grid, bracketing; settings persisted in an INI file.
- UI rotation in every orientation (deck on the right in landscape).
- Credits and lineage (`CREDITS.md`, Jolla Camera license text); the spec
  icon line fixed; build binaries untracked.

## 0.31.0 — app 0.4.0 (ui 75) (patch 0079)
- `captured` for raw/stack and `written` events; `NAME_vf.jpg` preview next
  to each DNG, shown by the gallery and the system's.

## Rename to indRAW (patches 0077–0078)
- Everything that was "rawbar" renamed to "indraw"; personal paths removed;
LICENSE (BSD-3-Clause), README introduction, app icon; focus circle styled
by the AF outcome (dotted / dashed / solid).

## 0.30.0 — app 0.3.1 (ui 73) (patch 0076)
- AE metering circle in full auto; front-camera orientation from caps;
  in-app screenshot (lipstick's service is unreachable from the sandbox).

## 0.29.0 — app 0.3.0 (ui 72) (patch 0075)
- `tap` (metering/focus region at a sensor point); swipe-down menu; focal
  "(=35)"; zebra level by image type.

## 0.28.0 — app 0.2.0 (ui 71) (patches 0073–0074)
- `indraw-engine` RPM with a version shared by library, CLI and spec (the
  CLI refuses a mismatch); camera button shows the equivalent focal length;
  gallery on an inner swipe; rpm's dependency scanner kept off the Android
  library.

## 0.27.0 — (ui 69–70) (patches 0071–0072)
- Real digital zoom (crop region), `max` sizes for any camera, focus loupe,
  volume double-press screenshot; zebra, peaking, grid; CLI comment lines.

## 0.26.0 — (ui 65–68) (patches 0065–0070)
- Auto / priority / manual exposure with the app's own AE loop on a RAW16
  meter; live `ae` and `caps` lines; EV; AE notch button; histogram with
  clipping bars; volume-key manual focus; camera switch; the app made to
  work inside Sailjail (install path, log location, engine in
  /usr/libexec).

## Before 0.26.0 (patches 0001–0064)
- The engine as a command-line tool: Camera2 session, JPEG, RAW16 DNG,
  stacked exposures, noise profiles, device profiles with focus calibration;
  the SF2P frame stream; the first viewfinder app (ui 64).

---

# Before the first release: the RawBar month (October 2026)

RawBar was the first name of this project (then indRAW, then
RAWfish-ir). The version numbers below are the internal development
ones of that time (0.1-0.25, ui 64), the engine's alone; they match the
"Before 0.26.0 (patches 0001-0064)" entry above, not the published 0.1.x.

The tests run and the choices made, with their reasons. RawBar was a
Camera2 camera for Sailfish OS on the Jolla Phone 2 (JP2, MediaTek
Dimensity): a bionic/NDK engine (librawbar.so) driving Camera2, a glibc
Sailfish bridge over libhybris, and a Qt/QML app that runs the engine as a
separate process.

Principles set at the start: everything atomic and reported
(no hidden/combined settings); a strictly WYSIWYG viewfinder with no cosmetic
display gain; RAW kept linear and raw; corrections of real sensor bias (white
balance, tone curve) only on the JPEG.


### Engine: warm session, JPEG, RAW (0.1–0.7)

Choice: a single warm Camera2 session, driven by text commands on stdin
answering in JSON, so that each function can be scripted and tested alone.

- Persistent warm session with JPEG capture; AF lock + AE precapture; edge/noise
  modes; the applied NR/edge reported back.
- Mode names carry their family (off_noise, hq_edge…); "default" restores the
  template value rather than keeping the last one.
- RAW16 stream in the same warm session, with a metadata sidecar.
- Manual exposure (exp=, iso=).

Test: a 16 s exposure, which led to the next section.


### Long exposure: the HAL's real ceiling (0.8–0.9)

Test: exposure variants and a sweep, with the RAW brightness measured against
the requested time. Finding: the JP2 HAL declares 16 s but applies at most
about 1/2 s.

Choice: single exposures capped at the measured ceiling; longer times reached
by stacking sub-frames (brute sum: film / sub / stk_denoise), not by a gain.


### DNG on the phone (0.9–0.10)

Choice: the DNG written by our own C code, without libtiff. Reasons: generic
TIFF writers drop or misplace DNG-private tags, especially the GainMap opcode
list (seen with RAWfish/Qt), and the engine runs on the bionic side, where
libtiff would have to be rebuilt.

Test: the GainMap byte layout checked against a RAWfish capture that renders
correctly in the phone's darktable: the opcode list is big-endian, the rest of
the file little-endian.

- A review pass fixed bugs and corrected the brute-sum stacking maths.
- Noise-profile generator for darktable.


### Several devices; review fixes (0.11–0.17)

Choice: files split by nature, not by device: a read-only probe
(generated-hal.json), atomic sensor corrections (override-hal.json), and UI
preferences in a separate file. Only atomic HAL controls: grouped modes (scene,
effect) are neutralised at open.

- Device probe and camera list; overrides read from override-hal.json
  (observed_shutter_max_ns, later min_frame_ns).
- Exif capture time and timestamped file names; names validated; decimal-only
  exposures; name and Exif timestamps aligned.
- Focus modes separated from AE precapture.

Review: two external code reviews found, and we fixed: a triple double-free in
stacking, an uninitialised error path, an AF trigger never released (frozen
viewfinder), the stacking level/noise maths (exact factor, 1/n noise, real
white level), and JSON truncation never reported. A -O2 -Wall pass added to
check-host.sh found the uninitialised variable too.


### Focus: the lens moved, then calibrated (0.18–0.20)

Test: manual focus distances were requested and confirmed by the HAL, but the
image did not change. Finding: the distance set on the capture request alone
does not move the lens; the continuous-AF preview pulls it back.

Choice: manual focus driven on the repeating preview request, with a wait for
the lens to settle (LENS_STATE), as RAWfish does.

Test: a focus sweep (scripts/focus-calib.sh) at measured distances: the JP2
reports focus_distance_calibration = uncalibrated; infinity is reached near
focus=0.5m, and the mapping is not linear.

Choice: a per-device focus_calibration table in override-hal.json, interpolated
in diopters, extrapolated and clamped to the lens's range. The measured values
are the JP2's starting table; users can refine them.

- Test captures ignored by git; the DCG dark-frame read-noise analysis added.


### Viewfinder stream (0.21–0.23)

Phase 1. Choice: a diagnostic first: YUV to RGB conversion, one preview frame
saved as PPM. Tests: default preview raised to 1280×960; framing matches the
capture (RAWfish's viewfinder sometimes did not). An occasional flat,
colourless frame was taken during 3A convergence: fixed by waiting for AE.

The "watercolour" loss of detail: measured that the noise/edge modes do not
change the preview and that the loss follows the ISO. It is the HAL's own
high-ISO preview noise reduction (also in Jolla Camera and RAWfish, as the
forum confirmed), not our code. Photos (off_noise JPEG, RAW) are not affected.

Phase 2. Choice: a continuous "stream" mode on stdout, like RAWfish's SF2P.
Test: about 14 fps at 1280×960, 313 MB in 6 s. Fixes found by the tests: the
binder pool was started only for "run" (no frame in stream mode); JSON mixed
into the frame channel (moved to --log); the 3A gate could stall the stream.
Choice: stream at once, without the gate: an image that settles in about a
second is better than a blank viewfinder.


### The app: viewfinder and deck (phase 3)

Choice: a C++ QQuickItem that starts the engine and draws the SF2P frames on
the GPU; QML above. No renderExposure.

- Packaging fixes found by building: the .desktop installed by the spec, QML
  loaded by absolute path, an unneeded dependency removed.
- Orientation: Qt owns the screen orientation; the app compensates the sensor
  mounting (image = sensorOrientation − screenRotation), so the image is upright
  in all orientations; notch band reserved; viewfinder area clipped. Each fix
  was tested on the phone (sign in portrait and landscape, notch height).
- Deck after RAWfish's: four-column grid (20/41/19/rest), caption header,
  column-1 cycle buttons (focal/type/focus), Jolla shutter icon, ISO/shutter/EV
  wheels, zoom +/− (named "zoom", separate from focus_crop internally). Sizes,
  colours (secondaryHighlightColor notch, white deck text) and positions set on
  the phone. The shutter wheel marks stacked exposures (> 1/2 s) with a sigma,
  up to 16 s.
- Blank screens found only on the phone: Column.topPadding and a bare `bold:`
  are not supported by this QtQuick.


### Orientation of the saved photo, flash, shutter (0.24–0.25, ui 64)

Test: photos appeared rotated by 90° in the gallery. The image content was
right (same framing and size as Jolla Camera); only the Exif orientation tag
was wrong. Choice: ACAMERA_JPEG_ORIENTATION set from the sensor mounting angle;
the gallery shows them upright. (The sensor is landscape and the screen
portrait, so a vertical photo is a crop of the horizontal frame, as on all
phones.)

Choice: the capture flash fires when the user may move again, at the end of the
capture, not after the file is written (a long RAW write must not delay it).
Rather than mix events into the frame stream, an SF2M metadata/event channel:
frames and events share stdout, serialised by a lock, told apart by their
4-byte magic, as in RAWfish. The engine sends "captured" before writing the
file; the app flashes on it. Later live data uses the same channel.

- Viewfinder crop fixed in C++: the component knows the QML display rotation
  and swaps width and height in its fit, so the rotated frame fills the width
  with no crop and no borders.
- Shutter wired to a capture command (raw/jpg by type, focus= from the focus
  mode, exp=/iso= from the wheels; a stacked speed sends a stack command). UI
  rotation set aside (portrait only) for now.


### Status (late October 2026, before the first release)

Engine done and reviewed (sanitizers and -O2 clean). The app shows a live
viewfinder with the RAWfish-style deck, takes photos with a flash at the end of
the capture, and shows them upright. Next: auto/manual wheel logic, live AE
values on the wheels (via SF2M), notch-button actions, the metering/focus circle
with touch mapping, the swipe-down menu, the gallery swipe, then UI rotation.
Later: the YUV JPEG of our own, bracketing, scenes.
