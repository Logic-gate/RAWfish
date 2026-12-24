/*
 * FiltersPanel.qml -- the filters' panel (docs/FILTERS.md;
 * patches 0578, 0580): pulled in from the right by a right-to-left swipe
 * that starts inside the image (a swipe from the screen's very edge is the
 * system's).
 *
 * Two positions (patch 0580), and closed:
 *  - "full": the strength slider, then the effects as small squares and
 *    the chosen one's choices (for Colour: "none" and the LUT files);
 *  - "strip": only that slider, at the image's right edge, vertical, thin,
 *    on a transparent background: the image stays in view, and the camera
 *    can be used meanwhile (the image takes touches again);
 *  - closed.
 * A swipe to the right anywhere on the panel -- a square, a name, the
 * slider's strip, the empty parts -- pushes it back, following the finger:
 * from full to the strip, from the strip to closed (as the menu goes back up
 * by a swipe up anywhere on it); with only the strip out, a swipe to the
 * right on the image hides it too (patch 0582). A swipe to the left (on the
 * strip, or on the image) brings it out to full. A tap outside the full
 * panel takes it to the strip.
 *
 * A tap on a square that is not the chosen one makes it the chosen one
 * (its slider shown) and turns its effect on if it was off, never off, so
 * that an effect can be reached again to change its level (patch 0623); a
 * tap on the chosen square turns its effect off, or on. Moving the
 * slider turns the chosen one on. Each start of the app begins with every effect off, their levels
 * kept (patch 0585).
 *
 * The effects: Colour (a LUT and its strength), Bleach (the bleach
 * bypass), Vignette (patch 0581), Grain and Soft (patch 0583), Super 8
 * (patch 0584), Rolapoid (0695), Leaks (0586), Toning and Split (0589: Toning and
 * Split show their toners and pairs as choices, under what they do), each square
 * marked when its effect is on. Before them, the adjustments (patch 0671):
 * Haze, Contrast, Vibrance, Saturation, the last three -100..100 with 0 in
 * the middle of the slider. The slider is the chosen effect's strength.
 *
 * The settings are the menu's (SettingsMenu: filterLut, filterLutStrength,
 * kept in rawfish-ir.conf [filters]); the panel only shows and changes them.
 * The camera page holds it in a box the size of the image, clipped: it
 * slides in at the image's right edge, never over the deck.
 */
import QtQuick 2.6
import Sailfish.Silica 1.0

Item {
    id: fp
    property var menu                           // SettingsMenu: the settings and their commands
    property var viewfinder
    // At rest: "closed", "strip" or "full".
    property string rest: "closed"
    readonly property bool open: rest !== "closed"
    readonly property bool full: rest === "full"
    // The slider's strip, at the panel's left edge (with only the strip out,
    // it is what shows at the image's right edge); the whole panel.
    readonly property real stripW: Theme.itemSizeMedium
    readonly property real panelW: Math.min(width, Math.max(width * 0.6, 5 * Theme.iconSizeMedium + stripW))
    function restShown(r) { return r === "full" ? panelW : r === "strip" ? stripW : 0 }
    // How much of the panel is in the image: set by a swipe as the finger
    // moves (dragTo), and by settle at its end.
    property real shown: 0
    property bool dragging: false
    // The effect whose choices and strength are shown.
    property string effect: "lut"
    // The effects, as squares: key, the word in the square, the long name,
    // what it does (the effects without choices show it under the squares).
    readonly property var allEffects: [
        { key: "haze", word: qsTr("Haze removal"), name: qsTr("Haze removal"),
          what: qsTr("Clears the veil of mist or distance. Approximate in the viewfinder; exact in the photo.") },
        { key: "contrast", word: qsTr("Contrast"), name: qsTr("Contrast"),
          what: qsTr("Harder upwards, softer downwards; 0 in the middle.") },
        { key: "vibrance", word: qsTr("Vibrance"), name: qsTr("Vibrance"),
          what: qsTr("Livens the pale colours, spares the strong ones and skin; muted downwards.") },
        { key: "saturation", word: qsTr("Saturation"), name: qsTr("Saturation"),
          what: qsTr("All the colours alike: doubled at the top, black and white at the bottom.") },
        { key: "lut", word: qsTr("Colour"), name: qsTr("Colour table (LUT)"), what: "" },
        { key: "tone", word: qsTr("Toning"), name: qsTr("Toning"),
          what: qsTr("Black and white, toned as an old print:") },
        { key: "split", word: qsTr("Split"), name: qsTr("Split toning"),
          what: qsTr("Shadows tinted one way, highlights another:") },
        { key: "bleach", word: qsTr("Bleach"), name: qsTr("Bleach bypass"),
          what: qsTr("A film developed without bleach: muted colours, harder contrast.") },
        { key: "vignette", word: qsTr("Vignette"), name: qsTr("Vignette"),
          what: qsTr("Darker edges, the corners darkest.") },
        { key: "grain", word: qsTr("Grain"), name: qsTr("Film grain"),
          what: qsTr("Grain as on film, faint in the blacks, the picture softer beneath. A new pattern at each turning on. Its size, as a film's speed:") },
        { key: "soft", word: qsTr("Soft"), name: qsTr("Soft focus"),
          what: qsTr("An old lens's softness.") },
        { key: "super8", word: qsTr("Super 8"), name: qsTr("Super 8 film"),
          what: qsTr("Its colours, flicker, scratches, dust or a hair, in the gate's frame. Turning it on also sets grain, leaks, soft focus and vignette. A new moment at each turning on, kept in the photo.") },
        { key: "rolapoid", word: qsTr("Rolapoid"), name: qsTr("Rolapoid"),
          what: qsTr("The photo as an old instant one: square, in its card, blue blacks and cream whites. Goes to the wide camera, zoomed one step. Its settings: rolapoid.conf. The Super 8 film goes off.") },
        { key: "leaks", word: qsTr("Leaks"), name: qsTr("Light leaks"),
          what: qsTr("Warm glows from an edge, as light in an old camera. A new moment at each turning on, kept in the photo.") }
    ]
    // the toners' and the pairs' names, shown
    function kindLabel(k) {
        return k === "sepia" ? qsTr("Sepia") : k === "selenium" ? qsTr("Selenium") : k === "blue" ? qsTr("Blue (cyanotype)") : k === "copper" ? qsTr("Copper")
             : k === "green" ? qsTr("Green") : k === "platinum" ? qsTr("Platinum")
             : k === "teal-orange" ? qsTr("Teal / orange") : k === "blue-yellow" ? qsTr("Blue / yellow")
             : k === "purple-gold" ? qsTr("Purple / gold") : k === "green-magenta" ? qsTr("Green / magenta")
             : k === "100" ? qsTr("Fine (100)") : k === "400" ? qsTr("Medium (400)")
             : k === "1600" ? qsTr("Coarse (1600)") : k === "3200" ? qsTr("Very coarse (3200, pushed)") : k
    }
    // the effects shown: [filters] filterShown (patch 0613)
    readonly property var effects: !menu ? allEffects
        : allEffects.filter(function (e) { return menu.filterIsShown(e.key) })
    // the chosen effect hidden: the first shown one instead
    onEffectsChanged: if (menu && effects.length > 0 && !menu.filterIsShown(effect)) effect = effects[0].key
    function effectInfo(key) {
        for (var i = 0; i < allEffects.length; ++i) if (allEffects[i].key === key) return allEffects[i]
        return allEffects[0]
    }
    signal opened()                             // the first opening ends the swipe handle

    visible: shown > 0
    Behavior on shown { enabled: !fp.dragging; NumberAnimation { duration: 180; easing.type: Easing.OutQuad } }

    // A swipe in progress: d = how far the finger went towards the left
    // since it touched (negative: towards the right), from where it rests.
    function dragTo(d) {
        dragging = true
        shown = Math.max(0, Math.min(panelW, restShown(rest) + d))
    }
    // The ONE way the panel comes to rest (as the menu's settle: a drag
    // given up half-way never leaves it there).
    function settle(r) {
        dragging = false
        var was = rest
        rest = r
        shown = restShown(r)
        if (r === "full" && was !== "full" && menu) menu.lutRefresh()
        if (r !== "closed" && was === "closed") opened()
    }
    // A swipe let go: the position it was taken to, a fifth of the way
    // being enough -- towards full from the strip or closed, towards the
    // strip from full, closed from the strip (a fifth of the strip: a finger
    // on it has little room left before the screen's edge).
    function release() {
        var s = shown, part = (panelW - stripW) * 0.2
        if (rest === "full") settle(s > panelW - part ? "full" : s > stripW * 0.5 ? "strip" : "closed")
        else if (rest === "strip") settle(s > stripW + part ? "full" : s > stripW * 0.8 ? "strip" : "closed")
        else settle(s > panelW * 0.2 ? "full" : "closed")
    }

    // A press of the panel that may become a swipe: `area` a MouseArea, x
    // and y in the panel's own box (fp: it does not move, the body does --
    // in the moving body's coordinates the finger would seem to stand still
    // as the body follows it); a
    // move to the right (or, on the strip, to the left) of more than a
    // finger's width, mostly sideways, makes it the panel's. The item's own
    // tap is then not made (swiped).
    function swipeStart(area, x, y) { area.startX = x; area.startY = y; area.swiped = false }
    function swipeMove(area, x, y, both) {
        var dx = x - area.startX, dy = y - area.startY
        if (!area.swiped && Math.abs(dx) > Theme.paddingLarge && Math.abs(dx) > Math.abs(dy) && (dx > 0 || both))
            area.swiped = true
        if (area.swiped) dragTo(-dx)
    }

    // Outside the full panel: a tap or a swipe to the right takes it to the
    // strip; nothing reaches the image under it meanwhile (no focus point
    // set by mistake). With only the strip out, the image is free.
    MouseArea {
        id: outsideArea
        anchors.fill: parent
        enabled: fp.full
        property real startX: 0
        property real startY: 0
        property bool swiped: false
        onPressed: fp.swipeStart(outsideArea, mouse.x, mouse.y)
        onPositionChanged: fp.swipeMove(outsideArea, mouse.x, mouse.y, false)
        onReleased: if (swiped) fp.release(); else fp.settle("strip")
        onCanceled: fp.settle(fp.rest)
    }

    Item {
        id: body
        x: fp.width - fp.shown
        width: fp.panelW; height: fp.height

        // --- the right part: the effects and their choices (full only) ---
        Item {
            id: choices
            anchors { left: strip.right; top: parent.top; bottom: parent.bottom; right: parent.right }
            Rectangle { anchors.fill: parent; color: "black"; opacity: 0.8 }
            // its empty parts: a swipe pushes the panel back; a tap does nothing
            MouseArea {
                id: emptyArea
                anchors.fill: parent
                property real startX: 0
                property real startY: 0
                property bool swiped: false
                onPressed: { var p = emptyArea.mapToItem(fp, mouse.x, mouse.y); fp.swipeStart(emptyArea, p.x, p.y) }
                onPositionChanged: { var p = emptyArea.mapToItem(fp, mouse.x, mouse.y); fp.swipeMove(emptyArea, p.x, p.y, false) }
                onReleased: if (swiped) fp.release()
                onCanceled: if (swiped) fp.settle(fp.rest)
            }
            Label {
                id: title
                anchors { top: parent.top; left: parent.left; right: parent.right; margins: Theme.paddingMedium }
                text: qsTr("Filters")
                color: Theme.highlightColor; font { pixelSize: Theme.fontSizeSmall; bold: true }
            }
            // Our JPG only: said when another type is chosen.
            Label {
                id: onlyJpg
                anchors { top: title.bottom; left: parent.left; right: parent.right; leftMargin: Theme.paddingMedium; rightMargin: Theme.paddingMedium }
                visible: fp.menu && fp.menu.yuvColumnsOff
                height: visible ? implicitHeight : 0
                wrapMode: Text.Wrap
                text: qsTr("Filters act on our JPG only (type jpg, no bracket)")
                color: Theme.secondaryHighlightColor; font.pixelSize: Theme.fontSizeTiny
            }
            // The effects: small squares, the chosen one lit.
            Flow {
                id: squares
                anchors { top: onlyJpg.bottom; left: parent.left; right: parent.right; margins: Theme.paddingMedium }
                spacing: Theme.paddingSmall
                Repeater {
                    model: fp.effects
                    MouseArea {
                        id: squareArea
                        width: Theme.iconSizeMedium * 1.3; height: width
                        readonly property bool chosen: fp.effect === modelData.key
                        property real startX: 0
                        property real startY: 0
                        property bool swiped: false
                        onPressed: { var p = squareArea.mapToItem(fp, mouse.x, mouse.y); fp.swipeStart(squareArea, p.x, p.y) }
                        onPositionChanged: { var p = squareArea.mapToItem(fp, mouse.x, mouse.y); fp.swipeMove(squareArea, p.x, p.y, false) }
                        onReleased: if (swiped) fp.release()
                        onCanceled: if (swiped) fp.settle(fp.rest)
                        // a tap on a square: not the chosen one, it becomes
                        // chosen (its slider shown) and its effect on if it
                        // was off, never off (patch 0623); the chosen one:
                        // its effect off, or on. Its level stays as it was.
                        onClicked: {
                            if (swiped || !fp.menu) return
                            var wasOn = fp.menu.effectOn(modelData.key)
                            var on = chosen ? !wasOn : true
                            fp.effect = modelData.key
                            if (on !== wasOn) fp.menu.setEffectOn(modelData.key, on)
                        }
                        Rectangle {
                            anchors.fill: parent; radius: Theme.paddingSmall
                            color: parent.chosen ? Theme.highlightBackgroundColor : "transparent"
                            opacity: parent.chosen ? 0.5 : 1.0
                            border { width: Math.max(1, Math.round(Theme.pixelRatio)); color: parent.chosen ? Theme.highlightColor : Theme.secondaryColor }
                        }
                        Rectangle {                  // the effect is on: a dot
                            visible: fp.menu && fp.menu.effectActive(modelData.key)
                            anchors { top: parent.top; right: parent.right; margins: Theme.paddingSmall / 2 }
                            width: Theme.paddingSmall * 1.5; height: width; radius: width / 2
                            color: Theme.highlightColor
                        }
                        Label {
                            anchors { fill: parent; margins: 2 }
                            horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                            wrapMode: Text.WordWrap; fontSizeMode: Text.Fit; minimumPixelSize: Theme.fontSizeTiny / 1.5   // a word shrinks, never cut
                            text: modelData.word
                            color: parent.chosen ? Theme.highlightColor : Theme.lightPrimaryColor
                            font { pixelSize: Theme.fontSizeExtraSmall; bold: parent.chosen }
                        }
                    }
                }
            }
            Label {
                id: effectName
                anchors { top: squares.bottom; left: parent.left; right: parent.right; margins: Theme.paddingMedium }
                wrapMode: Text.Wrap
                text: fp.effectInfo(fp.effect).name
                color: Theme.highlightColor; font.pixelSize: Theme.fontSizeExtraSmall
            }
            // --- an effect other than Colour: what it does ---------------
            Label {
                id: whatLabel
                visible: fp.effect !== "lut"
                anchors { top: effectName.bottom; left: parent.left; right: parent.right; margins: Theme.paddingMedium }
                wrapMode: Text.Wrap
                text: fp.effectInfo(fp.effect).what
                color: Theme.secondaryHighlightColor; font.pixelSize: Theme.fontSizeExtraSmall
            }
            // --- Toning, Split: the toners, the pairs (patch 0589) --------
            ListView {
                id: kinds
                visible: fp.effect === "tone" || fp.effect === "split" || fp.effect === "grain"
                anchors { top: whatLabel.bottom; bottom: parent.bottom; left: parent.left; right: parent.right
                          bottomMargin: Theme.paddingMedium }
                clip: true
                flickableDirection: Flickable.VerticalFlick
                boundsBehavior: Flickable.StopAtBounds
                model: !fp.menu ? [] : fp.effect === "tone" ? fp.menu.toners : fp.effect === "split" ? fp.menu.pairs
                     : fp.effect === "grain" ? fp.menu.grainSizes : []
                delegate: MouseArea {
                    id: kindArea
                    width: kinds.width; height: Theme.itemSizeExtraSmall
                    readonly property bool chosen: fp.menu && (fp.effect === "tone" ? fp.menu.filterToner
                                                               : fp.effect === "grain" ? fp.menu.filterGrainSize : fp.menu.filterPair) === modelData
                    property real startX: 0
                    property real startY: 0
                    property bool swiped: false
                    onPressed: { var p = kindArea.mapToItem(fp, mouse.x, mouse.y); fp.swipeStart(kindArea, p.x, p.y) }
                    onPositionChanged: { var p = kindArea.mapToItem(fp, mouse.x, mouse.y); fp.swipeMove(kindArea, p.x, p.y, false) }
                    onReleased: if (swiped) fp.release()
                    onCanceled: if (swiped) fp.settle(fp.rest)
                    onClicked: if (!swiped) {
                        if (fp.effect === "tone") fp.menu.setToner(modelData)
                        else if (fp.effect === "grain") fp.menu.setGrainSize(modelData)
                        else fp.menu.setPair(modelData)
                    }
                    Rectangle {
                        anchors.fill: parent
                        color: Theme.highlightBackgroundColor
                        opacity: parent.chosen ? 0.4 : parent.pressed && !parent.swiped ? 0.2 : 0.0
                    }
                    Label {
                        anchors { verticalCenter: parent.verticalCenter; left: parent.left; right: parent.right
                                  leftMargin: Theme.paddingMedium; rightMargin: Theme.paddingMedium }
                        truncationMode: TruncationMode.Fade
                        text: fp.kindLabel(modelData)
                        color: parent.chosen ? Theme.highlightColor : Theme.lightPrimaryColor
                        font { pixelSize: Theme.fontSizeSmall; bold: parent.chosen }
                    }
                }
            }
            // --- Colour (LUT): the tables of the folder, "none" first ----
            ListView {
                id: luts
                visible: fp.effect === "lut"
                anchors { top: effectName.bottom; bottom: parent.bottom; left: parent.left; right: parent.right
                          topMargin: Theme.paddingSmall; bottomMargin: Theme.paddingMedium }
                clip: true
                // up and down only, stopped at its ends: it does not float
                flickableDirection: Flickable.VerticalFlick
                boundsBehavior: Flickable.StopAtBounds
                model: fp.menu ? fp.menu.lutChoices : []
                delegate: MouseArea {
                    id: lutArea
                    width: luts.width; height: Theme.itemSizeExtraSmall
                    readonly property bool chosen: fp.menu && fp.menu.filterLut === modelData
                    property real startX: 0
                    property real startY: 0
                    property bool swiped: false
                    onPressed: { var p = lutArea.mapToItem(fp, mouse.x, mouse.y); fp.swipeStart(lutArea, p.x, p.y) }
                    onPositionChanged: { var p = lutArea.mapToItem(fp, mouse.x, mouse.y); fp.swipeMove(lutArea, p.x, p.y, false) }
                    onReleased: if (swiped) fp.release()
                    onCanceled: if (swiped) fp.settle(fp.rest)
                    onClicked: if (!swiped) fp.menu.setFilterLut(modelData)
                    Rectangle {
                        anchors.fill: parent
                        color: Theme.highlightBackgroundColor
                        opacity: parent.chosen ? 0.4 : parent.pressed && !parent.swiped ? 0.2 : 0.0
                    }
                    Label {
                        anchors { verticalCenter: parent.verticalCenter; left: parent.left; right: parent.right
                                  leftMargin: Theme.paddingMedium; rightMargin: Theme.paddingMedium }
                        truncationMode: TruncationMode.Fade
                        text: modelData === "" ? qsTr("none") : modelData.replace(/\.[^.]*$/, "")
                        color: parent.chosen ? Theme.highlightColor : Theme.lightPrimaryColor
                        font { pixelSize: Theme.fontSizeSmall; bold: parent.chosen }
                    }
                }
                // no table in the folder yet: where to put them
                footer: Item {
                    width: luts.width
                    visible: !fp.menu || fp.menu.lutChoices.length <= 1
                    height: visible ? hint.implicitHeight + Theme.paddingMedium : 0
                    Label {
                        id: hint
                        x: Theme.paddingMedium; y: Theme.paddingSmall
                        width: parent.width - 2 * Theme.paddingMedium
                        wrapMode: Text.Wrap
                        text: qsTr("Put .cube or Hald .png files in %1")
                              .arg(fp.viewfinder ? String(fp.viewfinder.lutDir).replace(/^\/home\/[^\/]+/, "~") : "")
                        color: Theme.secondaryHighlightColor; font.pixelSize: Theme.fontSizeTiny
                    }
                }
            }
        }

        // --- the left part: the chosen effect's strength, a vertical slider
        // on a transparent background, discreet (patch 0580). A move up or
        // down sets the strength (the viewfinder follows; the photo's is sent
        // when the finger lifts); a move sideways moves the panel; a tap
        // sets the strength where it touched.
        Item {
            id: strip
            anchors { left: parent.left; top: parent.top; bottom: parent.bottom }
            width: fp.stripW
            readonly property bool usable: fp.effect !== "lut" || (fp.menu && fp.menu.filterLut !== "")
            // the effect off: its level shown faint (moving the slider turns it on)
            readonly property bool on: fp.menu && fp.menu.effectOn(fp.effect)
            // the strength shown: the chosen effect's setting, or the
            // finger's while it moves
            // the slider's lowest value: 0, or -100 for a two-sided adjustment
            readonly property int low: fp.menu ? fp.menu.effectMin(fp.effect) : 0
            property int value: fp.menu ? fp.menu.effectStrength(fp.effect) : 100
            property bool moving: false
            Binding on value { when: !strip.moving; value: fp.menu ? fp.menu.effectStrength(fp.effect) : 100 }
            opacity: usable && (on || moving) ? 1.0 : Theme.opacityLow

            Label {                                  // the value, small, outlined
                id: readout
                anchors { top: parent.top; topMargin: Theme.paddingMedium; horizontalCenter: parent.horizontalCenter }
                text: strip.low < 0 ? (strip.value > 0 ? "+" : strip.value < 0 ? "−" : "") + Math.abs(strip.value) : strip.value + "%"
                color: "white"; font { pixelSize: Theme.fontSizeExtraSmall; bold: true }
                style: Text.Outline; styleColor: "black"
            }
            Item {
                id: rail
                anchors { top: readout.bottom; bottom: word.top; horizontalCenter: parent.horizontalCenter
                          topMargin: Theme.paddingMedium; bottomMargin: Theme.paddingMedium }
                width: parent.width
                readonly property real knob: Theme.paddingLarge
                readonly property real usableH: height - knob
                function valueAt(y) { return Math.round(Math.max(strip.low, Math.min(100, 100 - (y - knob / 2) / usableH * (100 - strip.low))) / 5) * 5 }
                Rectangle {                          // the line, thin, with a dark edge
                    anchors { horizontalCenter: parent.horizontalCenter; top: parent.top; bottom: parent.bottom
                              topMargin: rail.knob / 2; bottomMargin: rail.knob / 2 }
                    width: Math.max(2, Math.round(Theme.pixelRatio * 2))
                    color: "white"; opacity: 0.7
                    border { width: 1; color: Qt.rgba(0, 0, 0, 0.5) }
                }
                Rectangle {                          // a two-sided one: a notch at 0
                    visible: strip.low < 0
                    anchors { horizontalCenter: parent.horizontalCenter; verticalCenter: parent.verticalCenter }
                    width: rail.knob; height: Math.max(2, Math.round(Theme.pixelRatio * 2))
                    color: "white"; opacity: 0.7
                }
                Rectangle {                          // the knob
                    width: rail.knob; height: width; radius: width / 2
                    anchors.horizontalCenter: parent.horizontalCenter
                    y: (100 - strip.value) / (100 - strip.low) * rail.usableH
                    color: Theme.highlightColor
                    border { width: Math.max(1, Math.round(Theme.pixelRatio)); color: Qt.rgba(0, 0, 0, 0.6) }
                }
            }
            Label {                                  // the effect, in a word
                id: word
                anchors { bottom: parent.bottom; bottomMargin: Theme.paddingMedium; horizontalCenter: parent.horizontalCenter }
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                fontSizeMode: Text.HorizontalFit; minimumPixelSize: Theme.fontSizeTiny / 1.5
                text: fp.effectInfo(fp.effect).word
                color: "white"; font.pixelSize: Theme.fontSizeTiny
                style: Text.Outline; styleColor: "black"
            }
            MouseArea {
                id: stripArea
                anchors.fill: parent
                preventStealing: true                // the gallery's strip never takes these
                property real startX: 0
                property real startY: 0
                property bool swiped: false
                property string mode: ""             // "" | "value" | "panel"
                onPressed: { var p = stripArea.mapToItem(fp, mouse.x, mouse.y); fp.swipeStart(stripArea, p.x, p.y); mode = "" }
                onPositionChanged: {
                    var p = stripArea.mapToItem(fp, mouse.x, mouse.y), dx = p.x - startX, dy = p.y - startY
                    if (mode === "" && Math.abs(dx) + Math.abs(dy) > Theme.paddingMedium)
                        mode = Math.abs(dy) >= Math.abs(dx) ? "value" : "panel"
                    if (mode === "value" && strip.usable) {
                        strip.moving = true
                        strip.value = rail.valueAt(mapToItem(rail, mouse.x, mouse.y).y)
                        if (fp.menu) fp.menu.previewEffectStrength(fp.effect, strip.value)
                    } else if (mode === "panel") fp.swipeMove(stripArea, p.x, p.y, true)
                }
                onReleased: {
                    if (mode === "panel") { if (swiped) fp.release(); return }
                    if (!strip.usable) return
                    if (mode === "") strip.value = rail.valueAt(mapToItem(rail, mouse.x, mouse.y).y)   // a tap
                    if (fp.menu) fp.menu.setEffectStrength(fp.effect, strip.value)
                    strip.moving = false
                }
                onCanceled: { if (mode === "panel" && swiped) fp.settle(fp.rest); strip.moving = false }
            }
        }
    }
}
