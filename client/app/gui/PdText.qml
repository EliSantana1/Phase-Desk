import QtQuick

// Phase Desk body text in dialogs.
Text {
    readonly property var c: PdC
    width: parent ? parent.width : implicitWidth
    wrapMode: Text.WordWrap
    font.family: c.sans; font.pixelSize: 14
    lineHeight: 1.15
    color: c.text2
}
