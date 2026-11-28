/*
 * MenuHeader.qml -- the label at the top of the settings overlay that names
 * the value under the finger (Jolla Camera's HeaderLabel): shown while an
 * item is pressed, kept 3 s after release, then fades.
 */
import QtQuick 2.6
import Sailfish.Silica 1.0

Item {
    id: header
    height: Theme.itemSizeSmall
    function show(text) { label.text = text; label.opacity = 1.0; hold.stop() }
    function hide() { hold.restart() }
    // An upward swipe that began on a value (MenuColumn): the menu that owns
    // this header closes on it (patch 0569; the band floated before, and the
    // swipe was its own).
    signal swipedUp()
    function swipeUp() { hide(); swipedUp() }
    // Never wider than the screen (patch 0573: a long name ran off both
    // sides): wrapped on up to three lines within the header's box, and made
    // smaller (down to the tiny size) when even that does not fit.
    Label {
        id: label
        anchors { fill: parent; leftMargin: Theme.horizontalPageMargin; rightMargin: Theme.horizontalPageMargin }
        horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
        wrapMode: Text.Wrap; maximumLineCount: 3
        fontSizeMode: Text.Fit; minimumPixelSize: Theme.fontSizeTiny
        font { pixelSize: Theme.fontSizeExtraSmall; bold: true }
        color: Theme.highlightColor
        opacity: 0.0
        Behavior on opacity { FadeAnimation {} }
    }
    Timer { id: hold; interval: 3000; onTriggered: label.opacity = 0.0 }
}
