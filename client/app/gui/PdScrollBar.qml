import QtQuick 2.15
import QtQuick.Controls 2.15

// Phase Desk scroll bar: a fixed 10 px track. Every scrolling area keeps a gutter of at
// least this width on its right, so the bar never sits on top of content.
ScrollBar {
    id: sb
    property color handleColor: "#9A988F"
    policy: ScrollBar.AsNeeded
    // Shown only when there is something to scroll (a custom bar has to say so itself).
    visible: size < 1.0
    implicitWidth: 10
    padding: 2
    contentItem: Rectangle {
        implicitWidth: 6
        radius: 3
        color: sb.handleColor
        opacity: sb.pressed ? 0.9 : (sb.hovered ? 0.75 : 0.5)
    }
    background: Item {}
}
