import QtQuick
import QtQuick.Controls

// Phase Desk text field.
TextField {
    id: f
    readonly property var c: PdC
    implicitHeight: 40
    leftPadding: 12; rightPadding: 12
    color: c.text
    placeholderTextColor: c.text3
    selectionColor: c.accentLine
    selectedTextColor: c.text
    font.family: c.sans; font.pixelSize: 15
    // Our own placeholder: the Material style would float it over the border.
    property string hint: ""
    Text {
        visible: f.text.length === 0 && f.hint !== ""
        x: f.leftPadding; anchors.verticalCenter: parent.verticalCenter
        text: f.hint
        font: f.font
        color: c.text3
    }
    background: Rectangle {
        color: c.card
        radius: 4
        border.color: f.activeFocus ? c.accent : c.control
        border.width: f.activeFocus ? 2 : 1
    }
}
