/*
 * conftable.h -- every key of rawfish-ir.conf: its section, its default, the
 * values it takes and what it does (0.3.11, patch 0551; the readme 0553).
 *
 * The one place the settings are written down. The app reads it to place a
 * key in its section (confKey), to complete the file with the keys it lacks,
 * to carry the user's values into a new file or under a key's new name
 * (k_conf_former) and to write rawfish-ir.conf.readme, the user's
 * reference, which nothing reads (conf_write_readme; rawfish-ir.conf.example
 * until 0.3.11-551). Plain C, also valid C++: the app includes it, and so
 * does a host test (check-host.sh), which checks that every default passes
 * its own check and that the readme reads back as the table.
 *
 * check: "list:a,b,c" one of those words ("list:,4:3" admits the empty
 * value), "range:LO..HI" a number from LO to HI (whole-number ends), "re:REGEX" a POSIX extended
 * regular expression the whole value matches, "any" anything.
 * def NULL: a key the app writes itself (state with no default): never
 * written at its default, carried to a new file when it is there.
 */
#ifndef RAWFISH_CONFTABLE_H
#define RAWFISH_CONFTABLE_H

#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const char *name, *doc; } conf_section_t;
typedef struct { const char *section, *key, *def, *check, *doc; } conf_key_t;

/* The readme's text before its first section. */
static const char *const k_conf_head =
        "rawfish-ir.conf.readme -- a reference, for you to read: every key of\n"
        "~/.config/com.rawfish/rawfish-ir/rawfish-ir.conf, what it does, the values it\n"
        "takes and, on the line \"key=value\" below its text, its DEFAULT value.\n"
        "\n"
        "RAWfish-ir writes this file from its own table at each start; it never reads\n"
        "it. Deleting or editing it changes nothing (it comes back at the next start).\n"
        "It is not a settings file and cannot be used as one: copy a line from it\n"
        "into rawfish-ir.conf, in the same section, to change a setting.\n"
        "\n"
        "The real file, rawfish-ir.conf:\n"
        "- holds every setting, in sections; the app writes it in ALPHABETICAL order\n"
        "  (the sections, and the keys in each), without comments: look here for what\n"
        "  a key means. Its values are yours; the values here are the defaults.\n"
        "- A new install writes it with every key at its default. A new version of\n"
        "  the app carries your values into a new file (a key renamed since keeps its\n"
        "  value, one it no longer has is left out, a value no longer allowed takes\n"
        "  its default) and keeps the earlier\n"
        "  file in ~/.config/com.rawfish/rawfish-ir/backup-<earlier version>-<date>/;\n"
        "  only our JPG's processing of each camera ([camera_N], its jpg* keys)\n"
        "  starts again at \"default\", the new version's defaults.\n"
        "- To edit it: CLOSE the app first (it rewrites the file when a setting\n"
        "  changes), edit, reopen. A value out of its range is clamped, a value not in\n"
        "  its list takes the default: a typo never stops the app. A key must stay in\n"
        "  its own section: in another one it is not read (and is dropped at the next\n"
        "  start).\n"
        "- Back to the defaults: Settings > Apps > RAWfish-ir > \"Reset the camera\n"
        "  settings\" (the file is kept as rawfish-ir.conf.bak), or delete the file\n"
        "  with the app closed.\n"
        "\n"
        "The sections (in this file in a reading order): [menu] the camera menu,\n"
        "[develop] the look of the HDR photos and of Develop, [shooting] how a photo is\n"
        "taken, [jpeg] the JPEGs' processing, [viewfinder], [white_balance], [lens_shading], [filters]\n"
        "the filters and adjustments of our JPG, [kept] the values kept for a manual\n"
        "start, [advanced] tests and diagnostics, [internal] the app's own\n"
        "bookkeeping, and one [camera_N] per camera: our JPG's processing, the lens\n"
        "fix and the white's correction (see the end).\n"
        "\n"
        "Settings NOT in this file (dconf, from Settings > Apps > RAWfish-ir):\n"
        "  /apps/rawfish-ir/menu/startMode     last | simple | advanced   mode at start\n"
        "  /apps/rawfish-ir/menu/startManual   true | false               start in manual focus + exposure\n"
        "  /apps/rawfish-ir/menu/zebraAtStart, peakingAtStart   true | false     the two aids on at start\n"
        "  /apps/rawfish-ir/wb/                each camera's white (warmth and tint)\n"
        "  /apps/rawfish-ir/menu/showScenes    true | false               scenes in the camera menu (no switch in Settings at present)\n"
        "  output folders and file prefix (the [output] settings of the Settings page)\n"
        "The device's own data (sensor limits, focus calibration, the default JPG\n"
        "processing of each camera) are not here either: they are in the device\n"
        "profile, ~/.local/share/com.rawfish/rawfish-ir/device-profiles/override-hal.json\n"
        "for your own corrections (see override-hal.example.jsonc beside it).\n";

/* The sections, in the readme's order (the real file sorts them).
 * "camera" stands for one [camera_N] per camera. */
static const conf_section_t k_conf_sections[] = {
    { "menu",
        "--- The camera menu --------------------------------------------\n" },
    { "develop",
        "--- HDR photos and Develop: read each time, so the app can stay open ---------\n" },
    { "shooting",
        "--- How a photo is taken -------------------------------------------------\n" },
    { "jpeg",
        "--- The JPEGs' processing, every camera alike (each camera's own: [camera_N]) ---\n" },
    { "viewfinder",
        "--- The viewfinder and its aids --------------------------------------------\n" },
    { "white_balance",
        "--- White balance (the deck's ± and readouts) ------------------------------\n" },
    { "lens_shading",
        "--- Lens shading (vignetting) in the DNG -------------------------------------\n" },
    { "filters",
        "--- Filters and adjustments of our JPG (docs/FILTERS.md) ---------------------\n" },
    { "kept",
        "--- Kept for \"Start in manual focus and exposure\" --------------------------\n" },
    { "advanced",
        "--- Tests and diagnostics ----------------------------------------------------\n" },
    { "internal",
        "--- The app's own bookkeeping: not to edit -------------------------------------\n" },
    { "camera",
        "--- [camera_N]: per camera, our JPG's processing, the lens fix, the white's correction ---\n"
        "JPG is RAWfish-ir's JPEG: the camera's image before its own noise reduction\n"
        "and sharpening (its YUV stream), processed by RAWfish-ir, then compressed.\n"
        "The menu shows these with Settings > \"JPG processing in the camera menu\".\n"
        "Each camera has its own section, [camera_0], [camera_2], ..., written with\n"
        "its keys the first time the camera is used. \"default\" is the camera's\n"
        "own default: its device profile's (jpg_* keys and lens_fix_default,\n"
        "docs/DEVICE-PROFILES.md), else the app's, given below. A value is your\n"
        "choice for that camera (the menu writes it; choosing the default in the\n"
        "menu writes \"default\" again). For example, a camera whose sharpening was\n"
        "set to 1 in the menu:\n" },
    { NULL, NULL }
};

/* Keys whose meaning or default changed in the version CONF_RESET_VERSION:
 * at the first start of that version (a new version: the file is rebuilt,
 * confRebuild in rawfish-ir-preview.cpp) they start again at their default
 * instead of carrying the user's value, which now means something else;
 * every other value is carried as usual. Tied to the version, so a later
 * version carries them again. "section/key".
 * 0.3.13 (patch 0657): the warmth shift counted in % of the red/blue ratio
 * (it was steps of 5 %), the warmth and tint buttons' steps 2 %
 * and 1 % by default (wbWarmthButtonStep 1 meant 5 %, now 1 %; wbTintButtonStep was 5); patch
 * 0671: filtersShown, whose list of before would hide the new squares; patch
 * 0701: filtersAnimated, whose 0 was the default, now "default"; patch 0749: the
 * vibrations, 25 % longer. */
#define CONF_RESET_VERSION "0.3.13"
static const char *const k_conf_reset_at_version[] = {
    "white_balance/wbWarmer", "white_balance/wbWarmthButtonStep", "white_balance/wbTintButtonStep",
    "filters/filtersShown", "filters/filtersAnimated",
    "shooting/vibrateShutterMs", "shooting/vibrateTypeChangeMs", NULL
};

/* The names keys had before, so that a user's values follow them (confStored,
 * rawfish-ir-preview.cpp): a key with no value of its own takes that of its
 * former name, converted when the numbers changed too. The one place for a
 * rename: nothing is added to rawfish-ir.conf, and the former key goes with
 * the others the table does not have. A key that only moved to another
 * section needs no line here. Patch 0737.
 * The frames merged (one key since the merge without tiles, "classic", is
 * gone) are read by conf_former_frames, below. */
typedef enum { CONF_AS_IS, CONF_TWEAK_TO_PERCENT, CONF_ONE_IN_N_TO_FPS } conf_convert_t;
typedef struct { const char *key, *former; conf_convert_t how; } conf_former_t;
static const conf_former_t k_conf_former[] = {
    { "imageProportion", "format", CONF_AS_IS },
    { "captureSize4_3", "captureSize43", CONF_AS_IS },
    { "captureSize16_9", "captureSize169", CONF_AS_IS },
    { "hdrShowInMenu", "hdrMenu", CONF_AS_IS },
    { "focusWaitMaxMs", "focusScanWait", CONF_AS_IS },
    { "vibrateShutterMs", "hapticShutter", CONF_AS_IS },
    { "vibrateTypeChangeMs", "hapticType", CONF_AS_IS },
    { "halJpegNoiseReduction", "halJpegNoise", CONF_AS_IS },
    { "peakingStrength", "peakTweak", CONF_TWEAK_TO_PERCENT },   /* -30, 0, 30: negative was more */
    { "zebraStrength", "zebraTweak", CONF_TWEAK_TO_PERCENT },
    { "viewfinderNoiseReduction", "viewfinderNoise", CONF_AS_IS },
    { "stackViewfinderFps", "sigmaPreviewFps", CONF_AS_IS },
    { "menuHintSeen", "menuDiscovered", CONF_AS_IS },
    { "filtersHintSeen", "filtersDiscovered", CONF_AS_IS },
    { "galleryHintSeen", "galleryDiscovered", CONF_AS_IS },
    { "wbWarmer", "wbShift", CONF_AS_IS },
    { "wbMoreMagenta", "tint", CONF_AS_IS },
    { "wbWarmthButtonStep", "fineWarmthStep", CONF_AS_IS },
    { "wbTintButtonStep", "fineTintStep", CONF_AS_IS },
    { "filterHazeRemoval", "filterHaze", CONF_AS_IS },
    { "filtersShown", "filterShown", CONF_AS_IS },
    { "filtersAnimated", "filterAnimate", CONF_AS_IS },
    { "filterToning", "filterTone", CONF_AS_IS },
    { "filterToningColour", "filterToner", CONF_AS_IS },
    { "filterSplitToning", "filterSplit", CONF_AS_IS },
    { "filterSplitColours", "filterPair", CONF_AS_IS },
    { "calculateZebraPeakFps", "aidsEvery", CONF_ONE_IN_N_TO_FPS },   /* one frame in 1..4, of 30 a second */
    { "statsLogEverySec", "statsLog", CONF_AS_IS },
    { "viewfinderFramesInMemory", "vfBuffers", CONF_AS_IS },
    { "lastModeAdvanced", "advanced", CONF_AS_IS },
    { "whiteBaseWarmer", "whiteBaseWarmth", CONF_AS_IS },
    { "whiteBaseMoreMagenta", "whiteBaseTint", CONF_AS_IS },
    { NULL, NULL, CONF_AS_IS }
};

static const conf_key_t k_conf_keys[] = {
    /* [menu] */
    { "menu", "timerSec", "0", "list:0,3,10",
        "Self-timer before a shot, seconds.            values: 0, 3, 10        default 0\n" },
    { "menu", "imageProportion", "", "list:,4:3,16:9",
        "Image proportion of the JPEG (\"\" = the sensor's own, 4:3 on most phones).\n"
        "                                              values: \"\", 4:3, 16:9   default \"\"\n" },
    { "menu", "captureSize", "", "re:^([1-9][0-9]{2,4}x[1-9][0-9]{2,4})?$",
        "JPEG size, WIDTHxHEIGHT among the sizes the camera lists (\"\" = the largest\n"
        "of at most 13 megapixels: 4096x3072 on the JP2). Each camera keeps its own\n"
        "(captureSizeMap, written by the app); this is the one in force.\n"
        "                                              e.g. 4096x3072          default \"\"\n" },
    { "menu", "captureSize4_3", "", "re:^([1-9][0-9]{2,4}x[1-9][0-9]{2,4})?$",
        "The size last chosen in 4:3, taken again when that proportion is picked in the\n"
        "menu (\"\" = none yet).                         e.g. 4096x3072          default \"\"\n" },
    { "menu", "captureSize16_9", "", "re:^([1-9][0-9]{2,4}x[1-9][0-9]{2,4})?$",
        "The same in 16:9.                             e.g. 4096x2304          default \"\"\n" },
    { "menu", "jpegQuality", "95", "list:20,40,60,80,90,95,100",
        "JPEG quality (JPG and HAL JPG).\n"
        "                                values: 20, 40, 60, 80, 90, 95, 100   default 95\n" },
    /* "0" is 0x3's name until 0.3.11-551, still read (as 0x3) */
    { "menu", "bracket", "off", "list:off,0x3,0x5,0x7,1,2,3,0",
        "Bracketing: off; 0x3, 0x5, 0x7 = three, five or seven shots at the same\n"
        "exposure (x3, x5, x7); 1, 2, 3 = three shots at -N, 0, +N stops. In JPG\n"
        "they are the camera's own JPEGs; with TYPE on jpg+dng, the JPEG series, then\n"
        "the same series as DNGs.\n"
        "                                    values: off, 0x3, 0x5, 0x7, 1, 2, 3   default off\n" },
    { "menu", "gridOn", "0", "list:0,1",
        "Rule-of-thirds grid.                          values: 0, 1            default 0\n" },
    { "menu", "flash", "off", "list:off,auto,on,torch",
        "Flash.                                        values: off, auto, on, torch   default off\n" },
    { "menu", "sceneMode", "0", "range:0..18",
        "Scene mode (Camera2 number; 0 off). Used only when the scenes are shown.\n"
        "                                              range 0..18             default 0\n" },
    { "menu", "hdrShowInMenu", "1", "list:0,1",
        "The camera menu's HDR column, in advanced mode; 0 hides it.\n"
        "Read at the start of the app.                 values: 0, 1            default 1\n" },
    /* [develop] */
    { "develop", "developExposure", "0.3", "range:-3..3",
        "The look an HDR photo starts from, and Develop, in the gallery, as its sliders\n"
        "say it (docs/DEVELOP.md says what each does). Each Save made in Develop on an\n"
        "HDR photo is then averaged with it, for the HDR photos to come: it counts as\n"
        "three photos (develop-values.txt has the Saves; without that file, this alone).\n"
        "This one, the exposure in stops (EV), is not averaged: it depends on the scene.\n"
        "                                              range -3..3             default 0.3\n" },
    { "develop", "developContrast", "10", "range:-100..100",
        "Contrast; lower also shows more of a bright sky.\n"
        "                                              range -100..100         default 10\n" },
    { "develop", "developTemperature", "-6", "range:-100..100",
        "Warmer (+) or colder (-); 100: from lamp light to daylight.\n"
        "                                              range -100..100         default -6\n" },
    { "develop", "developTint", "-11", "range:-100..100",
        "More magenta (+) or greener (-), 0.2 % a step.\n"
        "                                              range -100..100         default -11\n" },
    { "develop", "developSaturation", "9", "range:-100..100",
        "Colours; -100: black and white.               range -100..100         default 9\n" },
    { "develop", "developLocalContrast", "16", "range:0..100",
        "Contrast inside each surface (bark, a floor), not between two of them.\n"
        "                                              range 0..100            default 16\n" },
    { "develop", "developSharpness", "29", "range:0..100",
        "Sharpness.                                    range 0..100            default 29\n" },
    { "develop", "developHazeRemoval", "0", "range:0..100",
        "Haze removal.                                 range 0..100            default 0\n" },
    { "develop", "developBlacks", "0 0 0 0 0 0", "re:^-?[0-9]{1,3}( -?[0-9]{1,3}){4,5}$",
        "One zone alone, by each pixel's own brightness: six numbers, its luminosity,\n"
        "contrast, temperature, tint, saturation and sharpness (-100..100).\n"
        "The blacks.                                   e.g. 0 20 0 0 -10 0       default 0 0 0 0 0 0\n" },
    { "develop", "developShadows", "0 0 0 0 0 0", "re:^-?[0-9]{1,3}( -?[0-9]{1,3}){4,5}$",
        "The same for the shadows.                                             default 0 0 0 0 0 0\n" },
    { "develop", "developMids", "0 0 0 0 0 0", "re:^-?[0-9]{1,3}( -?[0-9]{1,3}){4,5}$",
        "The same for the mids.                                                default 0 0 0 0 0 0\n" },
    { "develop", "developHighlights", "0 0 0 0 0 0", "re:^-?[0-9]{1,3}( -?[0-9]{1,3}){4,5}$",
        "The same for the highlights.                                          default 0 0 0 0 0 0\n" },
    { "develop", "developWhites", "0 0 0 0 0 0", "re:^-?[0-9]{1,3}( -?[0-9]{1,3}){4,5}$",
        "The same for the whites.                                              default 0 0 0 0 0 0\n" },
    /* [shooting] */
    { "shooting", "focusWaitMaxMs", "1000", "range:0..3000",
        "Continuous autofocus caught searching at the release (after a reframing):\n"
        "the photo waits for the search to end, at most this long, then is taken\n"
        "anyway. A lens already settled costs nothing. In milliseconds; 0 = never\n"
        "wait. The JP2's searches take 0.4 to 0.95 s.\n"
        "                                              values: 0 .. 3000      default 1000\n" },
    { "shooting", "vibrateShutterMs", "50", "range:0..200",
        "Vibration at the release (the press, or the end of the timer), in\n"
        "milliseconds; 0 = none.                       values: 0 .. 200       default 50\n" },
    { "shooting", "vibrateTypeChangeMs", "25", "range:0..100",
        "Vibration at a change of TYPE, in milliseconds; 0 = none. Below about\n"
        "15 ms the JP2's vibration motor does not move at all.\n"
        "                                              values: 0 .. 100       default 25\n" },
    /* [jpeg] */
    { "jpeg", "halJpegNoiseReduction", "auto", "list:auto,default,off,fast,hq,minimal",
        "Stacks, brackets and bursts use the HAL JPEG and its settings below. On a\n"
        "phone whose session cannot hold the YUV stream (exclusive streams), JPG is\n"
        "the HAL JPEG.\n"
        "The HAL JPEG's noise reduction.               values: auto, default, off, fast, hq, minimal   default auto\n"
        "auto: hq where the session cannot hold RAWfish-ir's YUV stream (a device\n"
        "profile's \"streams\": \"exclusive\"), whose JPG is the camera's JPEG; off elsewhere.\n" },
    { "jpeg", "halJpegSharpen", "hq", "list:default,off,fast,hq",
        "The HAL JPEG's sharpening.                    values: default, off, fast, hq            default hq\n" },
    { "jpeg", "jpgColourFix", "1", "list:0,1",
        "The colour shading and vignetting fix of our JPG, where the camera's\n"
        "device profile has one (docs/DEVICE-PROFILES.md, jpg_colour_fix). On the\n"
        "Jolla Phone 2's 26 mm: its red centre removed, as much as the light calls\n"
        "for (all of it in the sun, none under a warm LED), and half the vignetting\n"
        "evened out (the centre darkened as much as the corners are brightened).\n"
        "The viewfinder shows it too. Not part of it: each camera's white (warmth\n"
        "and tint, Settings > Apps > RAWfish-ir), which applies either way. The\n"
        "camera's JPEG is not changed; the DNG has its own lens shading\n"
        "([lens_shading]).\n"
        "                                              values: 0, 1            default 1\n" },
    /* [viewfinder] */
    { "viewfinder", "zebraJpegMode", "luma", "list:luma,channel",
        "The zebra in JPG: luma = a pixel is striped when it comes out white (its\n"
        "luminance reaches the level); channel = when any one colour channel does\n"
        "(a blue sky or a red folder then stripe long before they look burnt). In\n"
        "RAW this key is not used: the zebra stripes what the RAW meter finds\n"
        "clipped in the sensor data (its share, on the viewfinder's brightest\n"
        "pixels; zebraStrength scales it): full stripes where two or three colour\n"
        "channels are lost, light (white only) where one alone is -- mostly the\n"
        "green, which a RAW developer rebuilds from the two others.\n"
        "                                              values: luma, channel   default luma\n" },
    { "viewfinder", "peakingStrength", "100", "range:50..150",
        "How readily the focus peaking shows, in %: 100 = the device's own threshold\n"
        "(override-hal.json: peak_edge), 130 = more edges, 70 = fewer.\n"
        "                                              range 50..150           default 100\n" },
    { "viewfinder", "zebraStrength", "100", "range:50..150",
        "How early the zebra shows, in %: 100 = the device's own threshold\n"
        "(override-hal.json: zebra_jpeg, zebra_raw), 130 = earlier, 70 = later. In\n"
        "RAW it scales the share striped.              range 50..150           default 100\n" },
    { "viewfinder", "viewfinderNoiseReduction", "hq", "list:default,off,fast,hq,minimal",
        "The viewfinder's noise reduction (the HAL's).  values: default, off, fast, hq, minimal   default hq\n" },
    { "viewfinder", "viewfinderSharpen", "hq", "list:default,off,fast,hq",
        "The viewfinder's sharpening (the HAL's).      values: default, off, fast, hq            default hq\n" },
    { "viewfinder", "stackViewfinderFps", "10", "range:1..30",
        "Target frame rate of the Σ viewfinder: one frame of the stack's exposure, as\n"
        "short as this allows, the ISO raised to match (slower when the maximum ISO\n"
        "is reached). Also the viewfinder's rate for a manual speed of 1/4 s or 1/2 s,\n"
        "shown the same way.                                  range 1..30 frames/s    default 10\n" },
    { "viewfinder", "screenOnMinutes", "5", "range:0..60",
        "screenOnMinutes: the display kept on while the viewfinder runs, up to N\n"
        "minutes after the last touch; 0 = the system's own delay. Applied when\n"
        "this file is saved.                         values: 0 to 60   default 5\n" },
    { "viewfinder", "menuHintSeen", "0", "list:0,1",
        "The menu's swipe handle: an arrow at the top of the image, \"swipe\" and\n"
        "\"menu\" in turn, shown until the menu has been opened once (then 1).\n"
        "0 shows the handle again.\n"
        "                                              values: 0, 1            default 0\n" },
    { "viewfinder", "filtersHintSeen", "0", "list:0,1",
        "The filters' panel's swipe handle: an arrow at the right of the image,\n"
        "\"swipe\" and \"filters\" in turn, shown until the panel has been opened\n"
        "once (then 1). 0 shows the handle again.\n"
        "                                              values: 0, 1            default 0\n" },
    { "viewfinder", "galleryHintSeen", "0", "list:0,1",
        "The gallery's swipe handle: an arrow at the left of the image, \"swipe\"\n"
        "and \"gallery\" in turn, shown until the gallery has been reached once\n"
        "(then 1). 0 shows the handle again.\n"
        "                                              values: 0, 1            default 0\n" },
    /* [white_balance] */
    { "white_balance", "wbWarmer", "0", "range:-600..600",
        "Warmth shift from the white in force, % on the red/blue ratio (+ warmer;\n"
        "-S undoes +S).                                range -600..600         default 0\n" },
    { "white_balance", "wbMoreMagenta", "0", "range:-300..300",
        "Tint shift, % of green (- greener, + magenta). range -300..300        default 0\n" },
    { "white_balance", "wbFixed", "", "re:^([0-9]+(\\.[0-9]+)?(,[0-9]+(\\.[0-9]+)?){3})?$",
        "A white measured on a neutral object (the 2 s press on a readout): gains\n"
        "\"R,Ge,Go,B\"; \"\" = none. At start it is kept unless the countdown\n"
        "\"Tap to cancel the previous white balance\" is tapped.\n"
        "                                              e.g. 1.8868,1,1,1.4961  default \"\"\n" },
    { "white_balance", "wbWarmthButtonStep", "2", "range:1..10",
        "Size of one press of the warmth button, in % of red/blue. range 1..10 default 2\n" },
    { "white_balance", "wbTintButtonStep", "1", "range:1..25",
        "Size of one press of the tint button, in % of green.    range 1..25  default 1\n" },
    /* [lens_shading] */
    { "lens_shading", "shadingPivot", "50", "range:0..100",
        "When a measured calibration exists for the phone (one is shipped for the\n"
        "Jolla Phone 2), each DNG gets a gain map composed for its own lens position\n"
        "and light; these three set how it is applied (darktable applies it).\n"
        "Pivot: 0 = only brighten the edges, 100 = only darken towards the darkest\n"
        "corner; in between, both. darktable clips values pushed above white, so a\n"
        "pivot keeps bright edges from clipping (raise the exposure in darktable).\n"
        "                                              range 0..100            default 50\n" },
    { "lens_shading", "shadingStrength", "100", "range:0..100",
        "How much of the correction is applied.        range 0..100            default 100\n" },
    { "lens_shading", "shadingMaxGain", "5", "range:1..8",
        "The largest gain allowed (more amplifies the corners' noise).\n"
        "                                              range 1..8              default 5\n" },
    /* [filters] */
    { "filters", "filterHazeRemoval", "0", "range:0..100",
        "Haze removal of our JPG, 0 off .. 100 full (the viewfinder's is approximate).\n"
        "                                              range 0..100            default 0\n" },
    { "filters", "filterContrast", "0", "range:-100..100",
        "Contrast of our JPG: - softer, + harder; black, middle grey and white held.\n"
        "                                              range -100..100         default 0\n" },
    { "filters", "filterVibrance", "0", "range:-100..100",
        "Vibrance of our JPG: the weak colours made stronger (+) or weaker (-), the\n"
        "strong ones left alone, skin half as much.    range -100..100         default 0\n" },
    { "filters", "filterSaturation", "0", "range:-100..100",
        "Saturation of our JPG, every colour alike: -100 black and white, +100\n"
        "doubled.                                      range -100..100         default 0\n" },
    { "filters", "filterBleach", "0", "range:0..100",
        "The filter's bleach bypass (the film process that skips the bleach: colours\n"
        "muted, contrast harder), 0 off .. 100 full.   range 0..100            default 0\n" },
    { "filters", "filterVignette", "0", "range:0..100",
        "The filter's vignette: the picture darker towards its edges, the corners\n"
        "down to 1 - 0.8 x the strength; 0 off .. 100 full.\n"
        "                                              range 0..100            default 0\n" },
    { "filters", "filterGrain", "0", "range:0..100",
        "The filter's film grain: a fine random grain, most in the mid tones (in\n"
        "the viewfinder a new pattern held at each turning on; each photo has its\n"
        "own); 0 off .. 100 full.\n"
        "                                              range 0..100            default 0\n" },
    { "filters", "filterGrainSize", "400", "list:100,400,1600,3200",
        "The film grain's size, as a film's speed: 100 fine .. 3200 a pushed film's\n"
        "coarse grain (the picture under it a little softer).\n"
        "                                              e.g. 1600               default 400\n" },
    { "filters", "filterSoft", "0", "range:0..100",
        "The filter's soft focus: the picture slightly blurred, as by an old lens;\n"
        "0 off .. 100 full.                            range 0..100            default 0\n" },
    { "filters", "filterSuper8", "0", "range:0..100",
        "The filter's Super 8 film: its colours, a flicker, a coarse grain, passing\n"
        "scratches, now and then dust or a hair, the gate's black frame; in the\n"
        "viewfinder a new moment held at each turning on, the photo as the\n"
        "viewfinder. 0 .. 100 full; turned on, its gate shows at 0.\n"
        "                                              range 0..100            default 0\n" },
    { "filters", "filterRolapoid", "100", "range:0..100",
        "The Rolapoid filter: the photo as an old instant one, square, in its card.\n"
        "0 the plain square .. 100 full. Its other settings are in rolapoid.conf,\n"
        "beside rawfish-ir.conf (made when it is first turned on).\n"
        "                                              range 0..100            default 100\n" },
    { "filters", "filterLeaks", "0", "range:0..100",
        "The filter's light leaks: warm glows coming in from an edge, as light\n"
        "getting into an old camera; in the viewfinder a new moment held at each\n"
        "turning on, the photo as the viewfinder. 0 off .. 100 full.\n"
        "                                              range 0..100            default 0\n" },
    { "filters", "filtersShown", "contrast,saturation,vibrance,grain,bleach,vignette,soft,haze,rolapoid,tone,split,super8,leaks",
        "re:^([a-z0-9]+(,[a-z0-9]+)*)?$",
        "The filter's effects shown in the panel, by key, comma-separated:\n"
        "contrast, saturation, vibrance, grain, bleach, vignette, soft, haze,\n"
        "rolapoid, tone, split, super8, leaks. One left out is not shown and\n"
        "stays off, a word it does not know is ignored; read at the app's start.\n"
        "                                              e.g. contrast,grain     default all\n" },
    { "filters", "filtersAnimated", "default", "list:default,0,1",
        "The filter's moving effects in the viewfinder (grain, Super 8 film, light\n"
        "leaks): 0 frozen, each on the moment drawn when it was turned on (a new\n"
        "one at every turning on); 1 animated, a new frame at every camera frame;\n"
        "default: frozen, but on the Jolla Phone 2 animated while the Super 8 film\n"
        "is on. The photo shows what the viewfinder shows.\n"
        "                                              values: default, 0, 1   default: default\n" },
    { "filters", "filterToning", "0", "range:0..100",
        "The filter's toning: the picture in black and white, toned with the toner\n"
        "of filterToningColour. 0 off .. 100 full.\n"
        "                                              range 0..100            default 0\n" },
    { "filters", "filterToningColour", "sepia", "list:sepia,selenium,blue,copper,green,platinum",
        "The toning's toner: sepia (the brown of an old print), selenium (a cool\n"
        "purple-brown), blue (cyanotype), copper (red-brown), green, platinum (a\n"
        "warm, faint neutral).                         e.g. blue               default sepia\n" },
    { "filters", "filterSplitToning", "0", "range:0..100",
        "The filter's split toning: the picture kept in colour, its shadows pushed\n"
        "towards one hue and its light parts towards another (filterSplitColours), right\n"
        "after the toning. 0 off .. 100 full.          range 0..100            default 0\n" },
    { "filters", "filterSplitColours", "teal-orange", "list:teal-orange,blue-yellow,purple-gold,green-magenta",
        "The split toning's hues, shadows-lights.      e.g. blue-yellow        default teal-orange\n" },
    /* [kept] */
    { "kept", "lastFocusD", NULL, "range:0..100",
        "Saved when the app goes to the background or closes; leave them (absent\n"
        "from a new file: the start then takes the automatic values).\n"
        "Focus distance in diopters (1/metres; 0 = infinity).\n" },
    { "kept", "lastIso", NULL, "range:1..1000000",
        "ISO and shutter (nanoseconds; beyond 500000000 a Σ stack).\n" },
    { "kept", "lastShutterNs", NULL, "range:1..100000000000",
        "" },
    /* [advanced] */
    { "advanced", "rolapoidKeepOriginal", "0", "list:0,1",
        "1: each Rolapoid is saved a second time without the Rolapoid (the whole\n"
        "picture, the other filters in it, quality 100), named ..._original_DATE_TIME.jpg:\n"
        "to compare the two.                           values: 0, 1            default 0\n" },
    { "advanced", "jpgYuvStream", "jpeg", "re:^(jpeg|max|[0-9]{3,5}x[0-9]{3,5})$",
        "The YUV stream's size for JPG: jpeg = the photo's size, taken through the\n"
        "largest listed YUV size that is a whole multiple of it, averaged down (the\n"
        "normal case: a mid-size YUV stream makes the JP2's viewfinder lag, the full\n"
        "size does not); max = the largest, processed at that size (slow); or a\n"
        "WIDTHxHEIGHT the camera lists, which sets the photo's size to that size\n"
        "on EVERY camera (a 1280x960 stream makes 1.2 MP photos). A test key.\n"
        "                                              values: jpeg, max, WxH  default jpeg\n" },
    { "advanced", "viewfinderYuv", "1", "list:0,1",
        "viewfinderYuv: how the viewfinder's frames come from the engine. 1: as YUV\n"
        "(I420), turned into colour by the phone's GPU -- half the bytes through the\n"
        "pipe and no conversion on the camera's thread (0.3.11). 0: as RGB, converted\n"
        "by the engine, as up to 0.3.9: to compare the two (CPU, frames per second,\n"
        "the detailed log's \"vfpace\" line). Applied when this file is saved.\n"
        "                                              values: 0, 1            default 1\n" },
    { "advanced", "viewfinderZeroCopy", "1", "list:0,1",
        "viewfinderZeroCopy (branch zero_copy): the viewfinder's frames stay in the\n"
        "camera's buffers, drawn by the GPU as they are; only the buffers' ids go\n"
        "through the pipe (with the zebra or the peaking on, also their values per\n"
        "2x2 pixels, worked out by the engine). Falls back to viewfinderYuv by\n"
        "itself if anything fails (the log says \"# zero copy: ...\"). 0: off.\n"
        "Applied when this file is saved.            values: 0, 1      default 1\n" },
    { "advanced", "calculateZebraPeakFps", "15", "list:30,15,10,7",
        "How many times a second the zebra and the peaking are worked out (with\n"
        "viewfinderZeroCopy; the viewfinder itself keeps every frame). Fewer: less CPU\n"
        "and battery, the stripes and edges lag the picture a little when the phone\n"
        "moves. Applied when this file is saved.\n"
        "                                              values: 30, 15, 10, 7   default 15\n" },
    { "advanced", "statsLogEverySec", "0", "range:0..3600",
        "statsLogEverySec: every N seconds, a \"# stats\" line in the log: the viewfinder's\n"
        "mode and fps, CPU (100% = one core, as top), RSS, peak RSS and threads of\n"
        "the app and the engine, the system's CPU, the battery (current, voltage,\n"
        "charge, charging or not; unplug the phone to compare consumption). The\n"
        "first line after an engine starts has no engine CPU yet (\"-\").\n"
        "statsLogEverySec, viewfinderZeroCopy and viewfinderYuv apply as soon as this file\n"
        "is saved (\"# conf changed: ...\" in the log).\n"
        "                                            values: 0 (off) to 3600  default 0\n" },
    { "advanced", "viewfinderFramesInMemory", "6", "range:4..10",
        "The viewfinder's frames kept in memory, used in turn (the app may hold all\n"
        "but two). More smooth out a late frame, each costs one frame of\n"
        "memory (1.8 MB at 1280x960). Read when an engine starts.\n"
        "                                            values: 4 to 10   default 6\n" },
    /* [internal] */
    { "internal", "knownCameras", "", "any",
        "The camera ids and their sides (back, front), as the last session listed\n"
        "them, for the camera button when no session has opened yet (rewritten at\n"
        "each start).\n" },
    { "internal", "knownFacing", "", "any",
        "" },
    { "internal", "captureSizeMap", NULL, "any",
        "Each camera's JPEG size, as last chosen on it (JSON, written by the app).\n" },
    { "internal", "lastModeAdvanced", "0", "list:0,1",
        "Mode last used (simple 0, advanced 1); read when \"Mode at start\" is \"last\".\n"
        "A new install opens in simple mode.\n"
        "                                              values: 0, 1            default 0\n" },
    { "internal", "levelRoll0", NULL, "any",
        "The level's zero, recorded by holding \"level\" with the phone upright\n"
        "(degrees; empty or absent = the sensor's own zero).\n" },
    { "internal", "levelPitch0", NULL, "any",
        "" },
    /* [white_balance], written by the app (placed after the others in the example) */
    { "white_balance", "wbFixedMap", NULL, "any",
        "The whites measured per camera (JSON, written by the app).\n" },
    { "white_balance", "wbOffset", NULL, "any",
        "A measured white carried to another camera (written by the app).\n" },
    /* [camera_N]: our JPG's processing, one section per camera */
    { "camera", "jpgMergeFrames", "default", "list:default,auto,1,2,4,8",
        "Frames merged into one photo, each part of a frame aligned on its own: less\n"
        "grain, no texture lost, a little more time; 1 = no merge. auto: 1 to 8, more as\n"
        "the ISO rises and as the camera is noisy.\n"
        "                                              values: default, auto, 1, 2, 4, 8       app's default auto\n" },
    { "camera", "jpgNoiseColourFilter", "default", "list:default,0,1,2,3,4,5",
        "Colour noise filter: 0 off, 1..5 = 1, 2, 3, 5, 8 times the measured noise\n"
        "(4 and 5 deliberately too much).             values: default, 0..5             app's default 2\n" },
    { "camera", "jpgMoireFilter", "default", "list:default,0,1,2,3,4",
        "False colour on fine textures (a zipper, a weave): a median on the colour,\n"
        "0 off, 1..4 = 3x3, 5x5, 7x7, 9x9; it also removes real colour dots that\n"
        "small.                                        values: default, 0..4             app's default 0\n" },
    { "camera", "jpgLumaNoiseFilter", "default", "list:default,0,1,2,3",
        "The luminance noise filter, after the merge and before the sharpening:\n"
        "each pixel averaged with its neighbours that differ from it by less than\n"
        "1, 1.5 or 2.2 times the noise measured (1..3), so that grain goes and\n"
        "edges stay; 0 off.                            values: default, 0..3             app's default 0 (device profiles: 2)\n" },
    { "camera", "jpgSharpen", "default", "list:default,0,1,2,3,4,5",
        "RAWfish-ir's sharpening of the fine detail above the noise: 0 off, 1..5 =\n"
        "0.5, 1, 1.5, 2.5, 4 times the detail.        values: default, 0..5             app's default 3\n" },
    /* not a JPG setting: kept by a new version (confRebuild) */
    { "camera", "lensFix", "default", "list:default,0,1",
        "Lens distortion fix (the menu's Lens fix): the viewfinder and the JPGs\n"
        "corrected with the camera's measured lens profile (straight lines stay\n"
        "straight); DNGs are never touched. A camera without a profile is not\n"
        "corrected. A new version keeps it.\n"
        "                     values: default, 0, 1   default: the device profile's (1 on the JP2's 18 mm), else 0\n" },
    { "camera", "whiteBaseWarmer", "0", "range:-50..50",
        "The camera's white at 0 on the Settings page's warmth slider, in % of the\n"
        "red/blue ratio (+ warmer): added to the slider, not shown there. For a\n"
        "camera whose own white you find off. The two together are kept within\n"
        "-50..50. A new version keeps it.              range -50..50           default 0\n" },
    { "camera", "whiteBaseMoreMagenta", "0", "range:-50..50",
        "The same for the tint slider, in % of green (+ magenta).\n"
        "                                              range -50..50           default 0\n" },
    { NULL, NULL, NULL, NULL, NULL }
};

/* 1 when the value `v` passes `check` (see the top). */
static inline int conf_value_ok(const char *check, const char *v)
{
    if (!check || !v) return 0;
    if (!strcmp(check, "any")) return 1;
    if (!strncmp(check, "list:", 5)) {
        const char *p = check + 5;
        size_t n = strlen(v);
        for (;;) {
            const char *e = strchr(p, ',');
            size_t l = e ? (size_t)(e - p) : strlen(p);
            if (l == n && !strncmp(p, v, n)) return 1;
            if (!e) return 0;
            p = e + 1;
        }
    }
    if (!strncmp(check, "range:", 6)) {
        /* the ends as integers ("1..8": strtod would read "1." and stop on
         * the second dot), the value as any number */
        char *end;
        const char *dd = strstr(check + 6, "..");
        double lo, hi, x;
        if (!dd) return 0;
        lo = (double)strtoll(check + 6, NULL, 10);
        hi = (double)strtoll(dd + 2, NULL, 10);
        x = strtod(v, &end);
        return end != v && *end == '\0' && x >= lo && x <= hi;
    }
    if (!strncmp(check, "re:", 3)) {
        regex_t re;
        int ok;
        if (regcomp(&re, check + 3, REG_EXTENDED | REG_NOSUB) != 0) return 0;
        ok = regexec(&re, v, 0, NULL, 0) == 0;
        regfree(&re);
        return ok;
    }
    return 0;
}

/* A key of the table: in `section` ("camera" for any [camera_N], "" for the
 * top of the file), or NULL. */
static inline const conf_key_t *conf_find(const char *section, const char *key)
{
    int i;
    for (i = 0; k_conf_keys[i].key; ++i)
        if (!strcmp(k_conf_keys[i].section, section) && !strcmp(k_conf_keys[i].key, key)) return &k_conf_keys[i];
    return NULL;
}

/* A value written under a key's former name, as the key takes it now, into
 * out (n bytes); 0, or -1 when it is not a value of before. */
static inline int conf_former_value(conf_convert_t how, const char *v, char *out, size_t n)
{
    static const int fps[] = { 30, 15, 10, 7 };
    char *end;
    long x;
    if (how == CONF_AS_IS) return snprintf(out, n, "%s", v) < (int)n ? 0 : -1;
    x = strtol(v, &end, 10);
    if (end == v || *end) return -1;
    if (how == CONF_TWEAK_TO_PERCENT) x = 100 - x;
    else if (x >= 1 && x <= 4) x = fps[x - 1];
    else return -1;
    snprintf(out, n, "%ld", x);
    return 0;
}

/* The frames merged, from the three keys of before in a [camera_N] ("" when
 * absent): the merge's method and the frames of each. The menu wrote
 * "default" for a camera's default, so a method named is the other one, and
 * its frames at "default" were the app's (1 classic, 4 tiles). With the
 * method at "default", which one it was is the device profile's: the frames
 * the user chose, if any. */
static inline const char *conf_former_frames(const char *method, const char *classic, const char *tiles)
{
    const int c = *classic && strcmp(classic, "default"), t = *tiles && strcmp(tiles, "default");
    if (!strcmp(method, "classic")) return c ? classic : "1";
    if (!strcmp(method, "tiles")) return t ? tiles : "4";
    return t ? tiles : c ? classic : "default";
}

/* Writes rawfish-ir.conf.readme (the user's reference) from the table, as
 * plain text to read (no ';' before the texts, which made it hard to read:
 * it is not a settings file): the head, then each section in its reading
 * order -- its "[name]" and its text -- and in it each key after an empty
 * line: its text, then the key at its default ("key=value": what the real
 * file holds when nothing was changed). A key with no default (written by
 * the app) is shown as "key=...   (written by the app; absent until then)".
 * The [camera_N] sections at the end, as an example ([camera_2]), then the
 * text of each of their keys. Until 0.3.11-551 this was
 * rawfish-ir.conf.example, every text line behind a ';'. Returns 0, or -1
 * on a write error. */
static inline int conf_write_readme(FILE *f)
{
    int s, i;
    fputs(k_conf_head, f);
    for (s = 0; k_conf_sections[s].name; ++s) {
        const char *name = k_conf_sections[s].name;
        const int cam = !strcmp(name, "camera");
        fputs("\n\n", f);
        if (!cam) fprintf(f, "[%s]\n", name);
        fputs(k_conf_sections[s].doc, f);
        if (cam) fputs("\n[camera_2]\n", f);
        for (i = 0; k_conf_keys[i].key; ++i) {
            const conf_key_t *k = &k_conf_keys[i];
            if (strcmp(k->section, name)) continue;
            if (cam) {
                fprintf(f, "%s=%s\n", k->key, !strcmp(k->key, "jpgSharpen") ? "1" : k->def);
                continue;
            }
            fputs("\n", f);
            fputs(k->doc, f);
            if (k->def) fprintf(f, "%s=%s\n", k->key, k->def);
            else fprintf(f, "%s=...   (written by the app; absent until then)\n", k->key);
        }
        if (cam) {
            fputs("\nIts keys:\n", f);
            for (i = 0; k_conf_keys[i].key; ++i)
                if (!strcmp(k_conf_keys[i].section, "camera")) {
                    fprintf(f, "\n%s\n", k_conf_keys[i].key);
                    fputs(k_conf_keys[i].doc, f);
                }
        }
    }
    return ferror(f) ? -1 : 0;
}

#endif
