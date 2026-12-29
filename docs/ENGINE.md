# (AI generated)
# The RAWfish-ir engine: command reference

`rawfish-ir-cli` (the command-line tool, `/usr/bin/rawfish-ir-cli`; its functions keep the development prefix, `indraw_`) loads `librawfish-ir.so`
through libhybris and drives the camera with Android's Camera2. The app uses
exactly this interface; everything here can be done by hand in a terminal on
the phone. The app must be closed while you use the tool (one user of the
camera at a time).

Every result is **one line of JSON** on stdout (`"ok":true|false`);
diagnostics go to stderr. With `--log FILE`, the command line, every command
read (`> ...`) and every result are appended to FILE with a timestamp.

## Invocation

    rawfish-ir-cli [--log FILE] [--jpgdir DIR] [--dngdir DIR] COMMAND ...

| Option | Meaning | Default |
|---|---|---|
| `--log FILE` | append a timestamped transcript to FILE | none |
| `--jpgdir DIR` | where JPEGs go (`~/` = home); created if needed, refused at start if impossible | `~/Pictures/RAWfish-ir` |
| `--dngdir DIR` | where DNGs (and their `.previews/`) go | `~/Pictures/RAWfish-ir` |
| `--lensfix on\|off\|default\|FILE` | the lens distortion correction of the viewfinder and the JPEGs, with the phone's profile or FILE; `default`: the camera's own (its device profile's `lens_fix_default`, else off) (`LENS-DISTORTION.md`) | off |

The options may come in any order, before the command.

| Command | What it does |
|---|---|
| `cameras` | lists the camera ids |
| `caps ID` | what camera ID offers, as JSON (sizes, ranges, modes; see `GENERATED-HAL.md`) |
| `probe` | writes `generated-hal.json` for every camera, and a starter `override-hal.json` if there is none (`DEVICE-PROFILES.md`) |
| `lensfix PROFILE IN.jpg OUT.jpg [q=Q] [rot=DEG]` | a JPEG lens-corrected with a lens distortion file; no camera (works on a PC). `rot=90\|180\|270`: its pixels were turned upright by that much (clockwise) with no Exif orientation (stripped Exif) |
| `run ID JPEG_WxH [PREVIEW_WxH] [raw=WxH]` | opens camera ID and reads commands on stdin, one per line |
| `stream ID JPEG_WxH [PREVIEW_WxH] [raw=WxH]` | the same, and streams the viewfinder on stdout (the app's mode; SF2P frames + SF2M events, binary) |

Sizes are `WIDTHxHEIGHT` from the camera's lists (`caps`), or `max`: the
largest JPEG / RAW16 size, the widest preview not wider than 1280. The preview
defaults to 1280x960. Without `raw=` there is no RAW stream (no `raw`, `stack`,
`meter`). An unlisted size is refused before the camera opens.

## Commands on stdin (`run` / `stream`)

Names (`NAME`) are letters, digits, `-` and `_` only (`+`: no prefix); the
engine writes `NAME_YYYYMMDD_HHMMSS.jpg` / `.dng` in the folders above, and
adds the milliseconds (`_mmm`, then `-2`...) when another shot already has
that name (a second photo in the same second), and always for the photos of
a series: a `burst`, and a `jpeg` / `raw` given `ms=1` (the app's bracket),
so that a series is named alike. The files of one shot (a JPEG and its DNG)
always share their name. Exposure times (`exp=`, `film=`, `sub=`) are decimal
seconds (`0.008`, `0.5`, `4`).

### Photos

| Command | Options | Limits |
|---|---|---|
| `jpeg NAME` | `q=N` JPEG quality | 1..100, default 95 |
| | noise mode: `default_noise` `off_noise` `fast_noise` `hq_noise` `minimal_noise` `zsl_noise` | those the camera lists (the app's menu leaves out the zsl ones) |
| | edge mode: `default_edge` `off_edge` `fast_edge` `hq_edge` `zsl_edge` | those the camera lists (idem) |
| | `focus=` (below) | default: keep the lens where it is |
| | `exp=SEC iso=N` manual exposure (AE off) | the sensor's ranges (`caps`); `exp` also capped by the single-exposure ceiling |
| | `easy` | the one combined path: AF + AE before the shot |
| `raw NAME` | `focus=`, `exp=SEC`, `iso=N` | as above; writes a DNG (+ its preview in `.previews/`) |
| `raw -` | same | measure only, nothing written |
| `jpeg` / `raw` | `ms=1` | the milliseconds (`_mmm`) always in the name: the photos of a bracket (the app sends it for each of its photos) |
| | `vres=KEY,...` (up to 8, e.g. `vres=0x80060010,0x80060011`) | diagnosis: the photo result's own values for these keys (chipset keys that only a result carries), in `"vendor_results"`; a key the result lacks says `"absent"`. See docs/VENDOR-TESTS.md |
| `stack NAME film=T` | `sub=T` sub-frame length | default and maximum: the single-exposure ceiling (1/2 s, or `observed_shutter_max_ns`) |
| | `iso=N` | the sensor's range |
| | | frames = film/sub, at most 4096; see `STACKING.md` |
| `burst NAME` | `n=N` frames | 2..8, default 3 |
| | `q=Q`, noise and edge modes | as for `jpeg` |
| | `exp=SEC iso=N` | default: the live automatic pair, frozen for the burst |
| | | JPEG only; one capture call, frames back to back at the sensor's pace; no flash; files `NAME_..._HHMMSS_mmm.jpg`, the first one's too (their timestamps one millisecond apart) |
| `hdr NAME` | `exp=SEC iso=N`: the exposure the frames are measured from; `burst=1`: the six frames asked of the camera at once (`android/rawseries.h`), instead of each once the one before it has come; if they do not all come, one by one after all, and for the next photos too until a camera is opened. The reply's `burst` says if it was `asked` and `given`, `frames_ms` how long the six took | default: the RAW meter's last one; needs `raw=` |
| | | the HDR photo as one DNG: a metering frame, then five short frames that keep the bright parts (1/10 s at most) and one long for the shadows (six short when the scene does not need it), aligned and merged (`android/hdrmerge.h`); `BaselineExposure` brings it to the viewfinder's brightness |
| `yuv NAME ...` | `dng=1`: the same exposure as a DNG too; `plain=1`: a Rolapoid's photo without it too | the JPG's name and description are given to the DNG once the JPG is written (`sailfish/dngpair.h`) |
| `yuv NAME hdr=1` | the other options of `yuv` but `ev=`; `dng=1`: the merged frames as a DNG too; `burst=1`: as for `hdr` | two pictures from one press: that JPG, and an HDR one, `NAME_hdr_...jpg` (with the detailed log, `hdr6` among its settings): the frames of `hdr NAME`, taken at once after it, developed with the `hdrlook` of now, whose sharpness replaces `sharpen=` (`android/hdrrender.h`). All the frames are taken before either is finished. Where the session has no YUV beside the RAW, the HDR one alone |
| `hdrlook [mean] N1 ... N38` | for the whole photo EXPOSURE (tenths of a stop, -30..30) CONTRAST TEMPERATURE TINT SATURATION (-100..100) LOCAL SHARPNESS HAZE (0..100); then for the blacks, shadows, mids, highlights and whites, 6 each, -100..100: LUMINOSITY CONTRAST TEMPERATURE TINT SATURATION SHARPNESS | the look of the photo of `hdrload`, and of the HDR photos (`yuv NAME hdr=1`) (`android/devtone.h`, docs/DEVELOP.md); `mean`: these numbers, counted as three photos, averaged with every Save of `develop-values.txt` made on an HDR photo, but for the exposure, kept as given (`sailfish/devvalues.h`): the reply says how many (`saves`) and the `look` |
| `hdrload DNG[<tab>JPG]`, `hdrload off` | a DNG of ours, HDR or not, and the JPG saved with it (its zoom, its shape) | opened to be developed again, kept in memory until `off`; until then the viewfinder and its RAW meter sleep (no `vf` frame, no automatic exposure), the camera still open; the event `hdrloaded ok= hdr= look=` gives the values it starts from, in `hdrlook`'s order: its own last Save's; else, for an HDR one, those of `hdrlook mean`; else those of the last `hdrlook` |
| `hdrpreview [start] [full]` | `start`: with the starting values, the last `hdrlook` before `hdrload`; `full`: not the small copy | that photo with the `hdrlook` of now, as a JPEG in the app's cache; the event `hdrpreview kind= full= path= ms=` |
| `yuv NAME hdr=again` | the options of `yuv` but `n=`, `ev=`, `dng=1` | that photo as our JPG, beside it: `ITSNAME_dev.jpg` |
| `noiseprofile FILE.json [sub=T]` | sweeps the ISOs and writes a darktable noise profile | developer tool |

Diagnostic variants for `jpeg` / `raw`: `preview=pause` (stop the preview
during the shot), `fps=low` (lowest AE frame-rate range), `control=off`.

A running `stack` stops at its next sub-frame on **SIGUSR1** or when stdin
closes, and writes the frames added so far with the exposure really reached.

### Focus

`focus=MODE` on a photo, or the live command `focus MODE`:

| MODE | Meaning |
|---|---|
| `auto` | one scan, then hold |
| `continuous` / `continuous_video` | the HAL focuses continuously |
| `macro` | like auto, restricted to near distances |
| `edof` | extended depth of field (if listed) |
| `inf` | manual, infinity |
| `hold` (live only) | AF off at the lens position the HAL reports now: the focus stays exactly where it is |
| `rawD` | AF off, the lens set to the HAL's OWN value D (LENS_FOCUS_DISTANCE), with no focus calibration: the same lens position on every phone of a model, used by the lens-shading assistant to walk positions |
| `<metres>m nowait` / `inf nowait` (live only) | the same, returning at once instead of waiting for the lens (the controller's volume-key stepping) |
| `<metres>m` (e.g. `0.5m`) | manual distance; mapped through the focus calibration when there is one. The command (or the photo carrying it) waits, at most 2 s (1.2 s until 0.3.11-551), until the lens is settled: stationary, the same position on two results in a row, and within 0.05 of the target in the HAL's units (0.5 until patch 0542, too wide at close range); not settled by then, it goes on all the same and the log's `lens` line says so |

A photo from 1/4 s, every burst (`burst`, `yuv` of several frames,
whatever the exposure: from 1/4 s only until patch 0567) and every stack
are taken with the focus held: a continuous AF is turned off at the lens
position of the release, on the viewfinder and on the photo, and comes
back after the photo, so that the AF cannot move the lens during the
exposure, nor between the frames of one burst (an 8-frame JPG at 1/33 s
on the JP2, 27 Nov 2026: the lens moved during the burst). A manual
distance or a locked focus is left as it is; the camera's JPEG burst
takes the viewfinder's focus, as our YUV burst does. Each photo writes two `lens`
lines in the log (engine event `lensdiag`): the lens's position (HAL value
and metres), whether it moves, how the wait for a distance ended and
whether the focus is held, just before the submit; its position and how far
it went, once the image is in.

A burst (`burst`, `yuv` of several frames) and a stack take the
viewfinder's focus as it is, and wait for it first, as a single photo does
(0.3.11, patch 0553; they started at once until then): a manual distance
or a held lens until the lens is settled there (at most 2 s), a continuous
AF caught searching until its search ends (at most `focusWaitMaxMs`, then a
`lens search:` line in the log says how long).

| Live command | Limits |
|---|---|
| `loupe FACTOR [CX CY]` | focus loupe on the **preview only**: crops it by FACTOR around (CX, CY), the centre in the sensor's active array (0..1, default the middle); limited so zoom x loupe stays within the camera's maximum; a camera whose `caps` says `crop_free=0` (centre-only cropping) always gets the centre; `loupe 1` closes it |
| `tap NX NY [ae] [af] [clear]` | point in the **viewfinder frame** (the preview crop: zoom and loupe), 0..1 each (clamped), mapped to the sensor by the engine; the metering region is 6 % of the frame's short side (so smaller in the loupe), the focus region at least 5 % of the sensor's short side (a contrast AF needs texture); default both ae and af; with `ae` the RAW meter also measures only that spot (a box of 12 % of the frame, so smaller in the loupe, sampled densely); `clear` = back to the HAL's regions and the centre-weighted meter |
| `afwait MS` | how long a photo waits for the scan / precapture it asked for when the flash fires or an AF scan was asked; 0 = 1500 ms (the default; shorter and the flash's precapture has no time to meter). Without flash nor scan, no precapture is sent (0.47.29): the photo only waits, at most 500 ms (or MS if smaller), for the continuous auto exposure to settle, cancelling a precapture left over from earlier |
| `calib D` / `calib inf` / `calib clear` | records the lens position now as distance D metres (> 0), up to 16 points; `clear` forgets them (`DEVICE-PROFILES.md`) |

### Live viewfinder settings

| Command | Limits |
|---|---|
| `exposure auto` / `exposure exp=SEC iso=N` | the manual pair: sensor ranges, `exp` at most the single-exposure ceiling |
| `orient DEG` | the phone's physical rotation (0, 90, 180, 270 clockwise from its natural portrait), read at each shot: the photo's orientation is the sensor's mounting plus it (minus it on a front camera), so photos come out upright on the ground whatever the screen does |
| `wb pick` | measure the white on the spot (a light reference) or the middle of the displayed window, on one RAW frame, and keep it as the base of the manual white balance (AWB off; the shift/tint reset and applying on top); outcome as an event: `wbpick ok=1 gains=R,Ge,Go,B` or `wbpick ok=0 why=clipped\|dark\|timeout\|no_raw\|apply` |
| `shading calibrate full lens=D1,D2,... [cct=K]` | measure a whole calibration: a flat field through a diffuser, RAW at each HAL lens value D (K = the light's colour temperature; default: as the camera sees it, which photos are matched by; the reply's `cct`); progress as `cal_progress done= total=`; the file goes to device-profiles/lens-shading/ |
| `shading calibrate light [cct=K]` | add this light (colour only, one position; `cct=` as above) to the existing calibration |
| `shading balance=B strength=S maxgain=M` | the measured map's dosing (pivot, strength, maximum gain) |
| `colourfix on\|off\|status` | the colour shading fix of our JPGs, from the open camera's device profile (`jpg_colour_fix`, `docs/DEVICE-PROFILES.md`); on by default; a camera without one is not changed by it; an event `colourfix state=on [red=... strength= light= sun=] warmth= tint= [vig=... vignette= pivot=] [array=WxH]` (or `state=off`) tells the interface, which draws the viewfinder with the same correction; the reply gives `warmth`, `tint` (in force), `base` (the user's sent) and `profile_warmth`, `profile_tint` |
| `colourfix base W T` \| `colourfix base off` | the user's white for the open camera (patch 0643): warmth W and tint T, -50..50 % each, replacing the profile's `warmth=` and `tint=`; applied whatever `colourfix on\|off` says, to our JPG (by the camera itself where the profile's `photo_white_in_camera` allows it and it follows, patch 0677: `white` and `white_by` in the `yuv` reply, `docs/DEVICE-PROFILES.md`), the viewfinder and the DNG's as-shot white (`AsShotNeutral` divided by its gains: the bridge's `indraw_neutral_scale`; the pixels unchanged). `off`: the profile's again. At each camera open the engine forgets it and sends `wbbase camera=ID warmth=W tint=T` (the profile's), again with every `colourfix on\|off` (the interface sends one at its start; the open's may go out before it reads), which the interface answers with the user's |
| `lensfix on\|off\|default\|status\|file=PATH` | the lens distortion correction (viewfinder and JPEGs; never DNGs; `default`: the camera's own, its device profile's `lens_fix_default`, else off); without a profile for this camera: not corrected, a warning, event `lensfix state=unavailable` (`any=0`: no profile for any camera of the phone, the menu hides the column; `LENS-DISTORTION.md`) |
| `wb fixed R,GE,GO,B` / `wb fixed off` | keep a white measured before (restored by the interface after a restart) / back to the AWB as the base |
| `wb offset R,B` / `wb offset off` | a white measured on another camera, carried as red and blue factors on this camera's automatic white (the AWB's gains, red x R, blue x B); a `wb fixed` of this camera takes precedence |
| `viewwin X Y W H` | the window the interface shows, normalised in the band (see below; the whole active array when the viewfinder has the sensor's shape) (the controller sends it with every view change): the histograms and the viewfinder's centre-weighted mean cover it, whatever the HAL's own frame |
| `aelock on` / `aelock off` | holds / frees the automatic exposure (a new `tap` with ae, `tap ... clear` and `exposure auto` free it too) |
| `ev STEPS` | the HAL's compensation steps (`caps` ev_min..ev_max, step ev_step) |
| `preview NOISE EDGE` | the noise / edge mode names above, for the **viewfinder only**: a photo uses the modes given with its own command, or the camera's still-capture defaults |
| `wb MODE` | `auto` `incandescent` `fluorescent` `warm_fluorescent` `daylight` `cloudy` `twilight` `shade`, if listed |
| `wb shift=S [tint=T]` | S -600..600 (% on the red/blue ratio, + warmer; 5 % steps before patch 0645), T -300..300 (% of green, + magenta); a negative value undoes the positive one; `shift=0 tint=0` = back to AWB |
| `flash off\|auto\|on\|torch` | only if the camera has a flash (`caps` flash=1); auto/on in automatic exposure add a pre-flash precapture (~0.5-1 s); with a manual exposure (or a pair the app holds) "on" fires a single flash and "auto" does not fire (an automatic flash needs the camera's metering) |
| `scene off` / `scene N` | a Camera2 scene number the camera lists (`caps` scene_modes) |
| `zoom FACTOR` | 1..the camera's maximum (clamped); the RAW stays full frame |
| `meter on [rate=HZ]` / `meter off` | 0 < HZ <= 20 (default 5); needs `raw=` |
| `preview-frame FILE.ppm` | saves one viewfinder frame (diagnostic) |
| `# TEXT` | a comment: logged, ignored |
| `quit` | closes the camera and exits (end of stdin does too) |

## Events on the stream (`stream` mode)

The RAW meter (`meter on`) measures only while a stream is attached
(`indraw_stream_start`): it serves an interface that is looking; with no
stream the command is accepted but no frame is measured.

`caps` carries `proto=N`, the version of this event/command protocol (1
since 0.47.15); an interface built against another version can tell. Since
0.3.8 it also gives `raw_cams=` (for each camera of `cameras=`, 1 if it gives
RAW), `yuv_stream=WxH/k` (the YUV stream our JPG is averaged from, and by
how much) and `min_focus_real=` (the closest focus in the diopters manual
focus works in: the HAL's through the calibration table). Since 0.3.11,
`jpg_default=frames,colour,moire,luma,sharpen`: our
JPG's processing by default on this camera (its device profile's `jpg_*`
keys, else the app's `auto,2,0,0,3`), what the menu's green rings
and "default" in `rawfish-ir.conf` mean (`luma_nr=` until 0.3.11-550,
the luminance filter alone). The meter lines
(`meter`, `vfmeter`) carry `mclip_lo=` / `mclip_hi=`, the metered area's
crushed and clipped shares in percent. `meter` also carries `zclip=`: the
share (percent) of the displayed window whose RAW photosites reach the RAW
zebra level (`zebra_raw`) in any of a quad's four values -- the interface
stripes that share of the viewfinder's brightest pixels (the RAW zebra) --
and `zlost=`: the share where two or three of red, green and blue reach it
(striped fully; the rest of `zclip`, one channel alone, lightly).

The frames are SF2P (16-byte header "SF2P", width, height, byte count, then
RGB888), or SF2Y after the command `vf yuv` (the same header with "SF2Y",
then I420: Y, U, V, the chroma at half resolution, (w+1)/2 by (h+1)/2;
0.3.11); `vf rgb` goes back. Besides the frames, the stream carries one-line events (SF2M): `caps`,
`ae` (the preview's live values; also `cct=` and `duv=`, the white balance in force as a correlated colour temperature and its Duv, estimated from the colour gains through the sensor's calibration matrix; `light=`, the same for the camera's own white, without the user's warmth and tint: what the colour shading fix goes by, 0 unknown; `sun=`, the sun's share in it, 0..1, `android/sunlight.h`), `meter` (the RAW meter; its histogram covers the displayed window (`viewwin`), and `shist=` is the spot's own while a reference is set -- `vfmeter` likewise), `vfmeter` (the viewfinder meter: the linear
mean -- centre-weighted, or the tap's spot --, clipping percentages, the
pair the frame was exposed with when known (`iso=`, `exp_ns=`, else 0) and
a 64-bin RGB histogram of the frame just sent, at most every 100 ms),
`captured`, `written` (with the lens fix on, a camera JPEG's only once the
CLI has corrected it), `renamed from= to=` (a DNG, with its preview, given its
JPG's name), `lensfix state=... any= default=` (the lens fix,
`LENS-DISTORTION.md`), `stack_start n=` (a stack began), `progress`, `stack_done`,
`hdr_start n= long=` and `hdr_captured frames= ms=` (the HDR photo's frames: their
number, then all taken),
with the detailed log (`checks on`) `vfpace fps= lat_ms= ours_ms=` (every
2 s: frames per second, a frame's age when received, our time per frame) --
written to the log by the controller, not passed on --, and `fcrop
x= y= w= h=` -- sent right before a frame whose crop differs from the
previous one: the crop that frame was really taken with (from its capture
result) -- the part of it the frame shows, of the frame's own shape --,
normalised in the band. A HAL applies a new crop a few frames after it is
asked to; a display that maps frames with `fcrop` never jumps.

The band (0.3.8, `android/viewfield.h`): Camera2 crops each stream to its
own shape, so a 16:9 viewfinder on a 4:3 sensor shows only the sensor's
middle band (camera 0: lines 384 to 2688 of 3072). The sensor fractions
the interface and the controller use -- `fcrop`, `viewwin`, the loupe's
centre -- are fractions of that band; a touch (`tap NX NY`) is a point of
the frame. The engine converts to the sensor itself. With a viewfinder of
the sensor's shape the band is the whole active array.

Internals: with a controller attached (`indraw_set_event_fd`, done by the
`rawfish-ir-cli` process at stream start), these events go to the controller through
a pipe and reach the stream through `indraw_emit`; the behaviour seen by an
interface is the same.

## Controller commands (`stream` mode)

In `stream` mode the `rawfish-ir-cli` process also runs the controller
(docs/ARCHITECTURE.md): the camera's behaviour, which the interface drives
with high-level commands on the same stdin. The controller turns them into
the engine commands above (logged with a `c> ` prefix) and reports its state
as events.

| Command | Meaning |
|---|---|
| `xp auto` | automatic exposure (the AE button) |
| `xp touch iso` / `xp touch speed` | that wheel is pinned where it is (a priority mode; both: manual) |
| `xp iso N` / `xp speed NS` | that wheel pinned to a value (NS in nanoseconds; beyond the ceiling: a stack, previewed as one frame of the same exposure, as short as `xp pvfps` allows, the ISO raised to match) |
| `xp ev STEPS` | the EV wheel (HAL steps): the HAL's compensation in automatic, the loop's target otherwise |
| `xp spot on` / `xp spot off` | a light reference in automatic: the spot measure (bounded, then held) / back to the HAL's AE |
| `xp pause on` / `xp pause off` | the exposure left alone (the loupe moving without a reference, a focus search) |
| `xp source raw` / `xp source vf` | which meter drives the loop (the RAW meter in raw, the viewfinder's otherwise) |
| `xp pvfps N` | the target frame rate of a Σ preview (1..30, 10 by default): one frame of the stack's exposure, as short as that, ISO permitting |
| `xp state` | the state once |
| `fc mode cont\|once\|manual` | the focus mode (applied to the preview; drops the reference) |
| `fc mode manual search` | the FOCUS button entering manual: AF off where the lens is (`focus hold`), then one search in the middle, whose distance becomes the manual one (no trip to the manual distance first); a camera without focus searches (`touch_focus_off`) gets the plain `fc mode manual` |
| `fc search` | one search in the middle (as `fc ref 0.5 0.5`), in the mode in force |
| `fc step N` | manual focus: N steps of 0.05 D (+ farther, - nearer) |
| `fc distance D` | manual focus set to D diopters (0 = infinity) |
| `fc ref FX FY` | a tap at a point of the viewfinder frame: the reference (search with the HAL's AE on, then hold / adopt the distance, then the spot measure); light only in continuous mode |
| `fc clear` | the reference removed (regions reset, exposure freed, mode restated) |
| `fc scene on\|off` | a scene drives the exposure: no spot measure after a tap |
| `fc state` | the state once |
| `vw zoom Z` / `vw loupe L` | the digital zoom (photo crop) / the focus loupe factor (1 closes it) |
| `vw pan DU DV` | moves the loupe by a fraction of the display window (the interface undoes its view rotation first) |
| `vw gesture on\|off` | a finger moves the loupe: the HAL crop stays at the zoom window meanwhile |
| `vw tap U V` | a tap at a display-window point: the controller maps it to the viewfinder frame and runs the focus sequence (as `fc ref`) |
| `vw clear` / `vw state` | the reference point forgotten / the state once |
| `sh name=N type=jpg\|raw\|yuv [hdr=1 [burst=1]] [frames=auto\|1\|2\|4\|8 colour=C median=D luma=L sharpen=S] q=Q noise=M edge=M bracket=off\|0\|1\|2\|3 bracket_n=3\|5\|7 [dng=1] [plain=1]` | a press of the shutter (`frames` to `sharpen`: type yuv, as for `yuv`; `auto`: by the ISO): the controller turns it into the engine's `jpeg` / `raw` / `stack` / `burst` lines (the held pair, the manual distance, a stack for a Σ speed, a burst or shots in turn for a bracket: bracket 0 takes `bracket_n` frames the same, 3 by default -- the menu's x3, x5, x7; bracket N three exposures; `type=jpg` with `dng=1`: the JPEG series, then the same series in raw; `plain=1`: a Rolapoid saved without it too; `hdr=1`: the HDR photo, `hdr` in raw, the ordinary JPG and the HDR one by `yuv ... hdr=1` with type yuv, with its DNG if `dng=1`, `burst=1` passed on), run as if typed; the self-timer is the interface's |

Event: `vwstate zoom= loupe= view=x,y,w,h ref=has,u,v` -- the view window to
show (array-normalised) and the reference point in display-window
coordinates.

Event: `fcstate mode= d= circle= searching= light=` -- the focus mode, the
manual distance (diopters), the circle to draw (0 none, 1 searching, 4 sharp,
5 locked but unsure, 6 failed, 7 sun), whether a search runs, whether a
reference measures the light.

Event: `xpstate stops= stops_valid= stops_clip= iso= exp_ns= iso_manual= shutter_manual= full_auto= full_manual= fixed= spot= ev= offset= offset_valid= pv_ms= pv_slow= deficit= too_dark= ev100=` --
(the `pv_*`, `deficit` and `too_dark` fields describe a Σ preview: its frame
time, slowed by the ISO limit, how many stops darker than the photo, and
whether its signal is too low to measure)
what the wheels and indicators show (`fixed`: a pair the controller holds,
which photos carry; `offset`: manual stops from automatic; `ev100`: the
metered light level, `nan` without an aperture; `stops`: in every mode but
automatic, the metered area's stops from a neutral grey correctly exposed,
with `stops_clip` +1 when much of it is clipped (a floor), -1 when crushed
(a ceiling) -- the number the interface shows). Sent whenever it changes.

## Device profile fields (`override-hal.json`)

Checked at every open; out-of-range values are ignored with a log line.

| Field | Range | Default |
|---|---|---|
| `observed_shutter_max_ns` | 1 ms .. 60 s | 500000000 (1/2 s) |
| `min_frame_ns` | 1 ms .. 1 s | 33333333 |
| `peak_edge` | 1 .. 255 | 40 |
| `peak_width` | 1 .. 6 | 2 |
| `zebra_jpeg` | 1 .. 255 | 250 |
| `zebra_raw` | 1 .. 1000 (per mille of the range black..white, measured on the RAW: `meter zclip=`) | 992 |
| `focus_calibration` | up to 16 `{ "real_m", "hal_diopters" }` | none (1:1) |

## Exit codes

| Code | Meaning |
|---|---|
| 0 | done |
| 2 | bad command line |
| 10 | libhybris / android_dlopen unavailable |
| 12 | `librawfish-ir.so` not loaded, a symbol missing, or library/tool version mismatch |
| 14 | binder thread pool could not start |
| 20 | the camera layer reported an error |

## Examples

List the cameras, then what the back camera offers:

    rawfish-ir-cli cameras
    rawfish-ir-cli caps 0

One JPEG and one DNG, automatic exposure, transcript in a log:

    printf 'jpeg test\nraw test\nquit\n' | rawfish-ir-cli --log /tmp/t.log run 0 max max raw=max

A manual 1/60 s at ISO 400, focused at 1.5 m, quality 90, no noise reduction:

    printf 'jpeg street q=90 off_noise focus=1.5m exp=0.0167 iso=400\nquit\n' | rawfish-ir-cli run 0 max

A Σ8s stack at ISO 400 (16 sub-frames, about 11 s), into
its own folder:

    printf 'stack night film=8 iso=400\nquit\n' | rawfish-ir-cli --dngdir ~/Pictures/night run 0 max max raw=max

Three JPEGs as fast as the sensor allows (a short moment), at a fixed 1/250 s:

    printf 'burst moment n=3 exp=0.004 iso=400\nquit\n' | rawfish-ir-cli run 0 4096x3072

Measure a scene's exposure without writing anything:

    printf 'raw - exp=0.01 iso=100\nquit\n' | rawfish-ir-cli run 0 max max raw=max

Dark frames for a noise measurement (lens covered; see `STACKING.md`):

    for iso in 100 400 1600; do for n in 1 2; do echo "raw dark-iso_${iso}-n_${n} focus=inf exp=0.01 iso=${iso}"; done; done > /tmp/d.txt
    echo quit >> /tmp/d.txt
    rawfish-ir-cli --dngdir ~/Pictures/darks run 0 max max raw=max < /tmp/d.txt

Write the device profile files:

    rawfish-ir-cli probe

## The preview's YUV -> RGB (0.47.61)

yuv420_to_rgb (android/yuv.h) converts the Camera2 YUV_420_888 planes with
the bounds checked once per row (a row whose last sample would fall outside
a plane is black) and the three chroma terms computed once per pair of
pixels. It is pixel-exact with the per-pixel loop it replaced
(android/tests/yuv_test.c: 40 random layouts, planar and semi-planar,
padded rows, odd widths, truncated planes). On an x86 host at -O2 it is
1.3x faster than the per-pixel loop (the compiler already hoisted much of
the per-pixel cost); the gain on the phones' ARM cores is to be measured,
not assumed.

## The DNG thumbnail's colour (0.47.69)

The thumbnail written next to each DNG is rendered the way a raw converter
reads the file: the light's temperature from the as-shot neutral through
ColorMatrix1/2 (ct_estimate, the same as the viewfinder's kelvin), the
ForwardMatrix1/2 interpolated at it (white-balanced camera RGB -> XYZ D50),
then XYZ D50 -> sRGB (Bradford). Until 0.47.68 it used ColorMatrix1 (D65)
alone, right in daylight only: under a 3500 K LED a cream wall came out
B/G 0.23 (yellow-green), now 0.65 -- as darktable shows it. Without the
forward matrices the one-matrix path remains as a fallback.
