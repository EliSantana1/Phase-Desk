import QtQuick
import QtQuick.Controls

// Phase Desk: Wake on LAN settings — a second network card's MAC address to wake as well.
PdDialog {
    id: dlg
    property var model: null
    property int pcIndex: -1
    property string pcName: ""
    property string _reported: ""
    signal accepted()
    title: qsTr("Wake on LAN")
    readonly property var pc: PdC

    readonly property string _digits: macField.text.replace(/[:\-. ]/g, "")
    readonly property bool _valid: _digits.length === 0
                                   || (/^[0-9A-Fa-f]{12}$/.test(_digits)
                                       && !/^0{12}$/.test(_digits)
                                       && (parseInt(_digits.substring(0, 2), 16) & 1) === 0)
    function _save() {
        if (!_valid) return
        if (model && pcIndex >= 0) model.setHostWakeMac(pcIndex, macField.text)
        dlg.accepted()
        close()
    }
    onAboutToShow: {
        var macs = model && pcIndex >= 0 ? model.hostWakeMacs(pcIndex) : ({})
        _reported = macs.reported || ""
        macField.text = macs.extra || ""
    }
    onOpened: { macField.forceActiveFocus(); macField.selectAll() }

    PdText {
        text: dlg._reported.length ? qsTr("%1 reports the network card %2. The wake signal is always sent to it.").arg(dlg.pcName).arg(dlg._reported)
                                   : qsTr("%1 has not reported a network card yet.").arg(dlg.pcName)
    }
    PdText { text: qsTr("Also wake this network card"); color: pc.text; font.weight: Font.Medium }
    PdField {
        id: macField
        width: parent.width
        maximumLength: 17
        font.family: pc.mono
        hint: "D8:BB:C1:52:0E:9F"
        inputMethodHints: Qt.ImhNoPredictiveText | Qt.ImhUppercaseOnly
        Keys.onReturnPressed: dlg._save()
        Keys.onEnterPressed: dlg._save()
    }
    PdText {
        text: dlg._valid ? qsTr("Optional. For a computer with a second network card. Leave empty for none.")
                         : qsTr("Twelve hexadecimal digits, like D8:BB:C1:52:0E:9F")
        color: dlg._valid ? pc.text3 : pc.danger; font.pixelSize: 13
    }
    actions: [
        PdButton { text: qsTr("Cancel"); onClicked: dlg.close() },
        PdButton { primary: true; text: qsTr("Save"); enabledState: dlg._valid; onClicked: dlg._save() }
    ]
}
