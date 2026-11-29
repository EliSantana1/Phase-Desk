import QtQuick
import QtQuick.Controls

import ComputerManager 1.0

// Ending a session from the command line (phase-desk quit <computer>).
//
// A small window of its own (main.qml: compactView), laid out like the app's dialogs — never
// the whole main window. It closes by itself once the session has ended (quitstream.cpp).
Item {
    id: page
    readonly property var c: PdC
    implicitWidth: 480
    implicitHeight: card.implicitHeight + 48

    // searching | quitting | failed
    property string stage: "searching"
    property string message: ""

    function onSearchingComputer() { stage = "searching" }
    function onQuittingApp() { stage = "quitting" }
    function onFailure(text) { message = text; stage = "failed" }

    Keys.onEscapePressed: Qt.quit()
    Keys.onBackPressed: Qt.quit()
    Keys.onCancelPressed: Qt.quit()

    StackView.onActivated: {
        if (!launcher.isExecuted()) {
            launcher.searchingComputer.connect(onSearchingComputer)
            launcher.quittingApp.connect(onQuittingApp)
            launcher.failed.connect(onFailure)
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
            text: qsTr("End Session")
            textFormat: Text.PlainText
            wrapMode: Text.WordWrap
            font.family: page.c.sans; font.pixelSize: 18; font.weight: Font.DemiBold; color: page.c.text
        }

        Row {
            visible: page.stage !== "failed"
            spacing: 10
            Spinner {
                bodySize: 14
                anchors.verticalCenter: parent.verticalCenter
                running: parent.visible
            }
            PdText {
                width: card.width - 30
                anchors.verticalCenter: parent.verticalCenter
                text: page.stage === "quitting" ? qsTr("Ending the session…")
                                                : qsTr("Connecting to the computer…")
            }
        }
        PdText {
            visible: page.stage === "failed"
            text: page.message
            color: page.c.text
        }

        Row {
            anchors.right: parent.right
            spacing: 8
            PdButton {
                id: closeBtn
                text: page.stage === "failed" ? qsTr("Close") : qsTr("Cancel")
                onClicked: Qt.quit()
            }
        }
    }
}
