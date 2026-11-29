import QtQuick
import QtQuick.Controls

// Phase Desk dialog: a title, the content, and a row of buttons on the right.
//   PdDialog { title: "…"; PdText { … }   actions: [ PdButton { … }, PdButton { primary: true … } ] }
Popup {
    id: d
    property string title: ""
    default property alias content: body.data
    property alias actions: actionRow.data
    readonly property var c: PdC
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    anchors.centerIn: Overlay.overlay
    width: Math.min(480, (Overlay.overlay ? Overlay.overlay.width : 480) - 32)
    padding: 24
    background: Rectangle { color: c.card; radius: 8; border.color: c.popupLine; border.width: 1 }
    Overlay.modal: Rectangle { color: c.scrim }
    contentItem: Column {
        spacing: 16
        Text {
            visible: d.title !== ""
            width: parent.width
            text: d.title
            textFormat: Text.PlainText
            wrapMode: Text.WordWrap
            font.family: c.sans; font.pixelSize: 18; font.weight: Font.DemiBold; color: c.text
        }
        Column { id: body; width: parent.width; spacing: 12 }
        Row { id: actionRow; anchors.right: parent.right; spacing: 8 }
    }
}
