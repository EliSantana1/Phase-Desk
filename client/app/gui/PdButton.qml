import QtQuick

// Phase Desk button: primary (filled), danger (filled red) or plain (outlined).
Rectangle {
    id: b
    property string text: ""
    property bool primary: false
    property bool danger: false
    property bool enabledState: true
    signal clicked()
    readonly property var c: PdC
    activeFocusOnTab: true
    implicitHeight: 36
    implicitWidth: Math.max(96, t.implicitWidth + 32)
    radius: 4
    opacity: enabledState ? 1 : 0.45
    readonly property bool _filled: primary || danger
    readonly property color _fill: danger ? c.danger : c.accent
    color: _filled ? (ma.containsMouse ? Qt.darker(_fill, 1.12) : _fill) : c.card
    border.width: activeFocus ? 2 : (_filled ? 0 : 1)
    border.color: activeFocus ? c.text : (ma.containsMouse ? c.text : c.control)
    Text {
        id: t
        anchors.centerIn: parent
        text: b.text
        font.family: c.sans; font.pixelSize: 14; font.weight: Font.Medium
        color: b.danger ? "#FFFFFF" : (b.primary ? c.textOnAccent : c.text)
    }
    MouseArea {
        id: ma; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor
        onClicked: if (b.enabledState) b.clicked()
    }
    Keys.onReturnPressed: if (enabledState) clicked()
    Keys.onEnterPressed: if (enabledState) clicked()
    Keys.onSpacePressed: if (enabledState) clicked()
}
