/*
 * SettingsPage.qml -- RAWfish-ir's page in the system Settings app (Settings >
 * Apps > RAWfish-ir), the way RAWfish has one. It holds what does not belong in
 * the camera's own menus: where captures go and how they are named. Values
 * live in dconf under /apps/rawfish-ir/output and the app reads them at every
 * engine start (Nemo.Configuration on both sides).
 *
 * Folders must be under ~/Pictures or on a memory card (/run/media/<user>/
 * <card>/...): those are the only places the sandboxed app may write
 * (permissions Pictures and RemovableMedia); the page refuses anything else
 * rather than let photos be lost. The "Storage" choice moves both folders at
 * once to the phone's ~/Pictures/RAWfish-ir or to <card>/Pictures/RAWfish-ir;
 * the two fields below it still take any folder in those places. When the
 * card asked for is not mounted, the app saves to ~/Pictures/RAWfish-ir.
 *
 * Each camera's white (warmth and tint) is kept under /apps/rawfish-ir/wb:
 * the app lists there the cameras it has opened ("cameras") and seeds each
 * one's values from its device profile the first time (and keeps that
 * default as default_warmth_ID / default_tint_ID, for the reset below);
 * this page edits them, and the app applies them when a camera opens or
 * when it comes back to the front.
 */
import QtQuick 2.6
import Sailfish.Silica 1.0
import Nemo.Configuration 1.0
import org.nemomobile.systemsettings 1.0   // PartitionModel: the memory cards, as the system camera's page lists them

Page {
    id: page

    ConfigurationGroup {
        id: output
        path: "/apps/rawfish-ir/output"
        property string prefix: "photo"
        property string jpgDir: "~/Pictures/RAWfish-ir"
        property string dngDir: "~/Pictures/RAWfish-ir"
        property bool jpgWithDng: false        // a DNG of the same instant with each JPG
    }

    // Tuning helpers: the calibration column in the camera's menu, and a
    // request for the app to write the device profile files at its next start
    // (the Settings app itself cannot run the engine).
    ConfigurationGroup {
        id: menuGroup
        path: "/apps/rawfish-ir/menu"
        property string startMode: "last"
        property bool showScenes: false
        property bool processingColumns: false
        property bool startManual: false
        property bool zebraAtStart: true        // the viewfinder aids on at the start
        property bool peakingAtStart: true
    }
    ConfigurationGroup {
        id: wb
        path: "/apps/rawfish-ir/wb"
        property string cameras: "[]"           // [{"id","facing","mm"}], written by the app
    }
    // The same group, opened anew for each read (see reload() below).
    Component {
        id: wbFresh
        ConfigurationGroup { path: "/apps/rawfish-ir/wb" }
    }
    // The cameras the app has opened, for the white balance section.
    readonly property var wbCameras: {
        var l = []
        try { l = JSON.parse(wb.cameras) } catch (e) { l = [] }
        return Array.isArray(l) ? l : []
    }
    function cameraName(c) {
        return c.facing === "front" ? qsTr("Selfie camera (%1 mm)").arg(c.mm) : qsTr("%1 mm camera").arg(c.mm)
    }
    ConfigurationGroup {
        id: device
        path: "/apps/rawfish-ir/device"
        property bool focusCalibrationMenu: false
        property bool probeRequested: false
        property string probeDone: ""        // the app writes the date when done
        property bool shadingCalRequested: false   // the lens-shading assistant, at the next start
        property bool resetSettingsRequested: false // rawfish-ir.conf back to the defaults, at the next start
        property bool extraLog: false               // a detailed log (checks in the reports), for bug reports
    }

    readonly property string picturesHome: StandardPaths.pictures     // "/home/<user>/Pictures"
    // The user's memory cards are mounted under /run/media/<user>/ (the user
    // name is the last part of the home folder, /home/<user>).
    readonly property string mediaHome: "/run/media/" + StandardPaths.home.split("/").pop() + "/"
    readonly property string defaultFolder: "~/Pictures/RAWfish-ir"
    // The card a folder is on ("/run/media/<user>/<card>"), "" for any other
    // folder (the app's own rule, rawfish-ir-preview.cpp cardRoot()).
    function cardOf(f) {
        var t = f.trim()
        if (t.indexOf(mediaHome) !== 0) return ""
        var name = t.substring(mediaHome.length).split("/")[0]
        return name === "" ? "" : mediaHome + name
    }
    function folderOk(f) {
        var t = f.trim()
        if (t.indexOf("~/Pictures") === 0) return true
        if (cardOf(t) !== "") return true
        return t.indexOf(picturesHome) === 0
    }
    // Both folders to one storage: "" the phone's memory, or a card's mount
    // folder. The fields show the new values at once.
    function useStorage(mountPath) {
        var f = mountPath === "" ? defaultFolder : mountPath + "/Pictures/RAWfish-ir"
        output.jpgDir = f; output.dngDir = f
        jpgField.text = f; dngField.text = f
    }

    // The memory cards (external partitions), mounted or not.
    PartitionModel {
        id: partitions
        storageTypes: PartitionModel.External | PartitionModel.ExcludeParents
        onExternalStoragesPopulatedChanged: storageCombo.updateCurrentIndex()
    }
    // Empty: no prefix (files named by the date alone). Not starting with
    // "-": a lone "-" is the engine's "measure only", which writes no file.
    function prefixOk(p) { return p === "" || /^[A-Za-z0-9_][A-Za-z0-9_-]{0,31}$/.test(p) }

    SilicaFlickable {
        anchors.fill: parent
        contentHeight: column.height

        Column {
            id: column
            width: parent.width
            spacing: Theme.paddingMedium

            PageHeader { title: "RAWfish-ir" }

            SectionHeader { text: qsTr("Captures") }

            TextSwitch {
                text: qsTr("Also save a DNG with each JPG")
                description: qsTr("Same exposure, same file name. Saved in the DNG folder. A bracket gives the camera's JPEG series, then the same series as DNGs. Not working with the camera's own JPEG (HAL JPG), on long exposures (Σ = DNG only) or on phones which can't do both at the same time.")
                checked: output.jpgWithDng
                onCheckedChanged: output.jpgWithDng = checked
            }

            TextField {
                id: prefixField
                width: parent.width
                label: qsTr("File name prefix")
                placeholderText: qsTr("No prefix")
                text: output.prefix
                inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                errorHighlight: !page.prefixOk(text)
                description: qsTr("Letters, digits, - and _ (up to 32; not starting with -). Files are named PREFIX_YYYYMMDD_HHMMSS.EXT, or YYYYMMDD_HHMMSS.EXT with the field empty; the milliseconds (_mmm) are added when two photos fall in the same second, and always for a bracket or a burst.")
                // Saved when the edit ends (Enter, or the field left), not at
                // every keystroke. (Silica's TextField has no editingFinished:
                // using it made the whole page fail to load.)
                onActiveFocusChanged: if (!activeFocus) { if (page.prefixOk(text)) output.prefix = text }
                EnterKey.iconSource: "image://theme/icon-m-enter-close"
                EnterKey.onClicked: { if (page.prefixOk(text)) output.prefix = text; focus = false }
            }

            // Where both folders go: the phone's memory or a memory card. The
            // item shown is found from the JPEG folder: on a card, that card
            // (or "not inserted" when it is not in the list); anywhere else,
            // the phone's memory.
            ComboBox {
                id: storageCombo
                width: parent.width
                label: qsTr("Storage")
                description: qsTr("Moves both folders below to Pictures/RAWfish-ir on the phone or on the memory card. If the card is not there when the camera starts, photos go to the phone's ~/Pictures/RAWfish-ir.")
                readonly property string wanted: page.cardOf(output.jpgDir)   // "" = the phone's memory
                onWantedChanged: updateCurrentIndex()
                Component.onCompleted: updateCurrentIndex()
                function updateCurrentIndex() {
                    if (!partitions.externalStoragesPopulated) return
                    for (var i = 0; i < menu.children.length; ++i) {
                        var item = menu.children[i]
                        if (item.hasOwnProperty("__silica_menuitem") && item.visible && item.mountPath === wanted) {
                            currentIndex = i
                            currentItem = item
                            return
                        }
                    }
                    currentIndex = -1
                }
                menu: ContextMenu {
                    MenuItem {
                        property string mountPath: ""
                        text: qsTr("Phone memory")
                        onClicked: page.useStorage("")
                    }
                    // The card the folders are on, when it is not in the list
                    // (taken out): shown so the choice stays visible.
                    MenuItem {
                        property string mountPath: storageCombo.wanted
                        text: qsTr("Memory card not inserted")
                        visible: storageCombo.wanted !== "" && partitions.externalStoragesPopulated && !storageCombo.cardListed
                        onVisibleChanged: storageCombo.updateCurrentIndex()
                        opacity: Theme.opacityLow
                    }
                    Repeater {
                        id: cardItems
                        model: partitions
                        delegate: MenuItem {
                            property string mountPath: model.mountPath
                            onMountPathChanged: storageCombo.updateCurrentIndex()
                            enabled: model.status === PartitionModel.Mounted && model.mountPath !== ""
                            text: model.status === PartitionModel.Mounted
                                  ? qsTr("Memory card (%1 free)").arg(Format.formatFileSize(model.bytesAvailable))
                                  : qsTr("Memory card not mounted")
                            onClicked: page.useStorage(model.mountPath)
                        }
                    }
                }
                // Whether the card the folders are on is in the list.
                readonly property bool cardListed: {
                    for (var i = 0; i < cardItems.count; ++i) {
                        var it = cardItems.itemAt(i)
                        if (it && it.mountPath === wanted) return true
                    }
                    return false
                }
            }

            TextField {
                id: jpgField
                width: parent.width
                label: qsTr("JPEG folder")
                placeholderText: "~/Pictures/RAWfish-ir"
                text: output.jpgDir
                inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText | Qt.ImhUrlCharactersOnly
                errorHighlight: !page.folderOk(text)
                description: qsTr("Under ~/Pictures or on the memory card (/run/media/…), the only places the app may write.")
                // Saved when the edit ends (Enter, or the field left), not at
                // every keystroke. (Silica's TextField has no editingFinished:
                // using it made the whole page fail to load.)
                onActiveFocusChanged: if (!activeFocus) { if (page.folderOk(text)) output.jpgDir = text.trim() }
                EnterKey.iconSource: "image://theme/icon-m-enter-close"
                EnterKey.onClicked: { if (page.folderOk(text)) output.jpgDir = text.trim(); focus = false }
            }

            TextField {
                id: dngField
                width: parent.width
                label: qsTr("DNG folder")
                placeholderText: "~/Pictures/RAWfish-ir"
                text: output.dngDir
                inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText | Qt.ImhUrlCharactersOnly
                errorHighlight: !page.folderOk(text)
                description: qsTr("May be another folder than the JPEGs. DNG previews go to its hidden .previews/ subfolder.")
                // Saved when the edit ends (Enter, or the field left), not at
                // every keystroke. (Silica's TextField has no editingFinished:
                // using it made the whole page fail to load.)
                onActiveFocusChanged: if (!activeFocus) { if (page.folderOk(text)) output.dngDir = text.trim() }
                EnterKey.iconSource: "image://theme/icon-m-enter-close"
                EnterKey.onClicked: { if (page.folderOk(text)) output.dngDir = text.trim(); focus = false }
            }

            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("Reset to defaults")
                onClicked: {
                    output.prefix = "photo"; output.jpgDir = page.defaultFolder; output.dngDir = page.defaultFolder
                    prefixField.text = output.prefix; jpgField.text = output.jpgDir; dngField.text = output.dngDir
                }
            }

            SectionHeader { text: qsTr("Camera menu") }

            TextSwitch {
                text: qsTr("JPG processing in the camera menu")
                description: qsTr("Shows RAWfish-ir's processing of the JPG in the advanced menu: Denoise (classic or tiles), Frames (1 to 8 merged), Colour NR, Moiré, Luma NR and Sharpen. Otherwise they are set in rawfish-ir.conf.")
                checked: menuGroup.processingColumns
                onCheckedChanged: menuGroup.processingColumns = checked
            }

            TextSwitch {
                text: qsTr("Start in manual focus and exposure")
                description: qsTr("At start, the focus is manual at the last distance and both wheels are pinned at the last ISO and speed (advanced mode).")
                checked: menuGroup.startManual
                onCheckedChanged: menuGroup.startManual = checked
            }

            ComboBox {
                label: qsTr("Mode at start")
                description: qsTr("Simple: JPEG only, a brightness slider, a short menu. Advanced: everything. \"As left\" keeps the last mode used.")
                currentIndex: menuGroup.startMode === "simple" ? 1 : menuGroup.startMode === "advanced" ? 2 : 0
                menu: ContextMenu {
                    MenuItem { text: qsTr("As left") }
                    MenuItem { text: qsTr("Simple") }
                    MenuItem { text: qsTr("Advanced") }
                }
                onCurrentIndexChanged: menuGroup.startMode = currentIndex === 1 ? "simple" : currentIndex === 2 ? "advanced" : "last"
            }

            TextSwitch {
                text: qsTr("Zebra at start")
                description: qsTr("The zebra (stripes over what will come out white) is on when RAWfish-ir starts. It can still be turned on and off from the camera.")
                checked: menuGroup.zebraAtStart
                onCheckedChanged: menuGroup.zebraAtStart = checked
            }

            TextSwitch {
                text: qsTr("Focus peaking at start")
                description: qsTr("The focus peaking (sharp edges highlighted) is on when RAWfish-ir starts. It can still be turned on and off from the camera.")
                checked: menuGroup.peakingAtStart
                onCheckedChanged: menuGroup.peakingAtStart = checked
            }

            SectionHeader { text: qsTr("White balance per camera") }
            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * Theme.horizontalPageMargin
                wrapMode: Text.Wrap
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.secondaryHighlightColor
                text: page.wbCameras.length > 0
                      ? qsTr("Each camera's colour, on top of its automatic white balance: our JPG, the viewfinder and the DNG's as-shot white (not the camera's own JPEG). The warmth and tint buttons of the camera start from zero on top of it. Applied when the camera opens or when RAWfish-ir comes back to the front.")
                      : qsTr("Open RAWfish-ir and each of its cameras once: they will be listed here.")
            }
            // One folding block per camera (a header to tap, the two
            // sliders and a reset under it), built from plain items.
            Repeater {
                model: page.wbCameras
                delegate: Column {
                    id: camBlock
                    width: column.width
                    readonly property string camId: String(modelData.id)
                    property bool open: false
                    property int warmth: Number(wb.value("warmth_" + camId, 0)) || 0
                    property int tint: Number(wb.value("tint_" + camId, 0)) || 0
                    property bool custom: wb.value("set_" + camId, false) === true
                    // Reads this camera's white again. A value() read is
                    // done once, when the page is built: a page left open
                    // while the app ran would keep the old values, and the
                    // reset would bring back an old default (patch 0691).
                    // toDefault: takes the device profile's default instead
                    // (written by the app at each open of the camera; 0 if
                    // it never wrote one).
                    function reload(toDefault) {
                        var c = wbFresh.createObject(page), k = toDefault ? "default_" : ""
                        warmth = Number(c.value(k + "warmth_" + camId, 0)) || 0
                        tint = Number(c.value(k + "tint_" + camId, 0)) || 0
                        custom = !toDefault && c.value("set_" + camId, false) === true
                        c.destroy()
                        // (a slider once moved no longer follows its binding)
                        warmthSlider.value = warmth; tintSlider.value = tint
                    }
                    // Back from the app (not over an edit still to be written).
                    Connections {
                        target: Qt.application
                        onActiveChanged: if (Qt.application.active && !saveTimer.running) camBlock.reload(false)
                    }
                    // An edit by a slider: shown at once, written a moment later
                    // (a drag gives one value per step) and pushed to the
                    // disk (sync), so that the app finds it even if Settings
                    // is closed right after. edited_ID: when, for the app's
                    // log (whether an edit reached it).
                    function edit(w, t) {
                        if (custom && w === warmth && t === tint) return
                        warmth = w; tint = t; custom = true
                        saveTimer.restart()
                    }
                    function save() {
                        saveTimer.stop()
                        wb.setValue("warmth_" + camId, warmth); wb.setValue("tint_" + camId, tint)
                        wb.setValue("set_" + camId, custom)
                        wb.setValue("edited_" + camId, Qt.formatDateTime(new Date(), "yyyy-MM-dd hh:mm:ss"))
                        wb.sync()
                    }
                    Timer { id: saveTimer; interval: 300; onTriggered: camBlock.save() }
                    Component.onDestruction: if (saveTimer.running) save()
                    function signed(v) { return (v > 0 ? "+" : v < 0 ? "\u2212" : "") + Math.abs(v) + " %" }
                    BackgroundItem {
                        width: parent.width
                        height: Theme.itemSizeSmall
                        onClicked: camBlock.open = !camBlock.open
                        Label {
                            anchors { left: parent.left; leftMargin: Theme.horizontalPageMargin; right: arrow.left; verticalCenter: parent.verticalCenter }
                            text: page.cameraName(modelData)
                            truncationMode: TruncationMode.Fade
                            color: parent.highlighted ? Theme.highlightColor : Theme.primaryColor
                        }
                        Label {
                            id: summary
                            anchors { right: arrow.left; rightMargin: Theme.paddingSmall; verticalCenter: parent.verticalCenter }
                            text: camBlock.custom ? qsTr("warmth %1, tint %2").arg(camBlock.signed(camBlock.warmth)).arg(camBlock.signed(camBlock.tint))
                                                  : qsTr("the camera's default")
                            font.pixelSize: Theme.fontSizeExtraSmall
                            color: Theme.secondaryColor
                        }
                        Image {
                            id: arrow
                            anchors { right: parent.right; rightMargin: Theme.horizontalPageMargin; verticalCenter: parent.verticalCenter }
                            source: "image://theme/icon-m-down"
                            rotation: camBlock.open ? 180 : 0
                        }
                    }
                    // Both while the finger moves the handle (down) and when it
                    // lets go: a tap on the bar only gives the second.
                    Slider {
                        id: warmthSlider
                        visible: camBlock.open
                        width: parent.width
                        label: qsTr("Warmth (+ warmer, \u2212 cooler)")
                        minimumValue: -50; maximumValue: 50; stepSize: 2
                        value: camBlock.warmth
                        valueText: camBlock.signed(Math.round(value))
                        onValueChanged: if (down) camBlock.edit(Math.round(value), camBlock.tint)
                        onReleased: camBlock.edit(Math.round(value), camBlock.tint)
                    }
                    Slider {
                        id: tintSlider
                        visible: camBlock.open
                        width: parent.width
                        label: qsTr("Tint (+ magenta, \u2212 green)")
                        minimumValue: -50; maximumValue: 50; stepSize: 2
                        value: camBlock.tint
                        valueText: camBlock.signed(Math.round(value))
                        onValueChanged: if (down) camBlock.edit(camBlock.warmth, Math.round(value))
                        onReleased: camBlock.edit(camBlock.warmth, Math.round(value))
                    }
                    Button {
                        visible: camBlock.open
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: qsTr("Back to the camera's default")
                        enabled: camBlock.custom
                        // Forgotten: the app takes the device profile's
                        // default again the next time this camera opens.
                        // The sliders show that default meanwhile (they
                        // showed 0 at first, and moving one then saved 0
                        // over the default).
                        onClicked: {
                            camBlock.reload(true)
                            camBlock.save()
                            camBlock.open = false
                        }
                    }
                }
            }

            SectionHeader { text: qsTr("Device tuning") }

            TextSwitch {
                text: qsTr("Focus calibration in the camera menu")
                description: qsTr("Shows the \"Focus cal.\" column: focus on a target at a known distance, tap that distance, the lens position is recorded. Off once the lens is calibrated.")
                checked: device.focusCalibrationMenu
                onCheckedChanged: device.focusCalibrationMenu = checked
            }

            SectionHeader { text: qsTr("Lens shading (vignetting)") }
            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * Theme.horizontalPageMargin
                wrapMode: Text.Wrap
                font.pixelSize: Theme.fontSizeSmall
                color: Theme.secondaryHighlightColor
                text: qsTr("Measures how the lens darkens the corners, for every DNG to be corrected. Needs a white translucent diffuser on the lens and an even light; about a minute. The assistant opens at the next start of RAWfish-ir.")
            }
            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                text: device.shadingCalRequested ? qsTr("Requested — open RAWfish-ir") : qsTr("Calibrate the lens shading")
                enabled: !device.shadingCalRequested
                onClicked: device.shadingCalRequested = true
            }
            SectionHeader { text: qsTr("Device profile files") }
            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * Theme.horizontalPageMargin
                wrapMode: Text.Wrap
                color: Theme.secondaryHighlightColor
                font.pixelSize: Theme.fontSizeSmall
                text: (device.probeDone.length > 0 ? qsTr("Last written: %1. ").arg(device.probeDone) : "")
                      + qsTr("RAWfish-ir writes them when it next opens: generated-hal.json (what the camera driver claims) and, if absent, a starter override-hal.json to edit (shutter ceiling, peaking and zebra thresholds), in ~/.local/share/com.rawfish/rawfish-ir/device-profiles/. Changes above apply the next time the camera starts.")
            }
            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                text: device.probeRequested ? qsTr("Requested — open RAWfish-ir") : qsTr("Create the device profile files")
                enabled: !device.probeRequested
                onClicked: device.probeRequested = true
            }

            SectionHeader { text: qsTr("Log") }
            TextSwitch {
                text: qsTr("Detailed log")
                description: qsTr("Turn it on before reproducing a problem of focus, exposure or gestures: the log then keeps every command and reply (the normal log keeps only the starts, the photos and the errors), and each photo's report the histogram the app showed and the photo's own; our JPG photos carry their settings in their file names (seen in the Gallery's details); the exposure's changes and a touch's focus are traced. Takes effect at the next start of RAWfish-ir.")
                checked: device.extraLog
                onCheckedChanged: device.extraLog = checked
            }

            SectionHeader { text: qsTr("Camera settings") }
            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * Theme.horizontalPageMargin
                wrapMode: Text.Wrap
                color: Theme.secondaryHighlightColor
                font.pixelSize: Theme.fontSizeSmall
                text: qsTr("Puts every setting of the camera and of rawfish-ir.conf back to its default when RAWfish-ir next opens (close it first if it is open). The current file is kept as rawfish-ir.conf.bak in ~/.config/com.rawfish/rawfish-ir/. The settings of this page are not changed.")
            }
            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                text: device.resetSettingsRequested ? qsTr("Requested — open RAWfish-ir") : qsTr("Reset the camera settings")
                enabled: !device.resetSettingsRequested
                onClicked: device.resetSettingsRequested = true
            }

            // The links open in the browser: here, and not in the camera,
            // whose sandbox has no access to it (nor to the network).
            SectionHeader { text: qsTr("About") }
            Label {
                x: Theme.horizontalPageMargin
                width: parent.width - 2 * Theme.horizontalPageMargin
                wrapMode: Text.Wrap
                color: Theme.highlightColor
                // the installed package's version, written here by the build (rpm/rawfish-ir.spec)
                readonly property string version: "@VERSION@"
                text: version.charAt(0) === "@" ? "RAWfish-ir" : "RAWfish-ir " + version
            }
            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("Source code (GitHub)")
                onClicked: Qt.openUrlExternally("https://github.com/Logic-gate/RAWfish/tree/indraw")
            }
            Item { width: 1; height: Theme.paddingMedium }
            Button {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("Discussion (Sailfish OS forum)")
                onClicked: Qt.openUrlExternally("https://forum.sailfishos.org/t/next-gen-native-camera-app-rawfish/34150")
            }
            Item { width: 1; height: Theme.paddingLarge }
        }
        VerticalScrollDecorator {}
    }
}
