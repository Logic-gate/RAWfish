/*
 * rawfish-ir.qml -- the camera page: display and gestures (docs/ARCHITECTURE.md).
 *
 * One page, as Jolla Camera: a horizontal strip (the switcher) holds the
 * gallery (GalleryView.qml) and, to its right, the camera. The camera,
 * portrait, top to bottom: the black top band with four text buttons
 * (zebra, peak / level, AE; on a screen with a notch, two either side of
 * the cutout, otherwise spread over the width); the viewfinder, at
 * the photo's proportions; the control deck (focal / type / focus cycle
 * buttons, the histogram and the shutter with the EV wheel and the fine
 * white balance, the speed and ISO wheels), scaled down on small screens.
 *
 * The camera's behaviour is not here: the controller in the engine process
 * decides the exposure (ExposureLogic.qml is its view, "xp" commands and
 * "xpstate"), the focus sequences ("fc" / "fcstate"), the geometry of zoom,
 * loupe and taps ("vw" / "vwstate") and what a shutter press becomes ("sh").
 * This page sends gestures in display terms (its view rotation undone),
 * draws the states it is told (the wheels, the circle, the view window),
 * and keeps what is purely display: the level, the grid, zebra and peaking,
 * the menu, the gallery, the self-timer, the stack overlay. All text qsTr().
 */
import QtQuick 2.6                 // 2.6: Image.autoTransform (Qt 5.6, Sailfish 4+)
import QtQuick.Window 2.0          // Screen.pixelDensity (px per mm) for real-size spacing
import Sailfish.Silica 1.0
import Nemo.Policy 1.0             // volume keys (Resource.ScaleButton)
import Nemo.Configuration 1.0      // /apps/rawfish-ir/output: the system Settings page's values
import Nemo.KeepAlive 1.2          // keep the screen on during a stacked exposure
import QtFeedback 5.0              // vibrations of a set length: the release, a TYPE change (an idea of IvanV's ProCam)
import com.indraw 1.0

ApplicationWindow {
    id: app

    readonly property color uiTextColor: Theme.secondaryHighlightColor   // notch buttons
    readonly property color captionColor: Theme.highlightColor           // headers
    readonly property color deckTextColor: "white"                       // deck controls
    readonly property string uiVersion: "208"                             // shown in the deck

    // Where captures go and how they are named: dconf keys edited in the
    // system Settings app (Settings > Apps > RAWfish-ir), applied to the engine
    // at its next start. Every IndrawPreview item (the camera's, the cover's)
    // takes them through applyOutput(); the gallery reads them from the
    // camera's.
    ConfigurationGroup {
        id: outputConf
        path: "/apps/rawfish-ir/output"
        property string prefix: "photo"
        property string jpgDir: "~/Pictures/RAWfish-ir"
        property string dngDir: "~/Pictures/RAWfish-ir"
        property bool jpgWithDng: false        // TYPE on jpg+dng: a DNG of the same instant with each JPG
    }
    function applyOutput(item) { item.setOutput(outputConf.prefix, outputConf.jpgDir, outputConf.dngDir) }
    // Device tuning flags from the same Settings page: whether the camera menu
    // shows the focus calibration column, and a one-shot request to write the
    // device profile files (done here, since the Settings app cannot run the
    // engine), answered with the date.
    // Which optional columns the camera menu shows (Settings page).
    ConfigurationGroup {
        id: menuConf
        path: "/apps/rawfish-ir/menu"
        property string startMode: "last"            // last | simple | advanced
        property bool showScenes: false              // scenes in the camera menu
        property bool processingColumns: false       // the JPG processing columns in the camera menu
        property bool startManual: false             // start in manual focus + exposure
        property bool zebraAtStart: false            // the zebra on at the start
        property bool peakingAtStart: false          // the focus peaking on at the start
    }
    // Each camera's white (Settings > Apps > RAWfish-ir): its warmth and tint,
    // % each, keys warmth_<ID> and tint_<ID>; set_<ID> once they hold a value
    // (seeded from the device profile's default the first time the camera
    // opens, "wbbase"); default_warmth_<ID> and default_tint_<ID>, that
    // default, kept at each open for the Settings page's reset. cameras: the
    // cameras seen, for the Settings page to list ([{"id","facing","mm"}],
    // written here as each one opens).
    ConfigurationGroup {
        id: wbConf
        path: "/apps/rawfish-ir/wb"
        property string cameras: "[]"
    }
    ConfigurationGroup {
        id: deviceConf
        path: "/apps/rawfish-ir/device"
        property bool focusCalibrationMenu: false
        property bool probeRequested: false
        property string probeDone: ""
        property bool shadingCalRequested: false   // Settings asked for the lens-shading assistant
        property bool resetSettingsRequested: false // Settings asked for rawfish-ir.conf back to the defaults
        property bool extraLog: false               // Settings: a detailed log (checks in the reports)
    }

    // The captures of the output folders, newest first: one list for the gallery
    // and the cover (../capturelist.h). Its folders come from the camera page.
    CaptureList { id: captureList }

    // Cover (the app's tile on the home screen): the newest capture, or the
    // name when there is none, and the running build.
    cover: Component {
        CoverBackground {
            Image {
                anchors.fill: parent
                source: captureList.newestJpg      // the list's: the folder is not read for the cover
                fillMode: Image.PreserveAspectCrop
                autoTransform: true
                sourceSize.width: 512
                asynchronous: true
                opacity: 0.85
            }
            Label {
                anchors { left: parent.left; bottom: parent.bottom; margins: Theme.paddingMedium }
                text: "RAWfish-ir"; color: Theme.primaryColor
                font { pixelSize: Theme.fontSizeMedium; bold: true }
                style: Text.Outline; styleColor: "black"
            }
            Label {
                anchors { right: parent.right; bottom: parent.bottom; margins: Theme.paddingMedium }
                text: "ui " + app.uiVersion; color: Theme.secondaryColor
                font.pixelSize: Theme.fontSizeTiny
            }
        }
    }

    // One page, as Jolla Camera: the gallery and the camera are the two items
    // of one horizontal strip (the camera page's switcher), not two pages.
    initialPage: cameraPage

    Component {
        id: cameraPage
        Page {
            id: page
            showNavigationIndicator: false           // the dots fought the notch buttons
            // The root page (the gallery is in the switcher, not a page before
            // this one): no page gesture back.
            backNavigation: false
            // Every orientation: the image and the touch mapping share one
            // transform (viewRotation / tapAt), the layout follows (deck
            // under the viewfinder in portrait, to its right in landscape).
            allowedOrientations: Orientation.All

            // At start, a white balance left on last time (measured, or
            // shifted with the + and -) is in force again: the system's
            // remorse countdown says so, across the top. Tapped: cancelled,
            // back to the automatic white. Run out: it stays.
            RemorsePopup {
                id: wbKeptRemorse
                z: 1000                                  // above the deck and the menus
                onCanceled: settingsMenu.resetWbAll()
            }
            function wbKeptOffer() {
                if (settingsMenu.wbManualAny && settingsMenu.advanced)
                    wbKeptRemorse.execute(qsTr("Tap to cancel the previous white balance"), function() {}, 5000)
            }

            function screenRotation() {
                switch (page.orientation) {
                case Orientation.Portrait:          return 0
                case Orientation.Landscape:         return 90
                case Orientation.PortraitInverted:  return 180
                case Orientation.LandscapeInverted: return 270
                default:                            return 0
                }
            }
            function viewRotation() {
                return (viewfinder.sensorOrientation - screenRotation() + 360) % 360
            }
            // The degrees clockwise a photo taken now is shown at: as the
            // engine's Exif orientation (photo_orientation_deg) -- the
            // camera's mounting and the phone's physical rotation, the screen
            // locked or not. For the filter's Super 8 film (patch 0592).
            function photoRotation() {
                var i = page.cameraIds.indexOf(viewfinder.cameraId)
                var front = i >= 0 && page.cameraFacing.length > i && page.cameraFacing[i] === "front"
                var d = orientLoader.item ? orientLoader.item.degrees : 0
                var s = viewfinder.sensorOrientation
                return front ? (s - d + 360) % 360 : (s + d) % 360
            }
            property bool portrait: page.orientation === Orientation.Portrait
                                    || page.orientation === Orientation.PortraitInverted
            readonly property bool lefty: page.orientation === Orientation.LandscapeInverted

            property real notchHeight: Theme.itemSizeMedium / 2
            // The streamed frame's proportions (long side / short side): the
            // photo's, since the engine picks the preview to match.
            readonly property real frameAspect: viewfinder.frameSize.width > 0 && viewfinder.frameSize.height > 0
                ? Math.max(viewfinder.frameSize.width, viewfinder.frameSize.height) / Math.min(viewfinder.frameSize.width, viewfinder.frameSize.height)
                : 4 / 3
            // The deck's minimum height in portrait: its caption row, the side
            // buttons, and a column tall enough for the histogram (34 %) above
            // the shutter block (two button rows, the shutter, their spacing).
            readonly property real deckMm: Screen.pixelDensity > 0 ? Screen.pixelDensity : 16
            readonly property real deckMinNormal: Theme.fontSizeTiny + Theme.paddingSmall + Theme.itemSizeSmall / 2
                + (2 * Theme.itemSizeSmall + Theme.itemSizeLarge + 10 * deckMm + Theme.paddingMedium) / 0.66
            // The top band (zebra, peak, level, AE) is black on every phone, in
            // portrait: the viewfinder starts under it, and the deck below gets
            // what is left (its scale, deckScale, counts the band's height).
            // Up to 0.3.9-509, a screen with no notch (the XA2, the Xperia 10
            // III) had the four words over the top of the image instead, with
            // no background: hard to read on a bright scene.
            // What a notch still changes is where the four buttons sit: a gap
            // in the middle for the cutout (two buttons either side), or none
            // (the four spread evenly over the width). The device profile says
            // whether the screen has a notch (caps notch: 1 / 0); for a phone
            // it does not know (-1), a guess from the screen's proportions: no
            // notch up to 1.9:1 (the XA2's 16:9 has none, the JP2's tall
            // screen has one).
            readonly property int screenNotch: viewfinder.caps.notch !== undefined ? viewfinder.caps.notch : -1
            readonly property bool noCutout: screenNotch === 0 || (screenNotch !== 1 && screenLong / screenShort < 1.9)
            // The height the band takes from the screen, for the viewfinder
            // and the deck. The same in both orientations, as it always was
            // on the JP2 (and in landscape on every phone): deckScale below is
            // meant to be the same in portrait and landscape, so the deck does
            // not change size when the phone turns. (In landscape the band
            // itself is 0 high: its four buttons move into the deck.)
            readonly property real bandSpace: notchHeight
            // A compact deck, when the photo at full width leaves less room than
            // the normal deck needs (the XA2; the JP2 in 4:3 has the room and
            // keeps its deck): a shorter histogram, tighter button rows, smaller
            // left buttons, wheels shortened with the deck. The deck scale still
            // applies on top if even that does not fit.
            readonly property bool compactDeck: portrait
                && (screenLong - bandSpace - screenShort * frameAspect) < deckMinNormal
            readonly property real deckMinHeight: compactDeck
                ? Theme.fontSizeTiny + Theme.paddingSmall + Theme.itemSizeSmall / 2
                  + (2 * Theme.itemSizeSmall + Theme.itemSizeLarge + 5 * deckMm + Theme.paddingSmall) / 0.80
                : deckMinNormal
            // The deck's scale. Sailfish sizes its controls to the same PHYSICAL
            // size on every phone, so on a smaller screen (Xperia XA2) the deck
            // takes a larger share of it. The deck is scaled down uniformly
            // (text, buttons, spacing together) until the viewfinder gets its
            // full width at the photo's proportions, down to half its size;
            // only beyond that does the viewfinder shrink. Computed from the
            // screen's sides, so the same in portrait and landscape.
            readonly property real screenLong: Math.max(page.width, page.height)
            readonly property real screenShort: Math.min(page.width, page.height)
            readonly property real deckScale: Math.max(0.5, Math.min(1.0,
                (screenLong - bandSpace - screenShort * frameAspect) / deckMinHeight))

            // Does this camera give RAW at all? (The JP2's front and wide cameras
            // offer no RAW16 stream: raw=0,0 in the caps.) Without it the RAW
            // type and the Σ speeds (a stack is a DNG) are not offered, and a
            // RAW type chosen before is set aside until a camera with RAW comes
            // back (ui 169). Unknown (no caps yet): assumed available.
            // A phone whose profile says "streams": "exclusive" has RAW in its
            // own session: available, even while the JPEG session runs.
            readonly property bool exclusiveStreams: String(viewfinder.caps.limits || "").indexOf("exclusive") >= 0
            // RAW is offered from the camera's capability (caps raw_cap), not from
            // this session's streams, which follow the type (sessionStreams).
            readonly property bool rawAvailable: exclusiveStreams || viewfinder.caps.rawCapW === undefined || viewfinder.caps.rawCapW > 0
                                                 || (viewfinder.caps.rawW !== undefined && viewfinder.caps.rawW > 0)
            property string imageTypeSetAside: ""         // "raw" set aside by a camera without RAW
            onRawAvailableChanged: {
                if (!rawAvailable && imageType === "raw") { imageTypeSetAside = imageType; imageType = "jpg" }
                else if (rawAvailable && imageTypeSetAside !== "") { imageType = imageTypeSetAside; imageTypeSetAside = ""; rawAloneCheck() }
            }
            // UI state. Internal values are plain keys; qsTr() only on display.
            // raw | jpg (RAWfish-ir's JPEG, from the ISP's image). Not kept
            // between starts: the app always opens in jpg. (snap, a light photo
            // for utility shots, went in 0.3.13.) HDR is not a type but a
            // switch of the menu (settingsMenu.hdrOn): our JPG and an HDR one, with its DNG; in advanced mode only.
            property string imageType: "jpg"
            // What the shutter gives: in HDR a JPG, whatever TYPE is on.
            readonly property string shotType: settingsMenu.hdrOn ? "jpg" : imageType
            // JPG is RAWfish-ir's own processing where the session holds the YUV
            // stream; elsewhere (exclusive streams, or a session that refused it)
            // it is the camera's JPEG, without a word: the photo is still a JPEG.
            readonly property bool ownJpeg: !page.exclusiveStreams && !viewfinder.yuvFellBack
            // The session holds only the streams the type and the settings need
            // (every stream costs the HAL): RAW for raw; our YUV for jpg, with
            // RAW too when a DNG is asked with it; the JPEG one instead of our
            // YUV for a bracket; the JPEG one for haljpg (or jpg without YUV).
            readonly property string sessionStreams: {
                // What the engine opens beside the viewfinder (streams=):
                //  - RAW in every session where the camera has it: the white-
                //    balance pick and the RAW meter measure on it (a camera
                //    without RAW: the pick measures on the viewfinder instead);
                //  - jpg and raw share ONE session (our YUV stream + RAW),
                //    so TYPE never restarts the engine; a bracket in jpg takes the camera's JPEG stream IN
                //    PLACE of our YUV (brackets are HAL JPEGs, the YUV would not
                //    be used: one restart when it is chosen, a rare case). It
                //    used to be added beside the YUV, four streams with the
                //    viewfinder, which the Xperia XA2's camera refuses (log of
                //    24 Nov 2026: the session failed twice, then our JPG fell
                //    back to the camera's until the next camera change);
                //  - where our YUV is not possible (exclusive streams, or a
                //    session that refused it): the camera's JPEG stream.
                // A change of this list restarts the engine (about a second).
                // RAW is ALWAYS asked, whatever the camera: the engine opens it
                // only where the camera has one (no RAW16 size: skipped, see
                // indraw_open), so asking costs nothing on the JP2's front and
                // wide cameras. It used to be asked from page.rawAvailable, i.e.
                // from the caps of the camera running BEFORE a switch: every
                // switch between a camera with RAW and one without started the
                // new camera with the old one's choice, then restarted it once
                // its own caps arrived -- 0.6 to 1.5 s lost at each switch (log
                // of 13 Nov 2026).
                var raw = ",raw"
                if (!page.ownJpeg) return "jpeg" + raw
                if (page.imageType === "jpg" && settingsMenu.effBracket !== "off") return "jpeg" + raw   // a bracket: the camera's JPEGs
                return "yuv" + raw                                    // jpg and raw alike
            }
            onSessionStreamsChanged: viewfinder.sessionStreams = sessionStreams
            Component.onCompleted: viewfinder.sessionStreams = sessionStreams
            // Starts in continuous focus (the "auto" label): the camera follows
            // the scene by itself until the user asks for more.
            // "cont" (shown as "auto": the camera chooses and follows) or "manual"
            // (a distance: a touch searches there, the volume keys adjust). The
            // third mode, "once" (a touch searches and holds), went in 0.3.3:
            // manual does the same and lets the distance be adjusted.
            property string focusMode: "cont"
            // The TYPE button's value: "DNG" (RAW until 0.3.11-551: what is
            // saved is a DNG), "jpg", "jpg+dng" over two lines.
            // The left column's buttons (FOCAL, TYPE, FOCUS) share its height.
            readonly property int leftButtons: 1 + (typeButtonShown ? 1 : 0) + (settingsMenu.simpleHides("focus") ? 0 : 1)
            // The types TYPE goes through (patch 0747): jpg, then jpg+dng, a DNG of
            // the same exposure with the JPG. A phone that cannot take both at once
            // (ownJpeg false) has the DNG alone instead. No DNG, so no choice (the
            // button is greyed, a tap says why): a camera without RAW, the Rolapoid.
            // Simple mode has no button, and gives jpg alone.
            readonly property bool dngChoice: rawAvailable && settingsMenu.advanced && !settingsMenu.rolapoidOn
            readonly property var typeChoices: !dngChoice ? ["jpg"] : ownJpeg ? ["jpg", "jpg+dng"] : ["jpg", "raw"]
            readonly property string typeChosen: imageType === "raw" ? "raw" : dngWithJpg ? "jpg+dng" : "jpg"
            function chooseType(t) {
                if (page.ownJpeg) outputConf.jpgWithDng = (t === "jpg+dng")   // kept from one start to the next
                page.imageType = t === "raw" ? "raw" : "jpg"
            }
            readonly property bool typeButtonShown: !settingsMenu.simpleHides("type")
            // FOCAL in simple mode: a name for the camera instead of a focal length.
            function cameraRoleName() {
                var c = viewfinder.caps, i = page.cameraIds.indexOf(viewfinder.cameraId)
                if (i >= 0 && page.cameraFacing.length > i && page.cameraFacing[i] === "front") return qsTr("Selfie")
                if (!(c.focalEq > 0)) return ""
                // "Std", not "standard": the word was cut on the camera button
                return c.focalEq < 22 ? qsTr("Wide") : c.focalEq > 40 ? qsTr("Tele") : qsTr("Std")   // capitalised alike
            }
            function typeLabel(t) { return t === "raw" ? qsTr("DNG") : t === "jpg+dng" ? qsTr("jpg\n+dng") : qsTr("jpg") }
            // A DNG with each JPG, now: chosen with TYPE, and possible. A bracket
            // then gives the camera's JPEG series, then the same series as DNGs
            // (ctl_shoot.c, 0553).
            readonly property bool dngWithJpg: outputConf.jpgWithDng && dngChoice && ownJpeg
            // The DNG alone is a choice only where jpg+dng is not (a Σ apart).
            function rawAloneCheck() { if (imageType === "raw" && !stackSelected && typeChoices.indexOf("raw") < 0) imageType = "jpg" }
            onTypeChoicesChanged: rawAloneCheck()
            // Labels (UI only; the engine keeps its Camera2 names):
            //   "auto"   = continuous focus by the HAL, until a touch or a volume
            //              key takes it over from where the lens is
            //   distance = manual: a touch searches there, the volume keys adjust;
            //              the FOCUS button hands it back to the HAL
            // One mode for the user (0.3.8): the two used to be chosen with the
            // FOCUS button, and auto ignored touches and the keys.
            function focusModeLabel(f) {
                switch (f) {
                case "cont":   return qsTr("auto")
                case "macro":  return qsTr("macro")
                case "manual": return page.focusDistanceLabel()
                default:       return qsTr("auto")
                }
            }

            // Manual focus distances (metres) stepped by the volume buttons;
            // the last one is infinity. Sent live to the preview ("focus 0.5m").
            // Manual focus is stepped in DIOPTERS (1/m), the lens's own unit:
            // equal steps are equal lens moves, fine near infinity where metres
            // would jump. 0.05 D per press, 0 D = infinity, up to 10 D (0.10 m);
            // holding a volume key auto-repeats, so the whole range takes a few
            // seconds and a calibration point can be placed precisely.
            // The focus behaviour is the controller's (sailfish/ctl_focus.c,
            // ARCHITECTURE.md step 4): the page sends the choices ("fc ...") and
            // draws its state ("fcstate": viewfinder.focusState).
            readonly property var fcs: viewfinder.focusState
            readonly property real focusDiopters: fcs.diopters !== undefined ? fcs.diopters : 1.0
            readonly property int  circleAf: fcs.circle !== undefined ? fcs.circle : 0   // 1 searching, 4 sharp, 5 unsure, 6 failed, 7 sun
            // Manual focus: the last touch's search failed (5 locked but not
            // focused, 6 failed): the lens went back to the distance in force
            // (the FOCUS button shows it), and the CIRCLE is red until a search
            // locks (4), a volume step sets a distance by hand, or the mode
            // changes.
            property bool focusUnlocked: false
            onCircleAfChanged: {
                if (focusMode !== "manual") return
                if (circleAf === 5 || circleAf === 6) focusUnlocked = true
                else if (circleAf === 4) focusUnlocked = false
            }
            readonly property bool focusSearching: !!fcs.searching
            readonly property bool lightRef: !!fcs.light
            // The manual focus in words: a distance for a camera with a focus
            // calibration; for one without, the lens value itself in diopters
            // ("1.50 D"), since a distance computed from it would be a guess
            // (the FOCUS button used to show that guess in red).
            function focusDistanceLabel() {
                if (focusDiopters <= 0) return "\u221e"
                if (!(viewfinder.caps.focusCal > 0)) return focusDiopters.toFixed(2) + " D"
                var m = 1 / focusDiopters
                return (m >= 10 ? m.toFixed(1) : m.toFixed(2)) + qsTr(" m")
            }
            // A volume step: a distance chosen by hand, which also ends the red of a
            // failed search (the distance is now the user's own, not a miss).
            function stepFocus(dir) { page.focusUnlocked = false; viewfinder.sendCommand("fc step " + dir) }   // > 0 = farther
            // --- Geometry: the controller's (sailfish/ctl_view.c, step 5) ----
            // The page works in DISPLAY-window coordinates (0..1 across what the
            // viewfinder shows), undoing the view rotation; the controller keeps
            // the zoom / loupe / frame / display windows, sends the engine its
            // "loupe" crops, maps taps to the viewfinder frame, and reports what
            // to show ("vwstate": the item applies the view window itself) and
            // where the reference point is (refU, refV) for the circle.
            readonly property var vws: viewfinder.viewState
            property bool loupeGesture: false
            onLoupeGestureChanged: {
                viewfinder.sendCommand("vw gesture " + (loupeGesture ? "on" : "off"))
                // The exposure is held only while the finger moves (the loupe's
                // sweep must not flicker), not for the whole loupe (ui 126).
                if (exposure.fullAuto && !page.lightRef) viewfinder.sendCommand(loupeGesture ? "aelock on" : "aelock off")
            }
            // Where the frame is drawn, in fractions of the image's place: all of
            // it, or, in the Rolapoid's card, a smaller one whose middle square
            // alone is seen (picSide its side, in pixels).
            readonly property rect pic: viewfinder.pictureRect
            readonly property real picSide: Math.min(pic.width * viewfinderZone.width, pic.height * viewfinderZone.height)
            onPicChanged: placeCircle()
            function picU(px) { return (px / viewfinderZone.width - pic.x) / pic.width }
            function picV(py) { return (py / viewfinderZone.height - pic.y) / pic.height }
            function picX(u) { return (pic.x + u * pic.width) * viewfinderZone.width }
            function picY(v) { return (pic.y + v * pic.height) * viewfinderZone.height }
            // A touch on the card, beside the picture: nothing there to focus on.
            function onCard(px, py) {
                return viewfinder.cardShown && (Math.abs(px - picX(0.5)) > picSide / 2 || Math.abs(py - picY(0.5)) > picSide / 2)
            }
            // Display (item pixels) <-> the display window's own 0..1 axes,
            // through the view rotation.
            function unrotate(u, v) {
                var r = page.viewRotation()
                if (r === 90)  return { u: v, v: 1 - u }
                if (r === 180) return { u: 1 - u, v: 1 - v }
                if (r === 270) return { u: 1 - v, v: u }
                return { u: u, v: v }
            }
            function rotate(u0, v0) {
                var r = page.viewRotation()
                if (r === 90)  return { u: 1 - v0, v: u0 }
                if (r === 180) return { u: 1 - u0, v: 1 - v0 }
                if (r === 270) return { u: v0, v: 1 - u0 }
                return { u: u0, v: v0 }
            }
            // The circle, where the controller says the reference is.
            function placeCircle() {
                if (!vws.hasRef) return
                var p = rotate(vws.refU, vws.refV)
                meterCircle.x = picX(p.u) - meterCircle.width / 2
                meterCircle.y = picY(p.v) - meterCircle.height / 2
            }
            onVwsChanged: {
                placeCircle()
                if (viewfinder.running && !pendingRestore && vws.hasRef !== undefined && !restoreTimer.running) { keptRef = vws.hasRef; keptRefU = vws.refU; keptRefV = vws.refV; keptCamera = viewfinder.cameraId; if (viewfinder.caps.focalEq > 0) keptFocalEq = viewfinder.caps.focalEq }
            }
            // A tap on the viewfinder: the reference point, in display-window
            // coordinates; the controller maps it and runs the focus / light
            // sequence, then reports the circle to draw.
            // Whether the circle is meant to be on screen. Its opacity fades over
            // 300 ms, and a focus state arriving during the fade-out used to set
            // it back (onSettledChanged): the circle stayed, and needed a second
            // tap. The state's styling now only touches a circle meant to show.
            property bool circleShown: false
            // Vibrations of a set length (rawfish-ir.conf: vibrateShutterMs,
            // vibrateTypeChangeMs, in ms; 0 = none): at the release, and a very short tick
            // when TYPE changes. A system event was tried first: the system
            // camera's shutter event did not vibrate (it is tied to the shutter
            // sound), and a pulley menu's tick was too strong for TYPE; a
            // HapticsEffect lets the length be chosen. With thanks to IvanV
            // (ProCam) for the idea.
            HapticsEffect { id: shutterFeedback; intensity: 1.0; duration: settingsMenu.vibrateShutterMs }
            HapticsEffect { id: typeFeedback; intensity: 1.0; duration: settingsMenu.vibrateTypeChangeMs }
            // A bracket in jpg is taken by the camera's own JPEG, not by our
            // processing: said when the bracket is chosen, or when the type comes
            // to jpg with a bracket already chosen.
            readonly property bool bracketByHal: imageType === "jpg" && ownJpeg && settingsMenu.effBracket !== "off"
            onBracketByHalChanged: if (bracketByHal) { page.noticeText = qsTr("bracket: taken as the camera's own JPEG"); noticeTimer.restart() }
            property string noticeText: ""                 // a line in the viewfinder for a few seconds
            // The HDR photo's frames being taken (hdr_start .. hdr_captured):
            // a line asks to hold still. Cleared by a failure too, and after
            // 15 s at most should the engine say nothing more.
            property bool hdrCapturing: false
            property int hdrFrame: 0
            property int hdrTotal: 0
            Timer { id: hdrSafetyTimer; interval: 15000; onTriggered: page.hdrCapturing = false }
            property bool probing: false                   // the device profile being written (Settings asked)
            Timer { id: noticeTimer; interval: 3500; onTriggered: page.noticeText = "" }
            // The swipe handles (SwipeHandle.qml, in the viewfinder below):
            // shown over the running image until the menu / the gallery has
            // been opened once, never over a menu, a stack, the loupe, the
            // probe or a line already said in the viewfinder (they would
            // overlap it). They replace the menu's peek at the start (until
            // patch 0569).
            readonly property bool handlesAllowed: viewfinder.running && !settingsMenu.open && !filtersPanel.full && !page.stacking
                                                   && !page.loupeOpen && !page.probing
                                                   && page.noticeText === "" && !page.touchHintShown
            // The touch rule, said each time: a two-second line in the viewfinder.
            property bool touchHintShown: false
            Timer { id: touchHintTimer; interval: 2000; onTriggered: page.touchHintShown = false }
            function showTouchHint() { page.touchHintShown = true; touchHintTimer.restart() }
            function tapAt(px, py) {
                if (page.onCard(px, py)) return
                if (page.flashAuto) { page.flashLockedNotice(); return }   // the flash: full auto, no focus point
                page.showTouchHint()
                // A camera whose device profile says a touch cannot focus it (the
                // JP2's 18 mm): nothing sent; the hint says so (a hold still sets
                // the exposure).
                if (viewfinder.caps.touchFocus === 0) return
                // In auto, a touch takes the focus over: manual from where the
                // continuous focus left the lens (no jump), then the search
                // there. (The HAL ignores a region in its continuous mode.)
                if (page.focusMode === "cont") {
                    if (!page.manualAllowed) return
                    page.takeFocusHere()
                }
                page.circleShown = true
                meterCircle.opacity = 1.0
                var q = unrotate(page.picU(px), page.picV(py))
                viewfinder.sendCommand("vw tap " + q.u.toFixed(4) + " " + q.v.toFixed(4))
            }
            // Pans the loupe by a display move (pixels): a fraction of the display
            // window, through the view rotation.
            function panLoupe(dxPx, dyPx) {
                var q = unrotate(0.5 + dxPx / viewfinderZone.width, 0.5 + dyPx / viewfinderZone.height)
                viewfinder.sendCommand("vw pan " + (q.u - 0.5).toFixed(4) + " " + (q.v - 0.5).toFixed(4))
            }

            // Fine white balance (the small + / - around the shutter): the step
            // applied, and what it added shown for a moment in place of the
            // readout ("+5 % red/blue", "+5 % green").
            property bool wbKeptOffered: false          // the start-up banner, once per app run
            // "Start in manual focus and exposure" (Settings page): at the first
            // start of the engine in this app run, focus manual at the last
            // distance and both wheels pinned at the last ISO and speed. Waits a
            // moment so that, with nothing saved yet, the wheels are pinned
            // where the automatic exposure has settled. Advanced mode only (the
            // simple mode has no manual).
            Timer {
                id: startManualTimer
                interval: 1500
                onTriggered: {
                    if (!menuConf.startManual || !settingsMenu.advanced || page.flashAuto) return   // (with the flash on, everything stays automatic)
                    var d = Number(viewfinder.setting("lastFocusD", -1))
                    var iso = Number(viewfinder.setting("lastIso", 0))
                    var ns = Number(viewfinder.setting("lastShutterNs", 0))
                    if (d >= 0) viewfinder.sendCommand("fc distance " + d.toFixed(3))
                    page.focusMode = "manual"
                    if (iso > 0) exposure.setIso(iso); else exposure.touchIso()
                    if (ns > 0) exposure.setShutterNs(ns); else exposure.touchShutter()
                }
            }
            // The last values, kept for that option: saved when the app goes to
            // the background or closes (not at every change of the live values).
            Connections {
                target: Qt.application
                onActiveChanged: if (!Qt.application.active && viewfinder.running) {
                    viewfinder.setSetting("lastFocusD", page.focusDiopters)
                    viewfinder.setSetting("lastIso", exposure.displayIso)
                    viewfinder.setSetting("lastShutterNs", exposure.displayShutterNs)
                }
            }
            property string fineShown: ""
            property string fineText: ""
            function fineWb(what, d) {
                if (what === "warmth") { settingsMenu.stepWarmth(d); page.fineText = (d > 0 ? "+" : "−") + settingsMenu.wbWarmthButtonStep + "%" }
                else { settingsMenu.stepTint(d); page.fineText = (d > 0 ? "+" : "−") + settingsMenu.wbTintButtonStep + "%" }
                page.pickMessage = false
                page.fineShown = what
                fineTimer.interval = 2000; fineTimer.restart()
            }
            // A warmth or tint button held: the value runs, one step every
            // tenth of a second at first, then 2, 5 and 10 at a time (from 0
            // to an end in about 6 s). Saved once, when it stops.
            property string wbHoldWhat: ""              // "warmth", "tint", "" not held
            property int wbHoldDir: 0
            property double wbHoldStart: 0
            function wbHoldBegin(what, dir) { wbHoldWhat = what; wbHoldDir = dir; wbHoldStart = Date.now(); wbHoldTimer.start() }
            function wbHoldEnd() {
                if (wbHoldWhat === "") return
                wbHoldTimer.stop(); wbHoldWhat = ""
                settingsMenu.saveShift()
            }
            Timer {
                id: wbHoldTimer
                interval: 100; repeat: true
                onTriggered: {
                    var t = (Date.now() - page.wbHoldStart) / 1000
                    var d = page.wbHoldDir * (t < 1 ? 1 : t < 2 ? 2 : t < 4 ? 5 : 10)
                    var on = page.wbHoldWhat === "warmth" ? settingsMenu.stepWarmth(d, true) : settingsMenu.stepTint(d, true)
                    if (!on) page.wbHoldEnd()            // at an end
                }
            }
            // fineText is a step ("+5%") or, with pickMessage, a message of its own
            // ("measuring…", "WB set", "auto", "reset") shown in place of the offset.
            property bool pickMessage: false
            function fineReset(what) {
                page.pickMessage = true
                if (settingsMenu.wbFixed !== "" || settingsMenu.wbOffsetHere) {   // a measured white (here or carried): back to the automatic one
                    settingsMenu.clearWbFixed()
                    page.fineText = qsTr("auto"); page.fineShown = what
                } else {
                    if (what === "warmth") settingsMenu.resetWarmth(); else settingsMenu.resetTint()
                    page.fineText = qsTr("reset"); page.fineShown = what
                }
                fineTimer.restart()
            }
            // The white-balance pick: a 2.1 s press on a readout; the ring fills,
            // releasing early cancels; then the engine measures the white on the
            // spot (or the middle of the view) and keeps it. The measured zone is
            // drawn meanwhile (wbZone), until the measure is over.
            readonly property int pickHoldMs: 2100
            property bool pickMeasuring: false
            property real pickProgress: 0
            property double pickStartMs: 0
            function pickHoldStart() { page.pickStartMs = Date.now(); page.pickProgress = 0.001; pickHold.start() }
            function pickHoldStop() { pickHold.stop(); page.pickProgress = 0 }
            Timer {
                id: pickHold
                interval: 40; repeat: true
                onTriggered: {
                    page.pickProgress = Math.min(1, (Date.now() - page.pickStartMs) / page.pickHoldMs)
                    if (page.pickProgress >= 1) {
                        stop(); page.pickProgress = 0
                        page.pickMeasuring = true
                        viewfinder.sendCommand("wb pick")
                        page.pickMessage = true
                        page.fineText = qsTr("measuring…"); page.fineShown = "warmth"; fineTimer.restart()
                    }
                }
            }
            Connections {
                target: viewfinder
                onWbPicked: {
                    page.pickMeasuring = false
                    if (ok) { settingsMenu.setWbFixed(gains, awb); page.fineText = qsTr("WB set") }
                    else page.fineText = why === "clipped" ? qsTr("too bright: no colour left")
                                       : why === "dark" ? qsTr("too dark to measure")
                                       : qsTr("could not measure")
                    page.fineShown = "warmth"
                    fineTimer.interval = 2500; fineTimer.restart()
                }
            }
            Timer { id: fineTimer; interval: 2000; onTriggered: { page.fineShown = ""; interval = 2000 } }
            // The two readouts' permanent texts: the offset asked ("+10% temp",
            // "−5% tint"; just "temp" / "tint" at zero) over the value in force.
            // Always "+n% Tmp" / "−n% tint" ("0%" at zero). After a measured
            // white the count starts again from it (the pick resets the shift
            // and the tint), and steps from there show as usual. "Tmp" is
            // short so as not to overlap the wheel beside it.
            readonly property string warmthOffset: (settingsMenu.wbWarmer === 0 ? "0" : (settingsMenu.wbWarmer > 0 ? "+" : "−") + Math.abs(settingsMenu.wbWarmer)) + "% " + qsTr("Tmp")
            readonly property string tintOffset: (settingsMenu.tint === 0 ? "0" : (settingsMenu.tint > 0 ? "+" : "−") + Math.abs(settingsMenu.tint)) + "% " + qsTr("tint")
            // Orange when warmer than the camera's white, blue when cooler;
            // magenta when tinted that way, green the other; a measured white
            // in cyan; the deck's colour at zero.
            readonly property color warmthColor: settingsMenu.wbWarmer > 0 ? "#ffb060" : settingsMenu.wbWarmer < 0 ? "#80b8ff" : (settingsMenu.wbFixed !== "" || settingsMenu.wbOffsetHere) ? "#80d8ff" : app.deckTextColor
            readonly property color tintColor: settingsMenu.tint > 0 ? "#ff70d0" : settingsMenu.tint < 0 ? "#80e0a0" : (settingsMenu.wbFixed !== "" || settingsMenu.wbOffsetHere) ? "#80d8ff" : app.deckTextColor
            // The tint as a Duv in thousandths: "+4" green side, "−4" magenta side.
            function duvLabel(duv) {
                var t = Math.round(duv * 1000)
                return (t > 0 ? "+" : "") + t + " " + qsTr("tint")
            }

            // The AE button (both orientations): automatic exposure on the whole
            // image (the light point goes; the focus circle stays: it is the
            // focus's); a loupe being moved keeps the exposure still, as always.
            function backToAuto() {
                exposure.resetAuto()
                if (page.lightShown) page.clearLight()
                if (page.loupeGesture) viewfinder.sendCommand("aelock on")
            }

            // Remove the reference point (the controller frees the exposure and
            // restates the focus mode; the circle goes).
            // The exposure's point (a long press), its own marker and command.
            readonly property bool lightShown: !!page.vws.hasLight && !!page.fcs.light
            function lightAt(px, py) {
                if (page.onCard(px, py)) return
                if (page.flashAuto) { page.flashLockedNotice(); return }   // the flash: full auto, no exposure point
                var q = unrotate(page.picU(px), page.picV(py))
                page.showTouchHint()
                viewfinder.sendCommand("vw light " + q.u.toFixed(4) + " " + q.v.toFixed(4))
            }
            // (0365-0370 logged the HAL's exposure 2.5 s after the sun was
            // removed -- "aestate" -- to check that it came back to its reading
            // before the sun. Checked, 14 Nov: the automatic call is gone; the
            // engine's "aestate" command stays for a hand check.)
            function clearLight() {
                viewfinder.sendCommand("vw lightclear")
            }
            function clearTap() {
                page.circleShown = false
                meterCircle.opacity = 0
                viewfinder.sendCommand("fc clear")
            }

            // The focus button's mode, to the controller (which applies it to the
            // preview and drops the reference).
            // searchOnManual: the FOCUS button entering manual -- one command
            // ("fc mode manual search"), so that the search starts from where the
            // lens is, without a trip to the manual distance first (~350 ms).
            property bool searchOnManual: false
            // manualHere: a touch or a volume key in auto -- manual from where
            // the lens is ("fc mode manual here"), not from the last manual
            // distance.
            property bool manualHere: false
            function applyFocus() {
                var search = page.searchOnManual, here = page.manualHere
                page.searchOnManual = false; page.manualHere = false
                if (!viewfinder.running) return
                viewfinder.sendCommand("fc mode " + (page.focusMode === "manual" ? (here ? "manual here" : search ? "manual search" : "manual") : "cont"))
            }
            // Whether a touch or a key may take the focus from the camera:
            // advanced mode, a lens that focuses, no scene, no automatic flash
            // (the camera's own focus then), no stack running.
            readonly property bool manualAllowed: settingsMenu.advanced && !page.fixedFocus && !page.sceneOn && !page.flashAuto && !page.stacking
            function takeFocusHere() { page.manualHere = true; page.focusMode = "manual" }
            // A mode change: the controller drops the focus point and the light
            // point with their markers ("fc mode"); the circle fades here.
            onFocusModeChanged: { applyFocus(); page.circleShown = false; meterCircle.opacity = 0; page.focusUnlocked = false }
            // Kept across an engine restart: the manual focus distance and the
            // reference point (the circle). Both live in the engine's process;
            // a restarted engine gets them back once its capabilities are in.
            // On another camera the focus goes back to automatic (patch 0649,
            // onCameraIdChanged: a distance is not carried to another lens); the
            // circle's point is carried through the focal lengths' ratio, if it
            // stays in the field.
            property real keptDiopters: -1
            property bool keptRef: false
            property real keptRefU: 0.5
            property real keptRefV: 0.5
            property string keptCamera: ""
            property real keptFocalEq: 0
            property bool pendingRestore: false
            onFcsChanged: if (viewfinder.running && !pendingRestore && page.focusMode === "manual" && fcs.diopters !== undefined && !restoreTimer.running) { keptDiopters = fcs.diopters; keptCamera = viewfinder.cameraId; if (viewfinder.caps.focalEq > 0) keptFocalEq = viewfinder.caps.focalEq }
            function restoreAtCaps() {
                pendingRestore = false
                var c = viewfinder.caps
                var other = page.keptCamera !== "" && page.keptCamera !== viewfinder.cameraId
                if (page.focusMode === "manual" && page.keptDiopters >= 0 && !other)
                    viewfinder.sendCommand("fc distance " + page.keptDiopters.toFixed(3))
                // A fixed-focus camera (the selfie) has nothing to aim: the kept
                // point is neither shown nor replayed there, and stays kept for
                // the next camera that has a focus (0.3.8: the selfie received
                // the same "vw tap" at each of its starts, log of 14 Nov).
                if (page.keptRef && page.fixedFocus) { page.circleShown = false; meterCircle.opacity = 0 }
                else if (page.keptRef) {
                    if (other && page.keptFocalEq > 0 && c.focalEq > 0) {
                        var r = c.focalEq / page.keptFocalEq          // a longer lens magnifies: the point moves out from the centre
                        page.keptRefU = 0.5 + (page.keptRefU - 0.5) * r
                        page.keptRefV = 0.5 + (page.keptRefV - 0.5) * r
                        if (page.keptRefU < 0.02 || page.keptRefU > 0.98 || page.keptRefV < 0.02 || page.keptRefV > 0.98) page.keptRef = false
                    }
                    page.circleShown = page.keptRef
                    if (page.keptRef) { meterCircle.opacity = 1.0; restoreTimer.restart() } else meterCircle.opacity = 0
                }
            }
            // The circle's tap is replayed a moment after the restart, once the
            // exposure has its manual choices back (a tap in automatic holds a
            // spot measure): the measure at that point is made again.
            Timer {
                id: restoreTimer
                interval: 400
                onTriggered: {
                    if (!viewfinder.running || page.fixedFocus) return   // (a fixed lens: nothing to aim)
                    if (page.keptRef) viewfinder.sendCommand("vw tap " + page.keptRefU.toFixed(4) + " " + page.keptRefV.toFixed(4))
                }
            }
            Connections {
                target: viewfinder
                // A (re)started engine -- another camera, another size, back from
                // the background -- is a new session that knows no circle, no
                // manual distance and no loupe. The loupe stays closed; the
                // distance and the circle are given back once the caps are in.
                onRunningChanged: if (viewfinder.running) {
                    page.circleShown = false
                    meterCircle.opacity = 0
                    page.pendingRestore = true
                    if (page.loupeOpen) page.loupe = 1
                    page.applyZoom(); page.applyFocus()
                    if (deviceConf.extraLog) viewfinder.sendCommand("checks on")   // Settings "Detailed log"
                    viewfinder.sendCommand("fc scene " + (page.sceneOn ? "on" : "off"))
                    if (viewfinder.caps.focalEq !== undefined) page.restoreAtCaps()   // the caps come before the first frame
                    if (orientLoader.item && orientLoader.item.valid) viewfinder.sendCommand("orient " + orientLoader.item.degrees)
                    if (!page.wbKeptOffered) {
                        page.wbKeptOffered = true; page.wbKeptOffer(); startManualTimer.start()
                        viewfinder.installExamples()          // the commented reference files, refreshed
                    }
                }
            }

            // Volume buttons: the camera resource class takes them from the
            // system volume control while the app is active. In distance focus
            // mode they step the distance (up = farther); in Develop, the slider
            // last touched (volumeStep).
            Permissions {
                enabled: Qt.application.active
                autoRelease: true
                applicationClass: "camera"
                Resource { type: Resource.ScaleButton; optional: true }
            }
            focus: true
            // Both volume keys within 250 ms = screenshot (the SFOS convention,
            // which the system can no longer do once we hold the keys); it
            // overrides the single-press actions, which are delayed by that
            // window and dropped if the other key arrives.
            property bool volUpHeld: false
            property bool volDownHeld: false
            property int pendingStep: 0
            Timer {
                id: volumeTimer
                interval: 120                   // shorter: the keys may be spammed
                onTriggered: {
                    // in auto, a key takes the focus over from where the lens is
                    if (page.pendingStep !== 0 && !hdrTuner.open && page.focusMode === "cont" && page.manualAllowed) page.takeFocusHere()
                    if (page.pendingStep !== 0) page.volumeStep(page.pendingStep)
                    page.pendingStep = 0
                }
            }
            // One step of a volume key: Develop's slider when it is open, else the
            // focus. Both keys down: a screenshot, and no step while they are held.
            function volumeStep(dir) {
                if (page.volUpHeld && page.volDownHeld) return
                if (hdrTuner.open) hdrTuner.step(dir)
                else if (page.focusMode === "manual") page.stepFocus(dir)
            }
            function volumePress(dir) {
                if (page.stacking) return              // locked during a stack
                var other = dir > 0 ? page.volDownHeld : page.volUpHeld
                if (dir > 0) page.volUpHeld = true; else page.volDownHeld = true
                if (other) { volumeTimer.stop(); page.pendingStep = 0; page.screenshot(); return }
                page.pendingStep = dir
                volumeTimer.restart()
            }
            function screenshot() {
                var d = new Date()
                function p2(n) { return (n < 10 ? "0" : "") + n }
                var name = "Screenshot_" + d.getFullYear() + p2(d.getMonth() + 1) + p2(d.getDate())
                           + "_" + p2(d.getHours()) + p2(d.getMinutes()) + p2(d.getSeconds()) + ".png"
                var path = StandardPaths.pictures + "/Screenshots/" + name
                // The app grabs its own window: lipstick's screenshot service
                // is unreachable from inside the Sailjail sandbox (D-Bus is
                // filtered; it answered ServiceUnknown), while ~/Pictures is
                // writable. The outcome goes to the engine log ("# ..." lines).
                var ok = viewfinder.saveScreenshot(path)
                if (ok) screenshotFlash.start()             // after the grab, so the flash is not in it
                viewfinder.sendCommand("# screenshot " + (ok ? "ok " : "failed ") + path)
            }
            // Holding a key auto-repeats the step (fast travel along the scale).
            Keys.onVolumeUpPressed:   { event.accepted = true; if (event.isAutoRepeat) page.volumeStep(1); else page.volumePress(1) }
            Keys.onVolumeDownPressed: { event.accepted = true; if (event.isAutoRepeat) page.volumeStep(-1); else page.volumePress(-1) }
            Keys.onReleased: {
                if (event.key === Qt.Key_VolumeUp) { event.accepted = true; page.volUpHeld = false }
                if (event.key === Qt.Key_VolumeDown) { event.accepted = true; page.volDownHeld = false }
            }

            // Exposure state machine (auto / priority / manual), see ExposureLogic.qml.
            ExposureLogic {
                id: exposure
                viewfinder: viewfinder
                imageType: page.shotType
                previewFps: settingsMenu.stackViewfinderFps
                // No exposure change while the loupe moves without a reference
                // (the controller pauses it by itself during a focus search).
                paused: page.loupeGesture && !page.lightRef
            }

            // Standard 1/3-stop ISO and shutter notches, bounded by the sensor
            // capabilities the engine reports (caps); shutter values are
            // nanoseconds. Above the single-exposure ceiling the notches are
            // stacked exposures (Σ), up to 16 s photo-equivalent.
            readonly property var isoSteps: [25,32,40,50,64,80,100,125,160,200,250,320,400,500,640,800,
                                             1000,1250,1600,2000,2500,3200,4000,5000,6400,8000,10000,
                                             12800,16000,20000,25600,32000,40000,51200,64000,80000,102400]
            // Single exposures in 1/3 stops up to the ceiling (1/2 s), then the
            // stacked (Σ) positions: photo-equivalent 1 s .. 8 min, done by
            // adding sub-frames of the ceiling length (docs/UI-NOTES.md).
            readonly property var shutterSteps: [1/8000,1/6400,1/5000,1/4000,1/3200,1/2500,1/2000,1/1600,
                                                 1/1250,1/1000,1/800,1/640,1/500,1/400,1/320,1/250,1/200,
                                                 1/160,1/125,1/100,1/80,1/60,1/50,1/40,1/30,1/25,1/20,1/15,
                                                 1/13,1/10,1/8,1/6,1/5,1/4,0.3,0.4,0.5,0.6,0.8]
            // (0.6 and 0.8 s, ui 163: a phone whose HAL really delivers more
            // than 0.5 s -- the XA2's 0.61 s -- gets them; rebuildModels keeps
            // only the steps up to the phone's single-exposure ceiling.)
            readonly property var stackSteps: [1, 2, 4, 8, 15, 30, 60, 120, 240, 480]
            property var isoModel: isoSteps
            property var shutterModel: shutterSteps.map(function(s) { return Math.round(s * 1e9) })
                                         .concat(stackSteps.map(function(s) { return s * 1e9 }))
            function rebuildModels() {
                var c = viewfinder.caps
                if (!c || !(c.isoMin > 0)) return
                var iso = isoSteps.filter(function(v) { return v >= c.isoMin && v <= c.isoMax })
                if (iso.length === 0 || iso[0] !== c.isoMin) iso.unshift(c.isoMin)
                if (iso[iso.length - 1] !== c.isoMax) iso.push(c.isoMax)
                isoModel = iso
                var sh = shutterSteps.map(function(s) { return Math.round(s * 1e9) })
                            .filter(function(ns) { return ns >= c.expMinNs && ns <= exposure.shutterMaxNs })
                // the Σ speeds only where the camera gives RAW (a stack is a DNG)
                shutterModel = page.rawAvailable ? sh.concat(stackSteps.map(function(s) { return s * 1e9 })) : sh
            }
            Connections { target: viewfinder; onCapsChanged: page.rebuildModels() }
            // The list of the captures: its folders, and each file as the engine writes it.
            Binding { target: captureList; property: "jpgDir"; value: viewfinder.jpgDir }
            Binding { target: captureList; property: "dngDir"; value: viewfinder.dngDir }
            Connections {
                target: viewfinder
                onFileWritten: captureList.fileWritten(kind, path)
                onFileRenamed: captureList.fileRenamed(from, to)
            }

            // Labels. Shutter: "1/125", "0.5", "Σ 2" (stacked, longer than the
            // single-exposure ceiling). Any real value is formatted, so the
            // wheels can show the live intermediate exposure in auto.
            // "1/125", "0.5s", and for stacks "Σ2m (5:12)": the photo-equivalent
            // time, then in brackets the REAL time the shot will take (frames x
            // measured time per frame), since a stack
            // is sub-frames plus the HAL's latency between them. The Σ is drawn
            // 30 % smaller than the digits.
            function timeText(s) {
                if (s < 0.29) return "1/" + Math.round(1 / s)     // up to 1/4 as a fraction
                //: seconds on the shutter wheel; keep it short (about 4 characters)
                if (s < 60) return qsTr("%1s").arg(s < 10 ? (Math.round(s * 10) / 10) : Math.round(s))
                //: minutes on the shutter wheel; keep it short
                if (s < 3600) return qsTr("%1m").arg(Math.round(s / 60))
                //: hours on the shutter wheel; keep it short
                return qsTr("%1h").arg(Math.round(s / 3600))
            }
            function clockText(s) {
                var m = Math.floor(s / 60), r = Math.round(s - m * 60)
                return m + ":" + (r < 10 ? "0" : "") + r
            }
            // Real duration of a stack: frames x (sub-frame + HAL latency).
            function stackSeconds(ns) {
                var frames = Math.ceil(ns / exposure.shutterMaxNs)
                return frames * (exposure.shutterMaxNs / 1e9 + settingsMenu.frameLatencyMs / 1000)
            }
            // The wheel's three parts for a speed: the value ("2m"), the small
            // Σ before it for a stack, and under it the real shot time "(2:48)".
            function shutterLabel(ns) { return timeText(ns / 1e9) }
            function shutterPrefix(ns) { return exposure.isStacked(ns) ? "\u03a3" : "" }
            function shutterSub(ns) { return exposure.isStacked(ns) ? "(" + clockText(stackSeconds(ns)) + ")" : "" }
            function isoLabel(v) { return String(Math.round(v)) }
            function evLabel(steps) {
                var v = steps * (viewfinder.caps.evStep ? viewfinder.caps.evStep : 1/3)
                return (v > 0 ? "+" : "") + Number(v).toFixed(1)
            }
            // EV wheel notches: the HAL's compensation steps within its range.
            property var evModel: {
                var c = viewfinder.caps, m = []
                var lo = (c && c.evMin !== undefined) ? c.evMin : -6
                var hi = (c && c.evMax !== undefined) ? c.evMax : 6
                for (var i = lo; i <= hi; ++i) m.push(i)
                return m
            }
            // Digital zoom (crop region on the preview AND the photo -- the
            // JPEG; a RAW stays full-frame). Bounded by caps.zoomMax. Kept
            // over a restart of the engine, back to 1 on another camera
            // (onCameraIdChanged).
            property real zoomValue: 1.0
            readonly property real zoomMax: viewfinder.caps.zoomMax > 1 ? viewfinder.caps.zoomMax : 1
            function applyZoom() { if (viewfinder.running) viewfinder.sendCommand("vw zoom " + zoomValue.toFixed(2)) }
            onZoomValueChanged: applyZoom()
            // The zoom buttons (the centre + and - of the deck): a tap steps by
            // 0.25, a double tap within 0.15 s goes to the end (max / x1, see
            // zoomTap), and a HOLD zooms
            // progressively:
            //  - by proportion, not by addition: as long from x1 to x2 as from x2
            //    to x4 -- how a magnification is seen (as the focus moves in
            //    diopters, not metres);
            //  - slowly at first, to aim, faster the longer the hold: half a
            //    doubling per second at the start, two after 2 s. On the JP2
            //    (x4 = two doublings) the whole range takes ~1.8 s of zooming
            //    (after the ~0.4 s it takes the press to count as a hold).
            // A new value goes out every 66 ms at most (~15 per second): enough
            // for a smooth zoom, without flooding the camera with requests.
            readonly property real zoomTapStep: 0.25
            // A double tap (to the max with +, back to x1 with -) is told apart
            // here, with its own window of 0.15 s: the system's (~0.4 s) took
            // two deliberate taps for a double tap and jumped to the end. Two
            // taps further apart are two steps.
            readonly property int zoomDoubleTapMs: 150
            property double zoomLastTap: 0
            property int zoomLastDir: 0
            function zoomTap(dir) {
                var now = Date.now()
                if (dir === zoomLastDir && now - zoomLastTap <= zoomDoubleTapMs) {
                    zoomValue = dir > 0 ? zoomMax : 1.0              // a double tap: to the end
                    zoomLastTap = 0
                } else {
                    zoomValue = dir > 0 ? Math.min(zoomMax, zoomValue + zoomTapStep)
                                        : Math.max(1.0, zoomValue - zoomTapStep)
                    zoomLastTap = now
                }
                zoomLastDir = dir
            }
            property int zoomHoldDir: 0                 // +1 in, -1 out, 0 not held
            property double zoomHoldStart: 0
            property double zoomHoldLast: 0
            function zoomHoldBegin(dir) {
                zoomHoldDir = dir; zoomHoldStart = zoomHoldLast = Date.now(); zoomHoldTimer.start()
            }
            function zoomHoldEnd() { zoomHoldDir = 0; zoomHoldTimer.stop() }
            Timer {
                id: zoomHoldTimer
                interval: 66; repeat: true
                onTriggered: {
                    var now = Date.now(), t = (now - page.zoomHoldStart) / 1000, dt = (now - page.zoomHoldLast) / 1000
                    page.zoomHoldLast = now
                    var rate = 0.5 + Math.min(1.5, 0.75 * t)            // doublings per second
                    var z = page.zoomValue * Math.pow(2, page.zoomHoldDir * rate * dt)
                    z = Math.max(1.0, Math.min(page.zoomMax, z))
                    if (z !== page.zoomValue) page.zoomValue = z
                    if (z <= 1.0 || z >= page.zoomMax) page.zoomHoldEnd()   // at a stop
                }
            }
            // Focus loupe (unpinch): the preview only, never the photo (see
            // "Coordinates"). A red frame marks focus-check mode. While a finger
            // moves it the exposure does not change (unless a light reference
            // circle measures a spot: a tap in the loupe meters there, precisely).
            property real loupe: 1.0
            readonly property bool loupeOpen: page.loupe > 1.01
            // A double tap in the loupe closes it (back to the zoom in force,
            // not to x1). So that its first tap does not move the focus point,
            // a single tap IN THE LOUPE waits loupeTapMs before it acts: a
            // second tap within that time closes the loupe instead. Outside
            // the loupe a tap acts at once, and a double tap does nothing more.
            readonly property int loupeTapMs: 300
            property real pendingTapX: 0
            property real pendingTapY: 0
            Timer {
                id: loupeTapTimer
                interval: page.loupeTapMs
                onTriggered: page.tapAt(page.pendingTapX, page.pendingTapY)
            }
            function viewfinderTap(px, py) {
                if (!page.loupeOpen) { page.tapAt(px, py); return }
                if (loupeTapTimer.running) { loupeTapTimer.stop(); page.loupe = 1; return }   // the second tap
                page.pendingTapX = px; page.pendingTapY = py
                loupeTapTimer.restart()
            }
            // A loupe closed any other way (a pinch, a restart) drops a waiting
            // tap: its point was taken in the loupe's coordinates.
            onLoupeOpenChanged: if (!loupeOpen) loupeTapTimer.stop()
            onLoupeChanged: viewfinder.sendCommand("vw loupe " + page.loupe.toFixed(3))
            // Rule-of-thirds grid: the menu's Grid column owns it (persisted there).
            readonly property bool gridOn: settingsMenu.gridOn
            property bool levelOn: false                  // the level (notch button)
            // The accelerometer, optional (LevelSensor.qml): roll and pitch.
            Loader {
                id: levelLoader
                source: "LevelSensor.qml"
                onLoaded: item.active = Qt.binding(function() { return page.levelOn && Qt.application.active })
            }
            readonly property bool levelAvailable: levelLoader.status === Loader.Ready
            // A long press on "level" with the phone held upright records the
            // sensor's reading as the zero (ui 175).
            // The sensor runs only while the level is on: it is switched on first
            // and the reading taken 0.8 s later (the filter settled).
            function zeroLevel() {
                if (!levelAvailable) return
                levelOn = true
                levelZeroTimer.restart()
            }
            Timer {
                id: levelZeroTimer
                interval: 800
                onTriggered: {
                    var it = levelLoader.item
                    if (it && it.valid) { settingsMenu.setLevelZero(it.roll, it.pitch); page.fineText = qsTr("level zeroed here") }
                    else page.fineText = qsTr("level: no reading")
                    page.fineShown = "warmth"; fineTimer.interval = 2500; fineTimer.restart()
                }
            }
            // Diagnostics (ui 172): two seconds after the level is switched on,
            // one line in the log says whether QtSensors loaded and whether the
            // accelerometer delivers (the XA2 showed no level: this tells why).
            Timer {
                id: levelDiag
                interval: 2000
                onTriggered: {
                    var it = levelLoader.item
                    viewfinder.sendCommand("# level: loader " + (levelLoader.status === Loader.Ready ? "ready" : levelLoader.status === Loader.Error ? "ERROR" : "status " + levelLoader.status)
                                           + (it ? ", " + it.readings + " readings in 2 s, valid " + it.valid + ", roll " + it.roll.toFixed(1) + " pitch " + it.pitch.toFixed(1) : ", no sensor item"))
                }
            }
            onLevelOnChanged: if (levelOn) levelDiag.restart()
            // The phone's physical rotation (gravity), for the photos' orientation:
            // whatever the OS does with its screen, a photo comes out upright on
            // the ground. Sent to the engine when it changes; it reads it at each
            // shot. Optional (QtSensors): without it, the sensor mounting only.
            Loader {
                id: orientLoader
                source: "OrientationSensor.qml"
                onLoaded: item.active = Qt.binding(function() { return Qt.application.active })
            }
            Connections {
                target: orientLoader.item
                onDegreesChanged: if (viewfinder.running) viewfinder.sendCommand("orient " + orientLoader.item.degrees)
            }
            // A scene mode hands AE/AWB/AF to the HAL: the atomic controls grey
            // out -- except FACE_PRIORITY (1), which Camera2 defines as keeping
            // the AE/AWB/AF modes the app set.
            readonly property bool sceneOn: settingsMenu.showScenes && settingsMenu.sceneMode > 1
                                            && settingsMenu.sceneAvailable.indexOf(settingsMenu.sceneMode) >= 0
            onSceneOnChanged: { viewfinder.sendCommand("fc scene " + (sceneOn ? "on" : "off")); if (sceneOn) exposure.stopSpot() }

            // ---- The flash makes everything automatic (0.3.8) ----
            //
            // Why: the flash needs the camera's own automatic exposure. It
            // meters with a pre-flash, then fires with the photo, and the
            // focus is the camera's too. With a manual pair (the user's, or a
            // sun's) there is nothing to meter: "on" fires a single flash with
            // the shot, "auto" does not fire at all -- the photos taken with
            // the flash on in manual (13 Nov) had neither the double flash nor
            // a focus before it.
            //
            // What: while the flash is "on" or "auto" on a camera that has
            // one (settingsMenu.flashAuto; the torch is a light, not a flash,
            // and changes nothing):
            //   - the exposure goes automatic (the sun is removed; the EV
            //     compensation stays, it is part of automatic), the focus
            //     goes to the camera's own (auto);
            //   - the manual controls (ISO, speed, FOCUS) are greyed; a touch
            //     on them, or on the viewfinder (tap: focus, hold: exposure
            //     point), says "Flash is activated: full auto.";
            //   - what was manual is remembered and comes back when the flash
            //     goes off (or the camera has none): the ISO and speed through
            //     the same restore as after an engine restart (which also
            //     carries them to another camera), the focus mode and its
            //     distance.
            // The state change is applied 250 ms after the flash state settles
            // (flashSettleTimer), so that a camera switch passing through a
            // camera without a flash does not flip back and forth.
            // ---- A camera without focus (0.3.8) ----
            //
            // The JP2's selfie camera has a fixed lens: its closest focus is
            // 0 diopters (Camera2's LENS_INFO_MINIMUM_FOCUS_DISTANCE: 0 means
            // "fixed focus") and its only AF mode is "off". A manual focus, a
            // search or a distance mean nothing there. So on such a camera the
            // focus is the automatic one, the FOCUS button says "fixed" and is
            // greyed. (Any change of camera starts in automatic focus, patch
            // 0649: onCameraIdChanged; fixedSavedManual only covers the caps
            // of the same camera arriving late.)
            // (Unknown caps -- before the first ones -- count as "has a focus".)
            readonly property bool fixedFocus: viewfinder.caps.min_focus_diopters !== undefined && viewfinder.caps.min_focus_diopters <= 0
            property bool fixedSavedManual: false
            onFixedFocusChanged: {
                if (fixedFocus) {
                    if (page.focusMode === "manual") { fixedSavedManual = true; page.focusMode = "cont" }
                } else if (fixedSavedManual) {
                    fixedSavedManual = false
                    // still not the time for a manual focus (scene, flash): it waits with them
                    if (page.flashAuto) { if (page.flashSaved) page.flashSaved.focusManual = true }
                    else if (!page.sceneOn) page.focusMode = "manual"
                }
            }

            readonly property bool flashAuto: settingsMenu.flashAuto
            readonly property bool controlsLocked: sceneOn || flashAuto
            property bool flashApplied: false          // the state the interface is in
            property var flashSaved: null              // what was manual before the flash
            Timer { id: flashSettleTimer; interval: 250; onTriggered: page.settleFlash() }
            onFlashAutoChanged: flashSettleTimer.restart()
            function flashNotice(text) { page.noticeText = text; noticeTimer.restart() }
            function flashLockedNotice() { flashNotice(qsTr("Flash is activated: full auto.")) }
            function settleFlash() {
                if (flashAuto === flashApplied) return
                flashApplied = flashAuto
                if (flashAuto) goFullAuto(); else backToManual()
            }
            function goFullAuto() {
                var expManual = exposure.kIsoManual || exposure.kShutterManual
                var focusManual = page.focusMode === "manual"
                var sun = page.lightShown
                // exposure.k*: the interface's copy of the engine's state, kept
                // at every change; taken now, before the automatic is sent.
                flashSaved = { expManual: expManual, isoManual: exposure.kIsoManual, iso: exposure.kIso,
                               shutterManual: exposure.kShutterManual, shutterNs: exposure.kShutterNs,
                               camera: exposure.kCamera, aperture: exposure.kAperture,
                               focusManual: focusManual, diopters: page.keptDiopters, focusCamera: viewfinder.cameraId }
                if (expManual || sun) {
                    var ev = exposure.kEv
                    page.backToAuto()                     // exposure automatic (EV 0), the sun removed
                    if (ev !== 0) exposure.setEv(ev)      // the compensation stays
                }
                if (focusManual) page.focusMode = "cont"  // "fc mode cont" goes with it (onFocusModeChanged)
                if (expManual || focusManual || sun) flashNotice(qsTr("Toggling to full auto."))
            }
            function backToManual() {
                var s = flashSaved
                flashSaved = null
                if (!s) return
                if (s.expManual) {
                    // The values as they were, then the restore an engine restart
                    // uses (it scales them if the camera is another one). The EV
                    // is left as it is now: it may have changed during the flash.
                    exposure.kIsoManual = s.isoManual; exposure.kIso = s.iso
                    exposure.kShutterManual = s.shutterManual; exposure.kShutterNs = s.shutterNs
                    exposure.kCamera = s.camera; exposure.kAperture = s.aperture
                    exposure.restore()
                }
                if (s.focusManual && page.fixedFocus) page.fixedSavedManual = true   // back with a camera that has a focus
                else if (s.focusManual && !page.sceneOn) {
                    page.focusMode = "manual"
                    if (s.diopters >= 0 && s.focusCamera === viewfinder.cameraId)
                        viewfinder.sendCommand("fc distance " + s.diopters.toFixed(3))   // the distance as it was (another camera: its own, afresh)
                }
            }
            // A stacked exposure (Σ) is a RAW-only feature: the TYPE button is
            // forced to raw and greyed while a Σ speed is selected (a JPEG of a
            // many-frame stack is not meaningful). Remember the type to restore.
            readonly property bool stackSelected: exposure.stackChosen   // stable across an engine restart (ExposureLogic)
            property string typeBeforeStack: "jpg"
            onStackSelectedChanged: {
                if (stackSelected) { if (imageType !== "raw") { typeBeforeStack = imageType; imageType = "raw" } }
                else if (imageType === "raw" && typeBeforeStack !== "raw") imageType = typeBeforeStack
            }
            // The HAL's camera ids, remembered from the first caps line (a
            // restart on another camera reports the same list), with their
            // facings; and the last back camera, to return to from the front.
            // The list is also kept in rawfish-ir.conf (knownCameras,
            // knownFacing): when no session has opened yet (a camera that
            // refuses its streams), a switch takes the list of an earlier
            // start instead of guessing ids. It guessed "0","1","2" and went
            // to a camera the Xperia XA2 does not have ("unknown camera id",
            // log of 24 Nov 2026).
            property var cameraIds: []
            property var cameraFacing: []
            property string lastBackCamera: ""
            function loadKnownCameras() {
                if (page.cameraIds.length > 0) return
                var ids = String(viewfinder.setting("knownCameras", "")).trim()
                var fc = String(viewfinder.setting("knownFacing", "")).trim()
                if (ids === "") return
                page.cameraIds = ids.split(" ")
                page.cameraFacing = fc !== "" ? fc.split(" ") : []
            }
            function saveKnownCameras() {
                var ids = page.cameraIds.join(" "), fc = page.cameraFacing.join(" ")
                if (String(viewfinder.setting("knownCameras", "")) !== ids) viewfinder.setSetting("knownCameras", ids)
                if (String(viewfinder.setting("knownFacing", "")) !== fc) viewfinder.setSetting("knownFacing", fc)
            }
            function switchCamera(longPress) {
                page.loadKnownCameras()
                // no list at all (the first start, before any session opened):
                // the back and the front camera, the two every phone has
                var ids = page.cameraIds.length > 0 ? page.cameraIds : ["0","1"]
                var fc = page.cameraFacing
                if (fc.length !== ids.length) {                       // no facings: cycle all
                    viewfinder.cameraId = ids[(ids.indexOf(viewfinder.cameraId)+1) % ids.length]
                    return
                }
                var backs = [], fronts = [], i
                for (i = 0; i < ids.length; i++) { if (fc[i] === "front") fronts.push(ids[i]); else backs.push(ids[i]) }
                var cur = viewfinder.cameraId
                var onFront = fronts.indexOf(cur) >= 0
                if (onFront) {                                        // back to the last back camera
                    if (longPress) return
                    viewfinder.cameraId = backs.indexOf(page.lastBackCamera) >= 0 ? page.lastBackCamera : (backs.length > 0 ? backs[0] : cur)
                    return
                }
                page.lastBackCamera = cur
                if (longPress || (backs.length === 1 && fronts.length > 0)) {   // the front one
                    if (fronts.length > 0) viewfinder.cameraId = fronts[0]
                    return
                }
                if (backs.length > 1) viewfinder.cameraId = backs[(backs.indexOf(cur)+1) % backs.length]
            }
            // The Rolapoid turned on (patch 0699) goes to the back wide camera
            // (the JP2's 18 mm), not zoomed (patch 0707): its square keeps
            // only the middle of the frame. Nothing moves on the
            // front camera, on a phone without a wide one (or never opened:
            // the focal lengths come from noteCamera's list), or while a
            // photo is taken or computed. Its photos are JPGs only (TYPE is
            // greyed): the JP2's 18 mm gives no RAW.
            // Turned off (patch 0703), the camera
            // and the zoom of before come back (rolapoidBack), unless another
            // camera was chosen meanwhile.
            property var rolapoidBefore: null           // { camera, zoom, wide }: before it, and where it went
            readonly property bool cameraBusy: page.stacking || viewfinder.processing
            onCameraBusyChanged: if (!cameraBusy && !settingsMenu.rolapoidOn) rolapoidBack()   // turned off during a photo
            function wideCamera() {
                var list = []
                try { list = JSON.parse(wbConf.cameras) } catch (e) { list = [] }
                if (!Array.isArray(list)) return ""
                var wide = null, here = null
                for (var i = 0; i < list.length; ++i) {
                    if (list[i].id === viewfinder.cameraId) here = list[i]
                    if (list[i].facing !== "front" && list[i].mm > 0 && list[i].mm < 22 && (!wide || list[i].mm < wide.mm)) wide = list[i]
                }
                return wide && here && here.facing !== "front" ? wide.id : ""
            }
            function rolapoidFrame() {
                if (page.cameraBusy) return
                var id = page.wideCamera()
                if (id === "") return
                // (off then on again during a photo: what was kept still holds)
                if (!page.rolapoidBefore) page.rolapoidBefore = { camera: viewfinder.cameraId, zoom: page.zoomValue, wide: id }
                viewfinder.sendCommand("# rolapoid: camera " + id + ", no zoom")
                if (viewfinder.cameraId !== id)
                    viewfinder.cameraId = id                  // restarts the engine; the zoom back to 1
                page.zoomValue = 1
            }
            function rolapoidBack() {
                var b = page.rolapoidBefore
                if (!b || page.cameraBusy) return             // busy: when the photo is done (onCameraBusyChanged)
                page.rolapoidBefore = null
                if (viewfinder.cameraId !== b.wide) return    // another camera chosen: it stays
                viewfinder.sendCommand("# rolapoid off: back to camera " + b.camera + ", zoom " + b.zoom.toFixed(2))
                viewfinder.cameraId = b.camera
                page.zoomValue = b.zoom
            }
            // Each camera's white (Settings page; wbConf): at each camera
            // open the engine gives the device profile's default ("wbbase");
            // the first time a camera opens, that default becomes its setting
            // (so the page shows it), and the setting is sent back
            // ("colourfix base W T": our JPG, the viewfinder, the DNG's
            // as-shot white; the camera's automatic white keeps running).
            // The interface's own warmth and tint shifts (the +/- buttons)
            // start from zero on top of it.
            // (From the event the engine is up, even before its first frame.)
            // Not set (the Settings page's reset): the profile's default
            // ("colourfix base off"), seeded again at the camera's next open.
            // Read through a new ConfigurationGroup each time: it opens the
            // settings file afresh, where wbConf may keep what it read
            // earlier if it missed the news of an edit made in Settings.
            Component {
                id: wbFresh
                ConfigurationGroup { path: "/apps/rawfish-ir/wb" }
            }
            function sendCameraWhite(id) {
                if (id === "") return
                wbConf.sync()                                  // our own writes first (the default just seeded)
                var c = wbFresh.createObject(page)
                var set = c.value("set_" + id, false) === true, edited = String(c.value("edited_" + id, "never"))
                var w = Math.max(-50, Math.min(50, Number(c.value("warmth_" + id, 0)) || 0))
                var t = Math.max(-50, Math.min(50, Number(c.value("tint_" + id, 0)) || 0))
                if (!set) { w = Number(c.value("default_warmth_" + id, 0)) || 0; t = Number(c.value("default_tint_" + id, 0)) || 0 }
                c.destroy()
                // The white's base (rawfish-ir.conf [camera_N], by hand; patch
                // 0689): what 0 on the sliders means, added to them.
                var bw = settingsMenu.whiteBase(id, "whiteBaseWarmer"), bt = settingsMenu.whiteBase(id, "whiteBaseMoreMagenta")
                if (bw !== 0 || bt !== 0) {
                    viewfinder.sendCommand("# camera white: camera " + id + ", base from rawfish-ir.conf: warmth " + bw + ", tint " + bt)
                    w = Math.max(-50, Math.min(50, w + bw)); t = Math.max(-50, Math.min(50, t + bt))
                    viewfinder.sendCommand("colourfix base " + Math.round(w) + " " + Math.round(t))
                    return
                }
                viewfinder.sendCommand("# camera white: camera " + id + (set ? ", warmth " + w + ", tint " + t : ", the profile's default")
                                       + "; last edit in Settings: " + edited)
                viewfinder.sendCommand("colourfix base " + (set ? Math.round(w) + " " + Math.round(t) : "off"))
            }
            Connections {
                target: viewfinder
                onWbBaseDefault: {
                    // the profile's default, kept for the Settings page's
                    // "Back to the camera's default" (it shows these values)
                    wbConf.setValue("default_warmth_" + camera, warmth)
                    wbConf.setValue("default_tint_" + camera, tint)
                    if (!wbConf.value("set_" + camera, false)) {
                        wbConf.setValue("warmth_" + camera, warmth)
                        wbConf.setValue("tint_" + camera, tint)
                        wbConf.setValue("set_" + camera, true)
                    }
                    page.sendCameraWhite(camera)
                }
            }
            // Back on the gallery: captures may have been deleted or copied meanwhile.
            Connections {
                target: Qt.application
                onActiveChanged: if (Qt.application.active && switcher.currentIndex === 0) captureList.refresh()
            }
            // Settings changed while the app was away: sent again on return.
            Connections {
                target: Qt.application
                onActiveChanged: if (Qt.application.active && viewfinder.running) {
                    page.sendCameraWhite(viewfinder.cameraId)
                    settingsMenu.viewLookUpdate()          // rolapoid.conf may have been edited
                }
            }
            // The open camera in the Settings page's list (its facing and
            // focal length, for the page to name it).
            function noteCamera() {
                var id = viewfinder.cameraId, i = page.cameraIds.indexOf(id)
                if (id === "" || !(viewfinder.caps.focalEq > 0)) return
                var facing = i >= 0 && page.cameraFacing.length > i ? page.cameraFacing[i] : "back"
                var mm = Math.round(viewfinder.caps.focalEq), list = []
                try { list = JSON.parse(wbConf.cameras) } catch (e) { list = [] }
                if (!Array.isArray(list)) list = []
                for (var k = 0; k < list.length; ++k)
                    if (list[k].id === id) {
                        if (list[k].facing === facing && list[k].mm === mm) return
                        list.splice(k, 1); break
                    }
                list.push({ id: id, facing: facing, mm: mm })
                list.sort(function(a, b) { return Number(a.id) - Number(b.id) })
                wbConf.cameras = JSON.stringify(list)
            }
            Connections {
                target: viewfinder
                onCapsChanged: {
                    if (viewfinder.caps.cameras && viewfinder.caps.cameras.length > 0) {
                        page.cameraIds = viewfinder.caps.cameras
                        page.cameraFacing = viewfinder.caps.facing ? viewfinder.caps.facing : []
                        page.saveKnownCameras()
                    }
                    page.noteCamera()
                    page.applyAidThresholds()
                    if (page.pendingRestore && viewfinder.running) page.restoreAtCaps()
                    // The caps line is on stdout, not in the engine's log: echo
                    // the parts worth having there (sizes, scenes, thresholds).
                    viewfinder.sendCommand("# caps jpeg_sizes=" + viewfinder.caps.jpegSizes
                                           + " scene_modes=" + viewfinder.caps.sceneModes
                                           + " peak_edge=" + viewfinder.caps.peakEdge + " peak_width=" + viewfinder.caps.peakWidth
                                           + " focal_mm=" + viewfinder.caps.focalMm + " focal_eq=" + viewfinder.caps.focalEq
                                           + " raw=" + viewfinder.caps.rawW + "x" + viewfinder.caps.rawH
                                           + " yuv_stream=" + (viewfinder.caps.yuvStream || "?"))   // e.g. 6560x4928/2: the stream, averaged by 2
                }
                // Another camera: its own size, the one last in force on it
                // (SettingsMenu.captureSizeMap; none: its default), with no
                // restart of its own -- this handler runs inside the camera
                // change, before the engine restarts, so the engine starts
                // with it directly. Its caps then settle the format's size,
                // restarting only if that size is not offered any more. (Up
                // to 0.3.7 the size was forgotten here: a 50 MP chosen on
                // camera 0 was lost on a visit to another camera. Up to ui 156
                // setSize("") restarted a second time: two starts per switch.)
                // Another camera starts in automatic focus (patch 0649): a
                // manual focus is not carried, since a distance does not mean
                // the same on another lens (their calibrations are not
                // reliable enough), and a fixed lens's saved one is dropped.
                // It starts without zoom too (patch 0679): the factor chosen
                // framed the other lens's picture. Set here, before the new
                // engine asks for it (applyZoom, onRunningChanged).
                onCameraIdChanged: {
                    page.zoomHoldEnd()                   // a zoom button still held stops
                    page.wbHoldEnd()                     // and a white balance one
                    page.zoomValue = 1.0
                    page.fixedSavedManual = false
                    if (page.flashSaved) page.flashSaved.focusManual = false
                    page.keptDiopters = -1
                    if (page.focusMode !== "cont") page.focusMode = "cont"
                    var sz = settingsMenu.sizeForCamera(viewfinder.cameraId)
                    settingsMenu.captureSize = sz; settingsMenu.save("captureSize", sz)
                    if (sz === "") viewfinder.captureSize = Qt.size(0, 0)
                    else { var p = sz.split("x"); viewfinder.captureSize = Qt.size(Number(p[0]), Number(p[1])) }
                }
            }
            // Zebra: in jpg, a level of the viewfinder (what the JPEG will
            // hold). In raw (0.3.8), the RAW's own clipping: the engine's RAW
            // meter measures the share of what is shown at the RAW zebra level
            // (zebra_raw), and the item stripes that share of the viewfinder's
            // brightest pixels: fully where two channels or three are lost,
            // lightly where one alone (mostly the green). Until then a viewfinder level stood for the
            // RAW (253, any channel), which the RAW's latitude does not
            // follow: a white wall the RAW held was striped (14 Nov). Peaking
            // uses the device's edge threshold.
            function applyAidThresholds() {
                var c = viewfinder.caps
                var pk = (200 - settingsMenu.peakingStrength) / 100, zb = settingsMenu.zebraStrength / 100   // 1 at 100 %
                viewfinder.peakEdge = Math.round((c.peakEdge > 0 ? c.peakEdge : 40) * pk)
                viewfinder.peakWidth = c.peakWidth > 0 ? c.peakWidth : 2
                // jpg: the strength scales the headroom (255 - level): 130 % stripes
                // earlier (it went the other way until patch 0737).
                var level = c.zebraJpeg > 0 ? c.zebraJpeg : 250
                viewfinder.zebraLevel = Math.round(255 - (255 - level) * zb)
                // JPEG: a pixel is striped when it comes out white (luminance),
                // unless rawfish-ir.conf asks for the channel test.
                viewfinder.zebraLuma = settingsMenu.zebraJpegMode !== "channel"
                // raw: the RAW's measured share; the strength scales it
                viewfinder.zebraRawShare = page.shotType === "raw"
                viewfinder.zebraShareScale = zb
            }
            onImageTypeChanged: {
                viewfinder.sendCommand("# type: " + imageType)   // logged: a type that changes by itself is a bug to see
                applyAidThresholds()
            }
            // Exclusive streams: the session follows the type; an HDR photo
            // is made from RAW frames.
            readonly property bool rawSessionWanted: imageType === "raw" || settingsMenu.hdrOn
            onRawSessionWantedChanged: viewfinder.rawSession = rawSessionWanted

            // Build and send the capture command from the exposure state: in
            // full auto the engine's AE (with the EV wheel's compensation)
            // exposes the photo; otherwise the pair the preview is showing.
            // The shutter: self-timer first (menu), then one capture, or the
            // bracketing burst (3 frames at -N, 0, +N stops, every frame a real
            // exposure around the current pair; in full auto the live pair is
            // the centre). Stacked speeds and RAW+bracket are sent as is.
            property int countdown: 0
            // During a stacked exposure the screen stays on (Jolla Camera does
            // this for video): the display is black with the progress, which
            // costs little on an OLED, and the user always sees the shot is
            // still running instead of a dark phone that might be touched.
            // The viewfinder too, while used: until rawfish-ir.conf
            // screenOnMinutes (default 5) without a touch.
            DisplayBlanking { preventBlanking: page.stacking || viewfinder.keepScreenOn }

            // A running stack: frames done / total, for the overlay.
            property int stackFrame: 0
            property int stackTotal: 0
            property int stackElapsedMs: 0
            readonly property bool stacking: viewfinder.stacking
            Timer {
                id: selfTimer
                interval: 1000; repeat: true
                onTriggered: { page.countdown--; if (page.countdown <= 0) { stop(); page.shoot() } }
            }
            function capture() {
                // A press still waits for its photo (the one before is being
                // made): this one is ignored, no vibration (patch 0755).
                if (viewfinder.shotWaiting || hdrTuner.open) return
                if (settingsMenu.timerSec > 0 && page.countdown === 0) {
                    page.countdown = settingsMenu.timerSec
                    selfTimer.restart()
                    return
                }
                page.shoot()
            }
            // A press of the shutter: the controller decides what it becomes
            // (sailfish/ctl_shoot.c, step 6) -- the held pair with the photo,
            // the manual distance, a stack for a Σ speed, a burst or three
            // shots for a bracket -- from the settings sent here.
            function shoot() {
                if (viewfinder.shotWaiting || hdrTuner.open) return      // (at the end of the timer's countdown too)
                // The release: a short vibration as the capture starts (at the
                // press, or at the end of the timer's countdown); the white flash
                // comes later, when the photo is taken and the phone may move.
                if (settingsMenu.vibrateShutterMs > 0) shutterFeedback.start()
                // Our own JPEG (type=yuv) is one photo: a bracket in jpg goes to the
                // camera's JPEG (type=jpg), whose stream the session holds as soon
                // as a bracket is chosen (see sessionStreams). Since 0.2.0 the
                // bracket was sent with type=yuv, which ignores it: one photo came
                // out instead of three.
                // HDR (hdr=1): our JPG as without it, then at once RAW frames, merged
                // (android/hdrmerge.h) and developed into an HDR JPG; the merged RAW is
                // kept too, as a DNG of the same name, for the gallery's Develop. burst=1: the
                // frames asked of the camera at once (one by one where it does not follow).
                var isRaw = (page.shotType === "raw"), hdr = settingsMenu.hdrOn
                var isYuv = (page.shotType === "jpg" && (page.ownJpeg || hdr) && settingsMenu.effBracket === "off")
                // its look: the mean of Develop's Saves on HDR photos, rawfish-ir.conf's
                // [develop] counting as three of them (sailfish/devvalues.h)
                if (hdr && isYuv) viewfinder.sendCommand(hdrTuner.lookCommand(hdrTuner.configured(), true))
                viewfinder.sendCommand("sh name=" + viewfinder.capturePrefix
                                       + " type=" + (isRaw ? "raw" : isYuv ? "yuv" : "jpg") + (hdr ? " hdr=1 burst=1" : "")
                                       + " q=" + settingsMenu.effQuality
                                       + settingsMenu.photoProcessingFields()
                                       + settingsMenu.bracketFields()
                                       // JPG + DNG with a bracket: the JPEG series, then the DNGs
                                       + (!isRaw && !isYuv && settingsMenu.effBracket !== "off" && page.dngWithJpg ? " dng=1" : "")
                                       // A flash fires on one frame: with "on" or "auto" our JPG is
                                       // one frame, whatever the Frames column says (a merge of
                                       // flashed and unflashed frames would be a mess).
                                       + (isYuv ? settingsMenu.yuvMergeFields(settingsMenu.flashAuto)
                                                + " colour=" + settingsMenu.yuvColour
                                                  + " median=" + settingsMenu.yuvMedian + settingsMenu.yuvLumaField()
                                                  + " sharpen=" + settingsMenu.yuvSharpen
                                                  + (hdr || page.dngWithJpg ? " dng=1" : "")
                                                  + (settingsMenu.rolapoidOn && settingsMenu.rolapoidKeepOriginal ? " plain=1" : "") : ""))
            }

            // --- Gallery: the first item of the switcher strip (below), as in
            // Jolla Camera: the camera is the second; a left-to-right swipe
            // anywhere on the camera slides to the gallery, and from the
            // newest capture a right-to-left swipe slides back, all in one
            // continuous movement under the finger. The camera stays running
            // under the gallery so coming back is instant. The gallery's
            // dismiss button comes back through returnToCaptureMode(). ---
            function returnToCaptureMode() { switcher.currentIndex = 1 }
            // The switcher: [ gallery | camera ], Silica's PagedView, no wrap,
            // opening on the camera. Nested with the gallery's own PagedView, a
            // swipe past the newest capture carries on into the camera (and
            // back) in one gesture. Off while a horizontal drag means something
            // else on the camera (loupe pan, menu, a stack) or the gallery's
            // picture is zoomed / a video plays.
            PagedView {
                id: switcher
                anchors.fill: parent
                wrapMode: PagedView.NoWrap
                currentIndex: 1
                // A sideways drag must cover ~1 cm before the strip takes it:
                // a slanting downward swipe on the viewfinder reaches the menu's
                // ~0.5 cm first (swipeArea then keeps it), a flat one becomes
                // the strip's, which then follows the finger to the gallery.
                dragThreshold: Math.round(10 * page.deckMm)
                interactive: !page.loupeOpen && !page.stacking && !settingsMenu.open && !filtersPanel.open && !hdrTuner.open
                             && !(galleryLoader.item && galleryLoader.item.positionLocked)
                // Leaving the camera for the gallery: the gallery is put on the
                // newest capture before it shows (Jolla's _positionViewAtBeginning).
                onMovingChanged: if (moving && currentIndex === 1) {
                    if (galleryLoader.item) galleryLoader.item.toNewest()
                    captureList.refresh()                // files copied or deleted elsewhere since
                }
                // The gallery reached once: its swipe handle is not shown any
                // more (rawfish-ir.conf galleryHintSeen=0 brings it back).
                onCurrentIndexChanged: if (currentIndex === 0 && !settingsMenu.galleryHintSeen) {
                    settingsMenu.galleryHintSeen = true
                    settingsMenu.save("galleryHintSeen", 1)
                }
                model: VisualItemModel {
                    Item {
                        id: galleryItem
                        width: page.width; height: page.height
                        Rectangle { anchors.fill: parent; color: "black" }
                        // The gallery gets the camera's item (its folders) AT
                        // creation, not after: given later, the folder models
                        // were created on an empty folder and only filled at the
                        // next new file -- the gallery said "No captures yet"
                        // until a photo was taken (ui 142-145).
                        Loader {
                            id: galleryLoader
                            anchors.fill: parent
                            asynchronous: true
                            Component.onCompleted: setSource("GalleryView.qml", { viewfinder: viewfinder, cameraPage: page, editor: hdrTuner, captures: captureList })
                        }
                    }
                    Item {
                        id: cameraContent
                        width: page.width; height: page.height
                        // black behind a viewfinder narrower than the screen
                        Rectangle { anchors.fill: parent; color: "black"; z: -1 }

            // --- Top band: zebra, peak (left), level, AE (right). Black, so the
            //     words are always readable; the viewfinder starts under it. ---
            Rectangle {
                id: notchBand
                color: "black"
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                height: page.portrait ? page.notchHeight : 0
                // The empty centre for the cutout; none without a notch: the four
                // words then spread evenly over the width.
                property real notchGap: page.noCutout ? 0 : width * 0.40   // ui 164: 0.28 put peak and level at the JP2's notch edges

                Row {
                    anchors.left: parent.left
                    width: (parent.width - parent.notchGap) / 2
                    height: parent.height
                    visible: page.portrait
                    Repeater {
                        model: [ qsTr("zebra"), qsTr("peak") ]
                        Item {
                            width: parent.width / 2; height: parent.height
                            readonly property bool on: index === 0 ? viewfinder.zebra : viewfinder.peaking
                            Label {
                                anchors.centerIn: parent; text: modelData
                                font.pixelSize: Theme.fontSizeExtraSmall
                                color: aidTap.pressed ? Theme.highlightColor : app.uiTextColor
                                font.bold: parent.on              // bold = active
                                opacity: parent.on ? 1.0 : Theme.opacityHigh
                            }
                            MouseArea {
                                id: aidTap
                                anchors.fill: parent
                                onClicked: {
                                    if (index === 0) viewfinder.zebra = !viewfinder.zebra
                                    else viewfinder.peaking = !viewfinder.peaking
                                }
                            }
                        }
                    }
                }
                Row {
                    anchors.right: parent.right
                    width: (parent.width - parent.notchGap) / 2
                    height: parent.height
                    visible: page.portrait
                    Repeater {
                        model: [ qsTr("level"), qsTr("AE") ]    // AE = reset full auto-exposure
                        Item {
                            width: parent.width / 2; height: parent.height
                            Label {
                                anchors.centerIn: parent; text: modelData
                                font.pixelSize: Theme.fontSizeExtraSmall
                                color: aeTap.pressed ? Theme.highlightColor : app.uiTextColor
                                font.bold: index === 0 && page.levelOn
                                // The AE button dims while everything is already auto;
                                // the level one when the device has no accelerometer.
                                opacity: (index === 1 && exposure.fullAuto && exposure.evSteps === 0)
                                         ? Theme.opacityLow
                                         : (index === 0 && (!page.levelOn || !page.levelAvailable) ? Theme.opacityHigh : 1.0)
                            }
                            MouseArea {
                                id: aeTap
                                anchors.fill: parent
                                onClicked: if (index === 1) { page.backToAuto() }
                                           else if (page.levelAvailable) page.levelOn = !page.levelOn
                                onPressAndHold: if (index === 0) page.zeroLevel()
                            }
                        }
                    }
                }
            }

            // --- Viewfinder zone (the photo's proportions). ---
            Rectangle {
                id: viewfinderZone
                color: "black"
                clip: true
                anchors.top: notchBand.bottom              // under the black top band (portrait; 0 high in landscape)
                anchors.horizontalCenter: page.portrait ? parent.horizontalCenter : undefined
                // Landscape: image on the left, deck on the right -- and the
                // other way round in inverted landscape (phone turned the other
                // way: left-handed use), since the deck belongs under the thumb.
                anchors.left: (page.portrait || page.lefty) ? undefined : parent.left
                anchors.right: page.lefty ? parent.right : undefined
                // The photo's proportions (the streamed frame's, 4:3 until the
                // first one), as large as the deck leaves room for: portrait,
                // full width unless the deck would get less than its minimum
                // height -- then narrower, centred, black on the sides (a 16:9
                // screen such as the Xperia XA2's); landscape, full height on the
                // left unless the deck would get less than its minimum width.
                // The deck is scaled first (deckScale, down to half), the image
                // shrinks only beyond that.
                readonly property real fullPortraitH: parent.width * page.frameAspect
                readonly property real roomPortraitH: parent.height - page.bandSpace - page.deckMinHeight * page.deckScale
                height: page.portrait ? Math.min(fullPortraitH, roomPortraitH)
                                      : Math.min(parent.height, (parent.width - page.deckMinHeight * page.deckScale) / page.frameAspect)
                width: page.portrait ? height / page.frameAspect : height * page.frameAspect

                // A filter on: a small dot at the image's top-right corner
                // (patch 0601), drawn over the viewfinder below; it takes no
                // touch (focusing there still works)
                Rectangle {
                    z: 2
                    visible: settingsMenu.filtersActive && viewfinder.running
                    anchors { top: parent.top; right: parent.right; margins: Theme.paddingMedium
                              // under the loupe's "focus help" label, when it is there
                              topMargin: page.loupe > 1.01 ? Theme.paddingSmall + Theme.fontSizeSmall * 1.6 : Theme.paddingMedium }
                    width: Theme.paddingMedium * 1.5; height: width; radius: width / 2
                    color: Theme.highlightColor
                    border { width: Math.max(1, Math.round(Theme.pixelRatio)); color: Qt.rgba(0, 0, 0, 0.5) }
                }
                IndrawPreview {
                    id: viewfinder
                    anchors.fill: parent
                    cameraId: "0"
                    previewSize: Qt.size(0, 0)        // engine picks (widest <= 1280)
                    captureSize: Qt.size(0, 0)        // engine picks the largest JPEG/RAW
                    fill: true                        // fill the full-width zone
                    // The camera's mounting angle, from the engine (caps); the
                    // back camera is 90, the front 270 on the JP2 (the hard-coded
                    // 90 left the front preview upside down).
                    sensorOrientation: viewfinder.caps.orientation !== undefined
                                       ? viewfinder.caps.orientation : 90
                    // Output settings before the first start, and whenever the
                    // Settings app changes them (effective at the next start).
                    // A pending "write the device profile" request is served
                    // first: probe is a short separate process.
                    // runProbe() waits for the probe (up to 15 s) and the screen
                    // does not move meanwhile: "Probing the camera..." is shown
                    // first, the probe run 0.2 s later so that a frame with the
                    // message is drawn before the wait. (The probe only reads
                    // the cameras' characteristics, it does not open one: the
                    // engine starting meanwhile is no conflict.)
                    Component.onCompleted: {
                        app.applyOutput(viewfinder)
                        if (deviceConf.probeRequested) { page.probing = true; probeTimer.start() }
                    }
                    Timer {
                        id: probeTimer
                        interval: 200
                        onTriggered: {
                            var ok = viewfinder.runProbe()
                            deviceConf.probeRequested = false
                            deviceConf.probeDone = ok ? Qt.formatDateTime(new Date(), "yyyy-MM-dd hh:mm") : qsTr("failed, see the log")
                            page.probing = false
                        }
                    }
                    // The lens-shading assistant asked for in Settings: pushed
                    // over the camera once the engine runs (it drives the live
                    // engine). The flag is cleared at once so a crash or a
                    // back-swipe does not reopen it forever.
                    onRunningChanged: {
                        if (running && deviceConf.shadingCalRequested) {
                            deviceConf.shadingCalRequested = false
                            pageStack.push(Qt.resolvedUrl("ShadingAssistant.qml"), { viewfinder: viewfinder, cameraPage: page })
                        }
                    }
                    Connections {
                        target: outputConf
                        onPrefixChanged: app.applyOutput(viewfinder)
                        onJpgDirChanged: app.applyOutput(viewfinder)
                        onDngDirChanged: app.applyOutput(viewfinder)
                    }
                    // Histogram/meter source: the RAW16 meter for raw (linear,
                    // the latitude of the file), the viewfinder for jpg.
                    histogramSource: page.shotType === "raw" ? "raw" : "vf"
                    // HDR: what is striped may well be kept by the photo's short
                    // frames: faint stripes
                    zebraFaint: settingsMenu.hdrOn
                    rotation: page.viewRotation()
                    displayRotation: page.viewRotation()   // so fill fits the rotated frame
                    photoRotation: page.photoRotation()    // up for the Super 8 film and the Rolapoid's card, as the photo's
                    loupeOpen: page.loupeOpen              // the card steps aside
                    // The focus point's 2x magnifier, inside the focus circle while
                    // the point stands (not for a light-only reference, the sun);
                    // the centre mapped into this item (its rotation undone).
                    bubbleRadius: page.circleShown && meterCircle.visible && !meterCircle.sun ? meterCircle.innerRadius : 0
                    bubbleCentre: {
                        var p = mapFromItem(meterCircle.parent, meterCircle.x + meterCircle.width / 2, meterCircle.y + meterCircle.height / 2)
                        return Qt.point(p.x, p.y)
                    }
                    // Running whenever the app is in front: also under the
                    // gallery, so coming back is instant.
                    active: Qt.application.active
                    // The white flash the moment the engine says the exposure is
                    // done: the sensor has the photo, the phone may move. (The
                    // vibration is at the release, in shoot().)
                    onCaptureFinished: flashAnim.restart()
                    // Stack progress: frame of n, elapsed; the overlay shows the
                    // time left from the measured per-frame time.
                    onStackStarted: { page.stackFrame = 0; page.stackTotal = n; page.stackElapsedMs = 0 }
                    onStackProgress: { page.stackFrame = frame; page.stackTotal = n; page.stackElapsedMs = elapsedMs }
                    // HDR: "don't move" while its frames are taken (hdr_start
                    // to hdr_captured); the merge then runs with the
                    // viewfinder back, the TYPE button's dots turning.
                    onHdrStarted: { page.hdrFrame = 0; page.hdrTotal = n; page.hdrCapturing = true; hdrSafetyTimer.restart() }
                    onHdrProgress: { page.hdrFrame = frame; page.hdrTotal = n }
                    onHdrCaptured: { page.hdrCapturing = false; hdrSafetyTimer.stop(); flashAnim.restart() }
                    onShotFailed: { page.hdrCapturing = false; hdrSafetyTimer.stop() }
                    onStackDone: {
                        page.stackFrame = 0; page.stackTotal = 0
                        // Remember the real time per frame for the wheel's estimate.
                        if (frames > 0 && ms > 0) {
                            var perFrame = ms / frames, sub = exposure.shutterMaxNs / 1e6
                            settingsMenu.frameLatencyMs = Math.max(0, Math.round(perFrame - sub))
                        }
                    }
                    // The DNG's preview (NAME_vf.jpg) now comes from the engine's
                    // render of the DNG's own pixels (kind=preview, converted in
                    // C++); nothing to do here for "dng" any more.
                }

                // Capture flash: a white overlay flashed briefly on shutter.
                Rectangle {
                    id: captureFlash
                    anchors.fill: parent
                    color: "white"
                    opacity: 0
                    // On, then off at once: faded out over 220 ms, it looked like
                    // a second, weaker flash (patch 0737).
                    SequentialAnimation {
                        id: flashAnim
                        PropertyAction { target: captureFlash; property: "opacity"; value: 0.8 }
                        PauseAnimation { duration: 60 }
                        PropertyAction { target: captureFlash; property: "opacity"; value: 0 }
                    }
                }
                Label {
                    anchors.centerIn: parent
                    // never wider than the image: wrapped, centred (patch 0573)
                    width: parent.width - 2 * Theme.paddingLarge
                    wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter
                    visible: !viewfinder.running
                    color: Theme.highlightColor
                    text: viewfinder.errorString.length > 0
                          ? viewfinder.errorString : qsTr("Starting camera…")
                }
                // A notice (a bracket goes to the camera's JPEG), a few seconds.
                Label {
                    anchors { horizontalCenter: parent.horizontalCenter; verticalCenter: parent.verticalCenter }
                    // never wider than the image: wrapped, centred (patch 0573)
                    width: parent.width - 2 * Theme.paddingLarge
                    wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter
                    visible: page.noticeText !== "" && viewfinder.running
                    text: page.noticeText
                    color: "white"; font.pixelSize: Theme.fontSizeSmall
                    style: Text.Outline; styleColor: "black"
                }
                // HDR: its frames being taken (a second or two): hold still.
                // Large, over the middle, above the notice; gone at the
                // white flash that says they are all taken.
                Label {
                    anchors { horizontalCenter: parent.horizontalCenter; verticalCenter: parent.verticalCenter }
                    width: parent.width - 2 * Theme.paddingLarge
                    wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter
                    visible: page.hdrCapturing
                    text: qsTr("HDR: don't move, sailor!") + (page.hdrTotal > 0 ? "\n" + page.hdrFrame + " / " + page.hdrTotal : "")
                    color: "white"; font.pixelSize: Theme.fontSizeLarge; font.bold: true
                    style: Text.Outline; styleColor: "black"
                }
                // The swipe handles (page.handlesAllowed): the menu's at the
                // top, an arrow down; the gallery's at the left, an arrow to
                // the right. Pictures only: the swipes are made on the image.
                SwipeHandle {
                    anchors { horizontalCenter: parent.horizontalCenter; top: parent.top; topMargin: Theme.paddingMedium }
                    name: qsTr("menu"); direction: "down"
                    visible: page.handlesAllowed && !settingsMenu.menuHintSeen
                }
                SwipeHandle {
                    anchors { left: parent.left; leftMargin: Theme.paddingMedium; verticalCenter: parent.verticalCenter }
                    name: qsTr("gallery"); direction: "right"
                    visible: page.handlesAllowed && !settingsMenu.galleryHintSeen
                }
                // the filters' panel's: at the right, an
                // arrow to the left
                SwipeHandle {
                    anchors { right: parent.right; rightMargin: Theme.paddingMedium; verticalCenter: parent.verticalCenter }
                    name: qsTr("filters"); direction: "left"
                    visible: page.handlesAllowed && !settingsMenu.filtersHintSeen
                }
                // The probe asked in Settings: the screen waits for it.
                Label {
                    anchors { horizontalCenter: parent.horizontalCenter; verticalCenter: parent.verticalCenter }
                    // never wider than the image: wrapped, centred (patch 0573)
                    width: parent.width - 2 * Theme.paddingLarge
                    wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter
                    visible: page.probing
                    text: qsTr("Probing the camera…")
                    color: "white"; font.pixelSize: Theme.fontSizeMedium
                    style: Text.Outline; styleColor: "black"
                }
                // The touch rule, two seconds after each tap or hold.
                Label {
                    anchors { horizontalCenter: parent.horizontalCenter; top: parent.top; topMargin: Theme.paddingLarge * 2 }
                    // never wider than the image: wrapped, centred (patch 0573)
                    width: parent.width - 2 * Theme.paddingLarge
                    wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter
                    visible: page.touchHintShown && viewfinder.running
                    // (auto where a touch may not take the focus: simple mode, a
                    // scene, the automatic flash)
                    text: page.focusMode === "cont" && !page.manualAllowed ? qsTr("Auto: tap to focus disabled. Hold for exposure.")
                        : viewfinder.caps.touchFocus === 0 ? qsTr("Touch focus not available on this camera. Hold for exposure.")
                        : qsTr("touch: focus · hold: exposure here")
                    color: "white"; font.pixelSize: Theme.fontSizeExtraSmall
                    style: Text.Outline; styleColor: "black"
                }
                // A white-balance change: what was added or removed and the
                // value now in force, shown in the viewfinder for two seconds.
                Label {
                    anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: Theme.paddingLarge * 3 }
                    visible: page.fineShown !== "" && viewfinder.running
                    // never wider than the image: wrapped (patch 0573)
                    width: parent.width - 2 * Theme.paddingLarge
                    wrapMode: Text.Wrap
                    horizontalAlignment: Text.AlignHCenter
                    font.pixelSize: Theme.fontSizeMedium; font.bold: true
                    color: page.fineShown === "warmth" ? page.warmthColor : page.tintColor
                    style: Text.Outline; styleColor: "black"
                    // "0% Tmp   3682K": the offset now in force and the value
                    // (a pick's messages stand alone).
                    text: (page.pickMessage ? page.fineText : (page.fineShown === "warmth" ? page.warmthOffset : page.tintOffset))
                          + "   " + (page.fineShown === "warmth"
                              ? (viewfinder.wbCct > 0 ? viewfinder.wbCct + "K" : "")
                              : (viewfinder.wbCct > 0 ? page.duvLabel(viewfinder.wbDuv) : ""))
                }

                // Unpinch = focus loupe (display only, 1x..12x); pinch back to 1
                // releases it. The red frame says "you are judging focus, the
                // photo is not zoomed".
                Rectangle {
                    anchors.fill: parent
                    visible: page.loupe > 1.01
                    color: "transparent"
                    border { color: "#e03030"; width: Math.max(4, Math.round(4 * Theme.pixelRatio)) }
                    // A red diagonal says "loupe on" even where the frame is off-screen.
                    Rectangle {
                        anchors.centerIn: parent
                        width: Math.sqrt(parent.width * parent.width + parent.height * parent.height)
                        height: Math.max(2, Math.round(2 * Theme.pixelRatio))
                        rotation: -Math.atan2(parent.height, parent.width) * 180 / Math.PI
                        color: "#e03030"; opacity: 0.6
                    }
                    Label {
                        anchors { top: parent.top; right: parent.right; margins: Theme.paddingSmall }
                        text: qsTr("focus help ×%1").arg(page.loupe.toFixed(1))
                        color: "#e03030"; font.pixelSize: Theme.fontSizeSmall
                    }
                }

                // The level: a thin line on the true horizon. It turns with the
                // phone's roll and moves up/down with its tilt (pitch) by the
                // angle seen through the lens (from the equivalent focal
                // length), so it sits where the real horizon is; two fixed
                // marks at the centre are the reference. Green when the phone is
                // level within 1 degree: a cross, its horizontal arm and H value
                // yellow for the roll, its vertical arm and V value yellow for the
                // pitch, all green when both; white otherwise. A fixed small cross
                // at the centre is the reference.
                // Pointing straight down or up (a document on a table, a
                // ceiling): a second mark shows the point straight below the
                // phone (a cross in a circle) or straight above it (a cross in a
                // square), placed from the gravity vector at the same scale. The
                // lens points plumb when that mark sits on the centre cross.
                Item {
                    id: levelOverlay
                    // over the frame as drawn (the whole place, or the Rolapoid's
                    // picture): its centre and its scale
                    x: page.picX(0); y: page.picY(0)
                    width: page.pic.width * parent.width; height: page.pic.height * parent.height
                    visible: page.levelOn && levelLoader.item && levelLoader.item.valid
                    // The readings minus the recorded zero (settings; long press on "level").
                    readonly property real roll: levelLoader.item ? levelLoader.item.roll - settingsMenu.levelRoll0 : 0
                    readonly property real pitch: levelLoader.item ? levelLoader.item.pitch - settingsMenu.levelPitch0 : 0
                    // Roll relative to the displayed page (the UI rotates with the phone).
                    // Roll relative to the displayed page, folded to -90..90: a
                    // horizon line has no direction, so a phone turned 180 deg
                    // (or the other way round in landscape) is level too. Wrapped
                    // to -180..180 only, the three non-portrait orientations sat
                    // at +-180 when level and never turned green.
                    readonly property real screenRoll: {
                        var r = roll - page.screenRotation()
                        return r - 180 * Math.round(r / 180)
                    }
                    // Each axis has its own colour: the horizontal arm and the H
                    // value turn yellow when the roll is level, wherever the pitch
                    // puts the cross; the vertical arm and the V value when the
                    // pitch is straight; all green when both are. White otherwise.
                    readonly property bool rollOk: Math.abs(screenRoll) < 1.0
                    readonly property bool pitchOk: Math.abs(pitch) < 1.0
                    readonly property bool isLevel: rollOk && pitchOk
                    // The camera in use: a selfie camera looks out of the screen's
                    // side (the device's +z), the others out of the back (-z).
                    readonly property bool front: {
                        var i = page.cameraIds.indexOf(viewfinder.cameraId)
                        return i >= 0 && page.cameraFacing.length > i && page.cameraFacing[i] === "front"
                    }
                    // Where the horizon is, in degrees above the image's centre.
                    // The pitch is positive when the screen faces up: the back
                    // camera then points down, so the horizon is ABOVE the
                    // centre; the selfie camera points up, so it is below.
                    readonly property real horizonUp: front ? -pitch : pitch
                    // A direction (device frame) as degrees right of and above
                    // the image's centre on the screen, or null when it is behind
                    // the lens or more than about 78 degrees off its axis.
                    // The back camera shows device +x on the right and +y up;
                    // the selfie camera (unmirrored, like a photo) shows +x on the
                    // left. The page turns with the phone: in its frame the
                    // device's axes appear turned anticlockwise by the screen
                    // rotation (the viewfinder turns the camera image the same
                    // way, viewRotation()). off: degrees from the lens axis.
                    function toScreen(dx, dy, dz) {
                        var depth = front ? dz : -dz
                        if (depth < 0.2) return null
                        var k = 180 / Math.PI
                        var r = Math.atan2(front ? -dx : dx, depth) * k
                        var u = Math.atan2(dy, depth) * k
                        var s = page.screenRotation() * Math.PI / 180
                        return { right: r * Math.cos(s) - u * Math.sin(s),
                                 up: r * Math.sin(s) + u * Math.cos(s),
                                 off: Math.acos(Math.min(1, depth)) * k }
                    }
                    // The points straight above (zenith) and below (nadir): at
                    // most one is ever in front of the lens. Not zeroed: the
                    // recorded zero is taken upright and does not carry over.
                    readonly property var sensor: levelLoader.item
                    readonly property var zenith: sensor ? toScreen(sensor.gx, sensor.gy, sensor.gz) : null
                    readonly property var nadir: sensor ? toScreen(-sensor.gx, -sensor.gy, -sensor.gz) : null
                    readonly property var plumb: nadir ? nadir : zenith
                    // Within 45 degrees of plumb, the readout at the bottom gives
                    // the angle to it instead of H and V (the roll means little there).
                    readonly property bool plumbNear: plumb !== null && plumb.off < 45
                    readonly property bool plumbOkX: plumb !== null && Math.abs(plumb.right) < 1.0
                    readonly property bool plumbOkY: plumb !== null && Math.abs(plumb.up) < 1.0
                    readonly property color inkPlumb: plumbOkX && plumbOkY ? "#40ff60" : "white"
                    readonly property color inkPlumbH: plumbOkX && plumbOkY ? "#40ff60" : plumbOkY ? "#ffe040" : "white"
                    readonly property color inkPlumbV: plumbOkX && plumbOkY ? "#40ff60" : plumbOkX ? "#ffe040" : "white"
                    // Pixels per degree along the vertical of the view: its field of
                    // view from the 35 mm-equivalent focal length (36 mm side
                    // vertical in portrait, 24 mm in landscape).
                    readonly property real vfovDeg: {
                        var f = viewfinder.caps.focalEq > 0 ? viewfinder.caps.focalEq : 26
                        var side = page.portrait ? 36 : 24
                        return 2 * Math.atan(side / 2 / f) * 180 / Math.PI
                    }
                    readonly property real pxPerDeg: height / vfovDeg
                    readonly property color inkRoll: isLevel ? "#40ff60" : rollOk ? "#ffe040" : "white"
                    readonly property color inkPitch: isLevel ? "#40ff60" : pitchOk ? "#ffe040" : "white"
                    readonly property real lineW: Math.max(1, Math.round(Theme.pixelRatio))
                    // Arms longer than the screen whatever the rotation (the
                    // diagonal), so the cross always runs edge to edge (ui 174).
                    readonly property real armLen: Math.sqrt(width * width + height * height)
                    // The fixed reference: a small cross at the centre, discreet.
                    Rectangle { width: parent.width * 0.08; height: levelOverlay.lineW; x: parent.width / 2 - width / 2; y: parent.height / 2 - height / 2; color: "white"; opacity: 0.45 }
                    Rectangle { width: levelOverlay.lineW; height: parent.width * 0.08; x: parent.width / 2 - width / 2; y: parent.height / 2 - height / 2; color: "white"; opacity: 0.45 }
                    // The moving cross (ui 173): rotated by the roll, shifted by the
                    // pitch at the image's own scale; its arms run past the edges.
                    Item {
                        id: levelCross
                        width: levelOverlay.armLen * 2; height: width
                        x: parent.width / 2 - width / 2
                        y: parent.height / 2 - height / 2 - levelOverlay.horizonUp * levelOverlay.pxPerDeg
                        rotation: -levelOverlay.screenRoll
                        Rectangle {                            // horizontal arm (roll)
                            width: parent.width; height: levelOverlay.lineW
                            y: parent.height / 2 - height / 2
                            color: levelOverlay.inkRoll; opacity: 0.9
                        }
                        Rectangle {                            // vertical arm (pitch)
                            width: levelOverlay.lineW; height: parent.height
                            x: parent.width / 2 - width / 2
                            color: levelOverlay.inkPitch; opacity: 0.9
                        }
                    }
                    // The plumb marks: straight below (index 0, a circle) and
                    // straight above (index 1, a square), a cross in each that
                    // stops at its outline, its arms along the screen's edges (gravity says nothing of
                    // the turn about the vertical). Each arm turns yellow when the
                    // mark is centred across it, everything green when both are.
                    Repeater {
                        model: 2
                        Item {
                            readonly property var at: index === 0 ? levelOverlay.nadir : levelOverlay.zenith
                            readonly property real size: Math.min(levelOverlay.width, levelOverlay.height) * 0.15
                            visible: at !== null
                            width: size; height: size
                            x: levelOverlay.width / 2 - width / 2 + (at ? at.right : 0) * levelOverlay.pxPerDeg
                            y: levelOverlay.height / 2 - height / 2 - (at ? at.up : 0) * levelOverlay.pxPerDeg
                            Rectangle {                        // the circle or the square
                                anchors.fill: parent
                                radius: index === 0 ? width / 2 : 0
                                color: "transparent"
                                border { width: levelOverlay.lineW; color: levelOverlay.inkPlumb }
                                opacity: 0.9
                            }
                            Rectangle {                        // horizontal arm
                                width: parent.width; height: levelOverlay.lineW
                                anchors.centerIn: parent
                                color: levelOverlay.inkPlumbH; opacity: 0.9
                            }
                            Rectangle {                        // vertical arm
                                width: levelOverlay.lineW; height: parent.height
                                anchors.centerIn: parent
                                color: levelOverlay.inkPlumbV; opacity: 0.9
                            }
                        }
                    }
                    // Near plumb: the angle to it, with an arrow for the side
                    // (down: the point below; up: the point above).
                    Label {
                        visible: levelOverlay.plumbNear
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: Theme.paddingMedium
                        text: (levelOverlay.nadir ? "\u2193 " : "\u2191 ") + (levelOverlay.plumb ? levelOverlay.plumb.off.toFixed(1) : "0.0") + "\u00b0"
                        color: levelOverlay.inkPlumb
                        font.pixelSize: Theme.fontSizeSmall
                        style: Text.Outline; styleColor: "#80000000"
                    }
                    // The degrees at the bottom of the image (ui 174): "H x.x°"
                    // and "V x.x°", each in its axis's colour.
                    Row {
                        visible: !levelOverlay.plumbNear
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: Theme.paddingMedium
                        spacing: Theme.paddingLarge * 2
                        Label {
                            text: qsTr("H %1°").arg((levelOverlay.screenRoll >= 0 ? "" : "\u2212") + Math.abs(levelOverlay.screenRoll).toFixed(1))   // H: the roll
                            color: levelOverlay.inkRoll
                            font.pixelSize: Theme.fontSizeSmall
                            style: Text.Outline; styleColor: "#80000000"
                        }
                        Label {
                            text: qsTr("V %1°").arg((levelOverlay.pitch >= 0 ? "" : "\u2212") + Math.abs(levelOverlay.pitch).toFixed(1))   // V: the pitch
                            color: levelOverlay.inkPitch
                            font.pixelSize: Theme.fontSizeSmall
                            style: Text.Outline; styleColor: "#80000000"
                        }
                    }
                }

                // Rule-of-thirds grid (the menu's Grid column).
                Repeater {
                    model: page.gridOn ? 4 : 0
                    Rectangle {
                        readonly property bool vertical: index < 2
                        // over the photo: in the Rolapoid's card, its square
                        readonly property real gw: viewfinder.cardShown ? page.picSide : parent.width
                        readonly property real gh: viewfinder.cardShown ? page.picSide : parent.height
                        x: page.picX(0.5) - gw / 2 + (vertical ? gw * (index + 1) / 3 : 0)
                        y: page.picY(0.5) - gh / 2 + (vertical ? 0 : gh * (index - 1) / 3)
                        width: vertical ? 1 : gw
                        height: vertical ? gh : 1
                        color: "white"; opacity: 0.5
                    }
                }

                // Gallery opener: a left-to-right swipe INSIDE the image drags
                // the gallery in from the left (the system's edge swipes, from
                // outside the image, are untouched). A single finger moving
                // mostly horizontally for more than a thumb's width counts; a
                // tap or a vertical move is left to the other handlers.
                // Two fingers = the loupe (PinchArea); one finger = the swipe
                // (its child MouseArea): the standard nesting so both work.
                // Two fingers: spreading/closing = zoom, always about the centre
                // (the fingers' own drift is ignored while the distance changes);
                // moving together at a steady distance = pan. One gesture can
                // do both in turn: zoom first, then walk around.
                // Two fingers. A gesture is classified ONCE: if the spread changes
                // by more than 15 % it is a zoom (about the centre, the fingers'
                // drift ignored) until the fingers lift; otherwise, as soon as
                // the centre has moved a little, it is a pan. Deciding at every
                // update on a 1 % wobble made most pans look like zooms.
                PinchArea {
                    id: pinchArea
                    anchors.fill: parent
                    property bool active: false
                    property string mode: ""                 // "" | "zoom" | "pan"
                    property real startLoupe: 1.0
                    property real lastCx: 0
                    property real lastCy: 0
                    onPinchStarted: {
                        active = true; mode = ""; startLoupe = page.loupe
                        page.loupeGesture = true
                        lastCx = pinch.center.x; lastCy = pinch.center.y
                        swipeArea.cancelSwipe()              // a second finger ends any swipe
                    }
                    onPinchFinished: { active = false; mode = ""; page.loupeGesture = false }
                    onPinchUpdated: {
                        if (mode === "") {
                            var spread = Math.abs(pinch.scale - 1.0)
                            var moved = Math.abs(pinch.center.x - pinch.startCenter.x) + Math.abs(pinch.center.y - pinch.startCenter.y)
                            if (spread > 0.15) mode = "zoom"
                            else if (moved > Theme.paddingLarge && page.loupe > 1.01) mode = "pan"
                        }
                        if (mode === "zoom") {
                            page.loupe = Math.max(1.0, Math.min(12.0, startLoupe * pinch.scale))
                        } else if (mode === "pan") {
                            page.panLoupe(pinch.center.x - lastCx, pinch.center.y - lastCy)
                        }
                        lastCx = pinch.center.x; lastCy = pinch.center.y
                    }
                    // One finger: a tap = the focus; a press held 1 s = the exposure's
                    // point; a downward drag pulls the
                    // settings menu down (anywhere in the image, so it never
                    // competes with the system's top-edge gesture); a sideways
                    // drag is not handled here -- the switcher takes it and
                    // brings the gallery in under the finger.
                    MouseArea {
                        id: swipeArea
                        anchors.fill: parent
                        // Who gets a drag: the gallery strip (the switcher) takes a
                        // sideways one only after ~1 cm (its dragThreshold); a drag
                        // going down ~0.5 cm, at least 3/4 as much down as sideways
                        // (~37 deg or steeper), is the menu, and from then on this
                        // area keeps it (preventStealing). In the loupe a drag is a
                        // pan and is always kept.
                        preventStealing: page.loupeOpen || dragging === "menu" || dragging === "filters"
                        readonly property real menuMin: 5 * page.deckMm
                        property real startX: 0
                        property real startY: 0
                        property real lastX: 0
                        property real lastY: 0
                        property string dragging: ""          // "" | "menu" | "filters" | "pinch" | "pan" | "held" (a long press, done)
                        // A swipe interrupted (second finger, system): the menu goes
                        // back where it was, nothing is left half-way.
                        function cancelSwipe() {
                            if (dragging === "menu") settingsMenu.settle(settingsMenu.open)
                            if (dragging === "filters") filtersPanel.settle(filtersPanel.rest)
                            dragging = "pinch"
                        }
                        // A press held 1 s without moving: the exposure's point (the light).
                        // (swipeArea by its id: a Timer is not an Item and has no "parent".)
                        Timer {
                            id: holdTimer; interval: 1000
                            onTriggered: { swipeArea.dragging = "held"; page.lightAt(swipeArea.startX, swipeArea.startY) }
                        }
                        onPressed: { startX = mouse.x; startY = mouse.y; dragging = ""; holdTimer.restart() }
                        onPositionChanged: {
                            var dx = mouse.x - startX, dy = mouse.y - startY
                            if (Math.abs(dx) + Math.abs(dy) > Theme.paddingLarge) holdTimer.stop()   // a drag is not a hold
                            if (pinchArea.active) { holdTimer.stop(); cancelSwipe(); return }        // two fingers: never a swipe
                            if (page.loupe > 1.01) {
                                // Loupe on: one finger pans the window (the gallery
                                // and menu swipes are off, so the finger is free);
                                // a short touch without movement stays a tap.
                                if (dragging === "" && Math.abs(dx) + Math.abs(dy) > Theme.paddingLarge) { dragging = "pan"; lastX = mouse.x; lastY = mouse.y; page.loupeGesture = true }
                                if (dragging === "pan") { page.panLoupe(mouse.x - lastX, mouse.y - lastY); lastX = mouse.x; lastY = mouse.y }
                                return
                            }
                            if (dragging === "" && dy > menuMin && dy >= 0.75 * Math.abs(dx)) dragging = "menu"
                            if (dragging === "menu") settingsMenu.y = viewfinderZone.y + Math.max(-settingsMenu.height, Math.min(0, -settingsMenu.height + dy))
                            // The filters' panel: a drag to the
                            // LEFT of ~0.5 cm, mostly sideways (at most ~37 deg
                            // off), pulls it in from the right and follows the
                            // finger; from then on this area keeps the drag (the
                            // gallery's strip, which waits ~1 cm, never sees it).
                            if (dragging === "" && !page.stacking && -dx > menuMin && -dx >= 1.33 * Math.abs(dy)) dragging = "filters"
                            // With only its slider out, a drag to the RIGHT on the
                            // image hides the slider too (patch 0582; the gallery's
                            // swipe is off meanwhile: a second swipe opens it).
                            if (dragging === "" && filtersPanel.open && dx > menuMin && dx >= 1.33 * Math.abs(dy)) dragging = "filters"
                            if (dragging === "filters") filtersPanel.dragTo(-dx)
                        }
                        onReleased: {
                            holdTimer.stop()
                            if (dragging === "held") { dragging = ""; return }  // the hold did its work
                            if (dragging === "pan") page.loupeGesture = false
                            if (dragging === "pinch" || dragging === "pan") { dragging = ""; return }
                            if (dragging === "menu")
                                settingsMenu.settle(settingsMenu.y - viewfinderZone.y > -settingsMenu.height * 0.8)   // 20 % pulled: open
                            else if (dragging === "filters")
                                filtersPanel.release()                                           // 20 % pulled: open
                            else if (Math.abs(mouse.x - startX) + Math.abs(mouse.y - startY) <= Theme.paddingLarge)
                                page.viewfinderTap(mouse.x, mouse.y)   // a tap = the focus here (in the loupe: after 0.3 s, a double tap closes it)
                            // (a drag that never said menu or gallery is nothing, not a tap)
                            dragging = ""
                        }
                        onCanceled: { holdTimer.stop(); if (dragging === "menu") settingsMenu.settle(settingsMenu.open); if (dragging === "filters") filtersPanel.settle(filtersPanel.rest); if (dragging === "pan") page.loupeGesture = false; dragging = "" }
                    }
                }

                // The zone a white-balance pick measures, while the readout is held
                // and until the measure is over. The engine measures on the
                // EXPOSURE's spot: the light point (the sun, 5 % of the view) when
                // one is set, else the middle of what is shown (12 %). It never
                // was the focus circle's point: the ring followed it by mistake.
                Rectangle {
                    id: wbZone
                    readonly property bool onLight: page.lightShown
                    visible: page.pickProgress > 0 || page.pickMeasuring
                    width: page.picSide * (onLight ? 0.05 : 0.12) * 1.414
                    height: width; radius: width / 2
                    color: "transparent"
                    border.color: "#80d8ff"; border.width: 2
                    x: page.picX(onLight ? page.rotate(page.vws.lightU, page.vws.lightV).u : 0.5) - width / 2
                    y: page.picY(onLight ? page.rotate(page.vws.lightU, page.vws.lightV).v : 0.5) - height / 2
                }

                // Metering/focus circle: shown where the user tapped, for a
                // moment. In auto/semi-auto a tap meters AND focuses there; in
                // full manual exposure it focuses only (the engine is told so).
                // Grey bands for what the photo will cut. Since ui 144 the preview
                // has the photo's proportions and the viewfinder IS the photo: no
                // bands. Only if the camera offered no preview of that shape is
                // the photo's format (4:3 or 16:9) wider than the frame: then the
                // bands show the share cut along the display axis that is the
                // sensor's short side.
                readonly property real formatAspect: settingsMenu.format === "16:9" ? 16 / 9 : 4 / 3
                Repeater {
                    model: viewfinderZone.formatAspect > page.frameAspect * 1.02 ? 2 : 0
                    Rectangle {
                        readonly property real cut: (1 - page.frameAspect / viewfinderZone.formatAspect) / 2
                        color: "black"; opacity: 0.55
                        x: page.portrait ? (index === 0 ? 0 : parent.width * (1 - cut)) : 0
                        y: page.portrait ? 0 : (index === 0 ? 0 : parent.height * (1 - cut))
                        width: page.portrait ? parent.width * cut : parent.width
                        height: page.portrait ? parent.height : parent.height * cut
                    }
                }
                // A phone limited by its device profile (raw_stream / jpeg_max)
                // says so for six seconds at every start: a limited phone
                // is a phone still to understand, not a setting to forget.
                Label {
                    id: limitsNotice
                    anchors { bottom: parent.bottom; horizontalCenter: parent.horizontalCenter; bottomMargin: Theme.paddingLarge * 3 }
                    // never wider than the image: wrapped, centred (patch 0573)
                    width: parent.width - 2 * Theme.paddingLarge
                    wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter
                    visible: text !== "" && limitsTimer.running
                    text: {
                        var l = String(viewfinder.caps.limits || "")
                        if (l.indexOf("raw_off") >= 0 && l.indexOf("jpeg_max") >= 0) return qsTr("Device profile: no RAW, JPEG size limited")
                        if (l.indexOf("raw_off") >= 0) return qsTr("Device profile: RAW stream off")
                        if (l.indexOf("jpeg_max") >= 0) return qsTr("Device profile: JPEG size limited")
                        if (l.indexOf("exclusive") >= 0) return qsTr("Device profile: JPEG or RAW, one session each")
                        return ""
                    }
                    color: Theme.highlightColor; font.pixelSize: Theme.fontSizeSmall
                    style: Text.Outline; styleColor: "black"
                    onTextChanged: if (text !== "") limitsTimer.restart()
                    Timer { id: limitsTimer; interval: 6000 }
                }
                // A photo not taken or not saved (the engine's "shotfailed"):
                // said big and red in the middle, 8 s, so that it cannot be
                // missed -- a full memory was seen only in the log before.
                Rectangle {
                    id: shotFailNotice
                    property string why: ""
                    property bool full: false
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 2 * Theme.horizontalPageMargin, shotFailText.implicitWidth + 2 * Theme.paddingLarge)
                    height: shotFailText.implicitHeight + 2 * Theme.paddingLarge
                    radius: Theme.paddingSmall
                    color: "#c00000"
                    visible: shotFailTimer.running
                    z: 50
                    Label {
                        id: shotFailText
                        anchors.centerIn: parent
                        width: Math.min(implicitWidth, shotFailNotice.parent.width - 2 * Theme.horizontalPageMargin - 2 * Theme.paddingLarge)
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        color: "white"; font.bold: true; font.pixelSize: Theme.fontSizeLarge
                        text: shotFailNotice.full ? qsTr("Photo NOT saved: storage full")
                                                  : qsTr("Photo NOT saved") + (shotFailNotice.why !== "" ? "\n" + shotFailNotice.why : "")
                    }
                    Timer { id: shotFailTimer; interval: 8000 }
                    MouseArea { anchors.fill: parent; onClicked: shotFailTimer.stop() }   // a touch dismisses it
                    Connections {
                        target: viewfinder
                        onShotFailed: { shotFailNotice.why = why; shotFailNotice.full = full; shotFailTimer.restart() }
                    }
                }
                // Little space left where the photos go: said at the top as long
                // as it lasts (a DNG is about 25 MB, a JPG 3 MB).
                Label {
                    id: lowSpaceNotice
                    anchors { top: parent.top; horizontalCenter: parent.horizontalCenter; topMargin: Theme.paddingLarge * 3 }
                    // never wider than the image: wrapped, centred (patch 0573)
                    width: parent.width - 2 * Theme.paddingLarge
                    wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter
                    visible: viewfinder.freeMb >= 0 && viewfinder.freeMb < 300
                    text: viewfinder.freeMb < 30 ? qsTr("Storage full: %1 MB left").arg(viewfinder.freeMb)
                                                 : qsTr("Storage almost full: %1 MB left").arg(viewfinder.freeMb)
                    color: viewfinder.freeMb < 30 ? "#ff4040" : "#ffb060"
                    font.bold: true; font.pixelSize: Theme.fontSizeMedium
                    style: Text.Outline; styleColor: "black"
                    z: 50
                }
                // Exclusive streams: the RAW session died at its first frame;
                // the viewfinder came back as JPEG, and the type follows.
                Label {
                    id: rawFailNotice
                    anchors { bottom: limitsNotice.top; horizontalCenter: parent.horizontalCenter; bottomMargin: Theme.paddingSmall }
                    // never wider than the image: wrapped, centred (patch 0573)
                    width: parent.width - 2 * Theme.paddingLarge
                    wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter
                    visible: rawFailTimer.running
                    text: qsTr("RAW failed on this camera: back to JPEG")
                    color: Theme.highlightColor; font.pixelSize: Theme.fontSizeSmall
                    style: Text.Outline; styleColor: "black"
                    Timer { id: rawFailTimer; interval: 6000; onRunningChanged: if (running) noDngTimer.stop() }
                    Connections {
                        target: viewfinder
                        onRawSessionFailed: { page.imageType = "jpg"; rawFailTimer.restart() }
                    }
                }
                // TYPE tapped where there is nothing to choose: why (same place as above).
                Label {
                    anchors { bottom: limitsNotice.top; horizontalCenter: parent.horizontalCenter; bottomMargin: Theme.paddingSmall }
                    width: parent.width - 2 * Theme.paddingLarge
                    wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter
                    visible: noDngTimer.running && (page.typeChoices.length < 2 || settingsMenu.hdrOn)
                    text: settingsMenu.hdrOn ? (page.ownJpeg ? qsTr("HDR: a JPG, an HDR JPG and its DNG") : qsTr("HDR: an HDR JPG and its DNG")) : settingsMenu.rolapoidOn ? qsTr("Rolapoid: jpg only") : qsTr("This camera can't make DNGs")
                    color: Theme.highlightColor; font.pixelSize: Theme.fontSizeSmall
                    style: Text.Outline; styleColor: "black"
                    Timer { id: noDngTimer; interval: 3000 }
                }
                // Stacking is still being validated on the device: say so while
                // a Σ speed is selected (and not during the shot's black screen).
                Column {
                    anchors { top: parent.top; horizontalCenter: parent.horizontalCenter; topMargin: Theme.paddingLarge }
                    visible: page.stackSelected && !page.stacking
                    Label {
                        anchors.horizontalCenter: parent.horizontalCenter
                        // never wider than the image (the column takes its
                        // width from its lines): wrapped, centred (patch 0573)
                        width: viewfinderZone.width - 2 * Theme.paddingLarge
                        wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter
                        text: qsTr("Σ stacking: experimental feature")
                        color: Theme.highlightColor; font.pixelSize: Theme.fontSizeSmall
                        style: Text.Outline; styleColor: "black"
                    }
                    // The Σ preview at its limits (see the user guide, "Σ").
                    Label {
                        anchors.horizontalCenter: parent.horizontalCenter
                        // never wider than the image (the column takes its
                        // width from its lines): wrapped, centred (patch 0573)
                        width: viewfinderZone.width - 2 * Theme.paddingLarge
                        wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter
                        visible: text !== ""
                        text: exposure.pvTooDark ? qsTr("too dark to measure: ISO and time at their limits")
                            : exposure.pvDeficit > 0.05 ? qsTr("preview %1 EV darker than the photo: histogram too dark, meter compensated").arg(exposure.pvDeficit.toFixed(1))
                            : exposure.pvSlow ? qsTr("ISO limit: preview slowed to %1 frames/s").arg(Math.max(1, Math.round(1000 / exposure.pvMs)))
                            : ""
                        color: exposure.pvTooDark ? "#ff6060" : exposure.pvDeficit > 0.05 ? "#ffb060" : Theme.secondaryHighlightColor
                        font.pixelSize: Theme.fontSizeExtraSmall
                        style: Text.Outline; styleColor: "black"
                    }
                }
                // A stack in progress: the preview is paused by the engine, so
                // show black (nothing stale, and an OLED saves power) with the
                // progress and an abort button; abort keeps the frames so far.
                Rectangle {
                    anchors.fill: parent
                    visible: page.stacking
                    color: "black"
                    MouseArea { anchors.fill: parent }       // nothing underneath reacts
                    Column {
                        anchors.centerIn: parent
                        spacing: Theme.paddingLarge
                        Label {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: "\u03a3 " + page.timeText(exposure.displayShutterNs / 1e9)
                            color: "white"; font.pixelSize: Theme.fontSizeLarge
                        }
                        Label {
                            anchors.horizontalCenter: parent.horizontalCenter
                            readonly property real perFrameMs: page.stackFrame > 0 ? page.stackElapsedMs / page.stackFrame
                                                             : exposure.shutterMaxNs / 1e6 + settingsMenu.frameLatencyMs
                            readonly property real leftS: Math.max(0, (page.stackTotal - page.stackFrame) * perFrameMs / 1000)
                            text: page.stackTotal > 0
                                  ? qsTr("%1 / %2 frames · %3 left").arg(page.stackFrame).arg(page.stackTotal).arg(page.clockText(leftS))
                                  : qsTr("starting…")
                            color: Theme.secondaryHighlightColor; font.pixelSize: Theme.fontSizeMedium
                        }
                        Rectangle {                              // progress bar
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: viewfinderZone.width * 0.6; height: Math.max(2, Math.round(2 * Theme.pixelRatio))
                            color: Theme.lightPrimaryColor; opacity: Theme.opacityLow
                            Rectangle { height: parent.height; width: page.stackTotal > 0 ? parent.width * page.stackFrame / page.stackTotal : 0
                                        color: Theme.highlightColor }
                        }
                        Label {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: qsTr("abort — keep what is done")
                            color: Theme.highlightColor; font.pixelSize: Theme.fontSizeMedium
                            MouseArea { anchors.fill: parent; anchors.margins: -Theme.paddingLarge; onClicked: viewfinder.abortCapture() }
                        }
                    }
                }

                // Self-timer countdown.
                Label {
                    anchors.centerIn: parent
                    visible: page.countdown > 0
                    text: page.countdown
                    font { pixelSize: Theme.fontSizeHuge * 2; bold: true }
                    color: "white"; style: Text.Outline; styleColor: "black"
                }

                // Styled by the AF outcome: dotted while searching, dashed when
                // the lens locked without focus (impossible), solid when sharp.
                // The circle STAYS (the reference must not vanish before the
                // photo): full while the AF works, dimmer once settled; a tap on
                // it removes it and hands the regions back to the HAL's default
                // (centre); the AE button removes it too.
                FocusCircle {
                    id: meterCircle
                    // What the controller says of its search: 1 searching, 4 sharp,
                    // 5 locked but unsure, 6 failed, 7 a light-only reference (sun).
                    afState: page.circleAf
                    // The focus region on the screen: 15 % of the viewfinder's short
                    // side, as the engine sizes it on what is shown (in the loupe the
                    // zone on the subject shrinks, the marker on the screen does not).
                    // The marker is the circle around that square, and inside it
                    // the viewfinder shows the point at 2x (bubble*, below).
                    regionSide: 0.15 * page.picSide
                    // Red, and it stays so, after a manual search that did not lock
                    // (until a lock, a volume step or a mode change).
                    colour: page.focusUnlocked ? "#ff4040" : "white"
                    sun: page.circleAf === 7
                    visible: opacity > 0
                    opacity: 0
                    Behavior on opacity { NumberAnimation { duration: 300 } }
                    readonly property bool settled: afState === 2 || afState === 4 || afState === 5 || afState === 6
                    onSettledChanged: if (page.circleShown) opacity = settled ? 0.6 : 1.0
                    MouseArea { anchors.fill: parent; onClicked: page.clearTap() }
                    // Manual focus: the distance found, under the circle; nothing when
                    // the search failed (5 locked but not focused, 6 failed): the lens
                    // is back at the distance in force, which the FOCUS button shows.
                    Label {
                        anchors { top: parent.bottom; horizontalCenter: parent.horizontalCenter }
                        visible: page.focusMode === "manual" && page.circleAf !== 5 && page.circleAf !== 6
                        text: page.focusSearching ? "…" : page.focusDistanceLabel()
                        color: "white"; font.pixelSize: Theme.fontSizeSmall
                        style: Text.Outline; styleColor: "black"
                    }
                }
                // The exposure's point (a long press): a sun. The exposure meters
                // a 5 % spot there; in a manual or priority exposure the light
                // there shows above it (stops from a neutral grey: a spot meter).
                // A tap on it: the exposure back to the whole image.
                FocusCircle {
                    id: lightMarker
                    sun: true
                    // placed from the view controller's light point (array
                    // coordinates), so it follows the zoom and the loupe's pans
                    readonly property var lp: page.rotate(page.vws.lightU !== undefined ? page.vws.lightU : 0.5, page.vws.lightV !== undefined ? page.vws.lightV : 0.5)
                    visible: !!page.vws.hasLight && !!page.fcs.light
                    x: page.picX(lp.u) - width / 2; y: page.picY(lp.v) - height / 2
                    MouseArea { anchors.fill: parent; onClicked: page.clearLight() }
                    Label {
                        anchors { bottom: parent.top; horizontalCenter: parent.horizontalCenter }
                        // Stops from a neutral grey correctly exposed, with the
                        // settings in force (0.3.8): ISO 500 -> 1000 adds one.
                        // It replaced the spot's absolute EV100 (the scene's
                        // light, which does not move with the settings: it
                        // read as a value going the wrong way). "≥ +2.5": the
                        // spot is clipped, at least that much.
                        visible: !exposure.fullAuto && exposure.stopsValid
                        text: exposure.stopsText()
                        color: "white"; font.pixelSize: Theme.fontSizeSmall
                        style: Text.Outline; styleColor: "black"
                    }
                }
            }

            // --- Swipe-down settings menu, over the viewfinder. ---
            SettingsMenu {
                id: settingsMenu
                viewfinder: viewfinder
                exclusiveStreams: page.exclusiveStreams     // halJpegNoiseReduction=auto: hq on the camera's JPEG
                focusCalibrationMenu: deviceConf.focusCalibrationMenu
                startMode: menuConf.startMode
                showScenes: menuConf.showScenes
                processingColumns: menuConf.processingColumns
                imageType: page.imageType
                yuvHere: page.ownJpeg
                rawHere: page.rawAvailable
                stackSelected: page.stackSelected      // Σ: the bracket shows "off", greyed
                onPeakingStrengthChanged: page.applyAidThresholds()
                onZebraStrengthChanged: page.applyAidThresholds()
                // Simple mode is JPG (no RAW type), and has no wheels: a
                // priority or manual exposure left over would be invisible, so
                // back to auto.
                onAdvancedChanged: if (!advanced) {
                    if (page.imageType === "raw") page.imageType = "jpg"   // simple mode: no RAW
                    if (page.focusMode !== "cont") page.focusMode = "cont"   // simple mode: auto focus
                    exposure.resetAuto()
                }
                // The zebra and the peaking at the start: on or off as the
                // Settings page says (menuConf; both off by default), in either
                // mode. Toggling them does not change that.
                Component.onCompleted: {
                    // Settings asked for the defaults: the file is set aside
                    // (rawfish-ir.conf.bak) before anything is read from it.
                    if (deviceConf.resetSettingsRequested) {
                        var bak = viewfinder.resetSettingsFile()
                        deviceConf.resetSettingsRequested = false
                        viewfinder.sendCommand("# settings back to the defaults" + (bak !== "" ? ", the previous file kept as " + bak : " (there was no file)"))
                    }
                    load()
                    viewfinder.zebra = menuConf.zebraAtStart
                    viewfinder.peaking = menuConf.peakingAtStart
                    applyCaptureSize(captureSize, false)  // the saved size, before the first start
                }
                // Resolution / format: the JPEG size is an argument of the
                // engine; the viewfinder restarts it with the chosen one.
                function applyCaptureSize(wxh, restart) {
                    if (wxh === "") viewfinder.captureSize = Qt.size(0, 0)
                    else { var p = wxh.split("x"); viewfinder.captureSize = Qt.size(Number(p[0]), Number(p[1])) }
                    if (restart) viewfinder.restart()
                }
                onCaptureSizeChosen: applyCaptureSize(wxh, true)

                // Over the viewfinder (same geometry), pulled down from inside
                // the image; tap outside the columns closes it (closeRequested).
                width: viewfinderZone.width
                height: viewfinderZone.height
                x: viewfinderZone.x
                property bool open: false
                y: viewfinderZone.y - height
                // settle(): the ONE way the menu is put at rest, open or closed.
                // Setting `open` alone did nothing when it did not change (a
                // cancelled drag on a closed menu left it half-way, stuck).
                function settle(want) { open = want; y = want ? viewfinderZone.y : viewfinderZone.y - height }
                onOpenChanged: {
                    y = open ? viewfinderZone.y : viewfinderZone.y - height
                    // found: its swipe handle is not shown any more
                    // (rawfish-ir.conf menuHintSeen=0 brings it back)
                    if (open && !menuHintSeen) { menuHintSeen = true; save("menuHintSeen", 1) }
                }
                z: 6
                visible: y > viewfinderZone.y - height
                Behavior on y { NumberAnimation { duration: 180; easing.type: Easing.OutQuad } }
                onCloseRequested: settle(false)
            }

            // --- The filters' panel (FiltersPanel.qml), pulled
            // in from the right by a right-to-left swipe on the image. In a
            // box the size of the image, clipped: it slides in at the image's
            // right edge, never over the deck (landscape). ---
            Item {
                x: viewfinderZone.x; y: viewfinderZone.y
                width: viewfinderZone.width; height: viewfinderZone.height
                clip: true
                z: 6
                visible: filtersPanel.shown > 0          // (not .visible: a hidden box hides its child)
                FiltersPanel {
                    id: filtersPanel
                    anchors.fill: parent
                    menu: settingsMenu
                    viewfinder: viewfinder
                    // opened once: its swipe handle is not shown any more
                    // (rawfish-ir.conf filtersHintSeen=0 brings it back)
                    onOpened: if (!settingsMenu.filtersHintSeen) {
                        settingsMenu.filtersHintSeen = true
                        settingsMenu.save("filtersHintSeen", 1)
                    }
                }
            }
            // The Rolapoid turned on: its camera and zoom (rolapoidFrame);
            // off: those of before (rolapoidBack).
            Connections {
                target: settingsMenu
                onRolapoidOnChanged: if (settingsMenu.rolapoidOn) page.rolapoidFrame(); else page.rolapoidBack()
            }

            // --- Control deck (portrait): caption header + 4-column grid. ---
            Rectangle {
                id: deck
                color: "black"                   // black deck background
                // Locked while a stack runs: a stray touch must not change a
                // wheel or fire the shutter (the abort is on the viewfinder).
                enabled: !page.stacking
                opacity: page.stacking ? Theme.opacityLow : 1.0
                // Laid out at its natural size (the room it gets divided by the
                // scale), then scaled from its top-left corner: everything in it
                // shrinks together, touch areas included.
                readonly property real roomX: page.portrait ? 0 : (page.lefty ? 0 : viewfinderZone.x + viewfinderZone.width)
                readonly property real roomY: page.portrait ? viewfinderZone.y + viewfinderZone.height : 0
                readonly property real roomW: page.portrait ? parent.width : parent.width - viewfinderZone.width
                readonly property real roomH: parent.height - roomY
                x: roomX; y: roomY
                width: roomW / page.deckScale; height: roomH / page.deckScale
                scale: page.deckScale
                transformOrigin: Item.TopLeft

                // Column proportions, RAWfish: 20 / 41 / 19 / rest of usable width.
                readonly property real sideMargin: Math.max(Theme.paddingMedium, width * 0.015)
                readonly property real columnGap: Math.max(1, Math.round(Theme.pixelRatio))
                readonly property real usableWidth: width - 2 * sideMargin - 3 * columnGap
                // The centre column a little wider than RAWfish's (41 %): the
                // fine white-balance buttons and readouts sit either side of
                // the shutter; the wheels and the left buttons each give a bit.
                readonly property real leftW:   Math.round(usableWidth * 0.18)
                readonly property real centerW: Math.round(usableWidth * 0.46)
                readonly property real speedW:  Math.round(usableWidth * 0.18)
                readonly property real isoW:    usableWidth - leftW - centerW - speedW

                // Tiny UI-version badge (so the running build is identifiable),
                // kept clear of the screen's rounded corner (ui 177: was 2 px
                // from the edge, cut by the JP2's corner).
                Label {
                    anchors { right: parent.right; bottom: parent.bottom; bottomMargin: 2
                              rightMargin: Math.round(2.5 * page.deckMm) }
                    text: "ui " + app.uiVersion
                    font.pixelSize: Theme.fontSizeTiny
                    color: app.uiTextColor
                    opacity: 0.6
                    z: 10
                }

                // Landscape: no notch band, so the four text buttons (zebra,
                // peak, grid, AE) sit in a row at the top of the deck.
                Row {
                    id: sideButtons
                    visible: !page.portrait
                    anchors { left: parent.left; right: parent.right; top: parent.top }
                    height: visible ? Theme.itemSizeSmall / 2 : 0
                    Repeater {
                        model: [ qsTr("zebra"), qsTr("peak"), qsTr("level"), qsTr("AE") ]
                        Item {
                            width: sideButtons.width / 4; height: sideButtons.height
                            readonly property bool on: index === 0 ? viewfinder.zebra
                                                     : index === 1 ? viewfinder.peaking
                                                     : index === 2 ? page.levelOn : false
                            Label {
                                anchors.centerIn: parent; text: modelData
                                font.pixelSize: Theme.fontSizeExtraSmall; font.bold: parent.on
                                color: app.uiTextColor
                                opacity: parent.on ? 1.0 : Theme.opacityHigh
                            }
                            MouseArea {
                                anchors.fill: parent
                                onClicked: {
                                    if (index === 0) viewfinder.zebra = !viewfinder.zebra
                                    else if (index === 1) viewfinder.peaking = !viewfinder.peaking
                                    else if (index === 2) { if (page.levelAvailable) page.levelOn = !page.levelOn }
                                    else page.backToAuto()          // same as in portrait
                                }
                                onPressAndHold: if (index === 2) page.zeroLevel()
                            }
                        }
                    }
                }

                // Caption header row (CAM / EV / SPEED / ISO).
                Row {
                    id: header
                    visible: !settingsMenu.simpleHides("headers")
                    anchors { left: parent.left; right: parent.right; top: sideButtons.bottom
                              leftMargin: deck.sideMargin; rightMargin: deck.sideMargin
                              topMargin: Theme.paddingSmall }
                    height: Theme.fontSizeTiny
                    spacing: deck.columnGap
                    Repeater {
                        model: [ { t: qsTr("CAM"), w: deck.leftW },
                                 { t: qsTr("EV"),  w: deck.centerW },
                                 { t: qsTr("SPEED"), w: deck.speedW },
                                 { t: qsTr("ISO"), w: deck.isoW } ]
                        Label {
                            width: modelData.w; height: parent.height
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            color: app.captionColor; opacity: Theme.opacityHigh
                            font { pixelSize: Theme.fontSizeTiny; bold: true }
                            text: modelData.t
                        }
                    }
                }

                // The four-column grid below the header.
                Row {
                    anchors { left: parent.left; right: parent.right
                              top: header.bottom; bottom: parent.bottom
                              leftMargin: deck.sideMargin; rightMargin: deck.sideMargin }
                    spacing: deck.columnGap

                    // Column 1: focal / type / focus, each a third of the height;
                    // in simple mode (no TYPE) focal and focus take a half each,
                    // so they stay evenly spread and centred.
                    Column {
                        width: deck.leftW
                        height: parent.height
                        // ui 166: the three buttons start lower (8 % of the column
                        // free at the top) and share the rest down to the bottom.
                        topPadding: Math.round(parent.height * 0.08)
                        CycleButton {
                            width: parent.width; height: (parent.height - parent.topPadding) / page.leftButtons
                            compact: page.compactDeck
                            caption: qsTr("FOCAL")
                            // The 35 mm-equivalent focal length of the current camera
                            // (caps), its id until the engine has reported it.
                            // 35 mm-equivalent focal length, marked "(=35)"
                            // so it is clear it is the equivalent, not the real
                            // focal (which is ~5 mm on a phone).
                            // Simple mode: the camera's role (standard, wide, tele, selfie).
                            value: !settingsMenu.advanced && page.cameraRoleName() !== "" ? page.cameraRoleName()
                                   : viewfinder.caps.focalEq > 0
                                   ? qsTr("%1mm").arg(Math.round(viewfinder.caps.focalEq))
                                   : qsTr("cam %1").arg(viewfinder.cameraId)
                            subCaption: settingsMenu.advanced && viewfinder.caps.focalEq > 0 ? qsTr("(=35)") : ""
                            // A tap cycles the back cameras; a long press goes to
                            // the front one; from the front, a tap returns to the
                            // last back camera. With one back and one front camera
                            // a tap toggles them. Without facings (an old engine),
                            // a tap cycles every camera as before.
                            onCycle: page.switchCamera(false)
                            onHeld: page.switchCamera(true)
                        }
                        CycleButton {
                            width: parent.width; height: (parent.height - parent.topPadding) / page.leftButtons
                            compact: page.compactDeck
                            caption: qsTr("TYPE"); value: settingsMenu.hdrOn ? (page.ownJpeg ? qsTr("HDR\n+ JPG") : qsTr("HDR")) : page.typeLabel(page.typeChosen)
                            // A photo being taken or computed (viewfinder.processing):
                            // three dots turn round the button, each a little behind
                            // and fainter than the one before.
                            Item {
                                id: busyDots
                                anchors.fill: parent
                                visible: viewfinder.processing
                                readonly property real dot: Math.max(2, Math.round(0.6 * page.deckMm))
                                readonly property real r: Math.min(width, height) / 2 - dot
                                property real t: 0
                                NumberAnimation on t { from: 0; to: 1; duration: 1400; loops: Animation.Infinite; running: busyDots.visible }
                                Repeater {
                                    model: 3
                                    Rectangle {
                                        readonly property real a: 2 * Math.PI * (busyDots.t - index * 0.06) - Math.PI / 2
                                        width: busyDots.dot; height: width; radius: width / 2
                                        x: busyDots.width / 2 + busyDots.r * Math.cos(a) - width / 2
                                        y: busyDots.height / 2 + busyDots.r * Math.sin(a) - height / 2
                                        color: Theme.highlightColor
                                        opacity: 1.0 - 0.3 * index
                                    }
                                }
                            }
                            visible: page.typeButtonShown
                            // Greyed on a Σ speed (stacking writes a DNG only), and
                            // where there is nothing to choose, no DNG or HDR: a tap then says why.
                            enabled: !page.stackSelected
                            opacity: page.stackSelected ? Theme.opacityLow : 1.0
                            // (the words alone: the dots of a photo being made stay clear)
                            textColor: page.typeChoices.length < 2 || settingsMenu.hdrOn ? Theme.rgba("white", Theme.opacityLow) : "white"
                            onCycle: {
                                var t = page.typeChoices          // see typeChoices
                                if (t.length < 2 || settingsMenu.hdrOn) { noDngTimer.restart(); return }
                                page.chooseType(t[(t.indexOf(page.typeChosen)+1) % t.length])
                                if (settingsMenu.vibrateTypeChangeMs > 0) typeFeedback.start()   // a very short tick
                            }
                        }
                        CycleButton {
                            width: parent.width; height: (parent.height - parent.topPadding) / page.leftButtons
                            compact: page.compactDeck
                            caption: qsTr("FOCUS")
                            visible: !settingsMenu.simpleHides("focus")   // simple mode: auto focus, no button
                            // Scenes: off. The flash: greyed but touchable, to say why.
                            // A fixed lens (the selfie): "fixed", greyed, nothing to change.
                            enabled: !page.sceneOn && !page.fixedFocus; opacity: (page.controlsLocked || page.fixedFocus) ? Theme.opacityLow : 1.0
                            // Manual focus shows the distance; the others a short label.
                            // The distance is red while this camera has no focus
                            // calibration (the HAL's lens value taken as 1:1), white
                            // once a table is in force (caps focus_cal).
                            value: page.fixedFocus ? qsTr("fixed") : page.focusModeLabel(page.focusMode)
                            textColor: "white"           // an uncalibrated lens shows its value in diopters instead of a red distance
                            onCycle: {
                                // auto <-> manual. Entering manual by this button starts
                                // one search in the middle of the frame: the distance found
                                // is the manual one to begin with (a start that restores a
                                // manual distance does not search: it keeps that distance).
                                if (page.flashAuto) { page.flashLockedNotice(); return }   // the flash: the camera's own focus
                                if (page.focusMode === "manual") { page.focusMode = "cont"; return }
                                page.searchOnManual = true                // "fc mode manual search" (onFocusModeChanged)
                                page.focusMode = "manual"
                            }
                        }
                    }

                    // Column 2: histogram (top third) + shutter (centred below).
                    Item {
                        width: deck.centerW
                        height: parent.height

                        // RGB histogram: 64 bins per colour from the chosen source
                        // (viewfinder.histR/G/B), with a clipping bar at each
                        // side whose height is the share of clipped pixels
                        // (left: at black, right: at white).
                        Canvas {
                            id: histogram
                            y: Math.round(2 * page.deckMm)          // ui 166: a little lower
                            width: parent.width
                            // 44 % of the column in the normal deck (was 34 %), 26 % in the
                            // compact one (was 20 %: the JP2 in 4:3 is compact on the phone)
                            // -- never so much that the + / shutter / - block lacks room.
                            readonly property real blockMin: 2 * Theme.itemSizeSmall + Theme.itemSizeLarge
                                                             + (page.compactDeck ? 3 : 6) * page.deckMm
                            height: Math.max(0, Math.min(parent.height * (page.compactDeck ? 0.26 : 0.44),
                                                         parent.height - y - blockMin - 3 * page.deckMm))
                            opacity: settingsMenu.simpleHides("histogram") ? 0.0 : 0.85
                            readonly property real barW: Math.max(2, Math.round(Theme.paddingSmall / 2))
                            readonly property bool hdr: settingsMenu.hdrOn
                            onHdrChanged: requestPaint()
                            function drawChannel(ctx, values, color, x0, w, h) {
                                if (!values || values.length === 0) return
                                ctx.beginPath()
                                ctx.moveTo(x0, h)
                                for (var i = 0; i < values.length; ++i)
                                    ctx.lineTo(x0 + i * w / (values.length - 1), h - values[i] / 1000 * h)
                                ctx.lineTo(x0 + w, h)
                                ctx.closePath()
                                ctx.fillStyle = color
                                ctx.fill()
                            }
                            function strokeChannel(ctx, values, color, x0, w, h) {
                                if (!values || values.length === 0) return
                                ctx.beginPath()
                                for (var i = 0; i < values.length; ++i) {
                                    var px = x0 + i * w / (values.length - 1), py = h - values[i] / 1000 * h
                                    if (i === 0) ctx.moveTo(px, py); else ctx.lineTo(px, py)
                                }
                                ctx.lineWidth = 2
                                ctx.strokeStyle = color
                                ctx.stroke()
                            }
                            onPaint: {
                                var ctx = getContext("2d")
                                ctx.clearRect(0, 0, width, height)
                                var x0 = barW + 1, w = width - 2 * (barW + 1)
                                ctx.strokeStyle = Qt.rgba(1,1,1,0.15)
                                ctx.beginPath(); ctx.moveTo(x0, height-1); ctx.lineTo(x0 + w, height-1); ctx.stroke()
                                drawChannel(ctx, viewfinder.histR, Qt.rgba(1.0, 0.2, 0.15, 0.32), x0, w, height)
                                drawChannel(ctx, viewfinder.histG, Qt.rgba(0.2, 1.0, 0.35, 0.28), x0, w, height)
                                drawChannel(ctx, viewfinder.histB, Qt.rgba(0.25, 0.55, 1.0, 0.32), x0, w, height)
                                // The spot's own tones (a light reference set), brighter and
                                // outlined over the whole picture's: where the circle sits.
                                if (viewfinder.spotHistG.length > 0) {
                                    strokeChannel(ctx, viewfinder.spotHistR, Qt.rgba(1.0, 0.45, 0.4, 0.95), x0, w, height)
                                    strokeChannel(ctx, viewfinder.spotHistG, Qt.rgba(0.5, 1.0, 0.6, 0.95), x0, w, height)
                                    strokeChannel(ctx, viewfinder.spotHistB, Qt.rgba(0.55, 0.75, 1.0, 0.95), x0, w, height)
                                }
                                // Clipping bars: full height = 10% of the pixels clipped.
                                var lo = Math.min(1, viewfinder.histClipLow / 10) * height
                                var hi = Math.min(1, viewfinder.histClipHigh / 10) * height
                                ctx.fillStyle = Qt.rgba(0.4, 0.6, 1.0, 0.9)
                                ctx.fillRect(0, height - lo, barW, lo)
                                // HDR: the white of the viewfinder may well be kept by
                                // the photo (its short frames): a hint, no longer a loss
                                ctx.fillStyle = Qt.rgba(1.0, 0.3, 0.3, hdr ? 0.3 : 0.9)
                                ctx.fillRect(width - barW, height - hi, barW, hi)
                            }
                            Connections {
                                target: viewfinder
                                onHistogramChanged: histogram.requestPaint()
                            }
                        }

                        // EV wheel overlaid on the histogram band (auto and
                        // priority modes): the HAL's compensation in full
                        // auto, the loop target's shift in priority modes.
                        ValueWheel {
                            id: evWheel
                            // Hidden with the wheels: the brightness slider is the same control.
                            visible: !exposure.fullManual && !settingsMenu.simpleHides("wheels")
                            enabled: !page.sceneOn; opacity: page.sceneOn ? Theme.opacityLow : 1.0
                            anchors.left: parent.left
                            anchors.right: parent.right
                            y: histogram.y                          // over the histogram
                            height: histogram.height
                            model: page.evModel
                            currentValue: exposure.evSteps
                            valueLabel: page.evLabel
                            orientationHorizontal: true
                            onValueSelected: exposure.setEv(value)
                        }
                        // Full manual: the EV wheel is replaced by a number, the
                        // measured offset in stops from what auto would choose.
                        Label {
                            anchors.centerIn: histogram
                            visible: exposure.fullManual
                            color: app.deckTextColor
                            font { pixelSize: Theme.fontSizeLarge; bold: true }
                            // the same measure as the sun's label (with its
                                // "at least / at most" marks when clipped)
                            text: exposure.stopsText()
                        }

                        // Shutter (Jolla system icon) with zoom + above and zoom -
                        // below. Advanced: below the histogram band, pushed down
                        // 4 mm (real size) so the shutter sits under the thumb.
                        // Simple (no histogram, no EV wheel): the three are
                        // centred in the whole column, with more air between.
                        Column {
                            id: shutterBlock
                            anchors.horizontalCenter: parent.horizontalCenter
                            readonly property real mm: Screen.pixelDensity > 0 ? Screen.pixelDensity : 16
                            readonly property bool simple: settingsMenu.simpleHides("histogram")
                            readonly property real contentH: 2 * Theme.itemSizeSmall + Theme.itemSizeLarge + 2 * spacing
                            y: simple ? (parent.height - contentH) / 2 : histogram.y + histogram.height + (page.compactDeck ? 1.5 : 3) * mm
                            width: parent.width                  // the three + / - spread across the column
                            height: contentH
                            // Normal deck: the block spreads over the height left under
                            // the histogram (ui 164), down to 2 mm from the bottom.
                            // The block spreads over the height left under the histogram,
                            // down to ~2 mm from the bottom, in both decks (ui 165).
                            spacing: simple ? 6 * mm
                                   : Math.max((page.compactDeck ? 1.5 : 3) * mm,
                                              (parent.height - histogram.y - histogram.height - (page.compactDeck ? 2 : 3.5) * mm
                                               - 2 * Theme.itemSizeSmall - Theme.itemSizeLarge) / 2)

                            // Three "+" spread across the column: warmth, zoom, tint;
                            // three "−" below the shutter likewise. A tap shows for a
                            // moment what it added; the readouts either side of the
                            // shutter give the white balance in force, in real terms
                            // (kelvin, and the tint as Duv x 1000), estimated by the
                            // engine from the camera's colour gains.
                            Row {
                                width: parent.width; height: Theme.itemSizeSmall
                                Repeater {
                                    model: 3
                                    MouseArea {
                                        width: parent.width / 3; height: parent.height
                                        enabled: index === 1 || settingsMenu.advanced
                                        opacity: enabled ? 1.0 : 0.0
                                        // (no onDoubleClicked: with it connected, Qt swallows the
                                        // second tap of a pair; zoomTap tells a double tap itself)
                                        onClicked: index === 0 ? page.fineWb("warmth", +1) : index === 2 ? page.fineWb("tint", +1)
                                                   : page.zoomTap(+1)
                                        // held: a progressive zoom in (see zoomHoldBegin), or the
                                        // warmth or tint runs (wbHoldBegin)
                                        onPressAndHold: if (index === 1) page.zoomHoldBegin(+1); else page.wbHoldBegin(index === 0 ? "warmth" : "tint", +1)
                                        onReleased: { if (index === 1) page.zoomHoldEnd(); else page.wbHoldEnd() }
                                        onCanceled: { if (index === 1) page.zoomHoldEnd(); else page.wbHoldEnd() }
                                        // the colour says what it does: warm, neutral (zoom), magenta
                                        Label { anchors.centerIn: parent; text: "+"
                                                font.pixelSize: Theme.fontSizeLarge
                                                color: index === 0 ? "#ffb060" : index === 2 ? "#ff70d0" : app.deckTextColor }
                                    }
                                }
                            }

                            Item {
                                width: parent.width; height: Theme.itemSizeLarge
                                // left: the colour temperature; right: the tint
                                // A double tap on a readout resets its shift (back to the AWB);
                                // a 2.1 s press measures the white on the spot / the middle and
                                // keeps it (a ring fills meanwhile; release early to cancel).
                                // The readouts sit between their own + and - (the
                                // warmth's in the left third, the tint's in the right
                                // third), no longer against the shutter.
                                Label {
                                    id: cctReadout
                                    // one character further out than the thirds, clear of the shutter
                                    x: parent.width / 6 - width / 2 - Theme.fontSizeTiny * 0.6
                                    anchors.verticalCenter: parent.verticalCenter
                                    visible: settingsMenu.advanced
                                    horizontalAlignment: Text.AlignHCenter
                                    // Two lines, always: the offset asked, the value in force
                                    // (a pick's progress message replaces the first line).
                                    text: (page.fineShown === "warmth" && page.pickMessage ? page.fineText : page.warmthOffset)
                                          + "\n" + (viewfinder.wbCct > 0 ? viewfinder.wbCct + "K" : "")
                                    font.pixelSize: Theme.fontSizeTiny
                                    lineHeight: 0.9
                                    color: page.warmthColor
                                    MouseArea { anchors.fill: parent; anchors.margins: -Theme.paddingSmall
                                                onDoubleClicked: page.fineReset("warmth")
                                                onPressed: page.pickHoldStart(); onReleased: page.pickHoldStop(); onCanceled: page.pickHoldStop() }
                                }
                                Label {
                                    id: tintReadout
                                    x: parent.width * 5 / 6 - width / 2 + Theme.fontSizeTiny * 0.6
                                    anchors.verticalCenter: parent.verticalCenter
                                    horizontalAlignment: Text.AlignHCenter
                                    visible: settingsMenu.advanced
                                    text: (page.fineShown === "tint" && page.pickMessage ? page.fineText : page.tintOffset)
                                          + "\n" + (viewfinder.wbCct > 0 ? page.duvLabel(viewfinder.wbDuv) : "")
                                    font.pixelSize: Theme.fontSizeTiny
                                    lineHeight: 0.9
                                    color: page.tintColor
                                    MouseArea { anchors.fill: parent; anchors.margins: -Theme.paddingSmall
                                                onDoubleClicked: page.fineReset("tint")
                                                onPressed: page.pickHoldStart(); onReleased: page.pickHoldStop(); onCanceled: page.pickHoldStop() }
                                }
                                // The ring of a white-balance pick being held (2.1 s).
                                Canvas {
                                    id: pickRing
                                    anchors.centerIn: shutter
                                    width: shutter.width + 2 * Theme.paddingMedium; height: width
                                    visible: page.pickProgress > 0
                                    onVisibleChanged: requestPaint()
                                    Connections { target: page; onPickProgressChanged: pickRing.requestPaint() }
                                    onPaint: {
                                        var ctx = getContext("2d")
                                        ctx.clearRect(0, 0, width, height)
                                        ctx.beginPath()
                                        ctx.arc(width / 2, height / 2, width / 2 - 3, -Math.PI / 2, -Math.PI / 2 + 2 * Math.PI * page.pickProgress)
                                        ctx.lineWidth = 4
                                        ctx.strokeStyle = "#80d8ff"
                                        ctx.stroke()
                                    }
                                }
                                MouseArea {
                                    id: shutter
                                    anchors.centerIn: parent
                                    width: Theme.itemSizeLarge; height: width
                                    enabled: viewfinder.running
                                    onClicked: page.capture()
                                    Image {
                                        anchors.fill: parent
                                        source: "image://theme/icon-camera-shutter"
                                        opacity: shutter.pressed ? 0.5 : 1.0
                                    }
                                    // HDR on: said on the button itself, a little wider than its
                                    // disc (0.85 of the icon): the H and the R stand out of it.
                                    Label {
                                        anchors.centerIn: parent
                                        visible: settingsMenu.hdrOn
                                        text: qsTr("HDR")
                                        color: Theme.highlightColor
                                        style: Text.Outline; styleColor: "black"
                                        font { pixelSize: Math.round(shutter.width * 0.50); bold: true }
                                    }
                                }
                            }

                            Row {
                                width: parent.width; height: Theme.itemSizeSmall
                                Repeater {
                                    model: 3
                                    MouseArea {
                                        width: parent.width / 3; height: parent.height
                                        enabled: index === 1 || settingsMenu.advanced
                                        opacity: enabled ? 1.0 : 0.0
                                        onClicked: index === 0 ? page.fineWb("warmth", -1) : index === 2 ? page.fineWb("tint", -1)
                                                   : page.zoomTap(-1)
                                        // held: a progressive zoom out
                                        onPressAndHold: if (index === 1) page.zoomHoldBegin(-1); else page.wbHoldBegin(index === 0 ? "warmth" : "tint", -1)
                                        onReleased: { if (index === 1) page.zoomHoldEnd(); else page.wbHoldEnd() }
                                        onCanceled: { if (index === 1) page.zoomHoldEnd(); else page.wbHoldEnd() }
                                        // cool, neutral (zoom), green
                                        Label { anchors.centerIn: parent; text: "−"
                                                font.pixelSize: Theme.fontSizeLarge
                                                color: index === 0 ? "#70b8ff" : index === 2 ? "#70e080" : app.deckTextColor }
                                    }
                                }
                            }
                        }
                    }

                    // Simple mode: a brightness slider where the wheels were
                    // (the EV wheel is hidden too: both drive the same AE
                    // compensation, one control is enough).
                    BrightnessSlider {
                        id: brightness
                        visible: settingsMenu.simpleHides("wheels")
                        width: visible ? deck.speedW + deck.isoW : 0
                        height: parent.height
                        exposure: exposure
                        caps: viewfinder.caps
                    }

                    // Column 3: shutter-speed wheel. Live (turning with the
                    // exposure) until touched, then frozen = manual.
                    Item {
                        width: brightness.visible ? 0 : deck.speedW
                        visible: !brightness.visible
                        height: parent.height
                        ValueWheel {
                            anchors.fill: parent
                            visible: !settingsMenu.simpleHides("wheels")
                            enabled: !page.controlsLocked; opacity: page.controlsLocked ? Theme.opacityLow : 1.0
                            model: page.shutterModel
                            currentValue: exposure.displayShutterNs
                            live: !exposure.shutterManual
                            liveText: page.shutterLabel(exposure.displayShutterNs)
                            valueLabel: page.shutterLabel
                            prefixFor: page.shutterPrefix           // Σ for stacked speeds
                            subFor: page.shutterSub                 // real shot time, second line
                            onTouched: exposure.touchShutter()
                            onValueSelected: exposure.setShutterNs(value)
                        }
                        // With the flash on the wheel is greyed (it does not take touches):
                        // a touch here says why.
                        MouseArea { anchors.fill: parent; z: 10; enabled: page.flashAuto; onClicked: page.flashLockedNotice() }
                        Label {
                            anchors { bottom: parent.bottom; horizontalCenter: parent.horizontalCenter }
                            visible: !exposure.shutterManual && !settingsMenu.simpleHides("wheels")
                            text: qsTr("auto")
                            font.pixelSize: Theme.fontSizeTiny; color: app.captionColor
                            opacity: Theme.opacityHigh
                        }
                    }

                    // Column 4: ISO wheel, same behaviour.
                    Item {
                        width: brightness.visible ? 0 : deck.isoW
                        visible: !brightness.visible
                        height: parent.height
                        ValueWheel {
                            anchors.fill: parent
                            anchors.leftMargin: page.compactDeck ? Theme.paddingLarge : 0   // compact: a little to the right
                            visible: !settingsMenu.simpleHides("wheels")
                            enabled: !page.controlsLocked; opacity: page.controlsLocked ? Theme.opacityLow : 1.0
                            model: page.isoModel
                            currentValue: exposure.displayIso
                            live: !exposure.isoManual
                            liveText: page.isoLabel(exposure.displayIso)
                            valueLabel: page.isoLabel
                            onTouched: exposure.touchIso()
                            onValueSelected: exposure.setIso(value)
                        }
                        // With the flash on the wheel is greyed (it does not take touches):
                        // a touch here says why.
                        MouseArea { anchors.fill: parent; z: 10; enabled: page.flashAuto; onClicked: page.flashLockedNotice() }
                        Label {
                            anchors { bottom: parent.bottom; horizontalCenter: parent.horizontalCenter }
                            visible: !exposure.isoManual && !settingsMenu.simpleHides("wheels")
                            text: qsTr("auto")
                            font.pixelSize: Theme.fontSizeTiny; color: app.captionColor
                            opacity: Theme.opacityHigh
                        }
                    }
                }
            }
                    }                                   // cameraContent
                }                                       // VisualItemModel
            }                                           // switcher
            // A photo developed again from its DNG, with sliders (HdrTuner.qml): one of
            // the gallery, by its Develop button. Over everything until closed.
            HdrTuner {
                id: hdrTuner
                anchors.fill: parent
                z: 900
                menu: settingsMenu
                viewfinder: viewfinder
                portrait: page.portrait
                onClosed: if (saved !== "" && galleryLoader.item) galleryLoader.item.showFile(saved)
            }
            // The screenshot's flash: the whole screen, over Develop, the gallery and
            // the menus. The photo's (captureFlash) is on the viewfinder only: it
            // stayed hidden under them. On, then off at once, as the photo's.
            Rectangle {
                id: screenshotFlashItem
                anchors.fill: parent
                z: 2000
                color: "white"
                opacity: 0
                SequentialAnimation {
                    id: screenshotFlash
                    PropertyAction { target: screenshotFlashItem; property: "opacity"; value: 0.8 }
                    PauseAnimation { duration: 60 }
                    PropertyAction { target: screenshotFlashItem; property: "opacity"; value: 0 }
                }
            }
        }
    }
}
