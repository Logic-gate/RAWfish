/*
 * SwipeHandle.qml -- a hint that a swipe on the image opens something (the
 * settings menu, the gallery): an arrow pointing the way to swipe, and next
 * to it a word that blinks, in turn "swipe" and the thing's name.
 *
 * Only a picture: it takes no touch. The swipe is made on the image as
 * always, and the swipe areas under the handle get every press (a drag
 * that starts on the handle is a swipe like any other).
 *
 * The camera page shows it until the thing has been opened once
 * (rawfish-ir.conf, [internal]: menuDiscovered, galleryDiscovered), then
 * never again. It replaces the menu's "peek" at the start (the menu came
 * down a quarter of the image and went back up; until patch 0569).
 */
import QtQuick 2.6
import Sailfish.Silica 1.0

Item {
    id: handle
    // The word shown in turn with "swipe" (already translated).
    property string name
    // Where the swipe goes: "down", "right", "left" or "up". The arrow
    // points that way; the word is always under it, so that a handle at
    // the image's side edge stays narrow.
    property string direction: "down"
    // In turn: false = "swipe", true = the name.
    property bool showName: false

    width: Math.max(arrow.width, word.implicitWidth)
    height: arrow.height + Theme.paddingSmall + word.height

    // The arrow: a chevron, drawn (white with a dark outline, readable on
    // any picture). Drawn pointing down, then turned to the direction.
    Canvas {
        id: arrow
        anchors.horizontalCenter: parent.horizontalCenter
        width: Theme.iconSizeMedium; height: width
        rotation: handle.direction === "right" ? -90 : handle.direction === "left" ? 90
                : handle.direction === "up" ? 180 : 0
        // A Canvas created hidden is not always painted when it is first
        // shown (FocusCircle.qml, 0345; LensFixIcon.qml, 0563): asked to
        // paint each time it becomes visible or available.
        onVisibleChanged: if (visible) requestPaint()
        onAvailableChanged: if (available) requestPaint()
        onWidthChanged: requestPaint()
        onPaint: {
            var ctx = getContext("2d"), w = width, h = height
            ctx.reset()
            ctx.lineCap = "round"; ctx.lineJoin = "round"
            // the chevron: from the upper left down to the middle, then up
            // to the upper right
            function chevron() {
                ctx.beginPath()
                ctx.moveTo(w * 0.18, h * 0.32)
                ctx.lineTo(w * 0.50, h * 0.66)
                ctx.lineTo(w * 0.82, h * 0.32)
                ctx.stroke()
            }
            ctx.strokeStyle = Qt.rgba(0, 0, 0, 0.6)          // the outline
            ctx.lineWidth = Math.max(4, w * 0.16)
            chevron()
            ctx.strokeStyle = "white"                         // the arrow itself
            ctx.lineWidth = Math.max(2, w * 0.08)
            chevron()
        }
    }

    // The word, blinking: it fades in, stays, fades out, and comes back as
    // the other word. Runs only while the handle is shown.
    Label {
        id: word
        anchors { horizontalCenter: parent.horizontalCenter; top: arrow.bottom; topMargin: Theme.paddingSmall }
        text: handle.showName ? handle.name : qsTr("swipe")
        color: "white"
        font { pixelSize: Theme.fontSizeExtraSmall; bold: true }
        style: Text.Outline; styleColor: "black"
        opacity: 0.0
    }
    SequentialAnimation {
        running: handle.visible
        loops: Animation.Infinite
        NumberAnimation { target: word; property: "opacity"; to: 1.0; duration: 250 }
        PauseAnimation { duration: 700 }
        NumberAnimation { target: word; property: "opacity"; to: 0.0; duration: 250 }
        ScriptAction { script: handle.showName = !handle.showName }
        onRunningChanged: if (!running) { word.opacity = 0.0; handle.showName = false }
    }
}
