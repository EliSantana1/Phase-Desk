import QtQuick
import QtQuick.Controls

import ComputerManager 1.0

// Pairing started from the command line (phase-desk pair <computer> [--pin 1234]).
//
// A small window of its own, laid out like the app's Pair With Computer dialog
// (PairDialog.qml) — never the whole main window. main.qml sizes the window to this page
// (compactView) and does not load the app's pages under it.
//
// The PIN is shown only when this app made it up. A PIN passed with --pin is already known to
// whoever passed it, so it stays off the screen.
Item {
    id: page
    readonly property var c: PdC
    implicitWidth: 480
    implicitHeight: card.implicitHeight + 48

    // searching | pairing | done | failed
    property string stage: "searching"
    property string pcName: ""
    property string pin: ""
    property string message: ""

    function onSearchingComputer() { stage = "searching" }
    function onPairing(name, generatedPin) {
        pcName = name
        pin = launcher.hasPredefinedPin() ? "" : generatedPin
        stage = "pairing"
    }
    function onFailed(text) { message = text; stage = "failed" }
    function onSuccess() { stage = "done" }

    // Backing out of pairing: Escape, the gamepad's back button, or closing the window.
    Keys.onEscapePressed: Qt.quit()
    Keys.onBackPressed: Qt.quit()
    Keys.onCancelPressed: Qt.quit()

    StackView.onActivated: {
        if (!launcher.isExecuted()) {
            launcher.searchingComputer.connect(onSearchingComputer)
            launcher.pairing.connect(onPairing)
            launcher.failed.connect(onFailed)
            launcher.success.connect(onSuccess)
            launcher.execute(ComputerManager)
        }
        closeBtn.forceActiveFocus()
    }

    Rectangle { anchors.fill: parent; color: page.c.card }

    Column {
        id: card
        x: 24; y: 24
        width: page.width - 48
        spacing: 16

        Text {
            width: parent.width
            text: qsTr("Pair With Computer")
            textFormat: Text.PlainText
            wrapMode: Text.WordWrap
            font.family: page.c.sans; font.pixelSize: 18; font.weight: Font.DemiBold; color: page.c.text
        }

        Column {
            width: parent.width
            spacing: 12

            Row {
                visible: page.stage === "searching" || page.stage === "pairing"
                spacing: 10
                Spinner {
                    bodySize: 14
                    anchors.verticalCenter: parent.verticalCenter
                    running: parent.visible
                }
                PdText {
                    width: card.width - 30
                    anchors.verticalCenter: parent.verticalCenter
                    text: page.stage === "pairing" ? qsTr("Pairing with %1…").arg(page.pcName)
                                                   : qsTr("Looking for %1…").arg(launcher.computerName())
                }
            }

            PdText {
                visible: page.stage === "pairing" && page.pin !== ""
                text: qsTr("On that computer, open the host application's web page and enter this PIN.")
            }
            Rectangle {
                visible: page.stage === "pairing" && page.pin !== ""
                width: parent.width; height: 72; radius: 6
                color: page.c.floor; border.color: page.c.line; border.width: 1
                Text {
                    anchors.centerIn: parent
                    text: page.pin
                    font.family: page.c.mono; font.pixelSize: 34; font.weight: Font.Medium; font.letterSpacing: 8
                    color: page.c.text
                }
            }
            PdText {
                visible: page.stage === "pairing" && page.pin === ""
                text: qsTr("Enter the PIN on that computer, in the host application's web page.")
            }

            PdText {
                visible: page.stage === "done"
                text: qsTr("Paired with %1.").arg(page.pcName)
                color: page.c.text
            }
            PdText {
                visible: page.stage === "failed"
                text: page.message
                color: page.c.text
            }
        }

        Row {
            anchors.right: parent.right
            spacing: 8
            PdButton {
                id: closeBtn
                text: page.stage === "done" || page.stage === "failed" ? qsTr("Close") : qsTr("Cancel")
                primary: page.stage === "done"
                onClicked: Qt.quit()
            }
        }
    }
}
