import QtQuick
import QtQuick.Controls

// Phase Desk: pairing. Shows the one-time PIN to enter on the other computer; closes by
// itself when pairing completes.
PdDialog {
    id: pop
    property string pin: "0000"
    title: qsTr("Pair With Computer")
    closePolicy: Popup.CloseOnEscape
    readonly property var pc: PdC

    PdText { text: qsTr("On that computer, open the host application's web page and enter this PIN.") }
    Rectangle {
        width: parent.width; height: 72; radius: 6
        color: pc.floor; border.color: pc.line; border.width: 1
        Text {
            anchors.centerIn: parent
            text: pop.pin
            font.family: pc.mono; font.pixelSize: 34; font.weight: Font.Medium; font.letterSpacing: 8
            color: pc.text
        }
    }
    PdText { text: qsTr("This window closes by itself when pairing is done."); color: pc.text3; font.pixelSize: 13 }
    actions: [ PdButton { id: cancelBtn; text: qsTr("Cancel"); onClicked: pop.close() } ]
    onOpened: cancelBtn.forceActiveFocus()
}
