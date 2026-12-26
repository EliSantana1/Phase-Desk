import QtQuick 2.0
import QtQuick.Controls 2.2

import ComputerManager 1.0

Item {
    readonly property var c: PdC
    Rectangle { anchors.fill: parent; color: c.floor }
    function onSearchingComputer() {
        stageLabel.text = qsTr("Connecting to the host…")
    }

    function onSearchingApp() {
        stageLabel.text = qsTr("Loading the app list…")
    }

    function onSessionCreated(appName, session, boxArt, isResume) {
        // A session window started by the main window: the display it asked for.
        if (typeof pdSessionVd !== "undefined" && pdSessionVd >= 0) session.setVirtualDisplayRequest(pdSessionVd)
        if (typeof pdSessionResume !== "undefined" && pdSessionResume) session.setForceResume(true)
        var component = Qt.createComponent("StreamSegue.qml")
        // Made here and then handed to the StackView, never stackView.push(component, ...):
        // a StackView destroys a screen it made itself as soon as that screen is replaced,
        // and StreamSegue.quitStarting() replaces this one with the "Ending the session"
        // screen while its sessionFinished() still has to run to close this window.
        // Moonlight lets the StackView make it because it never replaces its stream screen.
        // 0.1.7 and 0.1.8 did it Moonlight's way: the window stayed on "Ending the session".
        var segue = component.createObject(stackView, {
            "appName": appName,
            "session": session,
            // The cover and its blurred background, as a launch from the host page has them.
            "boxArt": boxArt,
            "isResume": isResume,
            "quitAfter": true
        })
        stackView.push(segue)
    }

    // A session window tells the main window, whose card shows it; this window then closes.
    function _reported(message, confirm) {
        return typeof sessionLink !== "undefined" && sessionLink && sessionLink.report("failed", message, confirm)
    }

    function onLaunchFailed(message) {
        if (_reported(message, false)) { Qt.quit(); return }
        errorDialog.text = message
        errorDialog.open()
        console.error(message)
    }

    function onAppQuitRequired(appName) {
        // Close It and Connect, from the card: the user already said yes.
        if (typeof pdSessionReplace !== "undefined" && pdSessionReplace) {
            quitAppDialog.appName = appName
            quitAppDialog.quitApp()
            return
        }
        if (_reported(qsTr("%1 is running on the host").arg(appName), true)) { Qt.quit(); return }
        quitAppDialog.appName = appName
        quitAppDialog.open()
    }

    StackView.onActivated: {
        // (toolbar removed in 3.0 redesign)

        if (!launcher.isExecuted()) {
            launcher.searchingComputer.connect(onSearchingComputer)
            launcher.searchingApp.connect(onSearchingApp)
            launcher.sessionCreated.connect(onSessionCreated)
            launcher.failed.connect(onLaunchFailed)
            launcher.appQuitRequired.connect(onAppQuitRequired)
            launcher.execute(ComputerManager)
        }
    }

    Row {
        anchors.centerIn: parent
        spacing: Math.round(stageLabel.font.pixelSize * 0.45)

        Spinner {
            id: stageSpinner
            bodySize: stageLabel.font.pixelSize
            running: visible
        }

        Text {
            id: stageLabel
            height: stageSpinner.height
            font.family: c.sans; font.pixelSize: 18; color: c.text
            verticalAlignment: Text.AlignVCenter
            wrapMode: Text.Wrap
        }
    }

    ErrorMessageDialog {
        id: errorDialog

        onClosed: {
            Qt.quit();
        }
    }

    NavigableMessageDialog {
        id: quitAppDialog
        text:qsTr("End the session running %1 on the host?").arg(appName)
        standardButtons: Dialog.Yes | Dialog.No
        property string appName : ""

        function quitApp() {
            stageLabel.text = qsTranslate("QuitSegue", "Quitting %1...").arg(appName)
            launcher.quitRunningApp()
        }

        onAccepted: quitApp()
        onRejected: Qt.quit()
    }
}
