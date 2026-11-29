import QtQuick
import QtQuick.Controls

// Phase Desk: progress of a Wake on LAN — the signal leaving this computer, then the other
// computer answering on the network. The owner (PhaseHome) runs the steps and times them.
PdDialog {
    id: dialog
    property string hostName: ""
    property int step: 0
    property string detail: ""
    property var  stepStart: [0, 0, 0]
    property var  stepMs: [-1, -1, -1]
    property var  stepResult: ["", "", ""]
    property real nowMs: 0
    property bool waitForStreamTweak: false      // kept for callers; unused
    signal cancelled()
    readonly property bool failed: stepResult.indexOf("fail") >= 0
    readonly property var _steps: [qsTr("Wake signal sent"), qsTr("Computer online")]

    title: qsTr("Waking %1").arg(hostName)
    closePolicy: Popup.NoAutoClose
    readonly property var pc: PdC

    function _secText(ms) {
        if (ms < 0) return ""
        var t = Math.floor(ms / 100), tenths = t % 10, s = Math.floor(t / 10)
        if (s >= 60) return Math.floor(s / 60) + ":" + ("0" + (s % 60)).slice(-2) + "." + tenths
        return s + "." + tenths + " s"
    }

    Repeater {
        model: dialog._steps
        delegate: Item {
            width: parent ? parent.width : 0; height: 28
            readonly property string res: dialog.stepResult[index] || ""
            readonly property bool done: res === "ok"
            readonly property bool bad: res === "fail"
            readonly property bool running: !done && !bad && index === dialog.step && !dialog.failed
            Rectangle {
                id: dot
                width: 18; height: 18; radius: 9
                anchors.verticalCenter: parent.verticalCenter
                color: done ? pc.online : (bad ? pc.danger : "transparent")
                border.width: done || bad ? 0 : 2
                border.color: running ? pc.accent : pc.control
                Text { anchors.centerIn: parent; visible: done || bad; text: done ? "✓" : "✕"; color: "#FFFFFF"; font.pixelSize: 11; font.bold: true }
                SequentialAnimation on opacity {
                    running: dot.parent.running; loops: Animation.Infinite
                    NumberAnimation { to: 0.35; duration: 600 } NumberAnimation { to: 1; duration: 600 }
                }
            }
            Text {
                x: 30; anchors.verticalCenter: parent.verticalCenter
                text: modelData
                font.family: pc.sans; font.pixelSize: 14
                color: bad ? pc.danger : (done || running ? pc.text : pc.text3)
            }
            Text {
                anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                visible: index > 0
                text: running ? (dialog.stepStart[index] ? dialog._secText(Math.max(0, dialog.nowMs - dialog.stepStart[index])) : "")
                              : dialog._secText(dialog.stepMs[index] !== undefined ? dialog.stepMs[index] : -1)
                font.family: pc.mono; font.pixelSize: 12; color: pc.text3
            }
        }
    }
    PdText { visible: dialog.detail !== ""; text: dialog.detail; color: dialog.failed ? pc.danger : pc.text3 }
    actions: [ PdButton { id: cancelBtn; text: dialog.failed ? qsTr("Close") : qsTr("Cancel"); onClicked: dialog.cancelled() } ]
    onOpened: cancelBtn.forceActiveFocus()
}
