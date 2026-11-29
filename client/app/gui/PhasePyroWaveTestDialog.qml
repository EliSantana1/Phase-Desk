import QtQuick
import QtQuick.Controls
import ComputerManager 1.0
import PyroWaveTest 1.0

// The PyroWave Link Test for one host: the network to it, then this computer's decoder, and
// the bitrate they can carry together. Nothing changes until "Use" is pressed.
PdDialog {
    id: dlg
    property string hostUuid: ""
    property string hostName: ""
    property int target: 1                 // PyroWaveTest.Recommended
    property string appliedText: ""
    readonly property var t: PyroWaveTest
    readonly property bool mine: t.hostUuid === hostUuid
    readonly property int phase: mine ? t.phase : 0
    readonly property bool running: phase === 1 || phase === 2
    readonly property var r: mine ? t.result : ({})
    property var fmt: ({})
    readonly property var c2: PdC

    title: qsTr("PyroWave Link Test")
    closePolicy: running ? Popup.NoAutoClose : Popup.CloseOnEscape
    onOpened: { appliedText = ""; fmt = PyroWaveTest.settingsFor(hostUuid); PyroWaveTest.show(hostUuid) }
    onClosed: if (running) PyroWaveTest.cancel()

    function mbps(kbps) { return Math.round(kbps / 1000) }

    PdText {
        text: qsTr("Measures what the network to %1 and this computer's decoder can carry with PyroWave, for %2.")
                  .arg(dlg.hostName).arg(dlg.fmt.format || "")
    }
    PdText {
        visible: dlg.fmt.pyroWave === false
        text: qsTr("Your video codec isn't PyroWave. The result applies once you choose PyroWave in Settings.")
    }

    // ── Before a test ──────────────────────────────────────────────────────────────────
    Column {
        visible: dlg.phase === 0 || dlg.phase === 4
        width: parent.width; spacing: 6
        PdText { text: qsTr("Aim for"); color: c2.text }
        PdDrop {
            width: parent.width
            value: dlg.target
            options: [{ t: qsTr("Minimum: the lowest bitrate that still looks good"), v: 0 },
                      { t: qsTr("Recommended: good quality, room to spare"), v: 1 },
                      { t: qsTr("Moderate: more detail, less room"), v: 2 },
                      { t: qsTr("Maximum: as much as the link holds"), v: 3 }]
            onPicked: function (v) { dlg.target = v }
        }
        PdText { visible: dlg.phase === 4; text: dlg.mine ? PyroWaveTest.error : ""; color: c2.danger }
    }

    // ── During ─────────────────────────────────────────────────────────────────────────
    Column {
        visible: dlg.running
        width: parent.width; spacing: 8
        PdText { text: (dlg.phase === 1 ? qsTr("Step 1 of 2: the network. ") : qsTr("Step 2 of 2: this computer's decoder. ")) + PyroWaveTest.status }
        Rectangle {
            width: parent.width; height: 6; radius: 3; color: c2.lineSoft
            Rectangle { width: parent.width * Math.max(0.03, PyroWaveTest.progress); height: parent.height; radius: 3; color: c2.accent
                        Behavior on width { NumberAnimation { duration: 250 } } }
        }
    }

    // ── Result ─────────────────────────────────────────────────────────────────────────
    Column {
        visible: dlg.phase === 3
        width: parent.width; spacing: 6
        Text {
            text: qsTr("%1 Mbps").arg(dlg.mbps(dlg.r.bitrateKbps || 0))
            font.family: c2.sans; font.pixelSize: 26; font.weight: Font.DemiBold; color: c2.text
        }
        PdText {
            text: (dlg.r.quality === "full" ? qsTr("Full quality")
                   : dlg.r.quality === "reduced" ? qsTr("Slightly softer picture") : qsTr("Noticeably softer picture"))
                  + " · " + (dlg.r.targetName || "") + " · " + (dlg.r.format || "")
        }
        PdText {
            text: qsTr("Network: %1 Mbps without loss").arg(dlg.r.budgetMbps || 0)
                  + (dlg.r.paceMbps > 0 ? qsTr(", frames paced at %1 Mbps").arg(dlg.r.paceMbps) : "")
        }
        PdText {
            text: dlg.r.keepsUp ? qsTr("Decoder: %1 ms per frame").arg(dlg.r.frameMs || 0)
                                : qsTr("Decoder: falls behind at this format (%1 ms per frame)").arg(dlg.r.frameMs || 0)
        }
        PdText {
            visible: !!dlg.r.linkLimited || !!dlg.r.deviceLimited
            text: dlg.r.linkLimited ? qsTr("Limited by the network.") : qsTr("Lowered so this computer keeps up.")
        }
        PdText { visible: !!dlg.r.testedDay; text: qsTr("Tested %1").arg(dlg.r.testedDay || ""); color: c2.text3 }
        PdText {
            visible: dlg.appliedText !== ""
            text: dlg.appliedText; color: c2.text
        }
    }

    actions: [
        PdButton {
            visible: dlg.running
            text: qsTr("Cancel")
            onClicked: PyroWaveTest.cancel()
        },
        PdButton {
            visible: !dlg.running
            text: qsTr("Close")
            onClicked: dlg.close()
        },
        PdButton {
            visible: dlg.phase === 3
            text: qsTr("Test Again")
            onClicked: { dlg.appliedText = ""; PyroWaveTest.start(ComputerManager, dlg.hostUuid, dlg.target) }
        },
        PdButton {
            visible: dlg.phase === 0 || dlg.phase === 4
            objectName: "pdPwtStart"
            primary: true
            text: dlg.phase === 4 ? qsTr("Try Again") : qsTr("Start Test")
            onClicked: PyroWaveTest.start(ComputerManager, dlg.hostUuid, dlg.target)
        },
        PdButton {
            visible: dlg.phase === 3
            objectName: "pdPwtUse"
            primary: true
            text: qsTr("Use %1 Mbps").arg(dlg.mbps(dlg.r.bitrateKbps || 0))
            onClicked: dlg.appliedText = qsTr("Bandwidth set to %1 Mbps %2.")
                           .arg(dlg.mbps(dlg.r.bitrateKbps || 0))
                           .arg(PyroWaveTest.applyBitrate(dlg.hostUuid, dlg.r.bitrateKbps || 0))
        }
    ]
}
