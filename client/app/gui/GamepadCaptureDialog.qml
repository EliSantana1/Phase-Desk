import QtQuick
import QtQuick.Controls
import ShortcutManager 1.0

// Builds a gamepad button combo by toggling buttons in a grid. Live SDL button
// capture isn't exposed to QML, and a picker is more reliable on a controller-
// only setup anyway. A valid combo must hold at least one system button
// (Start/Select/LB/RB/Guide) so it never collides with gameplay input.
Popup {
    id: pop

    property int action: -1
    property string actionName: ""

    signal captured(int action, int mask)

    property int _mask: 0
    property var _catalog: []
    property int _cols: 4

    readonly property bool _safe: ShortcutManager.gamepadMaskIsSafe(_mask)
    readonly property int  _conflict: ShortcutManager.gamepadConflict(action, _mask)
    readonly property bool _canSave: _safe && _conflict < 0

    function _toggle(flag) { _mask = (_mask & flag) ? (_mask & ~flag) : (_mask | flag) }

    modal: true
    focus: true
    parent: Overlay.overlay
    anchors.centerIn: Overlay.overlay
    width: Math.min(460, (Overlay.overlay ? Overlay.overlay.width : 460) - 32)
    padding: 24
    closePolicy: Popup.CloseOnEscape

    readonly property var c: PdC
    background: Rectangle { color: c.card; radius: 8; border.color: c.popupLine; border.width: 1 }
    Overlay.modal: Rectangle { color: c.scrim }

    contentItem: Column {
        spacing: 14

        Text { text: qsTr("Change Controller Shortcut"); font.family: c.sans; font.pixelSize: 18; font.weight: Font.DemiBold; color: c.text }
        Text { width: parent.width; wrapMode: Text.WordWrap; text: pop.actionName; font.family: c.sans; font.pixelSize: 14; color: c.text2 }
        Text { width: parent.width; wrapMode: Text.WordWrap; text: qsTr("Select the buttons to hold together."); font.family: c.sans; font.pixelSize: 13; color: c.text2 }

        Grid {
            id: grid
            anchors.horizontalCenter: parent.horizontalCenter
            columns: pop._cols
            rowSpacing: 8
            columnSpacing: 8

            Repeater {
                id: rep
                model: pop._catalog
                delegate: Rectangle {
                    id: chip
                    width: 84; height: 60; radius: 4
                    activeFocusOnTab: true
                    readonly property bool _sel: (pop._mask & modelData.flag) !== 0
                    color: _sel ? c.accentSoft : c.card
                    border.width: activeFocus ? 2 : 1
                    border.color: activeFocus ? c.text : (_sel ? c.accentLine : c.control)

                    MouseArea { anchors.fill: parent; cursorShape: Qt.ArrowCursor; onClicked: { chip.forceActiveFocus(); pop._toggle(modelData.flag) } }
                    Keys.onReturnPressed: pop._toggle(modelData.flag)
                    Keys.onEnterPressed:  pop._toggle(modelData.flag)
                    Keys.onSpacePressed:  pop._toggle(modelData.flag)
                    Keys.onDownPressed: function(event) {
                        var ni = index + pop._cols
                        if (ni < rep.count) rep.itemAt(ni).forceActiveFocus()
                        else saveBtn.forceActiveFocus()
                        event.accepted = true
                    }
                    Keys.onUpPressed: function(event) {
                        var ni = index - pop._cols
                        if (ni >= 0) { rep.itemAt(ni).forceActiveFocus(); event.accepted = true }
                    }
                    Keys.onLeftPressed: function(event) { if (index > 0) { rep.itemAt(index-1).forceActiveFocus(); event.accepted = true } }
                    Keys.onRightPressed: function(event) { if (index < rep.count-1) { rep.itemAt(index+1).forceActiveFocus(); event.accepted = true } }

                    Column {
                        anchors.centerIn: parent
                        spacing: 3
                        PadGlyph {
                            anchors.horizontalCenter: parent.horizontalCenter
                            buttonKey: modelData.key
                            label: modelData.label
                            size: 22
                        }
                        Text {
                            // Face buttons carry their symbol in the glyph itself.
                            visible: !["A","B","X","Y"].includes(modelData.key)
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: modelData.label
                            font.family: c.sans; font.pixelSize: 11
                            color: chip._sel ? c.accentText : c.text2
                        }
                    }
                }
            }
        }

        Text {
            width: parent.width; wrapMode: Text.WordWrap
            visible: text !== ""
            text: (pop._mask !== 0 && !pop._safe) ? qsTr("Use at least 3 buttons, including one of Start, Select, LB or RB.")
                : pop._conflict >= 0 ? qsTr("This combination is already used by another action.")
                : ""
            font.family: c.sans; font.pixelSize: 13; color: c.danger
        }

        Row {
            anchors.right: parent.right
            spacing: 8
            PdButton { id: cancelBtn; text: qsTr("Cancel"); onClicked: pop.close() }
            PdButton { id: saveBtn; primary: true; text: qsTr("Save"); enabledState: pop._canSave; onClicked: pop._commit() }
        }
    }

    function _commit() {
        if (!_canSave) return
        pop.captured(action, _mask)
        pop.close()
    }

    function openFor(act, name, mask) {
        action = act; actionName = name; _mask = mask
        _catalog = ShortcutManager.gamepadButtonCatalog()
        open()
    }

    onOpened: {
        if (rep.count > 0) rep.itemAt(0).forceActiveFocus()
    }
}
