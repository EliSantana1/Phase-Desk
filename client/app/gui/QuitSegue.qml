import QtQuick 2.15
import QtQuick.Controls 2.5

import Theme 1.0
import ComputerManager 1.0
import Session 1.0

// Phase Desk: the screen shown while a session is being ended on the host.
Item {
    id: quitSegue

    property url boxArt
    property string appName
    property string hostName: ""
    property var quitRunningAppFn

    // Called once the session has actually ended.
    property var onQuitSucceededFn: null
    // The session being ended, when this screen replaces its stream screen: kept referenced
    // here until this screen goes, because the session is still finishing.
    property var finishingSession: null
    property Session nextSession
    property string nextAppName : ""
    property url nextBoxArt : ""
    property var nextSessionEndedFn : null

    property string stageText : qsTr("Ending the session…")

    // Kept for callers that set it; there is no entrance animation.
    property string entrance: "cross"
    readonly property int entranceHoldMs: 0
    Component.onCompleted: stackView.entranceHoldMs = 0

    readonly property var pc: PdC
    Rectangle { anchors.fill: parent; color: pc.floor }

    Column {
        anchors.centerIn: parent
        width: Math.min(460, quitSegue.width - 48)
        spacing: 18
        Image {
            anchors.horizontalCenter: parent.horizontalCenter
            source: "qrc:/res/local.phasedesk.PhaseDesk.svg"
            width: 56; height: 56; sourceSize: Qt.size(112, 112)
        }
        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            textFormat: Text.PlainText
            text: quitSegue.hostName !== "" ? qsTr("Ending the session on %1").arg(quitSegue.hostName)
                                            : qsTr("Ending the session")
            font.family: pc.sans; font.pixelSize: 22; font.weight: Font.Medium; color: pc.text
        }
        Rectangle {
            width: parent.width; height: 4; radius: 2; color: pc.lineSoft
            clip: true
            visible: !quitSegue.failed
            Rectangle {
                id: sweep
                width: parent.width * 0.3; height: parent.height; radius: 2; color: pc.accent
                SequentialAnimation on x {
                    loops: Animation.Infinite
                    NumberAnimation { from: -sweep.width; to: sweep.parent.width; duration: 1400; easing.type: Easing.InOutSine }
                }
            }
        }
        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            visible: quitSegue.nextAppName !== ""
            text: qsTr("Then opening %1").arg(quitSegue.nextAppName)
            font.family: pc.sans; font.pixelSize: 14; color: pc.text2
        }
    }

    function quitAppCompleted(error)
    {
        // Display a failed dialog if we got an error, and wait for it to close before popping
        if (error !== undefined) {
            nextSession = null
            failed = true
            errorDialog.text = error
            errorDialog.open()
            console.error(error)
            return
        }

        if (error === undefined && nextSession === null && onQuitSucceededFn) {
            onQuitSucceededFn()
        }

        // If we're supposed to launch another game after this, do so now
        if (nextSession !== null) {
            var sessionToStart = nextSession
            nextSession = null
            var component = Qt.createComponent("StreamSegue.qml")
            // Made here and then handed over, for the reason given in CliStartStreamSegue.qml.
            var segue = component.createObject(stackView, {
                "appName":          nextAppName,
                "boxArt":           nextBoxArt,
                "session":          sessionToStart,
                "hostName":         hostName,
                "onSessionEndedFn": nextSessionEndedFn
            })
            stackView.replace(segue)
        }
        else {
            stackView.pop()
        }
    }

    property bool failed: false     // the host refused; the message is up
    property bool _started: false
    StackView.onActivating: _start()
    StackView.onActivated: _start()

    function _start() {
        if (_started) return
        _started = true
        ComputerManager.quitAppCompleted.connect(quitAppCompleted)
        if (quitRunningAppFn) {
            quitRunningAppFn()
        }
    }

    StackView.onDeactivating: {
        ComputerManager.quitAppCompleted.disconnect(quitAppCompleted)
    }

    ErrorMessageDialog {
        id: errorDialog
        onClosed: {
            stackView.pop()
        }
    }
}
