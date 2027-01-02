import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window

import Theme 1.0
import AppModel 1.0
import ComputerModel 1.0
import ComputerManager 1.0
import StreamingPreferences 1.0
import SessionWindows 1.0

// Phase Desk: the Computers page. PhaseComputers draws it; this file holds the computer
// list, what the buttons do (open a desktop, resume, wake, pair, …) and the dialogs.
FocusScope {
    id: home
    focus: true

    property var appShell: null
    property ComputerModel computerModel: createModel()

    function createModel() {
        var model = Qt.createQmlObject('import ComputerModel 1.0; ComputerModel {}', home, '')
        model.initialize(ComputerManager)
        model.pairingCompleted.connect(pairingComplete)
        model.connectionTestCompleted.connect(testConnectionDialog.connectionTestComplete)
        return model
    }

    // Computers are held by uuid, never by row: the rows are sorted by name and move whenever
    // a computer is renamed, found or removed.
    function hostIndexOf(uuid) {
        if (!computerModel || computerModel.layoutRevision < 0 || !uuid) return -1
        return computerModel.indexOfUuid(uuid)
    }
    function hostUuidAt(idx) { return computerModel ? computerModel.uuidAt(idx) : "" }

    // ── One record per computer, for PhaseComputers ─────────────────────────────────────
    function hostRecords() { return computerModel ? computerModel.records() : [] }

    // ── Starting a session ──────────────────────────────────────────────────────────────
    // A press left over from a session that has just ended, or a second press while the first
    // launch is still on its way, must not start anything.
    function _launchBlocked() {
        return !!Window.window && (Window.window._streamJustEnded === true
                                   || Window.window._streamLaunching === true)
    }

    // One of the computer's host apps by name ("Desktop"). vdMode: 0 = the computer's own
    // display, 1 = a virtual display matching this screen, -1 = leave it to the host.
    function launchNamed(h, appName, vdMode) {
        if (!h || !h.online || !h.paired || _launchBlocked()) return
        if (!h.serverSupported) {
            showError(qsTr("The host application on %1 is not supported by this version of Phase Desk.").arg(h.name))
            return
        }
        launchApp.initialize(ComputerManager, h.index, true)
        var appIndex = launchApp.indexOfAppNamed(appName)
        if (appIndex < 0) {
            showError(qsTr("%1 doesn't offer “%2”. Check the host application's settings on that computer.").arg(h.name).arg(appName))
            return
        }
        // Its own window and process (SessionWindows): this window stays as it is.
        var u = hostUuidAt(h.index)
        if (SessionWindows.isOpen(u)) { SessionWindows.show(u); return }
        if (!SessionWindows.launch(u, appName, vdMode !== undefined ? vdMode : -1))
            showError(qsTr("Couldn't open a session window for %1.").arg(h.name))
    }

    // Remote Monitor: a window of its own beside the computer's desktop session, streaming a
    // display the host adds for this screen (removed again when the window closes).
    function launchMonitor(h) {
        if (!h || !h.online || !h.paired || _launchBlocked()) return
        if (!h.serverSupported) {
            showError(qsTr("The host application on %1 is not supported by this version of Phase Desk.").arg(h.name))
            return
        }
        var u = hostUuidAt(h.index)
        var key = SessionWindows.monitorKey(u)
        if (SessionWindows.isOpen(key)) { SessionWindows.show(key); return }
        launchApp.initialize(ComputerManager, h.index, true)
        var name = launchApp.hostControlAppName("remoteMonitor")
        if (name === "") {
            showError(qsTr("%1 doesn't offer Remote Monitor right now. Check Phase Desk Host on that computer.").arg(h.name))
            return
        }
        if (!SessionWindows.launchMonitor(u, name))
            showError(qsTr("Couldn't open a Remote Monitor window for %1.").arg(h.name))
    }

    // Back into the session the computer is running.
    function resumeRunning(h) {
        if (!h || !h.online || !h.paired || _launchBlocked()) return
        var u = hostUuidAt(h.index)
        if (SessionWindows.isOpen(u)) { SessionWindows.show(u); return }
        var running = computerModel.runningAppFor(h.index)
        // The same kind of session as before: a virtual display again when it was one (with this screen's scaling).
        if (!SessionWindows.launch(u, running && running.name ? running.name : "Desktop",
                                   running && running.vdMode !== undefined ? running.vdMode : -1, true, false))
            showError(qsTr("Couldn't open a session window for %1.").arg(h.name))
    }

    function _pushSession(h, appName, session, isResume) {
        var comp = Qt.createComponent("StreamSegue.qml")
        if (comp.status !== Component.Ready) {
            console.warn("StreamSegue.qml not ready:", comp.errorString())
            return
        }
        var segue = comp.createObject(stackView, {
            "appName": appName,
            "hostName": h.name,
            "session": session,
            "isResume": isResume
        })
        if (Window.window) Window.window.markStreamLaunching()
        stackView.push(segue)
    }

    AppModel { id: launchApp }

    // ── Actions from PhaseComputers ─────────────────────────────────────────────────────
    function runAction(kind, h) {
        if (kind === "addHost") { addPcDialog.open(); return }
        if (!h) return
        switch (kind) {
        case "open":            // Host Apps…
            if (appShell) appShell.openHostApps(h.index, computerModel, h.name)
            break
        case "resume":
            resumeRunning(h)
            break
        case "pair":
            var pin = computerModel.generatePinString()
            computerModel.pairComputer(h.index, pin)
            pairDialog.pin = pin
            pairDialog.open()
            break
        case "wake":
            startWake(h.index, h.name)
            break
        case "profiles":
            hostProfilesDialog.pcUuid = hostUuidAt(h.index)
            hostProfilesDialog.hostName = h.name
            hostProfilesDialog.open()
            break
        case "pyroWaveTest":
            pyroWaveTestDialog.hostUuid = hostUuidAt(h.index)
            pyroWaveTestDialog.hostName = h.name
            pyroWaveTestDialog.open()
            break
        case "testNetwork":
            computerModel.testConnectionForComputer(h.index)
            testConnectionDialog.open()
            break
        case "testCodecs": {
            var before = computerModel.codecTestSummary(h.index)
            computerModel.retestCodecs(h.index)
            codecTestDialog.text = qsTr("The next stream from %1 tests the codecs again, newest first, and keeps the first one that keeps up.").arg(h.name)
                + (before !== "" ? "\n\n" + qsTr("Until now:") + "\n" + before : "")
            codecTestDialog.open()
            break
        }
        case "webInterface": {
            // The host's settings page, in the default browser.
            var url = computerModel.webInterfaceUrl(h.index)
            if (url === "") showError(qsTr("The address of %1 isn't known yet. Try again once it shows as online.").arg(h.name))
            else Qt.openUrlExternally(url)
            break
        }
        case "rename":
            renamePcDialog.pcUuid = hostUuidAt(h.index)
            renamePcDialog.originalName = h.name
            renamePcDialog.open()
            break
        case "connectionLog":
            connectionLogDialog.pcUuid = hostUuidAt(h.index)
            connectionLogDialog.pcName = h.name
            connectionLogDialog.open()
            break
        case "idleTimeout":
            idleTimeoutDialog.pcUuid = hostUuidAt(h.index)
            idleTimeoutDialog.pcName = h.name
            idleTimeoutDialog.open()
            break
        case "wakeMac":
            wakeMacDialog.pcUuid = hostUuidAt(h.index)
            wakeMacDialog.pcName = h.name
            wakeMacDialog.open()
            break
        case "stopHost":
            stopHostDialog.pcUuid = hostUuidAt(h.index)
            stopHostDialog.pcName = h.name
            stopHostDialog.open()
            break
        case "delete":
            deletePcDialog.pcUuid = hostUuidAt(h.index)
            deletePcDialog.pcName = h.name
            deletePcDialog.open()
            break
        case "viewDetails":
            // The link line follows when the probe answers (localLinkReady below).
            showPcDetailsDialog.pcUuid = hostUuidAt(h.index)
            showPcDetailsDialog.pcDetails = computerModel.detailsAt(h.index)
            showPcDetailsDialog.open()
            computerModel.probeLocalLinkAsync(h.index)
            break
        }
    }

    // This computer's own connection on the way to the host, for Computer Details.
    function linkLine(l) {
        if (!l || !l.status) return ""
        function rate(m) { return m >= 1000 ? qsTr("%1 Gbps").arg(Math.round(m / 100) / 10) : qsTr("%1 Mbps").arg(m) }
        var t
        switch (l.status) {
        case "wired": t = qsTr("Wired, %1").arg(rate(l.mbps)); break
        case "wireless": t = l.mbps > 0 ? qsTr("Wi-Fi, %1").arg(rate(l.mbps)) : qsTr("Wi-Fi"); break
        case "virtual": t = qsTr("VPN or virtual adapter"); break
        case "nolinkspeed": t = qsTr("Wired, speed not reported"); break
        default: return ""
        }
        if (l.adapter) t += " (" + l.adapter + ")"
        return "\n" + qsTr("This computer's link: %1").arg(t)
    }

    function openAddPc() { addPcDialog.open() }

    function showError(text) {
        errorDialog.text = text
        errorDialog.helpText = ""
        errorDialog.open()
    }

    // ── Wake on LAN ─────────────────────────────────────────────────────────────────────
    // Two steps: the wake signal leaves this computer, then the computer answers on the
    // network. The signal goes to every address the computer is known by, and as a broadcast
    // on each of this computer's networks.
    property string wakeUuid: ""
    readonly property int wakeIndex: hostIndexOf(wakeUuid)
    property string wakeHostName: ""
    property int    wakeStep: 0
    property bool   wakeActive: false
    property string wakeDetail: ""
    property var    wakeStepStart:  [0, 0, 0]
    property var    wakeStepMs:     [-1, -1, -1]
    property var    wakeStepResult: ["", "", ""]
    property real   wakeNow: 0

    function _wakeBeginStep(i) {
        if (i < 0 || i > 1 || wakeStepStart[i] > 0) return
        var a = wakeStepStart.slice(); a[i] = Date.now(); wakeStepStart = a; wakeNow = a[i]
    }
    function _wakeEndStep(i, ok) {
        if (i < 0 || i > 1 || wakeStepMs[i] >= 0) return
        _wakeBeginStep(i)
        var d = wakeStepMs.slice(); d[i] = Math.max(0, Date.now() - wakeStepStart[i]); wakeStepMs = d
        var r = wakeStepResult.slice(); r[i] = ok ? "ok" : "fail"; wakeStepResult = r
        if (ok && i < 1) _wakeBeginStep(i + 1)
    }
    function startWake(idx, hostName) {
        wakeUuid = hostUuidAt(idx)
        wakeHostName = hostName
        wakeStep = 0
        wakeDetail = ""
        wakeActive = true
        wakeStepStart = [0, 0, 0]; wakeStepMs = [-1, -1, -1]; wakeStepResult = ["", "", ""]
        wakeNow = Date.now()
        _wakeBeginStep(0)
        computerModel.wakeComputer(idx)
        wakeDialog.open()
        wakeWaitTimer.elapsed = 0
        wakeWaitTimer.restart()
    }
    function _endWake() {
        wakeActive = false
        wakeUuid = ""
        wakeWaitTimer.stop()
        wakeDialog.close()
    }
    Timer {
        interval: 100; repeat: true
        running: home.wakeActive && home.wakeStepResult.indexOf("fail") < 0
        onTriggered: home.wakeNow = Date.now()
    }
    Timer {
        id: wakeWaitTimer
        property int elapsed: 0
        interval: 1000; repeat: true
        onTriggered: {
            elapsed += 1
            if (!home.wakeActive || home.wakeIndex < 0) { stop(); return }
            var recs = home.hostRecords()
            var rec = home.wakeIndex < recs.length ? recs[home.wakeIndex] : null
            if (!rec) return
            if (!rec.online) {
                if (elapsed > 150) {
                    stop()
                    home._wakeEndStep(1, false)
                    home.wakeDetail = qsTr("The computer did not come online")
                }
                return
            }
            home._wakeEndStep(0, true)
            home._wakeEndStep(1, true)
            home.wakeStep = 2
            stop()
            home._endWake()
        }
    }
    // A session window went away and left its session running on the host (it crashed while
    // streaming, or never showed a picture): with its virtual display the computer's own screen
    // stays off, so the session is ended there.
    Connections {
        target: SessionWindows
        function onLeftOnHost(uuid) {
            var i = home.hostIndexOf(uuid)
            if (i >= 0) home.computerModel.quitRunningApp(i)
        }
    }
    Connections {
        target: home.computerModel
        function onWakeCompleted(index, sent) {
            if (!home.wakeActive || index !== home.wakeIndex) return
            home._wakeEndStep(0, sent)
            if (!sent) {
                wakeWaitTimer.stop()
                home.wakeDetail = qsTr("Could not send the wake signal")
                return
            }
            if (home.wakeStep < 1) home.wakeStep = 1
        }
    }

    // ── Pairing and adding ──────────────────────────────────────────────────────────────
    function pairingComplete(error) {
        pairDialog.close()
        if (error !== undefined) showError(error)
    }
    function addComplete(success, detectedPortBlocking) {
        if (success) return
        var t = qsTr("Could not connect to that computer. Check the address, and that a Moonlight-compatible host application is running on it.")
        if (detectedPortBlocking)
            t += "\n\n" + qsTr("This network is blocking the connection. Streaming over the internet may not work while you are on it.")
        showError(t)
    }
    function thisComputerRefused() {
        showError(qsTr("That's this computer. Phase Desk can't connect to the computer it's running on."))
    }
    Component.onCompleted: {
        ComputerManager.computerAddCompleted.connect(addComplete)
        ComputerManager.thisComputerRefused.connect(thisComputerRefused)
    }

    // ── Dialogs ─────────────────────────────────────────────────────────────────────────
    WakeDialog {
        id: wakeDialog
        hostName: home.wakeHostName
        step: home.wakeStep
        detail: home.wakeDetail
        stepStart:  home.wakeStepStart
        stepMs:     home.wakeStepMs
        stepResult: home.wakeStepResult
        nowMs:      home.wakeNow
        onCancelled: home._endWake()
    }

    PhaseProfilesDialog {
        id: hostProfilesDialog
        property string pcUuid: ""
        computerModel: home.computerModel
        pcIndex: home.hostIndexOf(pcUuid)
        onClosed: home.forceActiveFocus()
    }

    ErrorMessageDialog {
        id: errorDialog
        helpUrl: ""
    }

    PairDialog { id: pairDialog }

    NavigableMessageDialog {
        id: codecTestDialog
        headerText: qsTr("Test Codecs Again")
        closePolicy: Popup.CloseOnEscape
        standardButtons: Dialog.Ok
        onClosed: home.forceActiveFocus()
    }

    NavigableMessageDialog {
        id: stopHostDialog
        property string pcUuid: ""
        readonly property int pcIndex: home.hostIndexOf(pcUuid)
        property string pcName: ""
        headerText: qsTr("Stop Host")
        affirmativeIsDanger: true
        affirmativeText: qsTr("Stop Host")
        negativeText: qsTr("Cancel")
        text: qsTr("Stop Phase Desk Host on %1? Every stream from it ends, and it can't be started again from here: on %1, open Phase Desk Host again (or restart that computer, if it's installed).").arg(pcName)
        standardButtons: Dialog.Yes | Dialog.No
        onAccepted: if (pcIndex >= 0) home.computerModel.requestStopHost(pcIndex)
        onClosed: home.forceActiveFocus()
    }

    NavigableMessageDialog {
        id: deletePcDialog
        property string pcUuid: ""
        readonly property int pcIndex: home.hostIndexOf(pcUuid)
        property string pcName: ""
        headerText: qsTr("Remove Computer")
        affirmativeIsDanger: true
        affirmativeText: qsTr("Remove")
        negativeText: qsTr("Cancel")
        text: qsTr("Remove %1 from this list? You'll need to pair it again to use it.").arg(pcName)
        standardButtons: Dialog.Yes | Dialog.No
        onAccepted: if (pcIndex >= 0) home.computerModel.deleteComputer(pcIndex)
        onClosed: home.forceActiveFocus()
    }

    NavigableMessageDialog {
        id: testConnectionDialog
        headerText: qsTr("Network Test")
        closePolicy: Popup.CloseOnEscape
        standardButtons: Dialog.Ok
        onClosed: home.forceActiveFocus()
        onAboutToShow: {
            text = qsTr("Checking whether this network blocks the ports a remote session needs, using a public test server on the internet.") + "\n\n" + qsTr("This takes a few seconds…")
            showSpinner = true
        }
        function connectionTestComplete(result, blockedPorts) {
            if (result === -1) {
                text = qsTr("The test could not run: none of the test servers could be reached. Check this computer's internet connection and try again.")
            } else if (result === 0) {
                text = qsTr("This network does not block the ports a remote session needs. If connecting still fails, check the firewall on the other computer.")
            } else {
                text = qsTr("This network blocks some of the ports a remote session needs. Connecting over the internet may not work while you are on it.") + "\n\n" +
                       qsTr("Blocked ports:") + "\n" + blockedPorts
            }
            showSpinner = false
        }
    }

    PhasePyroWaveTestDialog {
        id: pyroWaveTestDialog
        onClosed: home.forceActiveFocus()
    }

    PdDialog {
        id: renamePcDialog
        property string originalName
        property string pcUuid: ""
        readonly property int pcIndex: home.hostIndexOf(pcUuid)
        title: qsTr("Rename Computer")
        function _save() {
            var t = editText.text.trim()
            if (t && pcIndex >= 0) home.computerModel.renameComputer(pcIndex, t)
            close()
        }
        onOpened: { editText.text = renamePcDialog.originalName; editText.forceActiveFocus(); editText.selectAll() }
        onClosed: { editText.clear(); home.forceActiveFocus() }
        PdText { text: qsTr("A name you'll recognize. It is only used in Phase Desk on this computer.") }
        PdField {
            id: editText
            width: parent.width
            maximumLength: 32
            Keys.onReturnPressed: renamePcDialog._save()
            Keys.onEnterPressed: renamePcDialog._save()
        }
        actions: [
            PdButton { text: qsTr("Cancel"); onClicked: renamePcDialog.close() },
            PdButton { primary: true; text: qsTr("Rename"); enabledState: editText.text.trim().length > 0; onClicked: renamePcDialog._save() }
        ]
    }

    // The host's session idle timeout (Phase Desk Host), read when it opens and set on Save.
    PdDialog {
        id: idleTimeoutDialog
        property string pcUuid: ""
        property string pcName: ""
        readonly property int pcIndex: home.hostIndexOf(pcUuid)
        property bool loaded: false
        property bool saving: false
        property bool canChange: false
        property string error: ""
        property int choice: 0          // minutes of the chosen preset; -1: Custom
        readonly property var presets: [{ t: qsTr("Off"), v: 0 }, { t: qsTr("30 min"), v: 30 }, { t: qsTr("1 h"), v: 60 }, { t: qsTr("2 h"), v: 120 }, { t: qsTr("Custom"), v: -1 }]
        readonly property int customMinutes: parseInt(idleCustom.text)
        readonly property bool valid: choice >= 0 || (customMinutes >= 1 && customMinutes <= 100000)
        title: qsTr("Session Idle Timeout")
        function _save() {
            if (!loaded || !canChange || !valid || saving || pcIndex < 0) return
            saving = true
            error = ""
            home.computerModel.requestIdleTimeout(pcIndex, choice >= 0 ? choice : customMinutes)
        }
        onOpened: {
            loaded = false; saving = false; canChange = false; error = ""; choice = 0; idleCustom.text = ""
            if (pcIndex >= 0) home.computerModel.requestIdleTimeout(pcIndex, -1)
        }
        onClosed: home.forceActiveFocus()
        Connections {
            target: home.computerModel
            function onIdleTimeoutReceived(uuid, ok, minutes, canChange, error) {
                if (!idleTimeoutDialog.visible || uuid !== idleTimeoutDialog.pcUuid) return
                if (idleTimeoutDialog.saving) {
                    idleTimeoutDialog.saving = false
                    if (ok) { idleTimeoutDialog.close(); return }
                    idleTimeoutDialog.error = error
                    return
                }
                idleTimeoutDialog.loaded = ok
                idleTimeoutDialog.canChange = canChange
                idleTimeoutDialog.error = error
                if (!ok) return
                var preset = [0, 30, 60, 120].indexOf(minutes) >= 0
                idleTimeoutDialog.choice = preset ? minutes : -1
                idleCustom.text = preset ? "" : String(minutes)
            }
        }
        PdText { text: qsTr("End a session on %1 after this long without input from the client. A client that was switched off or forgotten then no longer keeps the virtual display open or stops %1 from sleeping.").arg(idleTimeoutDialog.pcName) }
        PdText { visible: !idleTimeoutDialog.loaded && idleTimeoutDialog.error === ""; text: qsTr("Reading the current setting…") }
        Flow {
            visible: idleTimeoutDialog.loaded
            width: parent.width; spacing: 8
            Repeater {
                model: idleTimeoutDialog.presets
                PdButton { text: modelData.t; primary: idleTimeoutDialog.choice === modelData.v; enabledState: idleTimeoutDialog.canChange
                           onClicked: { idleTimeoutDialog.choice = modelData.v; if (modelData.v < 0) idleCustom.forceActiveFocus() } }
            }
        }
        Row {
            visible: idleTimeoutDialog.loaded && idleTimeoutDialog.choice < 0
            spacing: 10
            PdField {
                id: idleCustom
                width: 120
                hint: qsTr("Minutes")
                validator: IntValidator { bottom: 1; top: 100000 }
                inputMethodHints: Qt.ImhDigitsOnly
                Keys.onReturnPressed: idleTimeoutDialog._save()
                Keys.onEnterPressed: idleTimeoutDialog._save()
            }
            PdText { width: implicitWidth; anchors.verticalCenter: parent.verticalCenter; text: qsTr("minutes") }
        }
        PdText {
            visible: idleTimeoutDialog.loaded && !idleTimeoutDialog.canChange
            text: qsTr("This device isn't allowed to change host settings. To allow it, open the host's web interface, go to Devices, and turn on \"Change host settings\" for this device.")
        }
        PdText { visible: idleTimeoutDialog.error !== ""; color: PdC.danger; text: idleTimeoutDialog.error }
        actions: [
            PdButton { text: qsTr("Cancel"); onClicked: idleTimeoutDialog.close() },
            PdButton { primary: true; text: idleTimeoutDialog.saving ? qsTr("Saving…") : qsTr("Save")
                       enabledState: idleTimeoutDialog.loaded && idleTimeoutDialog.canChange && idleTimeoutDialog.valid && !idleTimeoutDialog.saving
                       onClicked: idleTimeoutDialog._save() }
        ]
    }

    // The host's recent connections (Phase Desk Host's session history), read when it opens.
    PdDialog {
        id: connectionLogDialog
        property string pcUuid: ""
        property string pcName: ""
        readonly property int pcIndex: home.hostIndexOf(pcUuid)
        property bool loaded: false
        property bool historyOn: true
        property var entries: []
        property string error: ""
        title: qsTr("Connection Log")
        function when(secs) { return Qt.formatDateTime(new Date(secs * 1000), Qt.locale().dateTimeFormat(Locale.ShortFormat)) }
        function lasted(e) {
            if (!e.end || e.end <= 0) return qsTr("Connected now")
            var m = Math.max(0, Math.round((e.end - e.start) / 60))
            return m < 60 ? qsTr("%1 min").arg(m) : qsTr("%1 h %2 min").arg(Math.floor(m / 60)).arg(m % 60)
        }
        onOpened: {
            loaded = false; historyOn = true; entries = []; error = ""
            if (pcIndex >= 0) home.computerModel.requestConnectionLog(pcIndex)
        }
        onClosed: home.forceActiveFocus()
        Connections {
            target: home.computerModel
            function onConnectionLogReceived(uuid, ok, enabled, entries, error) {
                if (!connectionLogDialog.visible || uuid !== connectionLogDialog.pcUuid) return
                connectionLogDialog.loaded = ok
                connectionLogDialog.historyOn = enabled
                connectionLogDialog.entries = entries
                connectionLogDialog.error = error
            }
        }
        PdText { text: qsTr("The most recent connections to %1, newest first.").arg(connectionLogDialog.pcName) }
        PdText { visible: !connectionLogDialog.loaded && connectionLogDialog.error === ""; text: qsTr("Reading the log…") }
        PdText { visible: connectionLogDialog.loaded && !connectionLogDialog.historyOn; text: qsTr("The host application on %1 isn't keeping a connection history. It can be turned on in its web interface.").arg(connectionLogDialog.pcName) }
        PdText { visible: connectionLogDialog.loaded && connectionLogDialog.historyOn && connectionLogDialog.entries.length === 0; text: qsTr("No connections recorded yet.") }
        ListView {
            visible: connectionLogDialog.loaded && connectionLogDialog.entries.length > 0
            width: parent.width
            height: Math.min(contentHeight, 320)
            clip: true
            model: connectionLogDialog.entries
            ScrollBar.vertical: PdScrollBar {}
            delegate: Column {
                width: ListView.view.width
                topPadding: 6; bottomPadding: 6
                PdText { color: PdC.text; text: (modelData.device || qsTr("Unknown device")) + (modelData.app ? "  ·  " + modelData.app : "") }
                PdText { font.pixelSize: 13; text: connectionLogDialog.when(modelData.start) + "  ·  " + connectionLogDialog.lasted(modelData) }
            }
        }
        PdText { visible: connectionLogDialog.error !== ""; color: PdC.danger; text: connectionLogDialog.error }
        actions: [
            PdButton { primary: true; text: qsTr("Close"); onClicked: connectionLogDialog.close() }
        ]
    }

    WakeMacDialog {
        id: wakeMacDialog
        property string pcUuid: ""
        model: home.computerModel
        pcIndex: home.hostIndexOf(pcUuid)
        onClosed: home.forceActiveFocus()
    }

    // The Details dialog's link line, when the probe answers.
    Connections {
        target: home.computerModel
        function onLocalLinkReady(uuid, result) {
            if (showPcDetailsDialog.visible && uuid === showPcDetailsDialog.pcUuid)
                showPcDetailsDialog.pcDetails += home.linkLine(result)
        }
    }
    NavigableMessageDialog {
        id: showPcDetailsDialog
        headerText: qsTr("Computer Details")
        property string pcDetails: ""
        property string pcUuid: ""
        text: pcDetails
        standardButtons: Dialog.Ok
        onClosed: home.forceActiveFocus()
    }

    AddHostDialog {
        id: addPcDialog
        onAccepted: function (ip) { ComputerManager.addNewHostManually(ip) }
    }

    // ── The page ────────────────────────────────────────────────────────────────────────
    PhaseComputers {
        anchors.fill: parent
        home: home
        shell: home.appShell
    }
}
