/*
 * HdrTuner.qml -- Develop: a photo of the gallery that has its DNG, HDR or not, made
 * into a JPG again with sliders under it (edit(), patch 0769).
 *
 * "hdrload" gives the DNG to the engine, which answers with the values to start
 * from (the signal hdrLoaded): those the JPG shown was developed with, when it comes
 * from here; else those of rawfish-ir.conf's [develop], by default as near as one
 * setting can be to RAWfish-ir's own JPG. At each move of a slider the engine
 * develops a small copy of it ("hdrpreview", its answer the signal hdrPreview), shown
 * here; zoomed in and at rest, the whole of it. One is asked for at a time (next()):
 * a slider moved meanwhile asks for the next when it comes. Save makes a new JPG
 * beside the photo, its values in its description and in develop-looks.txt; the
 * JPG and the DNG stay as they are.
 *
 * Six tabs: Global, for the whole photo, then the five tones, blacks to whites, each
 * with its own luminosity, contrast, warmth, tint and saturation
 * (android/hdrtones.h). A dot marks those where something was moved.
 *
 * Compare goes from the sliders' picture to the one with the starting values, then
 * to the photo's JPG as the gallery shows it, when it has one. The first two have
 * the tones and the colours only: no lens fix, noise filter nor sharpening, which
 * the JPG saved has.
 */
import QtQuick 2.6
import Sailfish.Silica 1.0

Rectangle {
    id: tuner
    property var menu                             // SettingsMenu: our JPG's processing
    property var viewfinder
    property bool portrait: true
    property bool open: false
    property bool busy: false                     // a picture asked for, not come yet
    property bool moved: false                    // a slider moved since the last one was asked for
    property bool saving: false
    property string said: ""
    property int lastMs: 0
    property int dark: 0                          // the share of the photo that is dark, %
    property var values: ({})
    property var start: ({})                      // those it was opened with
    property int shown: 0                         // 0 with the sliders, 1 the starting values, 2 the photo's JPG
    property var paths: ["", "", ""]              // their pictures ...
    property var whole: [false, false, false]     // ... and whether in full, not the small copy
    property int front: 0                         // which of the two Images is on the screen
    property bool ready: false                    // its DNG is read
    property string saved: ""                     // the last JPG saved here
    signal closed(string saved)
    readonly property var names: [qsTr("Edited"), qsTr("As opened"), qsTr("The photo's JPG")]
    // hdrlook's values, in its order: their names here; then the five of each tone,
    // which are kept together, one list a tone.
    readonly property var keys: ["developLighterShadows", "developContrast", "developSaturation", "developDarkerHighlights", "developTexture", "developWarmth",
                                 "developTint", "developLocalContrast", "developHazeRemoval", "developExposure", "developLighterBlacks"]
    readonly property var toneKeys: ["developBlacks", "developShadows", "developMids", "developHighlights", "developWhites"]
    // tab: where it is, 0 the whole photo, 1..5 the tones. lo, hi, def: hdrlook's
    // numbers; zero: the one shown as 0 (the contrast and the colours of the camera's
    // own JPEG); tenths: shown divided by ten. rawfish-ir.conf has the values as shown.
    readonly property var rows: [
        { tab: 0, key: "developExposure", name: qsTr("Exposure"), lo: -30, def: 6, hi: 30, zero: 0, tenths: true },
        { tab: 0, key: "developContrast", name: qsTr("Contrast"), lo: 0, def: 10, hi: 100, zero: 15 },
        { tab: 0, key: "developWarmth", name: qsTr("Warmth"), lo: -50, def: 0, hi: 50, zero: 0 },
        { tab: 0, key: "developTint", name: qsTr("Tint (green - magenta)"), lo: -50, def: 0, hi: 50, zero: 0 },
        { tab: 0, key: "developSaturation", name: qsTr("Saturation"), lo: 0, def: 40, hi: 100, zero: 30 },
        { tab: 0, key: "developDarkerHighlights", name: qsTr("Highlights darker"), lo: 0, def: 0, hi: 100, zero: 0 },
        { tab: 0, key: "developTexture", name: qsTr("Texture kept (with Highlights darker)"), lo: 0, def: 50, hi: 100, zero: 0 },
        { tab: 0, key: "developLocalContrast", name: qsTr("Local contrast"), lo: 0, def: 0, hi: 100, zero: 0 },
        { tab: 0, key: "developHazeRemoval", name: qsTr("Haze removal"), lo: 0, def: 0, hi: 100, zero: 0 },
        { tab: 1, key: "developLighterBlacks", name: qsTr("Blacks lighter"), lo: 0, def: 0, hi: 100, zero: 0 },
        { tab: 2, key: "developLighterShadows", name: qsTr("Shadows lighter (if a third is dark)"), lo: 0, def: 0, hi: 200, zero: 0 }
    ]
    readonly property var toneRows: [
        { name: qsTr("Luminosity"), lo: -100, hi: 100 },
        { name: qsTr("Contrast"), lo: -100, hi: 100 },
        { name: qsTr("Warmth"), lo: -50, hi: 50 },
        { name: qsTr("Tint (green - magenta)"), lo: -50, hi: 50 },
        { name: qsTr("Saturation"), lo: -100, hi: 100 }
    ]
    readonly property var tabs: [qsTr("Global"), qsTr("Blacks"), qsTr("Shadows"), qsTr("Mids"), qsTr("Highlights"), qsTr("Whites")]
    property int tab: 0
    // The tab's sliders: those of rows, then, for a tone, its five.
    readonly property var tabRows: {
        var out = rows.filter(function(r) { return r.tab === tab })
        if (tab > 0) for (var i = 0; i < 5; ++i) {
            var t = toneRows[i]
            out.push({ key: toneKeys[tab - 1], at: i, name: t.name, lo: t.lo, hi: t.hi, zero: 0 })
        }
        return out
    }
    function amount(r) {
        var v = values[r.key]
        return v === undefined ? (r.def === undefined ? 0 : r.def) : r.at === undefined ? v : v[r.at]
    }
    function touched(t) {                         // was anything moved in this tab?
        function moved(k) { return values[k] !== undefined && String(values[k]) !== String(start[k]) }
        return rows.some(function(r) { return r.tab === t && moved(r.key) }) || (t > 0 && moved(toneKeys[t - 1]))
    }
    // The starting values, from rawfish-ir.conf, read each time: it can be edited
    // while the app is open.
    function configured() {
        var v = {}
        function near(x, lo, hi, def) { x = Math.round(x); return isFinite(x) ? Math.max(lo, Math.min(hi, x)) : def }
        rows.forEach(function(r) {
            var x = parseFloat(viewfinder.setting(r.key, ""))
            v[r.key] = near((r.tenths ? 10 * x : x) + r.zero, r.lo, r.hi, r.def)
        })
        toneKeys.forEach(function(k) {
            var s = String(viewfinder.setting(k, "")).split(" ")
            v[k] = toneRows.map(function(r, i) { return near(parseFloat(s[i]), r.lo, r.hi, 0) })
        })
        return v
    }
    function lookCommand(v) {
        return "hdrlook " + keys.concat(toneKeys).map(function(k) { return Array.isArray(v[k]) ? v[k].join(" ") : v[k] }).join(" ")
    }
    // hdrlook's 36 numbers as values: the eleven, then a list for each tone.
    function valuesFrom(n) {
        var v = {}
        for (var i = 0; i < keys.length; ++i) v[keys[i]] = n[i]
        for (var t = 0; t < 5; ++t) v[toneKeys[t]] = [0, 1, 2, 3, 4].map(function(k) { return n[keys.length + 5 * t + k] })
        return v
    }
    visible: open
    color: "black"

    // A photo of the gallery: its DNG, and the JPG shown ("": none). Its JPG is
    // seen until the first picture is developed.
    function edit(dng, jpg) {
        if (open || !viewfinder.running) return
        said = qsTr("Opening..."); lastMs = 0; dark = 0; saving = false; shown = 0; moved = false
        paths = ["", "", jpg]; whole = [false, false, true]
        ready = false; saved = ""; values = ({}); start = ({})
        flick.reset()
        open = true
        busy = true
        if (jpg !== "") pictures.itemAt(1 - front).source = fileUrl(jpg)
        wait.restart()
        viewfinder.sendCommand(lookCommand(configured()))   // where a photo that does not say its values starts from
        viewfinder.sendCommand("hdrload " + dng + (jpg !== "" ? "\t" + jpg : ""))
    }
    function loaded(ok, hdr, look, why) {
        if (!open || ready) return
        busy = false
        if (!ok || look.length !== keys.length + 25) { said = qsTr("Cannot open it: %1").arg(why); return }
        start = valuesFrom(look)
        values = start
        said = ""; ready = true; moved = true
        next()
    }
    function fileUrl(path) { return "file://" + path.split("/").map(encodeURIComponent).join("/") }
    function close() {
        open = false; busy = false; moved = false; saving = false
        paths = ["", "", ""]
        for (var i = 0; i < 2; ++i) pictures.itemAt(i).source = ""
        if (viewfinder.running) viewfinder.sendCommand("hdrload off")
        closed(saved)
    }
    // Asks for the next picture needed, if none is being made: the sliders' first,
    // then the one of the starting values, then the whole of the one looked at closely.
    function next() {
        if (busy || !open || !ready) return
        var what = ""
        if (moved) { what = "hdrpreview"; viewfinder.sendCommand(lookCommand(values)); moved = false }
        else if (paths[1] === "") what = "hdrpreview start"
        else if (flick.zoom > 1.2 && !rest.running && shown < 2 && !whole[shown]) what = "hdrpreview" + (shown === 1 ? " start" : "") + " full"
        if (what === "") return
        busy = true
        wait.restart()
        viewfinder.sendCommand(what)
    }
    function came(kind, full, path, ms, share) {
        var i = kind === "start" ? 1 : 0
        if (!open || !ready) return
        busy = false
        if (path === "") { said = qsTr("No picture"); return }
        var p = paths.slice(), w = whole.slice()
        p[i] = path; w[i] = full
        paths = p; whole = w
        if (i === 0) { lastMs = ms; dark = share }
        if (i === shown) display()
        next()
    }
    function display() {
        var p = paths[shown]
        if (p === "") return
        pictures.itemAt(1 - front).source = ""        // also one still being read, not wanted any more
        var u = Qt.resolvedUrl(fileUrl(p))
        if (pictures.itemAt(front).source.toString() !== u.toString()) pictures.itemAt(1 - front).source = u
    }
    function compare() {
        shown = (shown + 1) % 3
        if (paths[shown] === "" && shown === 2) shown = 0     // it has no JPG
        display()
        rest.restart()
    }
    function move(r, v) {                         // r: the slider (tabRows)
        if (amount(r) === v || !ready) return
        var o = {}
        for (var k in values) o[k] = values[k]
        if (r.at === undefined) o[r.key] = v
        else { o[r.key] = values[r.key].slice(); o[r.key][r.at] = v }
        values = o
        shown = 0; moved = true
        rest.restart()
        next()
    }
    function reset() {                            // back to what it was opened with
        if (!ready) return
        values = start
        shown = 0; moved = true
        rest.restart()
        next()
    }
    function save() {
        if (saving || !ready) return
        saving = true; said = qsTr("Saving...")
        wait.restart()
        viewfinder.sendCommand(lookCommand(values))
        viewfinder.sendCommand("yuv " + viewfinder.capturePrefix + " hdr=again colour=" + menu.yuvColour + " median=" + menu.yuvMedian
                               + menu.yuvLumaField() + " sharpen=" + menu.yuvSharpen + " q=" + menu.effQuality)
    }

    Timer {                                       // no answer: the sliders are not left waiting
        id: wait
        interval: 15000
        onTriggered: { if (tuner.busy || tuner.saving) tuner.said = qsTr("No answer"); tuner.busy = false; tuner.saving = false; tuner.next() }
    }
    // Nothing moves any more: the picture in full, when zoomed in.
    Timer { id: rest; interval: 400; onTriggered: tuner.next() }
    Connections {
        target: tuner.viewfinder
        onFileWritten: if (kind === "jpeg") {
            if (tuner.open) tuner.saved = path
            if (tuner.saving) { tuner.saving = false; tuner.said = qsTr("Saved") }
        }
        onShotFailed: if (tuner.saving) { tuner.saving = false; tuner.said = qsTr("Not saved") }
        onHdrPreview: tuner.came(kind, full, path, ms, dark)
        onHdrLoaded: tuner.loaded(ok, hdr, look, why)
        // the camera closed (the app left): the RAW loaded went with it
        onRunningChanged: if (!tuner.viewfinder.running) tuner.open = false
    }

    MouseArea { anchors.fill: parent; preventStealing: true }     // nothing under it is touched

    // The picture, zoomed with two fingers or a double tap, moved with one: two
    // Images in turn, the new one shown once it is read, without a blank.
    Item {
        id: zone
        anchors { left: parent.left; top: parent.top }
        width: tuner.portrait ? parent.width : parent.width - panel.width
        height: tuner.portrait ? Math.min(parent.height, parent.width * 4 / 3) : parent.height
        clip: true
        Flickable {
            id: flick
            property real zoom: contentWidth / width
            function reset() { contentWidth = width; contentHeight = height; contentX = 0; contentY = 0 }
            function zoomTo(z, cx, cy) {          // cx, cy: the content's point that stays under the finger
                z = Math.max(1, Math.min(8, z))
                resizeContent(width * z, height * z, Qt.point(cx, cy))
                returnToBounds()
                rest.restart()
            }
            anchors.fill: parent
            contentWidth: width; contentHeight: height
            interactive: zoom > 1.001
            boundsBehavior: Flickable.StopAtBounds
            // where the panel lies over the picture, its foot can be brought above it
            bottomMargin: zoom > 1.001 && tuner.portrait ? Math.max(0, zone.height - panel.y) : 0
            onWidthChanged: reset()
            onHeightChanged: reset()
            PinchArea {
                width: flick.contentWidth; height: flick.contentHeight
                property real from: 1
                onPinchStarted: from = flick.zoom
                onPinchUpdated: {
                    flick.contentX += pinch.previousCenter.x - pinch.center.x
                    flick.contentY += pinch.previousCenter.y - pinch.center.y
                    flick.zoomTo(from * pinch.scale, pinch.center.x, pinch.center.y)
                }
                Repeater {
                    id: pictures
                    model: 2
                    Image {
                        anchors.fill: parent
                        fillMode: Image.PreserveAspectFit
                        verticalAlignment: Image.AlignTop
                        autoTransform: true       // turned upright by its Exif
                        asynchronous: true; cache: false
                        visible: index === tuner.front
                        onStatusChanged: if (status === Image.Ready && source.toString() !== "") tuner.front = index
                    }
                }
                MouseArea {
                    anchors.fill: parent
                    onDoubleClicked: flick.zoom > 1.2 ? flick.reset() : flick.zoomTo(3, mouse.x, mouse.y)
                }
            }
        }
        Rectangle {                               // which of the three is shown
            anchors { left: parent.left; top: parent.top; margins: Theme.paddingLarge }
            width: which.width + 2 * Theme.paddingMedium; height: which.height + Theme.paddingSmall
            radius: Theme.paddingSmall; color: "#a0000000"
            Label { id: which; anchors.centerIn: parent; text: tuner.names[tuner.shown]; color: "white"; font.pixelSize: Theme.fontSizeSmall }
        }
    }

    // The sliders, which scroll, and the buttons under them: below the picture, or over
    // its foot when the screen is short; to its right in landscape.
    Rectangle {
        id: panel
        readonly property real fixed: tabRow.height + foot.height + 3 * Theme.paddingMedium
        anchors { right: parent.right; bottom: parent.bottom }
        width: tuner.portrait ? parent.width : Math.max(parent.width * 0.42, Theme.itemSizeHuge * 2)
        height: tuner.portrait ? Math.max(parent.height - zone.height, 4.5 * Theme.itemSizeExtraSmall + fixed) : parent.height
        color: "#a0000000"
        MouseArea { anchors.fill: parent; preventStealing: true }
        Row {                                     // the tabs, as wide as their words need
            id: tabRow
            readonly property real words: { var w = 0; for (var i = 0; i < children.length; ++i) if (children[i].word) w += children[i].word; return w }
            readonly property real room: Math.max(0, (width - words) / tuner.tabs.length)
            anchors { left: parent.left; right: parent.right; top: parent.top; leftMargin: Theme.paddingSmall; rightMargin: Theme.paddingSmall }
            height: Theme.itemSizeExtraSmall
            Repeater {
                model: tuner.tabs
                Item {
                    readonly property real word: tabName.width
                    width: tabName.width + tabRow.room; height: tabRow.height
                    Label {
                        id: tabName
                        anchors.centerIn: parent
                        text: modelData
                        color: index === tuner.tab ? Theme.highlightColor : "white"
                        font { pixelSize: Theme.fontSizeExtraSmall; bold: index === tuner.tab }
                    }
                    Rectangle {                   // something is set there
                        visible: tuner.touched(index)
                        anchors { horizontalCenter: parent.horizontalCenter; top: tabName.bottom }
                        width: Theme.paddingSmall; height: width; radius: width / 2
                        color: Theme.highlightColor
                    }
                    MouseArea { anchors.fill: parent; onClicked: { tuner.tab = index; list.contentY = 0 } }
                }
            }
        }
        Flickable {
            id: list
            anchors { left: parent.left; right: parent.right; top: tabRow.bottom; bottom: foot.top; margins: Theme.paddingMedium
                      leftMargin: Theme.horizontalPageMargin; rightMargin: Theme.horizontalPageMargin }
            contentHeight: column.height
            clip: true
            Column {
                id: column
                width: parent.width
                Repeater {
                    model: tuner.tabRows
                    Item {
                        id: row
                        readonly property int value: tuner.amount(modelData)
                        readonly property int said: value - modelData.zero
                        width: column.width; height: Theme.itemSizeExtraSmall
                        Label {
                            anchors { left: parent.left; top: parent.top }
                            text: modelData.name
                            color: "white"; font.pixelSize: Theme.fontSizeExtraSmall
                        }
                        Label {
                            anchors { right: parent.right; top: parent.top }
                            text: (modelData.lo < modelData.zero && row.said > 0 ? "+" : "") + (modelData.tenths ? (row.said / 10).toFixed(1) + " EV" : row.said)
                            color: Theme.highlightColor; font { pixelSize: Theme.fontSizeExtraSmall; bold: true }
                        }
                        Rectangle {
                            id: track
                            anchors { left: parent.left; right: parent.right; bottom: parent.bottom; bottomMargin: knob.height / 2 }
                            height: Math.max(2, Theme.paddingSmall / 2); radius: height / 2
                            color: "#80ffffff"
                        }
                        Rectangle {
                            id: knob
                            width: Theme.iconSizeExtraSmall; height: width; radius: width / 2
                            anchors.verticalCenter: track.verticalCenter
                            x: (row.value - modelData.lo) / (modelData.hi - modelData.lo) * (row.width - width)
                            color: rowArea.mine ? Theme.highlightColor : "white"
                        }
                        MouseArea {
                            id: rowArea
                            anchors.fill: parent
                            // A finger that goes sideways first moves the value, from where it
                            // was; one that goes up or down scrolls the list.
                            property bool mine: false
                            property real fromX: 0
                            property real fromY: 0
                            property int fromV: 0
                            preventStealing: mine
                            onPressed: { mine = false; fromX = mouse.x; fromY = mouse.y; fromV = row.value }
                            onPositionChanged: {
                                var dx = mouse.x - fromX
                                if (!mine) {
                                    if (Math.abs(dx) < Theme.paddingSmall || Math.abs(dx) < Math.abs(mouse.y - fromY)) return
                                    mine = true; fromX = mouse.x; dx = 0
                                }
                                var v = fromV + dx / (row.width - knob.width) * (modelData.hi - modelData.lo)
                                tuner.move(modelData, Math.max(modelData.lo, Math.min(modelData.hi, Math.round(v))))
                            }
                            onReleased: mine = false
                            onCanceled: mine = false
                        }
                    }
                }
            }
        }
        Rectangle {                               // where the list is, when it does not fit
            visible: list.contentHeight > list.height
            anchors { right: parent.right; rightMargin: Theme.paddingSmall }
            width: Theme.paddingSmall / 2; radius: width / 2; color: "#80ffffff"
            y: list.y + list.visibleArea.yPosition * list.height
            height: list.visibleArea.heightRatio * list.height
        }
        Column {
            id: foot
            anchors { left: parent.left; right: parent.right; bottom: parent.bottom; margins: Theme.paddingMedium
                      leftMargin: Theme.horizontalPageMargin; rightMargin: Theme.horizontalPageMargin }
            Label {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                text: tuner.said !== "" ? tuner.said
                    : (tuner.lastMs > 0 ? tuner.lastMs + " ms" : " ") + (tuner.dark > 0 ? "  -  " + qsTr("dark parts %1 %").arg(tuner.dark) : "")
                color: "white"; font.pixelSize: Theme.fontSizeTiny
            }
            Row {
                spacing: Theme.paddingMedium
                Repeater {
                    model: [qsTr("Reset"), qsTr("Compare"), qsTr("Save"), qsTr("Close")]
                    Rectangle {
                        width: (foot.width - 3 * Theme.paddingMedium) / 4; height: Theme.itemSizeExtraSmall
                        radius: Theme.paddingSmall
                        color: buttonArea.pressed || (index === 1 && tuner.shown > 0) ? Theme.highlightColor : "#60ffffff"
                        opacity: (index === 0 || index === 2) && tuner.saving ? Theme.opacityLow : 1.0
                        Label { anchors.centerIn: parent; text: modelData; color: "white"; font { pixelSize: Theme.fontSizeExtraSmall; bold: true } }
                        MouseArea {
                            id: buttonArea
                            anchors.fill: parent
                            onClicked: {
                                if (index === 3) { tuner.close(); return }
                                if (index === 1) { tuner.compare(); return }
                                if (tuner.saving) return
                                tuner.said = ""
                                if (index === 0) tuner.reset(); else tuner.save()
                            }
                        }
                    }
                }
            }
        }
    }
}
