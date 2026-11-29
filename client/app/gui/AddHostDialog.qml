import QtQuick
import QtQuick.Controls

// Phase Desk: add a computer by its address or name.
PdDialog {
    id: pop
    signal accepted(string ipAddress)
    title: qsTr("Add Computer")

    function _commit() {
        var t = ipField.text.trim()
        if (t.length === 0) return
        pop.accepted(t)
        pop.close()
    }

    PdText { text: qsTr("Enter the computer's IP address or name. A Moonlight-compatible host application must be running on it.") }
    PdField {
        id: ipField
        width: parent.width
        hint: qsTr("For example 192.168.1.20")
        inputMethodHints: Qt.ImhNoPredictiveText | Qt.ImhUrlCharactersOnly
        Keys.onReturnPressed: pop._commit()
        Keys.onEnterPressed: pop._commit()
    }
    actions: [
        PdButton { text: qsTr("Cancel"); onClicked: pop.close() },
        PdButton { primary: true; text: qsTr("Add"); enabledState: ipField.text.trim().length > 0; onClicked: pop._commit() }
    ]
    onOpened: ipField.forceActiveFocus()
    onClosed: ipField.clear()
}
