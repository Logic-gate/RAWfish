/*
 * HdrTuner.qml -- Develop: a DNG of the gallery, HDR or not, made into a JPG with
 * sliders under it (edit()).
 *
 * "hdrload" gives the DNG to the engine, which answers once it is read (the signal
 * hdrLoaded) with the values it opens with (look): those the photo was last saved with;
 * else, for an HDR one, the mean of all the Saves made on HDR photos; else those of
 * rawfish-ir.conf's [develop] (configured()), sent to it first. The next HDR photo's JPG
 * is given that mean too, by the page (sailfish/devvalues.h). At each move of a slider the
 * engine develops a small copy of it ("hdrpreview", its answer the signal
 * hdrPreview), shown here; zoomed in and at rest, the whole of it. One is asked
 * for at a time (next()): a slider moved meanwhile asks for the next when it comes.
 * Save makes a new JPG beside the photo, its values in its description and in
 * develop-values.txt; the JPG and the DNG stay as they are.
 *
 * Six tabs: Global, for the whole photo, then the five zones, blacks to whites, by each
 * pixel's own brightness. The formulas are darktable's (android/devtone.h,
 * docs/DEVELOP.md). A zone's Luminosity pushed far takes the next zones' along (push()),
 * so that a black never gets lighter than a shadow; so does a photo opened with numbers
 * further apart than that, or a Contrast raised (inOrder()). A dot marks the tabs where something
 * was moved, pushed ones too. A double tap on a
 * slider takes it back to its starting value, that of [develop] (base), Reset all of
 * them; closed and opened again, the photo has the values it opened with once more. The slider last touched is
 * the one the volume keys move (step(), called by the page, which has the keys).
 *
 * Compare goes from the sliders' picture to our ordinary JPG of the same shot (made from
 * the camera's YUV; else the photo's JPG, when it has one), then to the picture with the
 * starting values, then back. The first and the last have the look only: no lens fix nor noise filter, which the JPG saved has.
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
    property var values: []
    property var start: []                        // those it was opened with
    property var base: []                         // the starting values, [develop] in rawfish-ir.conf
    property int shown: 0                         // 0 with the sliders, 1 with the starting values, 2 the YUV JPG
    property var paths: ["", "", ""]              // their pictures ...
    property var whole: [false, false, false]     // ... and whether in full, not the small copy
    property int front: 0                         // which of the two Images is on the screen
    property bool ready: false                    // its DNG is read
    property string saved: ""                     // the last JPG saved here
    property var kept: null                       // left with the app, to be opened again: its DNG, its JPG, its values
    signal closed(string saved)
    readonly property var names: [qsTr("Edited"), qsTr("Starting values"), kept && kept.yuv ? qsTr("YUV JPG") : qsTr("The photo's JPG")]
    // tab 0. lo, hi: the limits (devt_limits, android/devtone.h), in the order of the
    // "hdrlook" command; tenths: shown divided by ten; def: with nothing in
    // rawfish-ir.conf.
    readonly property var rows: [
        { key: "developExposure", name: qsTr("Exposure"), lo: -30, def: 3, hi: 30, tenths: true },
        { key: "developContrast", name: qsTr("Contrast"), lo: -100, def: 10, hi: 100 },
        { key: "developTemperature", name: qsTr("Temperature"), lo: -100, def: -6, hi: 100 },
        { key: "developTint", name: qsTr("Tint (green - magenta)"), lo: -100, def: -11, hi: 100 },
        { key: "developSaturation", name: qsTr("Saturation"), lo: -100, def: 9, hi: 100 },
        { key: "developLocalContrast", name: qsTr("Local contrast"), lo: 0, def: 16, hi: 100 },
        { key: "developSharpness", name: qsTr("Sharpness"), lo: 0, def: 29, hi: 100 },
        { key: "developHazeRemoval", name: qsTr("Haze removal"), lo: 0, def: 0, hi: 100 }
    ]
    // The five other tabs, all the same.
    readonly property var zoneKeys: ["developBlacks", "developShadows", "developMids", "developHighlights", "developWhites"]
    readonly property var zoneRows: [
        { name: qsTr("Luminosity"), lo: -100, hi: 100 },
        { name: qsTr("Contrast"), lo: -100, hi: 100 },
        { name: qsTr("Temperature"), lo: -100, hi: 100 },
        { name: qsTr("Tint (green - magenta)"), lo: -100, hi: 100 },
        { name: qsTr("Saturation"), lo: -100, hi: 100 },
        { name: qsTr("Sharpness"), lo: -100, hi: 100 }
    ]
    readonly property int light: 0                // Luminosity's place in zoneRows
    readonly property int contrast: 1             // Contrast's in rows
    // How far a zone's Luminosity may be over the next one's before it pushes it, in the
    // sliders' points: blacks over shadows, shadows over mids, mids over highlights,
    // highlights over whites, at the Contrast -100, -50, 0, 50, 100. From the engine's
    // devt_room (android/devtone.h); android/tests/devtone_test.c has the same table,
    // and scripts/check-host.sh compares them.
    readonly property var zoneRoom: [[56, 48, 46, 79], [45, 38, 36, 64], [36, 29, 27, 49], [29, 22, 21, 32], [24, 18, 16, 22]]
    readonly property var tabRows: tab === 0 ? rows : zoneRows
    readonly property var tabs: [qsTr("Global"), qsTr("Blacks"), qsTr("Shadows"), qsTr("Mids"), qsTr("Highlights"), qsTr("Whites")]
    property int tab: 0
    property int picked: -1                       // the slider last touched in this tab: the volume keys' (-1: none)
    onTabChanged: { picked = -1; keysFrom = null }
    onOpenChanged: { picked = -1; keysFrom = null }
    onPickedChanged: keysFrom = null
    // All the values as they were when the slider under the finger, or under the volume
    // keys, began to move: what it pushes is counted from there, so that going back lets
    // the neighbours come back too. null: none is moving.
    property var dragFrom: null
    property var keysFrom: null
    // The values: all of hdrlook's 38 numbers in one list, the whole photo's 8, then 6 a zone.
    function place(t, i) { return t === 0 ? i : rows.length + (t - 1) * zoneRows.length + i }
    function amount(i) { return values.length > 0 ? values[place(tab, i)] : 0 }
    function touched(t) {                         // was anything moved in this tab?
        return (t === 0 ? rows : zoneRows).some(function(r, i) { return values.length > 0 && values[place(t, i)] !== start[place(t, i)] })
    }
    // The starting values, from rawfish-ir.conf, read each time: it can be edited
    // while the app is open.
    function configured() {
        function near(x, r) { x = Math.round(x); return isFinite(x) ? Math.max(r.lo, Math.min(r.hi, x)) : (r.def || 0) }
        var v = rows.map(function(r) { return near((r.tenths ? 10 : 1) * parseFloat(viewfinder.setting(r.key, "")), r) })
        zoneKeys.forEach(function(k) {
            var s = String(viewfinder.setting(k, "")).split(" ")
            v = v.concat(zoneRows.map(function(r, i) { return near(parseFloat(s[i]), r) }))      // (the sixth, the sharpness, may be missing)
        })
        return v
    }
    function lookCommand(v, mean) { return "hdrlook " + (mean ? "mean " : "") + v.join(" ") }
    visible: open
    color: "black"

    // A photo of the gallery: its DNG, the JPG saved with it, our ordinary JPG of the same
    // shot, for Compare ("": none; not an HDR photo: the same one). Its JPG is
    // seen until the first picture is developed.
    function edit(dng, jpg, yuv) {
        if (open || !viewfinder.running) return
        said = qsTr("Opening..."); saving = false; shown = 0; moved = false
        base = configured()
        start = base
        paths = ["", "", yuv || jpg]; whole = [false, false, true]
        ready = false; saved = ""; values = []
        flick.reset()
        kept = { dng: dng, jpg: jpg, yuv: yuv || "", values: null, tries: 0 }
        open = true
        busy = true
        if (jpg !== "") pictures.itemAt(1 - front).source = fileUrl(jpg)
        load()
    }
    function load() {
        wait.restart()
        viewfinder.sendCommand(lookCommand(base))           // what the engine makes `start` from
        viewfinder.sendCommand("hdrload " + kept.dng + (kept.jpg !== "" ? "\t" + kept.jpg : ""))
    }
    // The app left, the camera closes and the photo opened goes with it; back, it
    // is opened again, with the sliders where they were. again: given the time for
    // the engine to have its settings; a few tries, it may not be ready.
    function gone() {                             // (not "left": the children's parent.left would be it)
        if (!open) return
        if (ready) kept.values = values
        ready = false; busy = false; saving = false; moved = false
        wait.stop(); rest.stop(); again.stop()
        said = qsTr("Opening...")
    }
    Timer {
        id: again
        interval: 700
        onTriggered: if (tuner.open && !tuner.ready && tuner.viewfinder.running) { tuner.busy = true; tuner.load() }
    }
    function loaded(ok, look, why) {
        if (!open || ready) return
        busy = false
        if (!ok && kept.values && ++kept.tries < 6) { again.restart(); return }
        if (!ok) { said = qsTr("Cannot open it: %1").arg(why); return }
        if (look.length === start.length) { var v = []; for (var i = 0; i < look.length; ++i) v.push(look[i]); start = v }
        values = kept.values || inOrder(start)     // (start stays as the photo has it: a dot marks what was moved)
        kept.values = null; kept.tries = 0
        paths = ["", "", kept.yuv || kept.jpg]; whole = [false, false, true]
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
    // then the one with the starting values, then the whole of the one looked at closely.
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
    function came(kind, full, path) {
        var i = kind === "start" ? 1 : 0
        if (!open || !ready) return
        busy = false
        if (path === "") { said = qsTr("No picture"); return }
        var p = paths.slice(), w = whole.slice()
        p[i] = path; w[i] = full
        paths = p; whole = w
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
        shown = (shown + 2) % 3                               // edited, JPG, starting values
        if (paths[shown] === "" && shown === 2) shown = 1     // it has no JPG
        display()
        rest.restart()
    }
    // The volume keys: the slider last touched, by one step (0.1 EV for the exposure).
    function step(dir) {
        if (!ready || picked < 0) return
        var r = tabRows[picked], from = keysFrom || values
        move(picked, Math.max(r.lo, Math.min(r.hi, amount(picked) + dir)), from)
        keysFrom = from                           // (move() has just forgotten it)
    }
    // i: the slider's place in the tab; from: the values its pushes are counted from.
    function move(i, v, from) {
        if (amount(i) === v || !ready) return
        var o = from.slice()
        o[place(tab, i)] = v
        if (tab > 0 && i === light) push(o, tab)
        else if (tab === 0 && i === contrast) o = inOrder(o)       // a higher one leaves the zones less room
        values = o; keysFrom = null
        shown = 0; moved = true
        rest.restart()
        next()
    }
    // The four rooms at the Contrast of the values o, between two lines of the table.
    function rooms(o) {
        var c = (o[contrast] + 100) / 50, k = Math.min(3, Math.floor(c))
        return zoneRoom[k].map(function(a, i) { return Math.floor(a + (zoneRoom[k + 1][i] - a) * (c - k)) })
    }
    // The values v with their zones' Luminosity within those rooms; v itself when they are
    // already. For numbers no finger has pushed: a photo saved before the sliders did it,
    // rawfish-ir.conf's, a mean; and for a Contrast raised afterwards. Without it the engine would
    // hold them back by itself (devt_hold), and the sliders say more than the picture has.
    // As it does: of two neighbours too far apart, the one moved more gives way more.
    function inOrder(v) {
        var room = rooms(v), o = v.slice(), size = [], i, n, a, b, over, moved = true
        for (i = 1; i < tabs.length; ++i) size[i] = Math.abs(v[place(i, light)]) + 1e-6
        for (n = 0; n < 200 && moved; ++n)        // one pair put right may undo the next: again, until none is
            for (moved = false, i = 1; i < tabs.length - 1; ++i) {
                a = place(i, light); b = place(i + 1, light)
                over = o[a] - o[b] - room[i - 1]
                if (over <= 0.01) continue
                o[a] -= over * size[i] / (size[i] + size[i + 1])
                o[b] += over * size[i + 1] / (size[i] + size[i + 1])
                moved = true
            }
        for (i = 1; i < tabs.length; ++i) {       // whole numbers again, still within the rooms
            a = place(i, light)
            o[a] = Math.round(o[a])
            if (i > 1) o[a] = Math.max(o[a], o[place(i - 1, light)] - room[i - 2])
        }
        return o
    }
    // The Luminosity of the tab t has moved, in the values o: the zones above it are kept
    // from being darker, those under it lighter, by more than the room between them. The
    // slider moved wins; the push goes from one zone to the next and stops at the first
    // that has room enough: what lies beyond is not this slider's doing.
    function push(o, t) {
        var room = rooms(o), z, limit
        for (z = t + 1; z < tabs.length; ++z) {
            limit = o[place(z - 1, light)] - room[z - 2]
            if (o[place(z, light)] >= limit) break
            o[place(z, light)] = limit
        }
        for (z = t - 1; z > 0; --z) {
            limit = o[place(z + 1, light)] + room[z - 1]
            if (o[place(z, light)] <= limit) break
            o[place(z, light)] = limit
        }
    }
    function reset() {                            // to rawfish-ir.conf's starting values, not the photo's own
        if (!ready) return
        values = inOrder(base); keysFrom = null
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
                               + menu.yuvLumaField() + " q=" + menu.effQuality)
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
            if (tuner.ready) tuner.saved = path   // (before that: a photo taken just before, still being finished)
            if (tuner.saving) { tuner.saving = false; tuner.said = qsTr("Saved") }
        }
        onShotFailed: if (tuner.saving) { tuner.saving = false; tuner.said = qsTr("Not saved") }
        onHdrPreview: tuner.came(kind, full, path)
        onHdrLoaded: tuner.loaded(ok, look, why)
        onRunningChanged: if (!tuner.viewfinder.running) tuner.gone(); else if (tuner.open && !tuner.ready) again.restart()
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
        BusyIndicator {                           // a picture is being made
            anchors { right: parent.right; top: parent.top; margins: Theme.paddingLarge }
            size: BusyIndicatorSize.Small
            running: tuner.busy || tuner.saving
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
            contentHeight: column.height + Theme.itemSizeExtraSmall / 2     // the last slider's touch zone too
            clip: true
            Column {
                id: column
                width: parent.width
                Repeater {
                    model: tuner.tabRows
                    Item {
                        id: row
                        readonly property int value: { tuner.values; return tuner.amount(index) }
                        width: column.width; height: Theme.itemSizeExtraSmall
                        Label {
                            anchors { left: parent.left; top: parent.top }
                            text: modelData.name
                            // the volume keys' slider: its name in colour
                            color: index === tuner.picked ? Theme.highlightColor : "white"
                            font { pixelSize: Theme.fontSizeExtraSmall; bold: index === tuner.picked }
                        }
                        Label {
                            anchors { right: parent.right; top: parent.top }
                            text: (modelData.lo < 0 && row.value > 0 ? "+" : "") + (modelData.tenths ? (row.value / 10).toFixed(1) + " EV" : row.value)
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
                            // as high as the row but centred on the track, half of it
                            // below: a finger rather lands under the knob than over it
                            anchors { left: parent.left; right: parent.right; verticalCenter: track.verticalCenter }
                            height: parent.height
                            // A finger that goes sideways first moves the value, from where it
                            // was; one that goes up or down scrolls the list. At the track's
                            // end it is at the slider's: from beside the knob, it moves it
                            // faster, up to three times.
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
                                    mine = true; fromX = mouse.x; dx = 0; tuner.picked = index; tuner.dragFrom = tuner.values
                                }
                                var most = (modelData.hi - modelData.lo) / (row.width - knob.width)
                                var room = Math.max(1, dx > 0 ? row.width - knob.width / 2 - fromX : fromX - knob.width / 2)
                                var v = fromV + dx * Math.min(3 * most, Math.max(most, (dx > 0 ? modelData.hi - fromV : fromV - modelData.lo) / room))
                                tuner.move(index, Math.max(modelData.lo, Math.min(modelData.hi, Math.round(v))), tuner.dragFrom || tuner.values)
                            }
                            onClicked: tuner.picked = index          // (not a drag that scrolls the list)
                            // Two taps: this slider alone back to its starting value (Reset
                            // does it for all).
                            onDoubleClicked: if (tuner.base.length > 0) tuner.move(index, tuner.base[tuner.place(tuner.tab, index)], tuner.values)
                            onReleased: { mine = false; tuner.dragFrom = null }
                            onCanceled: { mine = false; tuner.dragFrom = null }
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
                text: tuner.said !== "" ? tuner.said : " "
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
