/*
 * GalleryView.qml -- the captures, the first item of the camera page's
 * switcher strip ([ gallery | camera ]), the way Jolla Camera does it
 * (com.jolla.camera's GalleryView in a PagedView): one capture per screen,
 * the system's own ImageViewer (pinch zoom, EXIF orientation), the system's
 * GalleryOverlay (share, delete, details) on top, shown/hidden by a tap.
 *
 * Silica's PagedView, RightToLeft and without wrap: the newest capture is
 * index 0 and sits at the right end, next to the camera; the older ones lie
 * to its left; the strip ends at the oldest. Nested in the switcher: a
 * right-to-left swipe from the newest carries on into the camera in the same
 * movement, as in Jolla Camera. "3 / 27" says where one is. The dismiss
 * button goes back to the camera too.
 *
 * The list (CaptureList, C++) changes row by row, so the strip stays on
 * the capture shown. Deleting it shows the next older capture in its place,
 * at once (see goTo: Silica animates programmatic moves of a RightToLeft
 * PagedView the wrong way, so none is animated).
 *
 * What each capture is (YUV JPG, HDR DNG...) is written over it. "Develop" opens a DNG
 * in the editor (HdrTuner.qml); what it saves is one more JPG, NAME_dev.jpg, listed
 * just after the photo.
 *
 * DNGs are shown through their NAME_vf.jpg preview (nothing on the phone
 * decodes DNG); deleting a DNG deletes its preview too.
 */
import QtQuick 2.6
import Sailfish.Silica 1.0
import Sailfish.Silica.private 1.0 as Private
import Sailfish.Gallery 1.0

Item {
    id: gallery
    property var viewfinder                 // the camera's IndrawPreview: folders, deleteFile()
    property var cameraPage                 // returnToCaptureMode()
    property var editor                     // HdrTuner: a photo developed again from its DNG
    readonly property string folder: viewfinder ? "file://" + viewfinder.jpgDir : ""
    readonly property string dngFolder: viewfinder ? "file://" + viewfinder.dngDir : ""
    // A zoomed picture pans: the switcher must not take the drag then.
    readonly property bool positionLocked: slides.currentItem ? slides.currentItem.zoomed : false
    readonly property bool atNewest: slides.currentIndex === 0
    function toNewest() { slides.moveTo(0, PagedView.Immediate) }
    function toCamera() { if (cameraPage) cameraPage.returnToCaptureMode() }

    // The captures, newest first (../capturelist.h): fileName, filePath, fileURL, isDng,
    // preview. Index 0 at the right end of the RightToLeft strip, next to the camera.
    // The camera page's: the folders are read at its start, and when the gallery opens.
    property var captures
    Binding { target: gallery.captures; property: "shown"; value: slides.currentIndex }
    // goTo: the capture shown is gone (deleted) and its neighbour must show FIRST, so that
    // the page shown is never the row removed; or a new one came while on the newest.
    // Silica's PagedView, RightToLeft, animates any move it makes by itself the wrong way
    // (the removal of its current page, or a change of currentIndex: the picture leaves to
    // the left while the one from the left arrives), and offers no setting for it -- so
    // the move is immediate (moveTo with PagedView.Immediate, as documented): the
    // neighbour simply replaces the deleted capture.
    Connections {
        target: gallery.captures
        onGoTo: slides.moveTo(row, PagedView.Immediate)
        onChanged: if (gallery.toShow !== "") gallery.showFile(gallery.toShow)
    }
    // The files of one shot have the same date and time at the end of their names.
    // For a DNG shown: it, the JPG saved with it, and our ordinary JPG of the same shot, which
    // is that one but for an HDR photo ("" when there is none).
    function shotOf(n) { var r = /(\d{8}_\d{6}(?:_\d{3}(?:-\d+)?)?)(_dev(?:-\d+)?)?\.[A-Za-z]+$/.exec(n); return r ? { at: r[1], dev: !!r[2] } : null }
    function filesOf(i) {
        var c = i >= 0 && i < captures.count ? captures.get(i) : null, out = { dng: "", jpg: "", yuv: "" }
        if (!c || !c.isDng) return out
        out.dng = c.filePath
        var s = shotOf(c.fileName)
        // its neighbours in the list, which is in the order of the times
        if (s) for (var d = -1; d <= 1; d += 2) for (var k = i + d; k >= 0 && k < captures.count; k += d) {
            var o = captures.get(k), t = shotOf(o.fileName)
            if (!t || t.at !== s.at) break
            if (o.isDng || t.dev) continue
            // (an HDR photo's two JPGs: its own has the DNG's name)
            if (viewfinder.photoKind(o.filePath) === "yuv") out.yuv = o.filePath
            if (out.jpg === "" || o.fileName.replace(/\.[^.]+$/, "") === c.fileName.replace(/\.[^.]+$/, "")) out.jpg = o.filePath
        }
        return out
    }
    // What a file is, in two words, from what its description says (photoKind).
    function kindOf(name, path, isDng) {
        var k = viewfinder ? viewfinder.photoKind(path) : "", s = shotOf(name)
        if (isDng) return k === "hdr" ? qsTr("HDR DNG") : qsTr("DNG")
        if (s && s.dev) return k === "hdr" ? qsTr("JPG from HDR DNG") : qsTr("JPG from DNG")
        return k === "yuv" ? qsTr("YUV JPG") : k === "hdr" ? qsTr("HDR JPG") : qsTr("JPG")
    }
    readonly property var files: filesOf(slides.currentIndex, captures.revision)
    // The file saved by the editor, shown as soon as it is in the list.
    property string toShow: ""
    function showFile(path) {
        toShow = path
        var i = captures.indexOf(path)
        if (i >= 0) { toShow = ""; slides.moveTo(i, PagedView.Immediate) }
    }

    // The strip: Silica's PagedView, right to left, no wrap (Jolla Camera's).
    PagedView {
        id: slides
        anchors.fill: parent
        model: gallery.captures
        clip: true
        direction: PagedView.RightToLeft
        wrapMode: PagedView.NoWrap
        interactive: !gallery.positionLocked
        delegate: Item {
            width: slides.width; height: slides.height
            readonly property bool zoomed: viewer.zoomed
            readonly property string name: model.fileName
            readonly property bool isDng: model.isDng
            readonly property string shown: isDng ? model.preview : model.fileURL
            readonly property string path: model.filePath
            readonly property Item banner: dngBanner
            // Pinch zooms (the viewer's own); the overlay hides while zoomed,
            // as in Jolla Camera; a tap toggles it, or zooms out first.
            ImageViewer {
                id: viewer
                anchors.fill: parent
                source: shown
                active: slides.currentIndex === index && gallery.visible
                viewMoving: slides.moving
                // The viewer can report itself zoomed on its own as a picture
                // arrives (fitting a large or rotated image), with nobody
                // pinching: the strip then stayed locked (no swipe back to the
                // camera) and the overlay hidden, until a tap zoomed out. A
                // zoom that nobody has touched the picture for is not the
                // user's: it is undone at once. The first touch on a picture
                // (a tap, a pinch) is remembered until another picture shows.
                property bool touched: false
                onActiveChanged: if (active) touched = false
                onZoomedChanged: {
                    if (zoomed && !touched) { zoomOut(); return }
                    overlay.active = !zoomed
                }
                onClicked: { if (zoomed) zoomOut(); else overlay.active = !overlay.active }
                // Pinched in, then pinched back out to (nearly) the fitted size:
                // the viewer still reported itself zoomed, so the strip stayed
                // locked -- no swipe to the next picture or back to the camera --
                // until a tap zoomed it out (13 Nov: "it feels buggy"). While
                // zoomed, every 0.3 s: if the picture is back within 8 % of the
                // screen in both directions, it is zoomed out for good, which
                // unlocks the strip at once. contentWidth / contentHeight are
                // the viewer's (a Flickable's) scaled picture; if a viewer did
                // not give them, nothing happens (the tap still works). A timer
                // and not a handler on the content's size: a pinch starting from
                // the fitted size passes through that 8 % at once, and a handler
                // would zoom it out before it got anywhere; 0.3 s lets the
                // fingers go on. It runs only while zoomed, on the picture shown.
                Timer {
                    interval: 300; repeat: true
                    running: viewer.zoomed && viewer.active
                    onTriggered: {
                        var cw = Number(viewer.contentWidth), ch = Number(viewer.contentHeight)
                        if (!(cw > 0) || !(ch > 0) || viewer.width <= 0 || viewer.height <= 0) return
                        if (Math.max(cw / viewer.width, ch / viewer.height) < 1.08) viewer.zoomOut()
                    }
                }
                // Sees every touch first and lets it through (accepted: false),
                // so a pinch still zooms: it only records that a finger came.
                MouseArea {
                    anchors.fill: parent
                    z: 1
                    propagateComposedEvents: true
                    onPressed: { viewer.touched = true; mouse.accepted = false }
                }
            }
            // A DNG without a preview yet (older files): a tap here still
            // toggles the overlay, so the X is always reachable -- with no
            // viewer to tap, the overlay could not be brought back and the
            // page could not be left.
            MouseArea {
                anchors.fill: parent
                visible: isDng && shown === ""
                onClicked: overlay.active = !overlay.active
            }
            // What it is, at a glance: with or without the overlay, not while zoomed.
            Rectangle {
                z: 1
                visible: !viewer.zoomed && !dngBanner.visible      // (a DNG's is in its banner)
                anchors { top: parent.top; horizontalCenter: parent.horizontalCenter; topMargin: gallery.kindTop }
                width: kind.width + 2 * Theme.paddingMedium; height: kind.height + Theme.paddingSmall
                radius: Theme.paddingSmall; color: "#a0000000"
                Label {
                    id: kind
                    anchors.centerIn: parent
                    text: gallery.kindOf(name, path, isDng)
                    color: "white"; font { pixelSize: Theme.fontSizeSmall; bold: true }
                }
            }
            Column {
                anchors.centerIn: parent
                visible: isDng && shown === ""
                Label { text: "DNG"; font.pixelSize: Theme.fontSizeHuge; color: Theme.highlightColor
                        anchors.horizontalCenter: parent.horizontalCenter }
                Label { text: name; font.pixelSize: Theme.fontSizeSmall; color: Theme.primaryColor }
            }
            // A DNG is shown through its quick preview: a banner sits on the
            // top edge of the picture itself (not the screen's), so it reads
            // as part of it, and says that deleting it deletes the DNG. The
            // picture's top is found from its aspect ratio (a tiny hidden load
            // of the same file) and the fit-to-page layout; hidden while zoomed.
            Image {
                id: aspectProbe
                visible: false
                source: isDng ? shown : ""
                sourceSize.width: 64
                asynchronous: true
            }
            Rectangle {
                id: dngBanner
                visible: isDng && shown !== "" && !viewer.zoomed && aspectProbe.status === Image.Ready
                readonly property real aspect: aspectProbe.implicitWidth > 0 ? aspectProbe.implicitHeight / aspectProbe.implicitWidth : 0.75
                readonly property real paintedH: Math.min(parent.height, parent.width * aspect)
                readonly property real paintedW: Math.min(parent.width, parent.height / aspect)
                x: (parent.width - paintedW) / 2
                y: (parent.height - paintedH) / 2
                width: paintedW
                height: bannerText.height + 2 * Theme.paddingSmall
                color: Qt.rgba(0, 0, 0, 0.55)
                Column {
                    id: bannerText
                    anchors.centerIn: parent
                    width: parent.width - 2 * Theme.paddingMedium
                    Label {
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                        text: qsTr("%1 quick preview").arg(kind.text)
                        color: Theme.highlightColor
                        font { pixelSize: Theme.fontSizeMedium; bold: true }
                    }
                    Label {
                        width: parent.width
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        text: qsTr("Deleting this preview deletes the original DNG file.")
                        color: Theme.secondaryHighlightColor
                        font.pixelSize: Theme.fontSizeExtraSmall
                    }
                }
            }
        }
    }
    Label {
        anchors.centerIn: parent
        visible: captures.count === 0
        text: qsTr("No captures yet"); color: Theme.highlightColor
    }

    // The system's overlay: share, delete (with remorse), details, dismiss.
    // Where we are, counted from the newest (1 = the newest, next to the
    // camera); shown with the overlay.
    Label {
        id: where
        z: 1
        visible: overlay.active && captures.count > 0
        // below the screen's cutout (the notch), not in it
        anchors { top: parent.top; horizontalCenter: parent.horizontalCenter; topMargin: Theme.itemSizeLarge }
        text: (slides.currentIndex + 1) + " / " + captures.count
        color: Theme.highlightColor; font.pixelSize: Theme.fontSizeSmall
        style: Text.Outline; styleColor: "black"
    }
    // Under the count, what the capture is; under it, Develop.
    readonly property real kindTop: where.y + where.height + Theme.paddingSmall
    // Develop's place: under them, or under the DNG's banner where it would lie on it.
    readonly property real developTop: {
        var y = kindTop + where.height + 3 * Theme.paddingMedium, item = slides.currentItem, b = item ? item.banner : null
        return b && b.visible && y + Theme.itemSizeExtraSmall > b.y && y < b.y + b.height ? b.y + b.height + Theme.paddingMedium : y
    }
    // A DNG developed into a JPG, with sliders: when the engine, which does it, runs.
    Rectangle {                                  // the photo darkened behind the button, to read it on any
        z: 1
        visible: overlay.active && gallery.files.dng !== "" && !!gallery.editor && !!gallery.viewfinder && gallery.viewfinder.running
        anchors { top: parent.top; horizontalCenter: parent.horizontalCenter; topMargin: gallery.developTop }
        width: develop.width; height: develop.height
        radius: Theme.paddingSmall
        color: "#80000000"
        Button {
            id: develop
            text: qsTr("Develop")
            onClicked: gallery.editor.edit(gallery.files.dng, gallery.files.jpg, gallery.files.yuv)
        }
    }
    GalleryOverlay {
        id: overlay
        anchors.fill: parent
        active: captures.count > 0
        // Share / details / delete act on the capture itself (the DNG), never
        // on its preview; the viewer shows the preview.
        source: slides.currentItem ? "file://" + slides.currentItem.path : ""
        isImage: true
        editingAllowed: false
        onRemove: {
            var item = slides.currentItem
            if (!item) return
            var path = item.path, isDng = item.isDng
            remorseAction(qsTr("Deleting"), function() {
                viewfinder.deleteFile(path)
                captures.fileGone(path)             // its row alone, the folder is not read
                if (isDng) {                        /* and its preview, in .previews/ */
                    var i = path.lastIndexOf("/")
                    viewfinder.deleteFile(path.substr(0, i) + "/.previews/" + path.substr(i + 1, path.length - i - 5) + "_vf.jpg")
                }
            })
        }
        // The dismiss button goes forward to the camera page (attached to
        // the right), not back: this page is the root of the stack.
        Private.DismissButton { popPageOnClick: false; onClicked: gallery.toCamera() }
    }
}
