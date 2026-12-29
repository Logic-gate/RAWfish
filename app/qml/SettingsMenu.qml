/*
 * SettingsMenu.qml -- the settings overlay, pulled down over the viewfinder,
 * in the Jolla Camera / RAWfish style: the image dims, a header label names
 * the value under the finger, and the settings stand as columns of round
 * items (icon or short text), four columns per page, pages side by side
 * with dots. Everything atomic: one column = one control.
 *
 * Columns, in this order (November 2026): mode, flash (if the camera has
 * one), self-timer, grid, lens fix, format, resolution, JPEG quality, white balance
 * presets, bracketing, the JPG processing group (frames, colour noise,
 * moiré, sharpening: framed together, if the Settings page asks), level;
 * then, hidden unless the Settings page's switches are on, the focus
 * calibration and the scenes (grouped modes override the atomic controls).
 * The zebra and peaking tweaks are in rawfish-ir.conf only.
 * The band opens on its left end. The fine white balance lives on the
 * deck (the ± around the shutter), no longer here; the capture's 3A wait is
 * the engine's default (1.5 s). Values persist in the app's settings file
 * (viewfinder.setting / setSetting); the live ones are re-sent to the engine
 * at every (re)start.
 */
import QtQuick 2.6
import Sailfish.Silica 1.0

Item {
    id: menu
    property var viewfinder
    property bool gridOn: false
    // The lens distortion fix (docs/LENS-DISTORTION.md): the viewfinder and
    // the JPEGs corrected with the camera's measured lens profile (DNGs
    // never). lensFixState: the engine's word, "unavailable" when this
    // camera has no profile.
    // lensFixAny: this phone has a profile for some camera (the CLI says;
    // false on the phones without any: the column is hidden there).
    // Per camera (0.3.11, patch 0563): the key lensFix of its section
    // [camera_<ID>] in rawfish-ir.conf, "1" on, "0" off, or "default" --
    // the camera's own default, its device profile's lens_fix_default (on
    // for the JP2's 18 mm), which the CLI resolves and tells back
    // (lensFixDefault, the green ring). lensFixChoice: this camera's
    // choice, "" at its default.
    property string lensFixChoice: ""
    property bool lensFixDefault: false
    readonly property bool lensFix: lensFixChoice !== "" ? lensFixChoice === "1" : lensFixDefault
    property string lensFixState: ""
    property bool lensFixAny: true
    // The command for the CLI: this camera's choice, or "default" (the CLI
    // knows the camera's default before the app does). Off while the Rolapoid is
    // on (patch 0741): an old camera's lens was not corrected. The choice itself
    // is untouched, so turning the filter off brings the fix back if it was on.
    function lensFixCommand() { return "lensfix " + (rolapoidOn ? "off" : lensFixChoice === "1" ? "on" : lensFixChoice === "0" ? "off" : "default") }
    // Its place in the file for camera `cam` (as jpgConfKey).
    function lensFixConfKey(cam) { return "camera_" + cam + "/lensFix" }
    // The camera's white at 0 on the Settings page's sliders, set by hand in
    // its section: whiteBaseWarmer, whiteBaseMoreMagenta, -50..50 %, 0 by default.
    function whiteBaseKey(cam, key) { return "camera_" + cam + "/" + key }
    function whiteBase(cam, key) { return Math.max(-50, Math.min(50, Math.round(Number(viewfinder.setting(whiteBaseKey(cam, key), 0)) || 0))) }
    // Written at 0 when absent, so that the file shows them (jpgEnsureKeys).
    function whiteBaseEnsure(cam) {
        var k = ["whiteBaseWarmer", "whiteBaseMoreMagenta"]
        for (var i = 0; i < k.length; ++i)
            if (String(viewfinder.setting(whiteBaseKey(cam, k[i]), "")).trim() === "") save(whiteBaseKey(cam, k[i]), 0)
    }
    // Each effect on or off (patch 0585): a tap on its square in the panel
    // turns it off and on again; its level is
    // kept meanwhile, and in rawfish-ir.conf. Not kept: every start of the
    // app begins with the effects off, their levels where they were.
    property bool bleachOn: false
    property bool vignetteOn: false
    property bool grainOn: false
    property bool softOn: false
    property bool super8On: false
    property bool rolapoidOn: false
    property bool leaksOn: false
    property bool toneOn: false
    property bool splitOn: false
    // patch 0671: the adjustments, on or off together with their levels
    // (filterHazeRemoval 0..100; filterContrast, filterVibrance, filterSaturation
    // -100..100), by key: applied by the CLI on the merged frame, before the
    // sharpening and the effects. An object, replaced whole at
    // each change so that what reads it follows.
    readonly property var adjustKeys: ["haze", "contrast", "vibrance", "saturation"]
    property var adjustOn: ({ haze: false, contrast: false, vibrance: false, saturation: false })
    property var adjustLevel: ({ haze: 0, contrast: 0, vibrance: 0, saturation: 0 })
    function isAdjust(key) { return adjustKeys.indexOf(key) >= 0 }
    function adjustWith(o, key, v) { var n = {}; for (var k in o) n[k] = o[k]; n[key] = v; return n }
    function adjustConfKey(key) { return key === "haze" ? "filterHazeRemoval" : "filter" + key.charAt(0).toUpperCase() + key.slice(1) }
    // the slider's lowest value: the haze removal has no negative side
    function effectMin(key) { return isAdjust(key) && key !== "haze" ? -100 : 0 }
    // The filter's effects (docs/FILTERS.md; patch 0581): the bleach bypass and the
    // vignette, 0..100 % each (0: off; rawfish-ir.conf [filters]
    // filterBleach, filterVignette), applied by the CLI
    // ("fx"), shown in the viewfinder when the photo will get them.
    property int filterBleach: 0
    property int filterVignette: 0
    // patch 0583: the film grain and the soft focus (filterGrain, filterSoft)
    property int filterGrain: 0
    // patch 0611: the grain's size, as a film's speed (filterGrainSize; the
    // CLI's names, sailfish/grain.h), shown in the panel's choices
    property string filterGrainSize: "400"
    readonly property var grainSizes: ["100", "400", "1600", "3200"]
    function setGrainSize(v) { filterGrainSize = v; save("filterGrainSize", v); setEffectOn("grain", true) }
    property int filterSoft: 0
    // patch 0584: the Super 8 film (filterSuper8); 0586: the light leaks
    property int filterSuper8: 0
    // The Rolapoid (patch 0695): the photo as an old instant one, square, in its
    // card (filterRolapoid: its strength; the rest in rolapoid.conf, which
    // the CLI reads at each photo and the viewfinder at each viewLookUpdate).
    property int filterRolapoid: 100
    property int filterLeaks: 0
    // patch 0589: the toning and its toner (sepia the first since patch
    // 0611), the split toning and its pair (filterToning, filterToningColour,
    // filterSplitToning, filterSplitColours), applied before the others; the toners
    // and the pairs by the CLI's names (sailfish/tones.h), shown in the
    // panel's choices
    // [filters] filtersAnimated (patch 0599): the moving effects -- grain,
    // Super 8 film, light leaks -- animated in the viewfinder (1), or each
    // frozen on the moment drawn when it was turned on (0); a new moment at
    // every turning on, either way. "default" (patch 0701): frozen, except
    // while the Super 8 film is on, on a phone whose device profile says
    // film_animate (the JP2); the grain and the leaks then move with it.
    property string filtersAnimated: "default"
    property bool super8Animate: false             // the profile's (filterDefaults)
    readonly property bool viewAnimated: filtersAnimated === "default" ? super8Animate && effectOn("super8") : filtersAnimated === "1"
    onViewAnimatedChanged: if (viewfinder) viewfinder.setViewAnimate(viewAnimated)
    property int filterToning: 0
    property string filterToningColour: "sepia"
    property int filterSplitToning: 0
    property string filterSplitColours: "teal-orange"
    readonly property var toners: ["sepia", "selenium", "blue", "copper", "green", "platinum"]
    readonly property var pairs: ["teal-orange", "blue-yellow", "purple-gold", "green-magenta"]
    function setToner(v) { filterToningColour = v; save("filterToningColour", v); setEffectOn("tone", true) }
    function setPair(v) { filterSplitColours = v; save("filterSplitColours", v); setEffectOn("split", true) }
    // what an effect gives now: its level when it is on, else 0
    function effectNow(key) { return effectOn(key) ? effectStrength(key) : 0 }
    function fxCommand() {
        return "fx bleach=" + effectNow("bleach") + " vignette=" + effectNow("vignette") + " grain=" + effectNow("grain")
               + " soft=" + effectNow("soft") + " super8=" + effectNow("super8") + " leaks=" + effectNow("leaks")
               + " grainsize=" + filterGrainSize + " tone=" + effectNow("tone") + " toner=" + filterToningColour
               + " split=" + effectNow("split") + " pair=" + filterSplitColours
               + " haze=" + effectNow("haze") + " contrast=" + effectNow("contrast")
               + " vibrance=" + effectNow("vibrance") + " saturation=" + effectNow("saturation")
               + " super8on=" + (effectOn("super8") ? 1 : 0)       // its gate even at 0 % (patch 0590)
               + " rolapoid=" + effectNow("rolapoid") + " rolapoidon=" + (effectOn("rolapoid") ? 1 : 0)
    }
    // the viewfinder's effects: o, an effect being chosen ({key: value}),
    // over what they give now
    function viewLookUpdate(o) {
        o = o || {}
        function v(k) { return yuvColumnsOff ? 0 : (o[k] !== undefined ? o[k] : effectNow(k)) }
        viewfinder.setViewLook(v("bleach"), v("vignette"), v("grain"), v("soft"), v("super8"), v("leaks"), effectOn("super8") && !yuvColumnsOff)
        viewfinder.setViewRolapoid((effectOn("rolapoid") || o.rolapoid !== undefined) && !yuvColumnsOff, v("rolapoid"))
        viewfinder.setViewAdjust(v("haze"), v("contrast"), v("vibrance"), v("saturation"))
        viewfinder.setViewTone(v("tone"), filterToningColour, v("split"), filterSplitColours)
        viewfinder.setViewGrainSize(filterGrainSize)
        viewfinder.setViewAnimate(viewAnimated)
    }
    onYuvColumnsOffChanged: viewLookUpdate()
    // The panel's effects by their key ("bleach", "vignette"): the
    // strength, whether it does anything, a strength chosen (kept and sent)
    // or being chosen (the viewfinder only, while the slider moves).
    function effectStrength(key) {
        if (isAdjust(key)) return adjustLevel[key]
        return key === "bleach" ? filterBleach : key === "vignette" ? filterVignette
             : key === "grain" ? filterGrain : key === "soft" ? filterSoft : key === "super8" ? filterSuper8 : key === "rolapoid" ? filterRolapoid
             : key === "tone" ? filterToning : key === "split" ? filterSplitToning : filterLeaks
    }
    // [filters] filtersShown (patch 0613): the effects the panel shows, by
    // key, comma-separated; one left out is not shown and stays off
    readonly property var allFilters: ["contrast", "saturation", "vibrance", "grain", "bleach", "vignette", "soft", "haze", "rolapoid", "tone", "split", "super8", "leaks"]
    property var filtersShown: allFilters
    function filterIsShown(key) { return filtersShown.indexOf(key) >= 0 }
    function effectOn(key) {
        if (!filterIsShown(key)) return false
        if (isAdjust(key)) return adjustOn[key]
        return key === "bleach" ? bleachOn : key === "vignette" ? vignetteOn
             : key === "grain" ? grainOn : key === "soft" ? softOn : key === "super8" ? super8On : key === "rolapoid" ? rolapoidOn
             : key === "tone" ? toneOn : key === "split" ? splitOn : leaksOn
    }
    // on and doing something (the panel's dot)
    // Some effect of the filter applied now (our JPG, an effect on with a
    // level): the viewfinder's dot (patch 0601)
    readonly property bool filtersActive: !yuvColumnsOff
        && allFilters.some(effectActive)
    function effectActive(key) { return effectOn(key) && (key === "super8" || key === "rolapoid" || effectStrength(key) !== 0) }   // the film, the Rolapoid: their frame even at 0 %
    // The Super 8 film turned on brings the rest of a Super 8 frame's look
    // with it (patch 0621): the grain at "3200" 60 %, the light leaks 100 %,
    // the soft focus 50 %, the vignette 80 % -- each can be changed or
    // turned off after. The film itself has no grain of its own.
    // Turned off, the film turns those four off too, whatever their state
    // before it (patch 0647; super8Stops); their levels are kept.
    // The film and the Rolapoid each have their frame: one turned on turns
    // the other off.
    function super8Starts() {
        if (super8On) return
        rolapoidOn = false
        filterGrainSize = "3200"; save("filterGrainSize", "3200")
        filterGrain = 60; save("filterGrain", 60); grainOn = true
        filterLeaks = 100; save("filterLeaks", 100); leaksOn = true
        filterSoft = 50; save("filterSoft", 50); softOn = true
        filterVignette = 80; save("filterVignette", 80); vignetteOn = true
    }
    function super8Stops() {
        if (!super8On) return
        grainOn = false; leaksOn = false; softOn = false; vignetteOn = false
    }
    function rolapoidStarts() { super8Stops(); super8On = false; rolapoidOn = true }
    // A tap on a square: the effect off, or on again at its level.
    function setEffectOn(key, on) {
        if (isAdjust(key)) adjustOn = adjustWith(adjustOn, key, on)
        else if (key === "bleach") bleachOn = on
        else if (key === "vignette") vignetteOn = on
        else if (key === "grain") grainOn = on
        else if (key === "soft") softOn = on
        else if (key === "super8") { if (on) super8Starts(); else super8Stops(); super8On = on }
        else if (key === "rolapoid") { if (on) rolapoidStarts(); else rolapoidOn = false }
        else if (key === "tone") toneOn = on
        else if (key === "split") splitOn = on
        else leaksOn = on
        viewLookUpdate()
        if (viewfinder.running) viewfinder.sendCommand(fxCommand())
    }
    // A level chosen on the slider: kept, and the effect on.
    function setEffectStrength(key, v) {
        if (isAdjust(key)) { adjustLevel = adjustWith(adjustLevel, key, v); save(adjustConfKey(key), v); adjustOn = adjustWith(adjustOn, key, true) }
        else if (key === "bleach") { filterBleach = v; save("filterBleach", v); bleachOn = true }
        else if (key === "vignette") { filterVignette = v; save("filterVignette", v); vignetteOn = true }
        else if (key === "grain") { filterGrain = v; save("filterGrain", v); grainOn = true }
        else if (key === "soft") { filterSoft = v; save("filterSoft", v); softOn = true }
        else if (key === "super8") { filterSuper8 = v; save("filterSuper8", v); super8Starts(); super8On = true }
        else if (key === "rolapoid") { filterRolapoid = v; save("filterRolapoid", v); rolapoidStarts() }
        else if (key === "tone") { filterToning = v; save("filterToning", v); toneOn = true }
        else if (key === "split") { filterSplitToning = v; save("filterSplitToning", v); splitOn = true }
        else { filterLeaks = v; save("filterLeaks", v); leaksOn = true }
        viewLookUpdate()
        if (viewfinder.running) viewfinder.sendCommand(fxCommand())
    }
    function previewEffectStrength(key, v) {
        var o = {}; o[key] = v; viewLookUpdate(o)
    }
    onRolapoidOnChanged: if (viewfinder && viewfinder.running) viewfinder.sendCommand(lensFixCommand())
    // This camera's choice, from the file (anything but 0 or 1: its default).
    function lensFixLoad() {
        var v = currentCamera !== "" ? String(viewfinder.setting(lensFixConfKey(currentCamera), "default")).trim() : "default"
        lensFixChoice = v === "0" || v === "1" ? v : ""
    }
    // The level's zero (ui 175): the roll and pitch the sensor reports when
    // the phone is truly upright, recorded by a long press on "level" with
    // the phone held straight; subtracted from every reading.
    property real levelRoll0: 0
    property real levelPitch0: 0
    readonly property bool levelZeroed: levelRoll0 !== 0 || levelPitch0 !== 0
    function setLevelZero(r, p) { levelRoll0 = r; levelPitch0 = p; save("levelRoll0", r.toFixed(2)); save("levelPitch0", p.toFixed(2)) }
    function clearLevelZero() { levelRoll0 = 0; levelPitch0 = 0; save("levelRoll0", ""); save("levelPitch0", "") }
    property bool focusCalibrationMenu: false      // the Settings page's switch
    signal captureSizeChosen(string wxh)     // "" = largest (engine picks)
    signal closeRequested()

    // --- values (persisted) ---
    property int timerSec: 0
    property string captureSize: ""                 // the size in force, for the camera running
    // ---- The size chosen, per camera (0.3.8) ----
    //
    // Until 0.3.8 there was ONE saved size for the whole app, and a camera
    // change cleared it: a 50 MP chosen on camera 0 was lost on a visit to
    // the selfie, and at the next start the app opened camera 0 with the
    // size last saved -- often another camera's (the selfie's 3264x2448) --
    // then restarted it at its own a second later (log of 14 Nov: 1.4 s).
    // Now each camera keeps the size last in force on it (captureSizeMap:
    // camera id -> "WxH", "" = its default), the app starts camera 0 with
    // camera 0's, and a camera change starts the new camera with its own.
    // A stored size is still checked against the camera's list by the settle
    // below: one not offered any more (another format chosen meanwhile)
    // falls back to the default with one restart, as before.
    property string captureSizeMap: "{}"
    function sizeMapParse() { try { var m = JSON.parse(captureSizeMap); return (m && typeof m === "object") ? m : {} } catch (e) { return {} } }
    // The size kept for camera id ("" if none).
    function sizeForCamera(id) { var m = sizeMapParse(), v = m[String(id)]; return (v !== undefined && /^[1-9][0-9]{2,4}x[1-9][0-9]{2,4}$/.test(String(v))) ? String(v) : "" }
    // Keeps sz ("" = the default) for the camera running now.
    function storeSizeHere(sz) {
        if (currentCamera === "") return
        var m = sizeMapParse()
        if (sz === "") delete m[currentCamera]; else m[currentCamera] = sz
        captureSizeMap = JSON.stringify(m); save("captureSizeMap", captureSizeMap)
    }
    property string settleTried: ""                // the size a settle last restarted the engine for
    property string settleReported: ""
    // "" (the default, nothing saved): the RAW's shape -- 4:3 on the JP2,
    // 16:9 on the XA2 -- so an untouched install takes all the sensor gives.
    property string formatSaved: ""
    readonly property string format: formatSaved !== "" ? formatSaved : sensorFormat
    property int jpegQuality: 95
    property int awbMode: 1
    // Photo processing (the Noise / Sharpen columns): sent with each JPEG.
    property int noiseIndex: 1
    property int edgeIndex: 1
    // halJpegNoiseReduction=auto (the default since 0.3.9-492): the camera's
    // high-quality noise reduction where the session cannot hold our YUV
    // stream (a device profile's "streams": "exclusive"), whose JPG is the
    // camera's JPEG (off, the 10 III's came out grainy at ISO 800, 23 Nov 2026); off
    // everywhere else, as before (our JPG does its own). exclusiveStreams
    // is set by the page.
    property bool halNoiseAuto: true
    property bool exclusiveStreams: false
    readonly property string halNoise: halNoiseAuto ? (exclusiveStreams ? "hq_noise" : "off_noise") : noiseModes[noiseIndex]
    // Preview processing, separate: for judging framing, focus and exposure.
    // Default (0.3.8): the camera's high-quality noise reduction and
    // sharpening. Until then fast noise reduction and no sharpening, chosen
    // when a sharpened noisy preview turned into a maze at high ISO.
    property int previewNoiseIndex: 3      /* hq_noise (rawfish-ir.conf viewfinderNoiseReduction) */
    property int previewEdgeIndex: 3       /* hq_edge (rawfish-ir.conf viewfinderSharpen) */
    // The mode at start (Settings page): "last" = as left, else "simple" or "advanced".
    property string startMode: "last"
    // Bracketing: "off", "0x3", "0x5", "0x7" (three, five or seven shots in a
    // row at the same exposure, for a short moment), or "1".."3" (three shots
    // at -N, 0, +N stops). "0x3" was "0" until 0.3.11-551: an old "0" in
    // rawfish-ir.conf is read as 0x3 (and written so at the next pick).
    property string bracket: "off"
    // A stacked shutter (Σ) is one long exposure made of many frames: no
    // bracket with it. While Σ is chosen the bracket in force is "off" and
    // its column greyed; the chosen value is kept (saved as it is) and comes
    // back when the shutter leaves Σ, as the type does (typeBeforeStack).
    // Everything that sends or decides by the bracket reads effBracket.
    property bool stackSelected: false
    // The flash makes the photo fully automatic (0.3.8): in automatic
    // exposure the camera meters with a pre-flash, then fires with the
    // photo; with a manual pair there is nothing to meter and "on" fires a
    // lone flash. So while the flash is "on" or "auto" (and this camera has
    // one) the interface puts the exposure and the focus in automatic and
    // greys their manual controls (rawfish-ir.qml, flashAuto). A bracket is
    // three photos at chosen exposures: with an automatic exposure they
    // would be three identical photos, so it shows "off" and is greyed too
    // (its chosen value is kept and comes back, as with the Σ).
    // The flash in force: none in HDR (its frames are manual exposures, a
    // flash on one of them would be a mess; the column is greyed there).
    readonly property bool flashAuto: (flash === "on" || flash === "auto") && !!(viewfinder && viewfinder.caps && viewfinder.caps.flash)
                                      && !hdrOn
    readonly property string effBracket: (stackSelected || flashAuto || hdrOn) ? "off" : bracket
    // RAW is a DNG of the sensor's size: the JPEG's format, size and
    // quality do not apply (greyed, a tap says why). An HDR photo has the
    // RAW's size too, but its JPG keeps the format and the quality.
    readonly property bool dngType: imageType === "raw" && !hdrOn
    readonly property bool rawSize: dngType || hdrOn
    // The same-exposure series: "0x3" 3 frames, "0x5" 5, "0x7" 7; the
    // bracket's fields for the shutter's "sh" line (sailfish/controller.c,
    // which still says bracket=0 for the series).
    function bracketFrames(v) { return v === "0x5" ? 5 : v === "0x7" ? 7 : 3 }
    function bracketFields() {
        var v = effBracket
        if (v.charAt(0) === "0") return " bracket=0 bracket_n=" + bracketFrames(v)
        return " bracket=" + v
    }
    property string flash: "off"                   // off | auto | on | torch (if the camera has a flash)
    // Opened once: their swipe handles (SwipeHandle.qml) are not shown any
    // more. Set by the camera page; rawfish-ir.conf 0 brings a handle back.
    property bool menuHintSeen: false            // the menu opened once
    property bool galleryHintSeen: false         // the gallery reached once
    property bool filtersHintSeen: false         // the filters' panel opened once
    // The HDR column (off / on / burst): beside our JPG, several RAW frames merged into one photo
    // (android/hdrmerge.h, hdrrender.h). rawfish-ir.conf's
    // hdrShowInMenu=0 hides it. Not kept between starts. hdrOn: in
    // force, i.e. this camera has RAW and no Σ speed is chosen (a stack is
    // one long exposure).
    property bool hdrShowInMenu: true
    property bool hdrChosen: false
    // Its six RAW frames asked of the camera at once, not one by one: the same photo.
    // A trial: some cameras may not follow, the engine then takes them one
    // by one after all. Not kept between starts either.
    property bool hdrBurst: false
    property bool rawHere: true                    // this camera gives RAW (from the page)
    readonly property bool hdrOn: hdrShowInMenu && hdrChosen && rawHere && !stackSelected
    // HDR with no ordinary JPG beside it: a phone that cannot give the YUV and the
    // RAW together (the XA2).
    property bool yuvHere: true                    // our own JPG can be made here (from the page)
    readonly property bool hdrAlone: hdrOn && !yuvHere
    onHdrOnChanged: {
        settleTimer.restart()                      // the size is the RAW's (settleSize)
        if (viewfinder) viewfinder.sendCommand("# hdr: " + (hdrOn ? hdrBurst ? "burst" : "on" : "off"))
    }
    // JPG: RAWfish-ir's own processing of the ISP's image (rawfish-ir.conf only).
    // A Rolapoid's photo also saved without it, to compare (rawfish-ir.conf only).
    property bool rolapoidKeepOriginal: false
    property string zebraJpegMode: "luma"          // JPEG zebra: luma (a pixel that comes out white) or channel (any one)
    // ---- RAWfish-ir's JPG processing, per camera (0.3.11, patch 0551) ----
    // Five settings, each kept for each camera in rawfish-ir.conf, in its
    // section [camera_<ID>] (camera_2/jpgSharpen=1): a value is the user's
    // choice on that camera (the menu writes it), "default" the camera's
    // default -- its device profile's (jpg_* keys), else the app's
    // (jpgBuiltin) -- which the engine gives in the caps line
    // (caps.jpgDefault). The menu's green ring marks the default; picking it
    // writes "default" again. A camera's keys are written the first time it
    // is seen (jpgEnsureKeys), so that the file shows every setting.
    readonly property var jpgSettings: [
        { name: "frames",     key: "jpgMergeFrames",       values: ["auto", "1", "2", "4", "8"] },
        { name: "colour",     key: "jpgNoiseColourFilter", values: ["0", "1", "2", "3", "4", "5"] },
        { name: "moire",      key: "jpgMoireFilter",       values: ["0", "1", "2", "3", "4"] },
        { name: "luma",       key: "jpgLumaNoiseFilter",   values: ["0", "1", "2", "3"] },
        { name: "sharpen",    key: "jpgSharpen",           values: ["0", "1", "2", "3", "4", "5"] }
    ]
    // The app's own defaults, in that order (the engine's JPG_DEFAULT_BUILTIN).
    readonly property var jpgBuiltin: ["auto", "2", "0", "0", "3"]
    // This camera's choices: name -> value; a setting absent is at its default.
    property var jpgChosen: ({})
    function jpgIndex(name) {
        for (var i = 0; i < jpgSettings.length; ++i) if (jpgSettings[i].name === name) return i
        return -1
    }
    // This camera's default for one setting, as written in the file (a string).
    function jpgDefault(name) {
        var i = jpgIndex(name)
        var d = viewfinder && viewfinder.caps.jpgDefault ? String(viewfinder.caps.jpgDefault).split(",") : []
        var v = d.length === jpgSettings.length ? d[i] : jpgBuiltin[i]
        return jpgSettings[i].values.indexOf(v) >= 0 ? v : jpgBuiltin[i]
    }
    // A setting's place in the file for camera `cam`: its [camera_N] section.
    function jpgConfKey(s, cam) { return "camera_" + cam + "/" + s.key }
    // What this camera uses: its choice, else its default.
    function jpgValue(name) { var c = jpgChosen[name]; return c !== undefined ? c : jpgDefault(name) }
    // A pick in the menu: this camera's choice, or "default" for its default.
    function jpgPick(name, value) {
        var v = String(value), d = jpgDefault(name), m = {}, k
        for (k in jpgChosen) m[k] = jpgChosen[k]
        if (v === d) delete m[name]; else m[name] = v
        jpgChosen = m
        if (currentCamera !== "") save(jpgConfKey(jpgSettings[jpgIndex(name)], currentCamera), v === d ? "default" : v)
    }
    // This camera's choices, from the file ("default", "auto" -- the luma's
    // word until 0.3.11-550 -- or anything not one of the values: none).
    function jpgLoad() {
        var m = {}, i
        if (currentCamera !== "")
            for (i = 0; i < jpgSettings.length; ++i) {
                var s = jpgSettings[i], v = String(viewfinder.setting(jpgConfKey(s, currentCamera), "default")).trim()
                if (s.values.indexOf(v) >= 0) m[s.name] = v
            }
        jpgChosen = m
    }
    // At each caps: every camera listed gets the keys it does not have yet, at
    // "default".
    function jpgEnsureKeys() {
        var ids = viewfinder && viewfinder.caps.cameras ? viewfinder.caps.cameras : []
        var all = [], i, j
        for (j = 0; j < ids.length; ++j) all.push(String(ids[j]))
        if (currentCamera !== "" && all.indexOf(currentCamera) < 0) all.push(currentCamera)
        for (i = 0; i < jpgSettings.length; ++i)
            for (j = 0; j < all.length; ++j) {
                var k = jpgConfKey(jpgSettings[i], all[j])
                if (String(viewfinder.setting(k, "")).trim() === "") save(k, "default")
            }
        // The lens fix's key too (patch 0563), at "default": the file shows
        // it for each camera. The one-for-all key of 0561 (menu/lensFix,
        // never released) is dropped by the file's rebuild at the next start.
        for (j = 0; j < all.length; ++j)
            if (String(viewfinder.setting(lensFixConfKey(all[j]), "")).trim() === "") save(lensFixConfKey(all[j]), "default")
        for (j = 0; j < all.length; ++j) whiteBaseEnsure(all[j])
        jpgLoad()
    }
    onCurrentCameraChanged: { jpgLoad(); lensFixLoad() }
    Connections { target: viewfinder; onCapsChanged: menu.jpgEnsureKeys() }
    // The settings in force on this camera (read by the page's shoot command).
    readonly property string yuvFrames: jpgValue("frames")              // frames merged: "auto" (by the ISO, ctl_auto_frames), 1 (no merge), 2, 4 or 8
    // The shoot command's merge field; a flash fires on one frame: one frame then.
    function yuvMergeFields(oneFrame) { return " frames=" + (oneFrame ? 1 : yuvFrames) }
    readonly property int yuvColour: Number(jpgValue("colour"))         // colour filter: 0 off, 1..5 (1, 2, 3, 5, 8 x the noise)
    readonly property int yuvMedian: Number(jpgValue("moire"))          // false colour: 0 off, 1..4 (a 3x3 .. 9x9 median)
    readonly property int yuvLuma: Number(jpgValue("luma"))             // luminance filter (after the merge): 0 off, 1..3 (1, 1.5, 2.2 x the noise)
    readonly property int yuvSharpen: Number(jpgValue("sharpen"))       // our sharpening: 0 off, 1..5 (0.5 .. 4 x the detail)
    // The shoot command's luminance field (always sent: this camera's value).
    function yuvLumaField() { return " luma=" + yuvLuma }
    property int frameLatencyMs: 200               // HAL time between a stack's sub-frames: 200, then as measured (until the app closes)
    property bool advanced: true                   // simple = jpg only, no wheels
    // The Σ preview's target frame rate (rawfish-ir.conf, hand-edited): the ISO is
    // raised so that one frame this short stands for the stack -- and, from
    // 1/4 s, for a manual speed below the sensor's ceiling (the controller's
    // pv_equivalent).
    property int stackViewfinderFps: 10
    property int wbWarmer: 0                        // % on the red/blue ratio from the AWB; 0 = AWB
    property int tint: 0                           // percent of green, - green .. + magenta
    // Simple mode layout, from ~/.config/com.rawfish/rawfish-ir/simple.json
    // (defaults below): what it hides, what it fixes, which menu columns stay.
    property var simple: ({ "hide": ["wheels", "histogram", "headers", "focus"],
                            "quality": 95, "noise": "minimal_noise", "edge": "hq_edge",
                            "menu": ["timer", "format", "wb"] })
    function simpleHides(what) { return !advanced && simple.hide && simple.hide.indexOf(what) >= 0 }
    function simpleMenuHas(col) { return advanced || (simple.menu && simple.menu.indexOf(col) >= 0) }
    property int sceneMode: 0                      // 0 = off (atomic controls)
    property bool showScenes: false                // the Settings page's switch (scenes in the menu)
    property bool processingColumns: false         // the Settings page's switch (JPG processing in the menu)
    // RAWfish-ir's own JPG processing applies to jpg alone, and not to a
    // bracket: its three photos are the camera's JPEG.
    readonly property bool yuvColumnsOff: imageType !== "jpg" || effBracket !== "off"
    readonly property string yuvColumnsHint: imageType !== "jpg" ? qsTr("JPG only: RAWfish-ir's processing")
                                                                  : qsTr("bracket: the camera's own JPEG, not RAWfish-ir's processing")
    property int peakingStrength: 100              // % of how readily it shows on the device's own threshold
    property int zebraStrength: 100
    property string imageType: "jpg"               // from the deck, for the size rules
    readonly property var sceneAvailable: viewfinder && viewfinder.caps.sceneModes ? viewfinder.caps.sceneModes : []
    readonly property var sceneNames: { 0: qsTr("Off"), 1: qsTr("Face priority"), 2: qsTr("Action"), 3: qsTr("Portrait"),
                                        4: qsTr("Landscape"), 5: qsTr("Night"), 6: qsTr("Night portrait"), 7: qsTr("Theatre"),
                                        8: qsTr("Beach"), 9: qsTr("Snow"), 10: qsTr("Sunset"), 11: qsTr("Steady photo"),
                                        12: qsTr("Fireworks"), 13: qsTr("Sports"), 14: qsTr("Party"), 15: qsTr("Candlelight"),
                                        16: qsTr("Barcode"), 18: qsTr("HDR") }
    // Short forms under the menu's round buttons (about six characters).
    readonly property var sceneShort: { 0: qsTr("off"), 1: qsTr("face"), 2: qsTr("action"), 3: qsTr("portr."),
                                        4: qsTr("landsc"), 5: qsTr("night"), 6: qsTr("n.port"), 7: qsTr("theatr"),
                                        8: qsTr("beach"), 9: qsTr("snow"), 10: qsTr("sunset"), 11: qsTr("steady"),
                                        12: qsTr("firew."), 13: qsTr("sports"), 14: qsTr("party"), 15: qsTr("candle"),
                                        16: qsTr("barcod"), 18: qsTr("HDR") }
    readonly property var sceneIcons: { 3: "icon-camera-mode-portrait", 5: "icon-camera-mode-night",
                                        13: "icon-camera-mode-sports", 18: "icon-camera-mode-hdr" }
    readonly property var sceneList: [0].concat(sceneAvailable.filter(function(m) { return m > 0 && m !== 17 }))
    function sceneChunk(i) { return sceneList.slice(i * 5, i * 5 + 5) }

    // The photo's noise reduction and sharpening as offered to the user. The
    // ZSL modes are left out (ui 179): they belong to a zero-shutter-lag
    // capture with reprocessing that indRAW does not do; alone they mean what
    // the HAL decides (fast or high quality). An old saved index past the end
    // is clamped (zsl_noise -> minimal, zsl_edge -> hq). docs/ROADMAP: ZSL.
    readonly property var noiseModes: ["default_noise","off_noise","fast_noise","hq_noise","minimal_noise"]
    readonly property var edgeModes:  ["default_edge","off_edge","fast_edge","hq_edge"]
    readonly property var awbNames: { 1: qsTr("Automatic"), 2: qsTr("Incandescent"), 3: qsTr("Fluorescent"),
                                      4: qsTr("Warm fluorescent"), 5: qsTr("Daylight"), 6: qsTr("Cloudy"),
                                      7: qsTr("Twilight"), 8: qsTr("Shade") }
    // Short forms under the buttons (about three characters).
    readonly property var awbShort: { 1: qsTr("A"), 2: qsTr("inc"), 3: qsTr("flu"), 4: qsTr("wfl"), 5: qsTr("sun"),
                                      6: qsTr("cld"), 7: qsTr("twi"), 8: qsTr("shd") }
    readonly property var awbIcons: { 1: "icon-camera-wb-automatic", 2: "icon-camera-wb-tungsten",
                                      3: "icon-camera-wb-fluorecent", 5: "icon-camera-wb-sunny", 6: "icon-camera-wb-cloudy",
                                      7: "icon-camera-wb-sunset", 8: "icon-camera-wb-shade" }
    readonly property var awbCommands: { 1: "auto", 2: "incandescent", 3: "fluorescent", 4: "warm_fluorescent",
                                         5: "daylight", 6: "cloudy", 7: "twilight", 8: "shade" }
    // The camera's AWB modes without OFF (0): a manual white is set by the
    // shift, the tint or the pick, never by switching the AWB off here.
    readonly property var awbAvailable: viewfinder && viewfinder.caps.awbModes
                                        ? viewfinder.caps.awbModes.filter(function(m) { return Number(m) !== 0 }) : [1]
    readonly property var jpegSizes: viewfinder && viewfinder.caps.jpegSizes ? viewfinder.caps.jpegSizes : []
    // The shape of the RAW stream the HAL gives: "4:3" (the JP2, the whole
    // sensor) or "16:9" (the Xperia XA2: a 16:9 readout of a 4:3 IMX300 --
    // indRAW never sees more than the HAL delivers). The format that matches
    // it is "as the RAW"; the other one crops (or, on the XA2, is another
    // readout: 4208x3120, taller than the 16:9 JPEG but narrower).
    readonly property string sensorFormat: viewfinder && viewfinder.caps.rawW > 0 && viewfinder.caps.rawH > 0
                                           && viewfinder.caps.rawW / viewfinder.caps.rawH > 1.6 ? "16:9" : "4:3"
    // The JPEG size the engine is running at, "WxH" ("" until known).
    readonly property string runningSize: viewfinder && viewfinder.caps.jpegW > 0 ? viewfinder.caps.jpegW + "x" + viewfinder.caps.jpegH : ""

    // Settings come back from an INI file as strings: every one is parsed
    // and clamped to what the menu offers, so a hand-edited or corrupt file
    // cannot send the engine a value it refuses (a bad size stopped it).
    function num(key, def, lo, hi) {
        var v = Number(viewfinder.setting(key, def))
        if (!isFinite(v)) v = def
        return Math.max(lo, Math.min(hi, Math.round(v)))
    }
    function pick(key, def, allowed) {
        var v = String(viewfinder.setting(key, def))
        return allowed.indexOf(v) >= 0 ? v : def
    }
    function load() {
        timerSec = pick("timerSec", "0", ["0", "3", "10"]) * 1
        captureSizeMap = String(viewfinder.setting("captureSizeMap", "") || "{}")
        // The camera the app starts on (camera 0, rawfish-ir.qml) takes its own
        // size. With no map yet (0.3.7 or earlier), the one saved size goes
        // to camera 0: usually its own; if it was another camera's, the
        // settle restarts once, as it always did.
        var start = currentCamera !== "" ? currentCamera : "0"
        var sz = sizeForCamera(start)
        if (sz === "" && String(viewfinder.setting("captureSizeMap", "")) === "") {
            var legacy = String(viewfinder.setting("captureSize", ""))
            if (/^[1-9][0-9]{2,4}x[1-9][0-9]{2,4}$/.test(legacy)) {
                sz = legacy
                var m0 = {}; m0[start] = legacy; captureSizeMap = JSON.stringify(m0); save("captureSizeMap", captureSizeMap)
            }
        }
        captureSize = sz
        formatSaved = pick("imageProportion", "", ["4:3", "16:9"])   /* "" = the RAW's shape (format) */
        jpegQuality = pick("jpegQuality", "95", ["20", "40", "60", "80", "90", "95", "100"]) * 1
        // The menu's White bal. column starts on auto at each start of the app
        // (the mode chosen there lasted across starts and could be forgotten
        // on "daylight" or "tungsten"). Only this column: measured whites,
        // the temperature and tint shifts keep their behaviour.
        awbMode = 1
        // Set in rawfish-ir.conf only (not in the menu): the processing.
        rolapoidKeepOriginal = pick("rolapoidKeepOriginal", "0", ["0", "1"]) === "1"
        zebraJpegMode = pick("zebraJpegMode", "luma", ["luma", "channel"])
        var hn = pick("halJpegNoiseReduction", "auto", ["auto", "default", "off", "fast", "hq", "minimal"])
        halNoiseAuto = hn === "auto"
        noiseIndex = halNoiseAuto ? 1 : Math.max(0, noiseModes.indexOf(hn + "_noise"))
        edgeIndex = Math.max(0, edgeModes.indexOf(pick("halJpegSharpen", "hq", ["default", "off", "fast", "hq"]) + "_edge"))
        previewNoiseIndex = Math.max(0, noiseModes.indexOf(pick("viewfinderNoiseReduction", "hq", ["default", "off", "fast", "hq", "minimal"]) + "_noise"))
        previewEdgeIndex = Math.max(0, edgeModes.indexOf(pick("viewfinderSharpen", "hq", ["default", "off", "fast", "hq"]) + "_edge"))
        bracket = pick("bracket", "off", ["off", "0x3", "0x5", "0x7", "1", "2", "3", "0"])
        if (bracket === "0") bracket = "0x3"           // its name until 0.3.11-551
        jpgLoad()                                  // our JPG's processing: this camera's (per camera)
        hdrShowInMenu = num("hdrShowInMenu", 1, 0, 1) === 1
        menuHintSeen = num("menuHintSeen", 0, 0, 1) === 1
        galleryHintSeen = num("galleryHintSeen", 0, 0, 1) === 1
        filtersHintSeen = num("filtersHintSeen", 0, 0, 1) === 1
        adjustLevel = { haze: num("filterHazeRemoval", 0, 0, 100), contrast: num("filterContrast", 0, -100, 100),
                        vibrance: num("filterVibrance", 0, -100, 100), saturation: num("filterSaturation", 0, -100, 100) }
        filterBleach = num("filterBleach", 0, 0, 100)
        filterVignette = num("filterVignette", 0, 0, 100)
        filterGrain = num("filterGrain", 0, 0, 100)
        filterSoft = num("filterSoft", 0, 0, 100)
        filterSuper8 = num("filterSuper8", 0, 0, 100)
        filterLeaks = num("filterLeaks", 0, 0, 100)
        filterRolapoid = num("filterRolapoid", 100, 0, 100)
        filterGrainSize = pick("filterGrainSize", "400", grainSizes)
        filtersShown = String(viewfinder.setting("filtersShown", allFilters.join(","))).split(",")
            .map(function (k) { return k.trim() }).filter(function (k) { return allFilters.indexOf(k) >= 0 })
        // a list that names every effect there was before the Rolapoid is the
        // default of before: nothing was hidden, it is not either
        if (filtersShown.length === allFilters.length - 1 && filtersShown.indexOf("rolapoid") < 0) filtersShown = allFilters
        filtersAnimated = pick("filtersAnimated", "default", ["default", "0", "1"])
        filterToning = num("filterToning", 0, 0, 100)
        filterToningColour = pick("filterToningColour", "sepia", toners)
        filterSplitToning = num("filterSplitToning", 0, 0, 100)
        filterSplitColours = pick("filterSplitColours", "teal-orange", pairs)
        viewLookUpdate()
        gridOn = num("gridOn", 0, 0, 1) === 1
        lensFixLoad()                              // the lens fix: this camera's (per camera)
        levelRoll0 = num("levelRoll0", 0, -45, 45)
        levelPitch0 = num("levelPitch0", 0, -45, 45)
        advanced = startMode === "simple" ? false : startMode === "advanced" ? true : num("lastModeAdvanced", 0, 0, 1) === 1   /* a new install opens in simple mode */
        sceneMode = num("sceneMode", 0, 0, 18)
        peakingStrength = num("peakingStrength", 100, 50, 150)
        zebraStrength = num("zebraStrength", 100, 50, 150)
        flash = pick("flash", "off", ["off", "auto", "on", "torch"])
        wbWarmer = num("wbWarmer", 0, -wbShiftMax, wbShiftMax)
        wbLoad()
        stackViewfinderFps = num("stackViewfinderFps", 10, 1, 30)
        shadingPivot = num("shadingPivot", 50, 0, 100)
        shadingStrength = num("shadingStrength", 100, 0, 100)
        shadingMaxGain = num("shadingMaxGain", 5, 1, 8)
        jpgColourFix = num("jpgColourFix", 1, 0, 1) === 1
        wbWarmthButtonStep = num("wbWarmthButtonStep", 2, 1, 10)
        wbTintButtonStep = num("wbTintButtonStep", 1, 1, 25)
        vibrateShutterMs = num("vibrateShutterMs", 50, 0, 200)
        focusWaitMaxMs = num("focusWaitMaxMs", 1000, 0, 3000)
        vibrateTypeChangeMs = num("vibrateTypeChangeMs", 25, 0, 100)
        tint = num("wbMoreMagenta", 0, -tintMax, tintMax)
        // simple.json: only an object of the expected shape is taken; any
        // other content keeps the defaults (a typo must not break the mode).
        var j = viewfinder.readJsonFile(viewfinder.configDir + "/simple.json")
        if (j && j.hide instanceof Array && j.menu instanceof Array) {
            simple = { "hide": j.hide.filter(function(x) { return typeof x === "string" }),
                       "quality": Math.max(1, Math.min(100, Number(j.quality) || 95)),
                       "noise": noiseModes.indexOf(j.noise) >= 0 ? j.noise : "minimal_noise",
                       "edge": edgeModes.indexOf(j.edge) >= 0 ? j.edge : "hq_edge",
                       "menu": j.menu.filter(function(x) { return typeof x === "string" }) }
        }
    }
    // Simple mode: fixed JPEG quality from the layout (its noise and edge are
    // in photoProcessing()).
    readonly property int effQuality: advanced ? jpegQuality : Number(simple.quality || 95)
    function save(key, value) { viewfinder.setSetting(key, value) }
    // Fine white balance from the deck (the small + / - around the shutter):
    // warmth by a step in % of the red/blue ratio, tint by a step in % of
    // green (2 % and 1 % by default; the warmth's was 5 % before patch 0645).
    // Step sizes, from the .conf (hand-edited there, not in the menu):
    // wbWarmthButtonStep and wbTintButtonStep, in %.
    // ---- The measured white (a long press on the kelvin or tint readout) ----
    //
    // A measured white is the gains R, Ge, Go, B that make the measured object
    // grey ON THE CAMERA THAT MEASURED IT: each camera's sensor sees colours
    // its own way, so those gains are not valid on another camera (the JP2's
    // camera 0 gains, sent to camera 1, gave a colour cast). Since 0.3.8:
    //  - each camera keeps its own measured white (wbFixedMap: camera id ->
    //    "R,Ge,Go,B"), applied exact on that camera;
    //  - the LAST white measured is also kept as an offset from its camera's
    //    automatic white at that moment (wbOffset: "red factor,blue factor",
    //    e.g. "1.18,0.91" = 18 % more red, 9 % less blue than automatic). A
    //    camera with no white of its own gets that offset on top of ITS
    //    automatic white ("wb offset"): a deliberate colour (a white measured
    //    on a coloured card) follows to every camera, approximately (each
    //    camera's automatic white leans its own way).
    // Kept across restarts (the app offers at start to delete them).
    // Before 0.3.8 one measured white ("wbFixed") was kept for all cameras;
    // it was measured on RAW, which only camera 0 had: it becomes camera
    // 0's (wbLoad).
    property string wbFixedMap: "{}"                  // JSON: { "0": "R,Ge,Go,B", ... }
    property string wbOffset: ""                       // "R,B" factors, "" when none
    readonly property string currentCamera: viewfinder ? String(viewfinder.cameraId || "") : ""
    // This camera's own measured white, "" when it has none.
    readonly property string wbFixed: {
        var m = wbParseMap(); return m[currentCamera] !== undefined ? String(m[currentCamera]) : ""
    }
    // The offset applies here: a white was measured elsewhere, none here.
    readonly property bool wbOffsetHere: wbFixed === "" && wbOffset !== ""
    function wbParseMap() { try { var m = JSON.parse(wbFixedMap); return (m && typeof m === "object") ? m : {} } catch (e) { return {} } }
    function wbLoad() {
        wbFixedMap = String(viewfinder.setting("wbFixedMap", "") || "")
        if (wbFixedMap === "") wbFixedMap = "{}"
        wbOffset = String(viewfinder.setting("wbOffset", "") || "")
        var legacy = String(viewfinder.setting("wbFixed", "") || "")
        if (legacy !== "") {                            // a white kept by 0.3.7 or earlier: camera 0's
            var m = wbParseMap()
            if (m["0"] === undefined) m["0"] = legacy
            wbFixedMap = JSON.stringify(m); save("wbFixedMap", wbFixedMap); save("wbFixed", "")
        }
    }
    // A white just measured on this camera: gains "R,Ge,Go,B", and awb the
    // camera's automatic white at that moment (from the engine's event).
    function setWbFixed(gains, awb) {
        var m = wbParseMap(), g = String(gains).split(","), a = String(awb || "").split(",")
        m[currentCamera] = String(gains)
        wbFixedMap = JSON.stringify(m); save("wbFixedMap", wbFixedMap)
        // The offset: the measured white's red and blue against the
        // automatic one, each relative to its green (green stays the
        // reference). Without the automatic white (an old engine), no offset.
        if (g.length === 4 && a.length === 4 && Number(a[0]) > 0 && Number(a[3]) > 0 && Number(g[1]) > 0 && Number(a[1]) > 0) {
            var fr = (Number(g[0]) / Number(g[1])) / (Number(a[0]) / Number(a[1]))
            var fb = (Number(g[3]) / Number(g[1])) / (Number(a[3]) / Number(a[1]))
            wbOffset = fr.toFixed(4) + "," + fb.toFixed(4)
        } else wbOffset = ""
        save("wbOffset", wbOffset)
        wbWarmer = 0; tint = 0; save("wbWarmer", 0); save("wbMoreMagenta", 0)
        applyLive()
    }
    // Not on the camera's automatic white: a measured white (here or carried),
    // a shift or tint, or a preset mode. The countdown at start offers to
    // drop it all.
    readonly property bool wbManualAny: wbFixed !== "" || wbOffsetHere || wbWarmer !== 0 || tint !== 0 || awbMode !== 1
    // Back to automatic drops EVERY camera's measured white and the offset:
    // one gesture, the automatic white everywhere.
    function wbDropMeasured() {
        wbFixedMap = "{}"; save("wbFixedMap", wbFixedMap)
        wbOffset = ""; save("wbOffset", "")
        if (viewfinder && viewfinder.running) { viewfinder.sendCommand("wb fixed off"); viewfinder.sendCommand("wb offset off") }
    }
    function resetWbAll() {
        wbDropMeasured()
        wbWarmer = 0; tint = 0; save("wbWarmer", 0); save("wbMoreMagenta", 0)
        awbMode = 1
        applyLive()                                    // the mode, then shift 0: the camera's AWB again
    }
    function clearWbFixed() {
        wbDropMeasured()
        wbWarmer = 0; tint = 0; save("wbWarmer", 0); save("wbMoreMagenta", 0)
        applyLive()
    }
    // The measured lens-shading map's dosing (rawfish-ir.conf, hand-edited; see
    // shading.h): pivot 0..100 (0 only brightens the edges, 100 only darkens
    // towards the darkest corner -- darktable clips what is pushed above
    // white), strength 0..100, maximum gain.
    property int shadingPivot: 50
    property int shadingStrength: 100
    property real shadingMaxGain: 5
    // The colour shading fix of our JPG (rawfish-ir.conf jpgColourFix; the
    // camera's device profile says what to correct, colourfix.h): on by default.
    property bool jpgColourFix: true
    property int wbWarmthButtonStep: 2
    property int wbTintButtonStep: 1
    // Vibrations (rawfish-ir.conf): their length in milliseconds, 0 = none.
    // At the release, and at a change of type (a very short tick).
    property int vibrateShutterMs: 50
    // How long a photo may wait for a continuous-AF search in progress at the
    // release (rawfish-ir.conf focusWaitMaxMs, ms; 0 = never): 1 s by default.
    property int focusWaitMaxMs: 1000
    property int vibrateTypeChangeMs: 25               // 8 ms did not move the JP2's motor
    // A shift or tint step sends only the shift: the rest of the live settings
    // did not change (six commands and their replies per step filled the log).
    function applyShift() { if (viewfinder && viewfinder.running && advanced) viewfinder.sendCommand("wb shift=" + wbWarmer + " tint=" + tint) }
    function resetWarmth() { wbWarmer = 0; save("wbWarmer", 0); applyShift() }
    function resetTint() { tint = 0; save("wbMoreMagenta", 0); applyShift() }
    // How far they go (patch 0683; 100 and 100 since patch 0645): red/blue
    // x 7 or / 7, the 20 steps of 5 % on each of before, and green x 4 or
    // / 4. The engine's limits too (wb_apply).
    readonly property int wbShiftMax: 600
    readonly property int tintMax: 300
    // One step, or several at once while a button is held: `held` leaves the
    // value unsaved (saveShift, at the release).
    function stepWarmth(d, held) {
        var v = Math.max(-wbShiftMax, Math.min(wbShiftMax, wbWarmer + d * wbWarmthButtonStep))
        if (v === wbWarmer) return false              // at the end
        wbWarmer = v; if (!held) save("wbWarmer", v)
        applyShift(); return true
    }
    function stepTint(d, held) {
        var v = Math.max(-tintMax, Math.min(tintMax, tint + d * wbTintButtonStep))
        if (v === tint) return false
        tint = v; if (!held) save("wbMoreMagenta", v)
        applyShift(); return true
    }
    function saveShift() { save("wbWarmer", wbWarmer); save("wbMoreMagenta", tint) }
    // The noise and edge options a HAL JPEG / burst command carries.
    function photoProcessing() {
        return " " + halNoise + " " + edgeModes[edgeIndex]
    }
    // The same two modes as "noise=... edge=..." fields (the controller's "sh").
    // The HAL JPEG's processing, from rawfish-ir.conf (halJpegNoiseReduction,
    // halJpegSharpen); stacks, brackets and bursts use it too.
    function photoProcessingFields() {
        return " noise=" + halNoise + " edge=" + edgeModes[edgeIndex]
    }
    function applyLive() {
        if (!viewfinder || !viewfinder.running) return
        viewfinder.sendCommand("focuswait " + focusWaitMaxMs)
        // The preview's own processing (the photos' goes with each shot:
        // photoProcessing()).
        viewfinder.sendCommand("preview " + noiseModes[previewNoiseIndex] + " " + edgeModes[previewEdgeIndex])
        viewfinder.sendCommand("shading balance=" + shadingPivot + " strength=" + shadingStrength + " maxgain=" + shadingMaxGain)
        viewfinder.sendCommand(lensFixCommand())
        viewfinder.sendCommand("colourfix " + (jpgColourFix ? "on" : "off"))
        viewfinder.sendCommand(fxCommand())
        // A measured white first: it is the base the mode and the shifts keep.
        // This camera's own if it has one, else the offset of a white measured
        // on another camera (see wbFixedMap). A new session starts with
        // neither in the engine, so nothing needs clearing here.
        if (advanced && wbFixed !== "") viewfinder.sendCommand("wb fixed " + wbFixed)
        else if (advanced && wbOffset !== "") viewfinder.sendCommand("wb offset " + wbOffset)
        viewfinder.sendCommand("wb " + (awbCommands[awbMode] || "auto"))
        if (advanced) viewfinder.sendCommand("wb shift=" + wbWarmer + " tint=" + tint)
        // A scene the camera does not list (another device's setting, a hand
        // edit) is sent as off, never as a wrong number.
        var sc = showScenes && sceneMode > 0 && sceneAvailable.indexOf(sceneMode) >= 0 ? sceneMode : 0
        viewfinder.sendCommand("scene " + (sc > 0 ? sc : "off"))
        // The flash only where the camera has one (a front camera usually not).
        if (viewfinder.caps.flash) viewfinder.sendCommand("flash " + flash)
    }
    onAdvancedChanged: applyLive()
    Connections { target: viewfinder; onRunningChanged: if (viewfinder.running) menu.applyLive() }
    Connections { target: viewfinder; onFilterDefaults: menu.super8Animate = super8Animate }
    Connections { target: viewfinder; onLensFixState: { menu.lensFixState = state; menu.lensFixAny = anyProfile; menu.lensFixDefault = defaultOn } }

    function mp(sz) { if (sz === "") return qsTr("max"); var p = sz.split("x"); return qsTr("%1 MP").arg(Math.round(p[0] * p[1] / 1e5) / 10) }
    // Listed JPEG sizes of a ratio, largest first.
    // Listed JPEG sizes of a ratio that are clean binnings (1/1, 1/2, 1/4)
    // of the LARGEST SIZE OF THAT RATIO: the odd in-between sizes the HAL
    // lists (a 12.2 MP one froze the viewfinder) are left out. Judging them
    // against the largest size of all was wrong on a 16:9 RAW: the 4:3
    // sizes are smaller than the 16:9 maximum in every dimension (the XA2's
    // 4208x3120 under 5984x3392), so the 4:3 list came out empty and the
    // menu could not leave 16:9 (ui 158). In raw and HDR the size cannot be
    // wider than the RAW16 stream (the 50 MP mode goes; the size chosen for
    // jpg is kept for it, see settleSize).
    function sizesFor(fmt) {
        var want = fmt === "16:9" ? 16 / 9 : 4 / 3, same = [], list = [], refW = 0
        for (var i = 0; i < jpegSizes.length; ++i) {
            var q = jpegSizes[i].split("x"), qw = Number(q[0]), qh = Number(q[1])
            if (Math.abs(qw / qh - want) > 0.02) continue
            same.push(jpegSizes[i]); refW = Math.max(refW, qw)
        }
        var rawW = viewfinder && viewfinder.caps.rawW > 0 ? viewfinder.caps.rawW : refW
        for (var j = 0; j < same.length; ++j) {
            var p = same[j].split("x"), w = Number(p[0])
            var ratio = refW / w
            if (Math.abs(ratio - Math.round(ratio)) > 0.02 || [1, 2, 4].indexOf(Math.round(ratio)) < 0) continue
            if (rawSize && w > rawW) continue
            list.push(same[j])
        }
        list.sort(function(a, b) { var pa = a.split("x"), pb = b.split("x"); return pb[0]*pb[1] - pa[0]*pa[1] })
        return list
    }
    // The size in force: the chosen one if still allowed, else the largest allowed.
    // The size in force: the one chosen if this camera and format list it,
    // else the default: the largest size of at most 13 megapixels (12.5 on
    // the JP2: its 50 MP binned by four, the size its lens resolves and the
    // one that keeps the viewfinder and the files light), or the smallest
    // listed if every size is larger. Until 0.3.0 the default was the largest.
    function defaultSize(l) {
        for (var i = 0; i < l.length; ++i) {           // largest first
            var p = String(l[i]).split("x")
            if (p[0] * p[1] <= 13000000) return l[i]
        }
        return l.length > 0 ? l[l.length - 1] : ""
    }
    function effectiveSize() {
        var l = sizesFor(format)
        return l.indexOf(captureSize) >= 0 ? captureSize : defaultSize(l)
    }
    // A type change can narrow the sizes (in raw the JPEG is no wider than the
    // RAW16 stream): settle like a camera change -- restart only if the engine
    // is not already running at the size that results. Until ui 184 it always
    // set the size, and on a fresh install (the size still "", the engine on
    // "max") the first switch to RAW restarted the engine for nothing (XA2,
    // 29 Oct 2026: "Starting camera..." at the first RAW).
    // Deferred, like onJpegSizesChanged: a camera without RAW sets the type
    // aside to jpg while its caps are being taken in, and settling inside that
    // change used the PREVIOUS camera's sizes: the JP2's front camera was asked
    // for 8192x6144 (the main camera's 50 MP), which it does not list, and the
    // engine stopped ('# settle: format 4:3 wants 8192x6144', ui 185).
    onImageTypeChanged: settleTimer.restart()
    // Where the size last chosen in a format is kept (rawfish-ir.conf).
    function formatSizeKey(fmt) { return fmt === "16:9" ? "captureSize16_9" : "captureSize4_3" }
    function setSize(sz) {
        captureSize = sz; save("captureSize", sz)
        storeSizeHere(sz)                                /* this camera's own from now on */
        if (sz !== "") save(formatSizeKey(format), sz)   /* the format's own */
        captureSizeChosen(sz)
    }
    // The size the format implies for THIS camera, once its sizes are known:
    // restart only if the engine is not already running at it (it resolves
    // "max" itself; a new camera's largest size of the format usually is).
    function settleSize() {
        if (jpegSizes.length === 0) return
        var e = effectiveSize()
        // RAW and HDR (patch 0665): the engine runs at most at the RAW16
        // stream's size, but a larger size chosen for jpg (the JP2's 50 MP)
        // is not replaced by it: the engine restarts at e without saving it,
        // and jpg brings the choice back. Until 0.3.13 a visit to RAW saved
        // 12.5 MP over the 50 MP chosen.
        if (rawSize && captureSize !== "" && sizesFor(format).indexOf(captureSize) < 0) {
            if (e === runningSize || e === "") return
            if (e === settleTried) return                 /* asked once already: see below */
            settleTried = e
            viewfinder.sendCommand("# settle: " + (hdrOn ? "hdr" : imageType) + " runs " + e + ", the jpg size " + captureSize + " kept (restart)")
            captureSizeChosen(e)                          /* the engine at e; the choice not saved */
            return
        }
        // The engine must run at the size in force. captureSize "" (nothing
        // chosen, or forgotten on a camera change) starts it on "max": the
        // default (12.5 MP) then differs from what runs, and a restart follows.
        // (0.3.4 returned when e equalled captureSize, and with captureSize ""
        // the menu showed 12.5 MP while the engine stayed at 50.)
        if (e === captureSize && e === runningSize) return
        // One restart per size: if the engine comes back at another size
        // anyway (it fell back to "max" after a failure), say so and stop,
        // rather than restart at every caps.
        if (e === settleTried && e !== runningSize) {
            if (settleTried !== settleReported) { settleReported = settleTried; viewfinder.sendCommand("# settle: " + e + " asked, the engine runs " + runningSize + " (left so)") }
            return
        }
        if (e !== runningSize) settleTried = e
        viewfinder.sendCommand("# settle: format " + format + " wants " + e + ", engine runs " + runningSize
                               + (e === runningSize ? " (kept)" : " (restart)"))
        if (e === runningSize) { captureSize = e; save("captureSize", e); storeSizeHere(e) }   /* already so: no restart */
        else setSize(e)
    }
    // Deferred: inside onJpegSizesChanged the other bindings on the new caps
    // (runningSize, sensorFormat) are not re-evaluated yet -- the JP2 log
    // showed 'engine runs 4096x3072' (the previous camera's size) for a
    // camera just opened at 6560x4928, hence a second engine start on every
    // switch (ui 170). It runs once the bindings have settled: a zero-delay
    // timer (Qt.callLater is Qt 5.8; this works on any Sailfish OS), restarted
    // by each trigger, so several triggers in a row make one settle.
    Timer { id: settleTimer; interval: 0; repeat: false; onTriggered: menu.settleSize() }
    onJpegSizesChanged: settleTimer.restart()
    // And at every caps (each engine start): a start on the same camera brings
    // the same list, and a list that does not change sends no signal.
    Connections { target: viewfinder; onCapsChanged: settleTimer.restart() }

    // The band reopens where it was left, for as long as the app runs
    // (patch 0575; until then it always opened on its left end, Mode first).
    // Its columns may have changed meanwhile (another camera, the simple
    // mode): the place is kept within the band's ends.
    onVisibleChanged: if (visible) {
        band.cancelFlick()
        band.contentX = Math.max(0, Math.min(band.contentX, band.contentWidth - band.width))
    }

    // --- the overlay ---
    Rectangle { anchors.fill: parent; color: "black"; opacity: 0.6 }
    // Outside the columns: a tap closes the menu, and so does an upward swipe
    // (the mirror of the opening swipe). One MouseArea that keeps the press:
    // the earlier version gave the press away and never saw the swipe.
    MouseArea {
        anchors.fill: parent
        property real startY: 0
        property bool swiped: false
        onPressed: { startY = mouse.y; swiped = false }
        onPositionChanged: if (!swiped && startY - mouse.y > Theme.itemSizeSmall / 3) { swiped = true; menu.closeRequested() }
        onClicked: if (!swiped) menu.closeRequested()
    }

    // An upward swipe on a value of the band (MenuColumn) closes the menu,
    // as one outside the columns does: the columns say so through the header
    // they all share (swipeUp), and the menu closes.
    MenuHeader { id: header; anchors { top: parent.top; topMargin: Theme.paddingMedium; left: parent.left; right: parent.right }
                 onSwipedUp: menu.closeRequested() }

    // The settings band, wider than the screen (RAWfish): drag it left/right;
    // the bar below shows where you are, like a scroll indicator.
    Flickable {
        id: band
        anchors { top: header.bottom; left: parent.left; right: parent.right; bottom: bar.top; bottomMargin: Theme.paddingMedium }
        clip: true
        // Horizontal scrolling only, stopped at its two ends (patch 0569).
        // Until then the band could be dragged every way and past its ends,
        // springing back: it floated under the finger. It was made one pixel
        // taller than its view so that an upward drag on it closed the menu;
        // now the upward swipe is seen by the values themselves (MenuColumn)
        // and, between them, by the area below.
        flickableDirection: Flickable.HorizontalFlick
        boundsBehavior: Flickable.StopAtBounds
        contentWidth: row.width + 2 * Theme.horizontalPageMargin
        contentHeight: height
        // Between and under the columns: an upward swipe closes the menu (a
        // sideways one is the band's: the Flickable takes it from here). A
        // tap there does nothing, as before.
        MouseArea {
            width: band.contentWidth; height: band.height
            property real startY: 0
            property bool swiped: false
            onPressed: { startY = mouse.y; swiped = false }
            onPositionChanged: if (!swiped && startY - mouse.y > Theme.itemSizeSmall / 3) { swiped = true; menu.closeRequested() }
        }
        readonly property real colW: Theme.iconSizeMedium + 2 * Theme.paddingMedium
        // The values one column can stack in the band's height: below it (a
        // landscape screen), a column spreads over two or more (MenuColumn).
        // The room left for the caption, and the JPG group's name below it.
        readonly property int maxRows: Math.max(3, Math.floor((height - 2 * (Theme.fontSizeTiny + Theme.paddingSmall) - Theme.paddingSmall)
                                                              / (Theme.iconSizeMedium + Theme.paddingMedium)))
        Row {
            id: row
            x: Theme.horizontalPageMargin
            spacing: Theme.paddingMedium
            MenuColumn { colW: band.colW; maxRows: band.maxRows; header: header
                caption: qsTr("Mode"); values: [false, true]; current: menu.advanced
                labelFor: function(v) { return v ? qsTr("Advanced: wheels, raw, every control") : qsTr("Simple: JPEG, automatic") }
                shortFor: function(v) { return v ? qsTr("adv") : qsTr("simp") }
                onPicked: { menu.advanced = value; menu.save("lastModeAdvanced", value ? 1 : 0) } }
            // HDR (hdrShowInMenu above), in simple mode too.
            MenuColumn { visible: menu.hdrShowInMenu; colW: band.colW; maxRows: band.maxRows; header: header
                dimmed: !menu.rawHere || menu.stackSelected
                dimmedHint: !menu.rawHere ? qsTr("This camera can't make DNGs: no HDR") : qsTr("Σ: one long exposure, no HDR")
                caption: qsTr("HDR"); values: ["off", "on", "burst"]; current: !menu.hdrOn ? "off" : menu.hdrBurst ? "burst" : "on"
                labelFor: function(v) { return v === "burst" ? qsTr("HDR in one burst: six RAW frames taken at once, merged into one photo")
                                             : v === "on" ? qsTr("HDR on: six RAW frames merged into one photo") : qsTr("HDR off") }
                shortFor: function(v) { return v === "burst" ? qsTr("burst") : v === "on" ? qsTr("on") : qsTr("off") }
                onPicked: { menu.hdrBurst = value === "burst"; menu.hdrChosen = value !== "off" } }
            // Flash: off / auto / on (fires with the photo; automatic exposure
            // meters with a pre-flash first, ~0.5-1 s more) / torch (continuous).
            // Right after Mode, in simple mode too.
            MenuColumn { visible: !!(menu.viewfinder && menu.viewfinder.caps.flash)
                colW: band.colW; maxRows: band.maxRows; header: header
                dimmed: menu.hdrOn; dimmedHint: qsTr("HDR: no flash")
                caption: qsTr("Flash"); values: ["off", "auto", "on", "torch"]; current: menu.flash
                labelFor: function(v) { return v === "off" ? qsTr("Flash off") : v === "auto" ? qsTr("Flash when dark")
                                              : v === "on" ? qsTr("Flash always") : qsTr("Torch (continuous light)") }
                shortFor: function(v) { return v === "torch" ? qsTr("torch") : v }
                iconFor: function(v) { return v === "off" ? "icon-camera-flash-off" : v === "auto" ? "icon-camera-flash-automatic"
                                              : v === "on" ? "icon-camera-flash-on" : "" }
                onPicked: { menu.flash = value; menu.save("flash", value); if (viewfinder.running && viewfinder.caps.flash) viewfinder.sendCommand("flash " + value) } }
            MenuColumn { visible: menu.simpleMenuHas("timer"); colW: band.colW; maxRows: band.maxRows; header: header
                caption: qsTr("Timer"); values: [0, 3, 10]; current: menu.timerSec
                labelFor: function(v) { return v === 0 ? qsTr("No timer") : qsTr("%1 second timer").arg(v) }
                shortFor: function(v) { return v === 0 ? qsTr("off") : v + "s" }
                iconFor: function(v) { return v === 0 ? "icon-camera-timer" : "icon-camera-timer-" + v + "s" }
                onPicked: { menu.timerSec = value; menu.save("timerSec", value) } }
            // Rule-of-thirds grid (its notch button became the level).
            MenuColumn { colW: band.colW; maxRows: band.maxRows; header: header
                caption: qsTr("Grid"); values: [false, true]; current: menu.gridOn
                labelFor: function(v) { return v ? qsTr("Grid on") : qsTr("Grid off") }
                shortFor: function(v) { return v ? qsTr("on") : qsTr("off") }
                iconFor: function(v) { return v ? "icon-camera-grid-thirds" : "icon-camera-grid-none" }
                // The menu holds the state (the page reads it): loading it from the
                // settings file used to break a binding, so a second tap on "off"
                // was taken for no change and the grid stayed on.
                onPicked: { menu.gridOn = value; menu.save("gridOn", value ? 1 : 0) } }
            // Lens distortion fix: straight lines stay straight (the wide
            // camera above all), in the viewfinder and the JPEGs; DNGs are
            // never touched. A camera without a lens profile is not corrected
            // (the header says so); a phone with none for any camera does not
            // show the column. Kept per camera; the green ring is the
            // camera's default (picking it writes "default" again).
            MenuColumn { visible: menu.lensFixAny; colW: band.colW; maxRows: band.maxRows; header: header
                caption: qsTr("Lens fix"); values: [false, true]; current: menu.lensFix && !menu.rolapoidOn; defaultValue: menu.lensFixDefault
                dimmed: menu.rolapoidOn; dimmedHint: qsTr("Rolapoid: without the lens distortion fix")
                labelFor: function(v) { return !v ? qsTr("Lens distortion fix off")
                                              : menu.lensFixState === "unavailable" ? qsTr("Lens distortion fix on (no lens profile for this camera)")
                                              : qsTr("Lens distortion fix on: viewfinder and JPEG") }
                shortFor: function(v) { return v ? qsTr("on") : qsTr("off") }
                iconComponent: Component { LensFixIcon {} }   // a checkerboard: barrel-bent off, straight on
                onPicked: {
                    menu.lensFixChoice = value === menu.lensFixDefault ? "" : (value ? "1" : "0")
                    if (menu.currentCamera !== "") menu.save(menu.lensFixConfKey(menu.currentCamera), menu.lensFixChoice === "" ? "default" : menu.lensFixChoice)
                    if (viewfinder.running) viewfinder.sendCommand(menu.lensFixCommand())
                } }
            // Format, resolution and quality belong to the JPEG: in RAW the DNG
            // is the sensor's, so the three are greyed out (a tap says so).
            MenuColumn { visible: menu.simpleMenuHas("format"); colW: band.colW; maxRows: band.maxRows; header: header
                dimmed: menu.dngType; dimmedHint: qsTr("RAW has one size and one format: the sensor's")
                caption: qsTr("Format"); values: ["4:3", "16:9"]; current: menu.format
                // "as the RAW" is whichever format has the RAW stream's shape
                // (4:3 on the JP2, 16:9 on the XA2); the other one crops. Up to
                // ui 156 "4:3" asked for the largest size of all, which on a
                // 16:9 RAW is 16:9: the format did nothing on the XA2.
                labelFor: function(v) { return v === menu.sensorFormat ? qsTr("%1, as the RAW").arg(v) : qsTr("%1 (crop)").arg(v) }
                onPicked: {
                    // The size last chosen in that format, if still listed; else
                    // its largest (ui 170: coming back to 4:3 used to land on the
                    // largest, 50 MP, whatever the user had picked there).
                    var list = menu.sizesFor(value), sz = list[0] || ""
                    var remembered = String(viewfinder.setting(menu.formatSizeKey(value), ""))
                    if (list.indexOf(remembered) >= 0) sz = remembered
                    if (sz === "") { header.show(qsTr("No %1 size listed").arg(value)); return }
                    menu.formatSaved = value; menu.save("imageProportion", value); menu.setSize(sz) } }
            MenuColumn { visible: menu.advanced; colW: band.colW; maxRows: band.maxRows; header: header
                dimmed: menu.rawSize; dimmedHint: menu.dngType ? qsTr("RAW has one size and one format: the sensor's") : qsTr("HDR has one size: the RAW's")
                caption: qsTr("Resolution")
                values: menu.sizesFor(menu.format)
                current: menu.effectiveSize()
                labelFor: function(v) { return v }
                shortFor: function(v) { return menu.mp(v) }
                onPicked: menu.setSize(value) }
            MenuColumn { visible: menu.advanced; colW: band.colW; maxRows: band.maxRows; header: header
                dimmed: menu.dngType; dimmedHint: qsTr("RAW: no JPEG quality")
                caption: qsTr("Quality"); values: [20, 40, 60, 80, 90, 95, 100]; current: menu.jpegQuality
                labelFor: function(v) { return qsTr("JPEG quality %1").arg(v) }
                onPicked: { menu.jpegQuality = value; menu.save("jpegQuality", value) } }
            MenuColumn { visible: menu.simpleMenuHas("wb"); colW: band.colW; maxRows: band.maxRows; header: header
                caption: qsTr("White bal."); values: menu.awbAvailable.slice(0, 8); current: menu.awbMode
                labelFor: function(v) { return menu.awbNames[v] || String(v) }
                shortFor: function(v) { return menu.awbShort[v] || String(v) }
                iconFor: function(v) { return menu.awbIcons[v] || "" }
                // A preset also clears the manual shift and tint.
                onPicked: { menu.awbMode = value; menu.wbWarmer = 0; menu.tint = 0
                            menu.save("wbWarmer", 0); menu.save("wbMoreMagenta", 0); menu.applyLive() } }
            MenuColumn { visible: menu.advanced; colW: band.colW; maxRows: band.maxRows; header: header
                dimmed: menu.stackSelected || menu.flashAuto || menu.hdrOn
                dimmedHint: menu.stackSelected ? qsTr("Σ: one long exposure, no bracketing")
                          : menu.hdrOn ? qsTr("HDR: one photo from its own frames, no bracketing")
                          : qsTr("Flash: no bracketing")
                // "0x3", "0x5", "0x7": 3, 5 or 7 frames the same (bracketFields)
                caption: qsTr("Bracket"); values: ["off", "0x3", "0x5", "0x7", "1", "2", "3"]; current: menu.effBracket
                labelFor: function(v) { return v === "off" ? qsTr("No bracketing")
                                              : v.charAt(0) === "0" ? qsTr("%1 frames in a row, same exposure").arg(menu.bracketFrames(v))
                                              : qsTr("3 frames, ±%1 EV").arg(v) }
                shortFor: function(v) { return v === "off" ? qsTr("off") : v.charAt(0) === "0" ? "x" + menu.bracketFrames(v) : "±" + v }
                onPicked: { menu.bracket = value; menu.save("bracket", value) } }
            // RAWfish-ir's JPG processing, when Settings > Camera menu asks for
            // it (otherwise in rawfish-ir.conf only). Saved to the same keys.
            // The columns are one group, set off by a faint frame with its
            // name under them, and greyed together (yuvColumnsOff): they act on
            // our JPG only, not on RAW, Σ or the camera's own JPEG.
            Item {
                id: jpgGroup
                visible: menu.advanced && menu.processingColumns
                width: jpgRow.width; height: jpgRow.height + jpgGroupName.height + Theme.paddingSmall
                Rectangle {                                  // the frame, a little wider than the columns
                    anchors { fill: parent; leftMargin: -Theme.paddingSmall; rightMargin: -Theme.paddingSmall }   // (not above: the band clips there)
                    radius: Theme.paddingMedium
                    color: Theme.highlightBackgroundColor; opacity: menu.yuvColumnsOff ? 0.06 : 0.15
                    border { width: 1; color: Theme.highlightColor }
                }
                Row {
                    id: jpgRow
                    spacing: Theme.paddingMedium
                MenuColumn { colW: band.colW; maxRows: band.maxRows; header: header
                    defaultValue: menu.jpgDefault("frames")
                    // HDR alone (hdrAlone): greyed too, the engine takes and merges its own six
                    // RAW frames (hdrmerge.h). The noise columns do apply to it.
                    dimmed: menu.yuvColumnsOff || menu.hdrAlone
                    dimmedHint: menu.hdrAlone ? qsTr("HDR: always its own six frames") : menu.yuvColumnsHint
                    caption: qsTr("Frames"); values: ["auto", "1", "2", "4", "8"]; current: menu.yuvFrames
                    labelFor: function(v) { return v === "auto" ? qsTr("Frames merged: 1 to 8, more as the ISO rises") : v === "1" ? qsTr("One frame") : qsTr("%1 frames merged (less grain)").arg(v) }
                    shortFor: function(v) { return v === "auto" ? qsTr("auto") : v }
                    onPicked: menu.jpgPick("frames", value) }
                MenuColumn { colW: band.colW; maxRows: band.maxRows; header: header
                    defaultValue: Number(menu.jpgDefault("colour"))
                    dimmed: menu.yuvColumnsOff; dimmedHint: menu.yuvColumnsHint
                    caption: qsTr("Colour NR"); values: [0, 1, 2, 3, 4, 5]; current: menu.yuvColour
                    labelFor: function(v) { return v === 0 ? qsTr("Colour noise filter off") : qsTr("Colour noise filter: %1 x the noise").arg([0, 1, 2, 3, 5, 8][v]) }
                    shortFor: function(v) { return v === 0 ? qsTr("off") : String(v) }
                    onPicked: menu.jpgPick("colour", value) }
                MenuColumn { colW: band.colW; maxRows: band.maxRows; header: header
                    defaultValue: Number(menu.jpgDefault("moire"))
                    dimmed: menu.yuvColumnsOff; dimmedHint: menu.yuvColumnsHint
                    caption: qsTr("Moiré"); values: [0, 1, 2, 3, 4]; current: menu.yuvMedian
                    labelFor: function(v) { return v === 0 ? qsTr("False colour: nothing removed") : qsTr("False colour: a %1 median on the colour").arg(["", "3×3", "5×5", "7×7", "9×9"][v]) }
                    shortFor: function(v) { return v === 0 ? qsTr("off") : ["", "3×3", "5×5", "7×7", "9×9"][v] }
                    onPicked: menu.jpgPick("moire", value) }
                // Our luminance filter (as the other columns: the green ring
                // marks this camera's default, picking it writes "default").
                MenuColumn { colW: band.colW; maxRows: band.maxRows; header: header
                    defaultValue: Number(menu.jpgDefault("luma"))
                    dimmed: menu.yuvColumnsOff; dimmedHint: menu.yuvColumnsHint
                    caption: qsTr("Luma NR"); values: [0, 1, 2, 3]; current: menu.yuvLuma
                    labelFor: function(v) { return v === 0 ? qsTr("Luminance noise filter off") : qsTr("Luminance noise filter: %1 x the noise").arg([0, 1, 1.5, 2.2][v]) }
                    shortFor: function(v) { return v === 0 ? qsTr("off") : String(v) }
                    onPicked: menu.jpgPick("luma", value) }
                MenuColumn { colW: band.colW; maxRows: band.maxRows; header: header
                    defaultValue: Number(menu.jpgDefault("sharpen"))
                    // HDR alone: its look has a sharpness of its own (Develop's), not both
                    dimmed: menu.yuvColumnsOff || menu.hdrAlone
                    dimmedHint: menu.hdrAlone ? qsTr("HDR: sharpened as in Develop") : menu.yuvColumnsHint
                    caption: qsTr("Sharpen"); values: [0, 1, 2, 3, 4, 5]; current: menu.yuvSharpen
                    labelFor: function(v) { return v === 0 ? qsTr("RAWfish sharpening off") : qsTr("RAWfish sharpening: %1 x the fine detail").arg([0, 0.5, 1, 1.5, 2.5, 4][v]) }
                    shortFor: function(v) { return v === 0 ? qsTr("off") : String(v) }
                    onPicked: menu.jpgPick("sharpen", value) }
                }
                Label {                                      // the group's name, under its columns
                    id: jpgGroupName
                    anchors { top: jpgRow.bottom; horizontalCenter: parent.horizontalCenter }
                    text: qsTr("JPG processing")
                    font.pixelSize: Theme.fontSizeTiny
                    color: Theme.highlightColor; opacity: menu.yuvColumnsOff ? Theme.opacityLow : 1.0
                }
            }
            // The level's zero: "zeroed" once recorded (a long press on "level"
            // with the phone upright), "factory" clears it.
            MenuColumn { colW: band.colW; maxRows: band.maxRows; header: header
                caption: qsTr("Level"); values: ["factory", "zeroed"]; current: menu.levelZeroed ? "zeroed" : "factory"
                labelFor: function(v) { return v === "zeroed" ? qsTr("Level zero: as recorded (hold \"level\" with the phone upright)") : qsTr("Level zero: the sensor's own") }
                shortFor: function(v) { return v === "zeroed" ? qsTr("zeroed") : qsTr("factory") }
                onPicked: { if (value === "factory") menu.clearLevelZero(); else if (!menu.levelZeroed) header.show(qsTr("Hold \"level\" with the phone upright to record the zero")) } }
            // Focus calibration assistant. Focus (circle) on a target at one of
            // these distances, wait for the solid circle, then tap the distance:
            // the engine records "this distance = the lens value it has now" in
            // focus-calibration.json and applies the table at once. Repeat for
            // a few distances; the manual focus wheel is calibrated from then
            // on. The last entry forgets the assistant's points.
            // 0.08 m: below the autofocus' own limit on the JP2's camera 0
            // (~9 cm), within the manual focus' reach (~7 cm): without a point
            // there the distances under 10 cm were extrapolated (the stop
            // shown, 6.8 cm, too). Its focus is set by hand (volume keys),
            // not by a touch.
            MenuColumn { visible: menu.advanced && menu.focusCalibrationMenu; colW: band.colW; maxRows: band.maxRows; header: header
                confirm: true                    // two taps: a calibration is not erased by mistake
                caption: qsTr("Focus cal."); values: [0.08, 0.1, 0.25, 0.5, 1, 2, 5, "inf", "clear"]; current: null
                labelFor: function(v) { return v === "clear" ? qsTr("Forget the recorded points")
                                              : v === "inf" ? qsTr("Record: lens now = infinity")
                                              : qsTr("Record: lens now = %1 m (focus on it first)").arg(v) }
                shortFor: function(v) { return v === "inf" ? "\u221e" : v === "clear" ? qsTr("clear") : v + "m" }
                onPicked: { viewfinder.sendCommand("calib " + value); header.show(value === "clear" ? qsTr("Calibration points forgotten")
                                                                                 : qsTr("Recorded %1").arg(value === "inf" ? "\u221e" : value + " m")) } }
            // Focus peaking and zebra thresholds: no longer in the menu; the
            // strengths in % (peakingStrength, zebraStrength) are read from rawfish-ir.conf, the
            // device values from override-hal.json (see the .example files).
            // Scenes, far right: grouped modes; with one on, the HAL drives
            // 3A and the atomic controls grey out (see the deck).
            // Scenes: as many columns of five as the HAL's list needs.
            // Shown only when Settings > RAWfish-ir > "Scenes in the camera menu"
            // is on (off by default: not yet implemented properly), in the
            // simple mode as in the advanced one.
            Repeater {
                model: menu.showScenes ? Math.ceil(menu.sceneList.length / 5) : 0
                MenuColumn { colW: band.colW * 1.25; maxRows: band.maxRows; header: header
                    caption: index === 0 ? qsTr("Scene") : " "
                    values: menu.sceneChunk(index); current: menu.sceneMode
                    labelFor: function(v) { return menu.sceneNames[v] || qsTr("Scene %1").arg(v) }
                    shortFor: function(v) { return menu.sceneShort[v] || String(v) }
                    iconFor: function(v) { return menu.sceneIcons[v] || "" }
                    onPicked: { menu.sceneMode = value; menu.save("sceneMode", value); menu.applyLive() } }
            }
        }
    }
    // Position bar: as fine as the dots were; its length is the visible share
    // of the band, its place the scroll position.
    Item {
        id: bar
        anchors { bottom: parent.bottom; bottomMargin: Theme.paddingLarge; left: parent.left; right: parent.right
                  leftMargin: Theme.horizontalPageMargin; rightMargin: Theme.horizontalPageMargin }
        height: Math.max(2, Math.round(Theme.paddingSmall / 3))        // as fine as a hairline
        Rectangle { anchors.fill: parent; radius: height / 2; color: Theme.lightPrimaryColor; opacity: Theme.opacityLow }
        Rectangle {
            readonly property real share: band.contentWidth > 0 ? Math.min(1, band.width / band.contentWidth) : 1
            width: parent.width * share
            x: band.contentWidth > band.width ? (parent.width - width) * band.contentX / (band.contentWidth - band.width) : 0
            height: parent.height; radius: height / 2
            color: Theme.highlightColor; opacity: Theme.opacityHigh
        }
    }
}
