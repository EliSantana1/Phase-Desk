import QtQuick
import QtQuick.Controls
import QtCore
import ComputerManager 1.0
import StreamingPreferences 1.0
import SessionWindows 1.0
import PyroWaveTest 1.0
import WindowChrome 1.0

// Phase Desk: the Computers screen. It draws over HomeScreen and drives the host actions
// HomeScreen already implements (runAction, launchNamed), so pairing, waking, unlocking and
// launching keep StreamLight's tested behaviour.
Rectangle {
    id: root
    color: c.floor

    property var home: null          // HomeScreen
    property var shell: null         // AppShell
    property var hosts: []           // ComputerModel.records(), via HomeScreen
    property bool vdOn: true
    property bool compatOn: false

    readonly property var c: PdC

    Settings {
        id: prefs
        category: "phasedesk"
        property bool showOffline: true
        property string layout: "cards"
        property var hiddenFound: []
        // Order of the paired computers: "auto" (online first, then A–Z) or "custom" (as
        // arranged by dragging; uuids, first to last).
        property string sortMode: "auto"
        property var customOrder: []
    }

    // ── Host records ────────────────────────────────────────────────────────────────────
    // Read again only when the model says something changed (and when the page is shown):
    // nothing runs while the computers sit still.
    function refresh() {
        if (!home || !home.hostRecords) return
        if (dragUuid !== "") return     // the list holds still while a computer is dragged
        hosts = home.hostRecords()
        _keepAutoOrder()
    }
    // Changes arrive in bursts (one per computer polled); one read covers them all.
    function _modelChanged() { if (visible) Qt.callLater(refresh) }
    Connections {
        target: root.home ? root.home.computerModel : null
        function onDataChanged() { root._modelChanged() }
        function onRowsInserted() { root._modelChanged() }
        function onRowsRemoved() { root._modelChanged() }
        function onModelReset() { root._modelChanged() }
        function onLayoutChanged() { root._modelChanged() }
        function onHostStopResult(uuid, ok, message) {
            if (root.home && root.home.appShell) root.home.appShell.notice(message, ok ? 5000 : 9000)
        }
        function onHostUpdateResult(uuid, ok, message) {
            if (!ok) {
                var u = Object.assign({}, root.hostUpdating)
                delete u[uuid]
                root.hostUpdating = u
                // Right after End Session the host can still count the closing stream for a moment.
                const tries = root.hostUpdateRetries[uuid] || 0
                if (tries > 0 && String(message).indexOf("session is open") >= 0) {
                    const r = Object.assign({}, root.hostUpdateRetries); r[uuid] = tries - 1; root.hostUpdateRetries = r
                    const p = Object.assign({}, root.pendingHostUpdate); p[uuid] = Date.now(); root.pendingHostUpdate = p
                    return
                }
            }
            const r2 = Object.assign({}, root.hostUpdateRetries); delete r2[uuid]; root.hostUpdateRetries = r2
            const e = Object.assign({}, root.hostUpdateError)
            if (ok) delete e[uuid]; else e[uuid] = String(message)
            root.hostUpdateError = e
            if (root.home && root.home.appShell) root.home.appShell.notice(message, ok ? 5000 : 9000)
        }
    }

    // ── Host updates ────────────────────────────────────────────────────────────────────
    // Phase Desk Host on a computer can update itself (its serverinfo offers the version):
    // Update Now asks that host to install it; Ignore This Version hides it here for good.
    property var hostUpdating: ({})     // uuid -> true once the host was asked
    property var hostUpdateError: ({})  // uuid -> why the host didn't update, shown on its card
    // A host doesn't update during a stream. With one running, the button is "End Session and
    // Update": the session ends first, then the update is asked for once the host is free.
    property var pendingHostUpdate: ({}) // uuid -> when the session was asked to end (ms)
    property var hostUpdateRetries: ({}) // uuid -> refusals still to ride out right after it ended
    function hostSessionRunning(h) { return !!h && (openHere(h) || h.busy === true) }
    function updateHost(h) {
        if (!home || !home.computerModel) return
        var e = Object.assign({}, hostUpdateError); delete e[h.uuid]; hostUpdateError = e
        if (hostSessionRunning(h)) {
            var p = Object.assign({}, pendingHostUpdate); p[h.uuid] = Date.now(); pendingHostUpdate = p
            var r = Object.assign({}, hostUpdateRetries); r[h.uuid] = 5; hostUpdateRetries = r
            if (!(openHere(h) ? SessionWindows.isEnding(h.uuid) : isEnding(h))) endSession(h)
            return
        }
        var u = Object.assign({}, hostUpdating)
        u[h.uuid] = true
        hostUpdating = u
        home.computerModel.requestHostUpdate(h.index)
    }
    Timer {
        interval: 1500; repeat: true
        running: Object.keys(root.pendingHostUpdate).length > 0
        onTriggered: {
            const p = Object.assign({}, root.pendingHostUpdate)
            let changed = false
            for (const u in p) {
                const h = root.hostByUuid[u]
                if (h && !root.hostSessionRunning(h)) {
                    // Free: ask for the update (a refusal right after the session ended comes back here).
                    delete p[u]; changed = true
                    const v = Object.assign({}, root.hostUpdating); v[u] = true; root.hostUpdating = v
                    if (root.home && root.home.computerModel) root.home.computerModel.requestHostUpdate(h.index)
                } else if (Date.now() - p[u] > 60000) {
                    delete p[u]; changed = true
                    const e = Object.assign({}, root.hostUpdateError)
                    e[u] = qsTr("The session on %1 didn't end, so the update didn't start.").arg(h ? h.name : "")
                    root.hostUpdateError = e
                }
            }
            if (changed) root.pendingHostUpdate = p
        }
    }
    function ignoreHostUpdate(h) { if (home && home.computerModel) home.computerModel.ignoreHostUpdate(h.index) }
    // Settings that change only on the Settings page: read when this page is shown.
    function readPrefs() {
        var v = prefs.value("virtualDisplay", true)
        vdOn = (v === true || v === "true")
        var cp = prefs.value("compat", false)
        compatOn = (cp === true || cp === "true")
    }
    Component.onCompleted: { readPrefs(); refresh() }
    onHomeChanged: refresh()

    // ── Order ───────────────────────────────────────────────────────────────────────────
    // Automatic order is worked out when the page is shown, when a computer is added and when
    // a computer's state is first known — never while the page is in use, so a computer
    // going online or offline doesn't move the card under the pointer.
    property var _autoOrder: []
    property var _settled: ({})
    onVisibleChanged: {
        if (visible) { _autoOrder = []; readPrefs(); refresh() }
        else { endDrag(false); arranging = false }
    }
    function _sortedAuto() {
        var l = hosts.filter(function (h) { return h.paired || !h.online }).slice()
        l.sort(function (a, b) {
            var oa = a.online ? 0 : 1, ob = b.online ? 0 : 1
            if (oa !== ob) return oa - ob
            return a.name.toLowerCase().localeCompare(b.name.toLowerCase())
        })
        return l.map(function (h) { return h.uuid })
    }
    function _keepAutoOrder() {
        var resort = _autoOrder.length === 0
        var settled = _settled
        for (var i = 0; i < hosts.length; ++i) {
            var h = hosts[i]
            if (_autoOrder.indexOf(h.uuid) < 0 && (h.paired || !h.online)) resort = true
            if (!h.statusUnknown && !settled[h.uuid]) { settled[h.uuid] = true; resort = true }
        }
        _settled = settled
        if (resort) _autoOrder = _sortedAuto()
    }
    function _ordered(list) {
        var order = dragPreview !== null ? dragPreview : (prefs.sortMode === "custom" ? prefs.customOrder : _autoOrder)
        var pos = {}
        for (var i = 0; i < order.length; ++i) pos[order[i]] = i
        return list.slice().sort(function (a, b) {
            var pa = pos[a.uuid], pb = pos[b.uuid]
            if (pa === undefined && pb === undefined) return a.name.toLowerCase().localeCompare(b.name.toLowerCase())
            if (pa === undefined) return 1      // new computers go at the end
            if (pb === undefined) return -1
            return pa - pb
        })
    }
    function currentOrder() { return pairedHosts.map(function (h) { return h.uuid }) }

    // The cards and rows come from this model, kept in step with pairedHosts by moving,
    // adding and removing entries, so a card is never rebuilt: it keeps its hover and its
    // drag, and slides to a new place instead of jumping.
    ListModel { id: pairedModel }
    // What a card shows for the moment between its entry appearing and its record arriving.
    readonly property var _blankHost: ({ index: -1, uuid: "", name: "", online: false, paired: false, busy: false,
                                        statusUnknown: true, wakeable: false, serverSupported: true, details: "", address: "", pyroWaveTest: 0, virtualDisplay: false })
    readonly property var hostByUuid: {
        var m = {}
        for (var i = 0; i < hosts.length; ++i) m[hosts[i].uuid] = hosts[i]
        return m
    }
    onPairedHostsChanged: _syncModel()
    function _syncModel() {
        var want = currentOrder()
        for (var r = pairedModel.count - 1; r >= 0; --r)
            if (want.indexOf(pairedModel.get(r).uuid) < 0) pairedModel.remove(r)
        for (var i = 0; i < want.length; ++i) {
            if (i < pairedModel.count && pairedModel.get(i).uuid === want[i]) continue
            var j = -1
            for (var k = i + 1; k < pairedModel.count; ++k) if (pairedModel.get(k).uuid === want[i]) { j = k; break }
            if (j >= 0) pairedModel.move(j, i, 1)
            else pairedModel.insert(i, { uuid: want[i] })
        }
    }
    // Choosing Custom (again) starts arranging: only then can computers be dragged, and only
    // then does the hand show. Done, Esc or leaving the page ends it; the order stays.
    property bool arranging: false
    function setSortMode(m) {
        if (m === "custom" && prefs.sortMode !== "custom") prefs.customOrder = currentOrder()
        if (m === "auto") _autoOrder = _sortedAuto()
        prefs.sortMode = m
        arranging = m === "custom"
    }
    Shortcut {
        sequence: "Esc"
        enabled: root.arranging && root.visible && !orderMenu.opened && !hostMenu.opened
        onActivated: { root.endDrag(false); root.arranging = false }
    }
    function moveHost(h, step) {
        var o = currentOrder()
        var i = o.indexOf(h.uuid), j = i + step
        if (i < 0 || j < 0 || j >= o.length) return
        o.splice(i, 1); o.splice(j, 0, h.uuid)
        prefs.customOrder = o
        prefs.sortMode = "custom"
    }

    // ── Dragging ────────────────────────────────────────────────────────────────────────
    property string dragUuid: ""
    property string dragName: ""
    property var dragPreview: null          // the order shown while dragging
    property point dragPt: Qt.point(0, 0)
    function beginDrag(h) { dragUuid = h.uuid; dragName = h.name; dragPreview = currentOrder() }
    // Moves the dragged computer in the preview order to where the pointer is.
    function dragTo(targetUuid, after) {
        if (dragUuid === "" || targetUuid === "" || targetUuid === dragUuid) return
        var o = dragPreview.slice()
        o.splice(o.indexOf(dragUuid), 1)
        var t = o.indexOf(targetUuid)
        if (t < 0) return
        o.splice(after ? t + 1 : t, 0, dragUuid)
        if (o.join("|") !== dragPreview.join("|")) dragPreview = o
    }
    function endDrag(commit) {
        if (dragUuid === "") return
        if (commit) { prefs.customOrder = dragPreview; prefs.sortMode = "custom" }
        dragUuid = ""; dragPreview = null
        refresh()
    }

    function netLabel(h) {
        var a = addrOnly(h)
        if (!a || !home || !home.computerModel) return ""
        return home.computerModel.networkLabel(a)
    }
    // This screen's real pixels (see StreamingPreferences::screenNativeSize), read once and
    // again whenever the window moves to another screen.
    property size nativeSize: StreamingPreferences.screenNativeSize()
    Connections { target: root.Window.window; ignoreUnknownSignals: true
                  function onScreenChanged() { root.nativeSize = StreamingPreferences.screenNativeSize() } }
    // The address without its port: "a.b.c.d:port", "[v6]:port", or a bare IPv6 address.
    function addrOnly(h) {
        var a = h.address || ""
        if (a.charAt(0) === "[") { var e = a.indexOf("]"); return e > 0 ? a.substring(1, e) : a }
        return (a.split(":").length === 2) ? a.split(":")[0] : a
    }
    // As it stands on screen (Settings, Privacy, Hide IP addresses).
    function shownAddr(a) { return StreamingPreferences.hideHostIps ? StreamingPreferences.maskedAddress(a) : a }
    // A session window of this computer is open (or opening) here: see SessionWindows.
    function openHere(h) { return SessionWindows.revision >= 0 && !!h.uuid && SessionWindows.isOpen(h.uuid) }
    // Why the last connect to this computer didn't get going (SessionWindows.problem): the card
    // says it, with what can be done, until the user acts on it.
    // Only while the computer is online: offline, its card offers Wake on LAN as usual.
    function problemOf(h) { return SessionWindows.revision >= 0 && !!h.uuid && h.online && !openHere(h) ? SessionWindows.problem(h.uuid) : "" }
    function problemMessage(h) {
        switch (problemOf(h)) {
        case "confirm": return qsTr("Another session is open on %1. Close it to connect?").arg(h.name)
        case "timeout": return qsTr("Connecting to %1 stopped responding while %2").arg(h.name).arg(SessionWindows.problemStage(h.uuid))
        case "crashed": return qsTr("The session window closed unexpectedly")
        case "error":   return SessionWindows.problemText(h.uuid)
        case "lost":    return h.busy ? qsTr("%1 The session is still running there.").arg(SessionWindows.problemText(h.uuid))
                                      : SessionWindows.problemText(h.uuid)
        }
        return ""
    }
    // Try Again / Close It and Connect: the same launch, rejoining what runs if the host runs it.
    function retryProblem(h, replace) {
        if (!SessionWindows.retry(h.uuid, replace, !!h.busy && !replace) && home)
            home.showError(qsTr("Couldn't open a session window for %1.").arg(h.name))
    }
    function retryText(h) { return problemOf(h) === "lost" && h.busy ? qsTr("Resume") : qsTr("Try Again") }
    function problemSecond(h) {
        if (problemOf(h) === "confirm") { SessionWindows.dismiss(h.uuid); return }
        if (h.busy) endSession(h)
        SessionWindows.dismiss(h.uuid)
    }
    function problemSecondText(h) {
        if (problemOf(h) === "confirm") return qsTr("Cancel")
        if (h.busy) return isEnding(h) ? qsTr("Ending…") : qsTr("End Session")
        return qsTr("Dismiss")
    }
    function statusText(h) {
        if (openHere(h)) return SessionWindows.isEnding(h.uuid) ? qsTr("Ending…") : qsTr("Open in a window")
        if (problemOf(h) !== "") return problemOf(h) === "lost" ? qsTr("Connection lost") : qsTr("Couldn't connect")
        if (h.statusUnknown) return qsTr("Checking…")
        if (!h.paired && h.online) return qsTr("Not paired")
        if (h.online && h.busy) return qsTr("Session running")
        return h.online ? qsTr("Online") : qsTr("Offline")
    }
    function hintText(h) {
        if (openHere(h) && monitorOpen(h)) return qsTr("%1 · Remote Monitor open").arg(SessionWindows.detail(h.uuid))
        if (openHere(h)) return SessionWindows.detail(h.uuid)
        if (monitorOpen(h)) return qsTr("Remote Monitor open")
        if (problemOf(h) !== "") return problemMessage(h)
        if (h.statusUnknown) return ""
        if (h.online && h.paired && h.busy)
            return qsTr("Resume goes back to the running session. End Session closes it on the host")
        if (h.online && h.paired) {
            if (!root.vdFor(h)) return root.vdMissingText(h)
            // Read so that the line follows a change in Settings.
            var follow = StreamingPreferences.matchScreenResolution && StreamingPreferences.width
            var fixed = home && home.computerModel ? home.computerModel.fixedDisplaySize(h.index) : Qt.size(0, 0)
            if (fixed.width > 0) return qsTr("Virtual Display is set to %1 × %2").arg(fixed.width).arg(fixed.height)
            return qsTr("Virtual Display matches this screen: %1 × %2")
                    .arg(root.nativeSize.width).arg(root.nativeSize.height)
        }
        if (!h.online)
            return h.wakeable ? qsTr("Can be woken. Wake is sent on the local network")
                              : qsTr("Can't be woken remotely. No Wake on LAN details saved")
        return ""
    }

    readonly property var pairedHosts: _ordered(hosts.filter(function (h) {
        return (h.paired || !h.online) && (prefs.showOffline || h.online || h.statusUnknown)
    }))
    // Hidden found computers come back with the "Hidden Computers" toggle; shown that way they are marked and
    // their menu offers Unhide. Not remembered: the list opens with them hidden again.
    property bool showHidden: false
    function isHidden(h) { return prefs.hiddenFound.indexOf(h.name) >= 0 }
    readonly property int hiddenCount: hosts.filter(function (h) {
        return !h.paired && h.online && prefs.hiddenFound.indexOf(h.name) >= 0
    }).length
    readonly property var foundHosts: hosts.filter(function (h) {
        return !h.paired && h.online && (root.showHidden || prefs.hiddenFound.indexOf(h.name) < 0)
    })
    onHiddenCountChanged: if (hiddenCount === 0) showHidden = false

    function act(kind, h) { if (home) home.runAction(kind, h) }
    function openDesktop(h) {
        if (!home) return
        if (openHere(h)) { SessionWindows.show(h.uuid); return }
        if (h.busy) { home.runAction("resume", h); return }
        home.launchNamed(h, "Desktop", 0, 0)
    }
    // End Session: asks the host to close the running session. The card goes back to Open
    // Desktop once the host reports it closed; a failure is shown in a dialog.
    property var endingUuids: ({})
    function isEnding(h) { return home && endingUuids[home.hostUuidAt(h.index)] === true }
    function endSession(h) {
        // A quit session leaves no Remote Monitor behind.
        if (monitorOpen(h)) endMonitor(h)
        if (openHere(h)) { SessionWindows.end(h.uuid); return }
        if (!home || isEnding(h)) return
        var u = home.hostUuidAt(h.index)
        var m = Object.assign({}, endingUuids); m[u] = true; endingUuids = m
        home.computerModel.quitRunningApp(h.index)
    }
    Connections {
        target: ComputerManager
        function onQuitAppCompleted(error) {
            var mine = Object.keys(root.endingUuids).length > 0
            root.endingUuids = ({})
            if (mine && error && root.home) root.home.showError(String(error))
        }
    }
    function openVirtual(h) { if (home) home.launchNamed(h, "Desktop", 1, 0) }
    // Virtual Display is offered only where the setting is on and the host can create one.
    function vdFor(h) { return root.vdOn && h.virtualDisplay === true }
    // Why a host that normally has Virtual Display doesn't offer it now (the host says so).
    function vdMissingText(h) {
        if (!root.vdOn) return ""
        var kernel = h.virtualDisplayDetail ? String(h.virtualDisplayDetail) : ""
        if (h.virtualDisplayReason === "linux-driver-not-built")
            return kernel !== ""
                ? qsTr("No Virtual Display: Phase Desk Host on %1 has no display driver for its Linux kernel (%2) yet. Update Phase Desk Host there").arg(h.name).arg(kernel)
                : qsTr("No Virtual Display: Phase Desk Host on %1 has no display driver for its Linux kernel yet. Update Phase Desk Host there").arg(h.name)
        if (h.virtualDisplayReason === "linux-driver-not-loaded")
            return qsTr("No Virtual Display: the display driver on %1 isn't running. Restart %1").arg(h.name)
        return ""
    }

    // The ▾ on Open Desktop: Remote Monitor, as fits what is open. None during a Virtual Display
    // session (it would only show a copy of that display), or on a host without virtual displays.
    function rmItems(h) {
        if (SessionWindows.revision < 0 || !h || !h.uuid || !h.online || !h.paired || problemOf(h) !== "") return []
        const here = openHere(h)
        if (here && SessionWindows.isVirtual(h.uuid)) return []
        if (monitorOpen(h)) return [
            { k: "showMonitor", t: qsTr("Show Remote Monitor"), d: qsTr("Bring its window to the front") },
            { k: "endMonitor", t: qsTr("End Remote Monitor"), d: here ? qsTr("Removes the added display; the desktop stays") : qsTr("Removes the added display"), danger: true } ]
        // Remote Monitor is an added virtual display: hosts that can't create one don't offer it.
        if (h.virtualDisplay !== true) return []
        if (here) return [ { k: "addMonitor", t: qsTr("Add Remote Monitor"), d: qsTr("A second display, in its own window") } ]
        if (h.busy) return [ { k: "addMonitor", t: qsTr("Open Remote Monitor"), d: qsTr("An added display beside the running session") } ]
        return [
            { k: "desktopAndMonitor", t: qsTr("Open Desktop and Remote Monitor"), d: qsTr("Its own display plus an added one, each in a window") },
            { k: "addMonitor", t: qsTr("Open Remote Monitor Only"), d: qsTr("Just the added display, in a window") } ]
    }
    // "Desktop and Remote Monitor": the monitor opens once the desktop's stream is up.
    property var pendingMonitor: ({})
    function rmAction(k, h) {
        if (k === "showMonitor" || k === "addMonitor") openMonitor(h)
        else if (k === "endMonitor") endMonitor(h)
        else if (k === "desktopAndMonitor") {
            const m = Object.assign({}, pendingMonitor); m[h.uuid] = true; pendingMonitor = m
            openDesktop(h)
        }
    }
    function checkPendingMonitors() {
        let changed = false
        const m = Object.assign({}, pendingMonitor)
        for (const u in m) {
            if (SessionWindows.isConnected(u)) {
                delete m[u]; changed = true
                const h = hostByUuid[u]
                if (h) openMonitor(h)
            }
            else if (!SessionWindows.isOpen(u)) { delete m[u]; changed = true }
        }
        if (changed) pendingMonitor = m
    }

    // Remote Monitor: its own window, beside the desktop session's.
    function monitorOpen(h) { return SessionWindows.revision >= 0 && !!h.uuid && SessionWindows.isOpen(SessionWindows.monitorKey(h.uuid)) }
    function openMonitor(h) { if (home) home.launchMonitor(h) }
    function endMonitor(h) { SessionWindows.end(SessionWindows.monitorKey(h.uuid)) }
    Connections {
        target: SessionWindows
        function onMonitorFailed(uuid, text) {
            var h = root.hostByUuid[uuid]
            if (root.home) root.home.showError(qsTr("Remote Monitor on %1: %2").arg(h ? h.name : "").arg(text))
        }
        function onChanged() { if (Object.keys(root.pendingMonitor).length > 0) root.checkPendingMonitors() }
        // From a session window's menu.
        function onRequested(uuid, what) {
            var h = root.hostByUuid[uuid]
            if (!h) return
            if (what === "openMonitor") root.openMonitor(h)
            else if (what === "endMonitor") root.endMonitor(h)
            else if (what === "showMain") root.openDesktop(h)
        }
    }

    // ── Small building blocks ───────────────────────────────────────────────────────────
    component PText: Text {
        font.family: c.sans
        font.pixelSize: 14
        color: c.text
        wrapMode: Text.Wrap
    }

    // Column and button widths come from the real text, so no label is ever cut off (in any
    // language or font size): the widest status and the widest button label decide them.
    FontMetrics { id: fmBtn; font.family: c.sans; font.pixelSize: 13; font.weight: Font.Medium }
    FontMetrics { id: fmStatus; font.family: c.sans; font.pixelSize: 14 }
    function _maxW(fm, list) { var m = 0; for (var i = 0; i < list.length; ++i) m = Math.max(m, fm.advanceWidth(list[i])); return Math.ceil(m) }
    readonly property real wPrimaryBtn: _maxW(fmBtn, [qsTr("Open Desktop"), qsTr("Resume"), qsTr("Show Window"), qsTr("Wake on LAN"), qsTr("Try Again"), qsTr("Close It and Connect")]) + 28
    readonly property real wSecondBtn: _maxW(fmBtn, [qsTr("End Session"), qsTr("Ending…"), qsTr("Virtual Display"), qsTr("Wake on LAN"), qsTr("Cancel"), qsTr("Dismiss")]) + 28
    readonly property real wStatusCol: _maxW(fmStatus, [qsTr("Open in a window"), qsTr("Ending…"), qsTr("Session running"), qsTr("Couldn't connect"), qsTr("Online"), qsTr("Offline"), qsTr("Not paired"), qsTr("Checking…")]) + 8 + 6 + 20
    readonly property real wSplitBtn: wPrimaryBtn + 33
    // Host Apps (compatibility mode): a compact button sized to its icon and text.
    readonly property real wHostApps: _maxW(fmBtn, [qsTr("Host Apps")]) + 12 + 8 + 28
    readonly property real wActionsCol: wSplitBtn + 6 + wSecondBtn + 6 + (compatOn ? wHostApps + 6 : 0) + 36 + 8
    // A card is never narrower than its two buttons side by side plus the "…" button.
    readonly property real cardMinW: Math.max(300, 32 + 40 + 16 + 2 * Math.max(wPrimaryBtn, wSecondBtn))

    // Open Desktop / Show Window / Resume with a ▾ for Remote Monitor (when there is any).
    component SplitButton: Item {
        id: sb
        property string text: ""
        property bool showDrop: false
        property bool dropActive: false
        signal clicked()
        signal dropClicked()
        implicitHeight: Math.max(36, sbLabel.implicitHeight + 12)
        readonly property real dropW: showDrop ? 32 : 0
        Rectangle {
            id: sbMain
            width: sb.width - (sb.showDrop ? sb.dropW + 1 : 0); height: parent.height; radius: 4
            color: sbMainMa.containsMouse ? c.accentHover : c.accent
            Rectangle { visible: sb.showDrop; anchors.right: parent.right; width: 4; height: parent.height; color: parent.color }
            Text {
                id: sbLabel
                anchors.centerIn: parent
                width: Math.min(implicitWidth, sbMain.width - 12)
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignHCenter
                text: sb.text
                font.family: c.sans; font.pixelSize: 13; font.weight: Font.Medium
                color: c.textOnAccent
            }
            MouseArea { id: sbMainMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor; onClicked: sb.clicked() }
        }
        Rectangle {
            id: sbDrop
            visible: sb.showDrop
            anchors.right: parent.right
            width: sb.dropW; height: parent.height; radius: 4
            color: sbDropMa.containsMouse || sb.dropActive ? c.accentHover : c.accent
            Rectangle { anchors.left: parent.left; width: 4; height: parent.height; color: parent.color }
            Text { anchors.centerIn: parent; anchors.verticalCenterOffset: -3; text: "⌄"; font.pixelSize: 17; color: c.textOnAccent }
            MouseArea { id: sbDropMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor; onClicked: sb.dropClicked() }
        }
    }

    Popup {
        id: rmMenu
        property var h: ({})
        property var items: []
        padding: 4
        width: 340
        background: Rectangle { color: c.card; radius: 6; border.color: c.popupLine; border.width: 1 }
        onClosed: h = ({})
        contentItem: Column {
            Text { text: qsTr("REMOTE MONITOR"); font.family: c.sans; font.pixelSize: 12; font.weight: Font.DemiBold; font.letterSpacing: 1; color: c.text3; leftPadding: 10; topPadding: 6; bottomPadding: 4 }
            Repeater {
                model: rmMenu.items
                delegate: Rectangle {
                    width: 332; height: rmCol.implicitHeight + 14; radius: 4
                    color: rmMa.containsMouse ? c.floor : "transparent"
                    Column {
                        id: rmCol
                        x: 12; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 24
                        Text { width: parent.width; wrapMode: Text.Wrap; text: modelData.t; font.family: c.sans; font.pixelSize: 14; color: modelData.danger ? c.danger : c.text }
                        Text { width: parent.width; wrapMode: Text.Wrap; text: modelData.d; font.family: c.sans; font.pixelSize: 12; color: c.text3 }
                    }
                    MouseArea { id: rmMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor
                        onClicked: { const h = rmMenu.h, k = modelData.k; rmMenu.close(); root.rmAction(k, h) } }
                }
            }
        }
    }
    // Under its button; above it where it would run past the window's lower edge; in a window
    // too low for both, up to that edge. Bound to the menu's height, which is only known once
    // its entries are in (measured before, the last ones ended up outside the window).
    function placeMenu(menu, anchorItem, alignRight) {
        const p = anchorItem.mapToItem(root, 0, anchorItem.height + 4), top = p.y - anchorItem.height - 8
        menu.x = Math.max(8, Math.min(alignRight ? p.x + anchorItem.width - menu.width : p.x, root.width - menu.width - 8))
        menu.y = Qt.binding(function () {
            const last = root.height - 8 - menu.height
            return p.y <= last ? p.y : top - menu.height >= 8 ? top - menu.height : Math.max(8, last)
        })
    }
    function openRmMenu(anchorItem, h) {
        rmMenu.h = h
        rmMenu.items = rmItems(h)
        placeMenu(rmMenu, anchorItem, false)
        rmMenu.open()
    }

    // Host Apps (compatibility mode): compact and quieter than the main buttons, so Open Desktop
    // and Virtual Display keep their width.
    component HostAppsButton: Rectangle {
        id: hb
        signal clicked()
        implicitWidth: root.wHostApps
        implicitHeight: 36
        radius: 4; color: c.card
        border.width: 1; border.color: hbMa.containsMouse ? c.control : c.popupLine
        Row {
            anchors.centerIn: parent; spacing: 8
            Grid {
                columns: 2; spacing: 2; anchors.verticalCenter: parent.verticalCenter
                Repeater { model: 4; Rectangle { width: 5; height: 5; radius: 1; color: "transparent"; border.width: 1; border.color: c.text2 } }
            }
            Text { text: qsTr("Host Apps"); font.family: c.sans; font.pixelSize: 13; font.weight: Font.Medium; color: c.text2; anchors.verticalCenter: parent.verticalCenter }
        }
        MouseArea { id: hbMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor; onClicked: hb.clicked() }
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("Host Apps")
    }

    component PButton: Rectangle {
        id: b
        property string text: ""
        property string kind: "secondary"   // primary | secondary | outline
        property alias hovered: ma.containsMouse
        signal clicked()
        implicitHeight: Math.max(36, lbl.implicitHeight + 12)
        implicitWidth: lbl.implicitWidth + 28
        radius: 4
        color: kind === "primary" ? (ma.containsMouse ? c.accentHover : c.accent) : c.card
        border.width: kind === "primary" ? 0 : 1
        border.color: kind === "outline" ? c.accent : (ma.containsMouse ? c.text : c.control)
        Text {
            id: lbl
            anchors.centerIn: parent
            width: Math.min(implicitWidth, b.width - 12)
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
            text: b.text
            font.family: c.sans; font.pixelSize: 13; font.weight: Font.Medium
            color: b.kind === "primary" ? c.textOnAccent : (b.kind === "outline" ? c.accentText : c.text)
        }
        MouseArea { id: ma; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor; onClicked: b.clicked() }
        Accessible.role: Accessible.Button
        Accessible.name: b.text
    }

    component HostUpdateRow: Rectangle {
        id: hu
        property var h: null
        readonly property string version: h && h.hostUpdate ? h.hostUpdate : ""
        readonly property bool asked: !!(h && root.hostUpdating[h.uuid])
        readonly property bool ending: !!(h && root.pendingHostUpdate[h.uuid] !== undefined)
        readonly property string error: h && root.hostUpdateError[h.uuid] ? root.hostUpdateError[h.uuid] : ""
        visible: version !== ""
        height: visible ? huFlow.implicitHeight + 12 : 0
        radius: 4; color: c.accentSoft; border.color: c.accentLine; border.width: 1
        Flow {
            id: huFlow
            x: 8; y: 6; width: parent.width - 16
            spacing: 8
            Text {
                text: hu.asked ? qsTr("Updating Phase Desk Host to %1…").arg(hu.version)
                    : hu.ending ? qsTr("Ending the session, then updating Phase Desk Host to %1…").arg(hu.version)
                    : hu.error !== "" ? qsTr("Phase Desk Host %1 is available. %2").arg(hu.version).arg(hu.error)
                    : qsTr("Phase Desk Host %1 is available").arg(hu.version)
                width: Math.min(implicitWidth + 4, huFlow.width); height: Math.max(28, contentHeight)
                verticalAlignment: Text.AlignVCenter; wrapMode: Text.Wrap
                font.family: c.sans; font.pixelSize: 13; color: c.text
            }
            PButton { visible: !hu.asked && !hu.ending; height: 28; implicitHeight: 28; kind: "primary"
                      text: root.hostSessionRunning(hu.h) ? qsTr("End Session and Update") : qsTr("Update Now")
                      onClicked: root.updateHost(hu.h) }
            PButton { visible: !hu.asked && !hu.ending; height: 28; implicitHeight: 28; text: qsTr("Ignore This Version"); onClicked: root.ignoreHostUpdate(hu.h) }
        }
    }

    component DragArea: MouseArea {
        property var h: ({})
        property bool vertical: false
        property point p0: Qt.point(0, 0)
        // A disabled MouseArea still shows its cursor, so the shape itself follows arranging.
        enabled: root.arranging
        hoverEnabled: true
        preventStealing: true
        cursorShape: !root.arranging ? Qt.ArrowCursor : root.dragUuid !== "" ? Qt.ClosedHandCursor : Qt.OpenHandCursor
        onPressed: function (m) { p0 = Qt.point(m.x, m.y) }
        onPositionChanged: function (m) {
            if (!pressed || !h.uuid) return
            if (root.dragUuid === "") {
                if (Math.abs(m.x - p0.x) + Math.abs(m.y - p0.y) < 8) return
                root.beginDrag(h)
            }
            var cont = vertical ? listCol : cardFlow
            var q = mapToItem(cont, m.x, m.y)
            var t = cont.childAt(q.x, q.y)
            if (t && t.h && t.h.uuid)
                root.dragTo(t.h.uuid, vertical ? q.y > t.y + t.height / 2 : q.x > t.x + t.width / 2)
        }
        onReleased: root.endDrag(true)
        onCanceled: root.endDrag(false)
    }

    component DotsButton: Rectangle {
        id: d
        property bool active: false
        signal clicked()
        implicitWidth: 36; implicitHeight: 36
        radius: 4
        color: active ? c.chip : c.card
        border.width: 1
        border.color: active || dm.containsMouse ? c.text : c.line
        Row {
            anchors.centerIn: parent
            spacing: 3
            Repeater { model: 3; Rectangle { width: 3.6; height: 3.6; radius: 1.8; color: c.text2 } }
        }
        MouseArea { id: dm; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor; onClicked: d.clicked() }
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("More options")
    }

    component StatusDot: Rectangle {
        property var h: ({})
        width: 8; height: 8; radius: 4
        color: root.openHere(h) ? c.accent : h.online && h.paired ? c.online : "transparent"
        border.width: h.online && h.paired ? 0 : 1.5
        border.color: h.online ? c.controlHigh : c.offline
        Rectangle { anchors.fill: parent; radius: 4; visible: !h.online; color: c.offline }
    }

    component NetChip: Row {
        id: nc
        property var h: ({})
        property real maxWidth: -1
        spacing: 8
        Rectangle {
            id: chipBox
            visible: root.netLabel(h) !== ""
            height: 20; width: chipText.implicitWidth + 16; radius: 3
            color: c.accentSoft; border.width: 1; border.color: c.accentLine
            anchors.verticalCenter: parent.verticalCenter
            Text { id: chipText; anchors.centerIn: parent; text: root.netLabel(h); font.family: c.sans; font.pixelSize: 12; font.weight: Font.Medium; color: c.accentText }
        }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: root.shownAddr(root.addrOnly(h))
            width: nc.maxWidth > 0 ? Math.max(0, Math.min(implicitWidth, nc.maxWidth - (chipBox.visible ? chipBox.width + 8 : 0))) : implicitWidth
            wrapMode: Text.WrapAtWordBoundaryOrAnywhere
            font.family: c.mono; font.pixelSize: 13; color: c.text3
        }
    }

    component NameRow: Row {
        id: nr
        property var h: ({})
        property int size: 17
        property real maxWidth: -1
        spacing: 4
        Text {
            id: nm
            text: nr.h.name || ""
            // Room is kept for the rename pencil beside it.
            width: nr.maxWidth > 0 ? Math.max(0, Math.min(implicitWidth, nr.maxWidth - 30)) : implicitWidth
            wrapMode: Text.WrapAtWordBoundaryOrAnywhere
            font.family: c.sans; font.pixelSize: nr.size; font.weight: Font.DemiBold
            color: c.text
            anchors.verticalCenter: parent.verticalCenter
            MouseArea { id: nmHover; anchors.fill: parent; hoverEnabled: true; acceptedButtons: Qt.NoButton }
        }
        Rectangle {
            width: 26; height: 26; radius: 4
            anchors.verticalCenter: parent.verticalCenter
            color: "transparent"
            opacity: nmHover.containsMouse || penMa.containsMouse ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: 120 } }
            Canvas {
                anchors.centerIn: parent; width: 14; height: 14
                property color strokeCol: c.text3
                onStrokeColChanged: requestPaint()
                onPaint: {
                    var g = getContext("2d"); g.reset(); g.strokeStyle = c.text3; g.lineWidth = 1.6
                    g.lineCap = "round"; g.lineJoin = "round"
                    g.beginPath(); g.moveTo(2, 12); g.lineTo(3, 9); g.lineTo(10, 2); g.lineTo(12, 4); g.lineTo(5, 11); g.closePath(); g.stroke()
                }
            }
            MouseArea { id: penMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor; onClicked: root.act("rename", nr.h) }
            ToolTip.visible: penMa.containsMouse
            ToolTip.text: qsTr("Rename")
        }
    }

    // ── Host options menu ───────────────────────────────────────────────────────────────
    Popup {
        id: hostMenu
        property var h: ({})
        property var choices: []
        function reload() {
            if (!root.home || !root.home.computerModel || h.index === undefined) { choices = []; return }
            var l = root.home.computerModel.networkChoices(h.index)
            var anyChosen = false
            for (var i = 0; i < l.length; ++i) if (l[i].chosen) anyChosen = true
            l.push({ address: "", port: 0, label: qsTr("Automatic"), active: false,
                     isDefault: root.home.computerModel.defaultNetworkAddress(h.index) === "", chosen: !anyChosen })
            choices = l
            root.refresh()
        }
        padding: 0
        width: 320
        height: Math.min(menuCol.implicitHeight + 12, root.height * 0.6)
        background: Rectangle { color: c.card; radius: 6; border.color: c.popupLine; border.width: 1 }
        onClosed: h = ({})
        Flickable {
            id: menuFlick
            anchors.fill: parent; anchors.margins: 6
            contentHeight: menuCol.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: PdScrollBar { handleColor: c.controlHigh }
            Column {
                id: menuCol
                width: menuFlick.width - (menuFlick.contentHeight > menuFlick.height ? 12 : 0)
                Text { text: qsTr("CONNECT USING"); font.family: c.sans; font.pixelSize: 12; font.weight: Font.DemiBold; font.letterSpacing: 1; color: c.text3; leftPadding: 10; topPadding: 8; bottomPadding: 4 }
                Repeater {
                    model: hostMenu.choices
                    delegate: Item {
                        width: menuCol.width; height: Math.max(46, choiceCol.implicitHeight + 12)
                        Rectangle { anchors.fill: parent; radius: 4; color: chMa.containsMouse ? c.floor : "transparent" }
                        Rectangle {
                            x: 10; anchors.verticalCenter: parent.verticalCenter
                            width: 18; height: 18; radius: 9; color: c.card
                            border.width: modelData.chosen ? 5 : 1.5; border.color: modelData.chosen ? c.accent : c.control
                        }
                        Column {
                            id: choiceCol
                            x: 38; anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - 38 - 118
                            Text { width: parent.width; wrapMode: Text.Wrap; text: modelData.label; font.family: c.sans; font.pixelSize: 14; font.weight: Font.Medium; color: c.text }
                            Text { width: parent.width; wrapMode: Text.WrapAtWordBoundaryOrAnywhere; text: modelData.address === "" ? qsTr("Tries each network") : root.shownAddr(modelData.address); font.family: modelData.address === "" ? c.sans : c.mono; font.pixelSize: 12; color: c.text3 }
                        }
                        MouseArea { id: chMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor
                            onClicked: { root.home.computerModel.useNetwork(hostMenu.h.index, modelData.address, modelData.port); hostMenu.reload() } }
                        Rectangle {
                            visible: modelData.isDefault
                            anchors.right: parent.right; anchors.rightMargin: 10; anchors.verticalCenter: parent.verticalCenter
                            height: 20; width: dT.implicitWidth + 14; radius: 3; color: c.accent
                            Text { id: dT; anchors.centerIn: parent; text: qsTr("Default"); font.family: c.sans; font.pixelSize: 12; font.weight: Font.Medium; color: c.textOnAccent }
                        }
                        Rectangle {
                            visible: !modelData.isDefault
                            anchors.right: parent.right; anchors.rightMargin: 10; anchors.verticalCenter: parent.verticalCenter
                            height: 28; width: mdT.implicitWidth + 16; radius: 4; color: c.card
                            border.width: 1; border.color: mdMa.containsMouse ? c.text : c.line
                            Text { id: mdT; anchors.centerIn: parent; text: qsTr("Make Default"); font.family: c.sans; font.pixelSize: 12; font.weight: Font.Medium; color: c.accentText }
                            MouseArea { id: mdMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor
                                onClicked: { root.home.computerModel.setDefaultNetwork(hostMenu.h.index, modelData.address, modelData.port); hostMenu.reload() } }
                        }
                    }
                }
                Rectangle {
                    width: menuCol.width - 20; x: 10; height: wolNote.implicitHeight + 16; radius: 4; color: c.floor
                    Text { id: wolNote; x: 10; y: 8; width: parent.width - 20; wrapMode: Text.WordWrap
                           text: qsTr("Wake on LAN is always sent on the local network, whichever address was used last.")
                           font.family: c.sans; font.pixelSize: 12; color: c.text2 }
                }
                Item { width: 1; height: 6 }
                Rectangle { width: menuCol.width; height: 1; color: c.lineSoft }
                Item { width: 1; height: 4 }
                Repeater {
                    model: {
                        var l = []
                        l.push({ k: "wakeMac",     t: qsTr("Wake on LAN Settings…") })
                        if (hostMenu.h.online && hostMenu.h.paired) l.push({ k: "idleTimeout", t: qsTr("Session Idle Timeout…") })
                        if (hostMenu.h.online && hostMenu.h.paired) l.push({ k: "connectionLog", t: qsTr("Connection Log…") })
                        l.push({ k: "testNetwork", t: qsTr("Test Network") })
                        // The codec Automatic uses for this computer (backend/codectest.h).
                        if (hostMenu.h.paired) l.push({ k: "testCodecs", t: qsTr("Test Codecs Again") })
                        if (hostMenu.h.online) l.push({ k: "webInterface", t: qsTr("Open Host Web Interface") })
                        if (hostMenu.h.online && hostMenu.h.paired) l.push({ k: "stopHost", t: qsTr("Stop Host…"), danger: true })
                        // Only when PyroWave is the codec this computer uses (Settings or its profile).
                        if (hostMenu.h.pyroWaveTest === 2 && hostMenu.h.online && hostMenu.h.paired
                                && PyroWaveTest.settingsFor(hostMenu.h.uuid).pyroWave)
                            l.push({ k: "pyroWaveTest", t: qsTr("PyroWave Link Test…") })
                        l.push({ k: "profiles",    t: qsTr("Connection Profiles…") })
                        l.push({ k: "viewDetails", t: qsTr("Details") })
                        l.push({ k: "rename",      t: qsTr("Rename") })
                        // Arranging without a mouse; the same as dragging. Only in Custom order.
                        var o = root.currentOrder(), at = o.indexOf(hostMenu.h.uuid)
                        var list = prefs.layout === "list"
                        if (prefs.sortMode !== "custom") at = -1
                        if (at > 0) l.push({ k: "moveBack", t: list ? qsTr("Move Up") : qsTr("Move Left") })
                        if (at >= 0 && at < o.length - 1) l.push({ k: "moveFwd", t: list ? qsTr("Move Down") : qsTr("Move Right") })
                        l.push({ k: "delete",      t: qsTr("Remove Computer"), danger: true })
                        return l
                    }
                    delegate: Rectangle {
                        width: menuCol.width; height: 38; radius: 4
                        color: mi.containsMouse ? c.floor : "transparent"
                        Text { anchors.verticalCenter: parent.verticalCenter; x: 12; text: modelData.t; font.family: c.sans; font.pixelSize: 14; color: modelData.danger ? c.danger : c.text }
                        MouseArea { id: mi; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor
                            onClicked: {
                                var h = hostMenu.h; hostMenu.close()
                                if (modelData.k === "moveBack") root.moveHost(h, -1)
                                else if (modelData.k === "moveFwd") root.moveHost(h, 1)
                                else root.act(modelData.k, h)
                            } }
                    }
                }
            }
        }
    }
    function openMenu(anchorItem, h) {
        hostMenu.h = h
        hostMenu.reload()
        placeMenu(hostMenu, anchorItem, true)
        hostMenu.open()
    }

    Popup {
        id: foundMenu
        property var h: ({})
        padding: 6; width: 240
        background: Rectangle { color: c.card; radius: 6; border.color: c.popupLine; border.width: 1 }
        // Not paired yet: its web interface (to set its password and enter the pairing PIN),
        // and hiding it from this list.
        contentItem: Column {
            Rectangle {
                width: foundMenu.availableWidth; height: 38; radius: 4
                visible: foundMenu.h.online === true
                color: fw.containsMouse ? c.floor : "transparent"
                Text { anchors.verticalCenter: parent.verticalCenter; x: 12; text: qsTr("Open Host Web Interface")
                       font.family: c.sans; font.pixelSize: 14; color: c.text }
                MouseArea { id: fw; objectName: "pdFoundWebItem"; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor
                    onClicked: { var h = foundMenu.h; foundMenu.close(); root.act("webInterface", h) } }
            }
            Rectangle {
                width: foundMenu.availableWidth; height: 38; radius: 4
                color: fm.containsMouse ? c.floor : "transparent"
                Text { anchors.verticalCenter: parent.verticalCenter; x: 12; text: root.isHidden(foundMenu.h) ? qsTr("Unhide") : qsTr("Hide")
                       font.family: c.sans; font.pixelSize: 14; color: c.text }
                MouseArea { id: fm; objectName: "pdFoundMenuItem"; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor
                    onClicked: {
                        var l = prefs.hiddenFound.slice()
                        var i = l.indexOf(foundMenu.h.name)
                        if (i >= 0) l.splice(i, 1); else l.push(foundMenu.h.name)
                        prefs.hiddenFound = l
                        foundMenu.close()
                    } }
            }
        }
    }
    function openFoundMenu(anchorItem, h) {
        foundMenu.h = h
        placeMenu(foundMenu, anchorItem, true)
        foundMenu.open()
    }

    // ── Header ──────────────────────────────────────────────────────────────────────────
    Rectangle {
        id: header
        anchors { left: parent.left; right: parent.right; top: parent.top }
        height: 56
        color: c.header
        Rectangle { anchors { left: parent.left; right: parent.right; bottom: parent.bottom } height: 1; color: c.line }
        Row {
            anchors { left: parent.left; leftMargin: 24; verticalCenter: parent.verticalCenter }
            spacing: 10
            Image { source: "qrc:/res/local.phasedesk.PhaseDesk.svg"; width: 34; height: 34; sourceSize: Qt.size(68, 68); anchors.verticalCenter: parent.verticalCenter }
            Text { text: "Phase Desk"; font.family: c.sans; font.pixelSize: 21; font.weight: Font.DemiBold; color: c.text; anchors.verticalCenter: parent.verticalCenter }
        }
        Row {
            // Clear of minimize, maximize and close where the app draws them (Windows).
            anchors { right: parent.right; rightMargin: 24 + (WindowChrome.inset > 0 ? WindowChrome.buttonWidth * 3 : 0); verticalCenter: parent.verticalCenter }
            spacing: 4
            Repeater {
                model: [{ t: qsTr("Computers"), on: true }, { t: qsTr("Settings"), on: false }]
                delegate: Rectangle {
                    height: 38; width: navT.implicitWidth + 28; radius: 4
                    color: modelData.on ? c.chip : (navMa.containsMouse ? c.lineSoft : "transparent")
                    Text { id: navT; anchors.centerIn: parent; text: modelData.t; font.family: c.sans; font.pixelSize: 15; font.weight: modelData.on ? Font.Medium : Font.Normal; color: modelData.on ? c.text : c.text2 }
                    MouseArea { id: navMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor
                        onClicked: if (!modelData.on && root.shell) root.shell.openSettings() }
                }
            }
        }
    }

    // ── Page ────────────────────────────────────────────────────────────────────────────
    Flickable {
        id: page
        anchors { left: parent.left; right: parent.right; top: header.bottom; bottom: parent.bottom }
        contentHeight: pageCol.implicitHeight + 40
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: PdScrollBar { handleColor: c.controlHigh }

        Column {
            id: pageCol
            x: 24; y: 20
            width: page.width - 48
            spacing: 16

            // Title and toolbar
            // The toolbar moves under the title when they no longer fit side by side.
            Item {
                id: titleBar
                width: parent.width
                TextMetrics { id: subMetrics; font.family: c.sans; font.pixelSize: 14; text: qsTr("Paired machines on your network. Select one to open its Desktop.") }
                readonly property bool stacked: subMetrics.advanceWidth + toolbar.implicitWidth + 24 > width
                height: stacked ? titleCol.height + 12 + toolbar.height : Math.max(48, titleCol.height)
                Column {
                    id: titleCol
                    anchors.left: parent.left
                    y: titleBar.stacked ? 0 : (titleBar.height - height) / 2
                    width: titleBar.stacked ? parent.width : Math.ceil(subMetrics.advanceWidth) + 2
                    spacing: 2
                    Text { text: qsTr("Computers"); font.family: c.sans; font.pixelSize: 22; font.weight: Font.Medium; color: c.text }
                    Text { width: parent.width; wrapMode: Text.WordWrap; text: qsTr("Paired machines on your network. Select one to open its Desktop."); font.family: c.sans; font.pixelSize: 14; color: c.text3 }
                }
                Row {
                    id: toolbar
                    x: titleBar.stacked ? 0 : titleBar.width - implicitWidth
                    y: titleBar.stacked ? titleCol.height + 12 : (titleBar.height - height) / 2
                    spacing: 12
                    Row {
                        spacing: 8; anchors.verticalCenter: parent.verticalCenter
                        Rectangle {
                            id: offSw
                            width: 44; height: 24; radius: 12
                            anchors.verticalCenter: parent.verticalCenter
                            color: prefs.showOffline ? c.accent : c.control
                            Rectangle { x: prefs.showOffline ? 23 : 3; y: 3; width: 18; height: 18; radius: 9; color: c.textOnAccent; Behavior on x { NumberAnimation { duration: 120 } } }
                            MouseArea { anchors.fill: parent; cursorShape: Qt.ArrowCursor; onClicked: prefs.showOffline = !prefs.showOffline }
                            Accessible.role: Accessible.CheckBox
                            Accessible.name: qsTr("Show offline")
                            Accessible.checked: prefs.showOffline
                        }
                        Text { text: qsTr("Show offline"); font.family: c.sans; font.pixelSize: 14; color: c.text2; anchors.verticalCenter: parent.verticalCenter
                            MouseArea { anchors.fill: parent; cursorShape: Qt.ArrowCursor; onClicked: prefs.showOffline = !prefs.showOffline } }
                    }
                    Rectangle {
                        height: 38; width: segRow.width + 2; radius: 4; color: c.card; border.color: c.control; border.width: 1; clip: true
                        anchors.verticalCenter: parent.verticalCenter
                        Row {
                            id: segRow; x: 1; y: 1
                            Repeater {
                                model: [{ k: "cards", t: qsTr("Cards") }, { k: "list", t: qsTr("List") }]
                                delegate: Rectangle {
                                    height: 36; width: segT.implicitWidth + 26
                                    color: prefs.layout === modelData.k ? c.accent : c.card
                                    Text { id: segT; anchors.centerIn: parent; text: modelData.t; font.family: c.sans; font.pixelSize: 14; color: prefs.layout === modelData.k ? c.textOnAccent : c.text }
                                    MouseArea { objectName: "pdLayout_" + modelData.k; anchors.fill: parent; cursorShape: Qt.ArrowCursor; onClicked: prefs.layout = modelData.k }
                                }
                            }
                        }
                    }
                    // Order of the computers: automatic, or as arranged by dragging.
                    Rectangle {
                        id: orderBtn
                        height: 38; width: ordRow.width + 24; radius: 4; color: orderMenu.opened ? c.chip : c.card
                        border.width: 1; border.color: ordMa.containsMouse || orderMenu.opened ? c.text : c.control
                        anchors.verticalCenter: parent.verticalCenter
                        activeFocusOnTab: true
                        Accessible.role: Accessible.ComboBox
                        Accessible.name: ordT.text
                        Keys.onSpacePressed: orderMenu.open()
                        Keys.onReturnPressed: orderMenu.open()
                        Row {
                            id: ordRow
                            anchors.centerIn: parent; spacing: 8
                            Text { id: ordT; anchors.verticalCenter: parent.verticalCenter
                                   text: prefs.sortMode === "custom" ? qsTr("Order: Custom") : qsTr("Order: Automatic")
                                   font.family: c.sans; font.pixelSize: 14; color: c.text }
                            Text { anchors.verticalCenter: parent.verticalCenter; text: "⌄"; font.pixelSize: 15; color: c.text2 }
                        }
                        MouseArea { id: ordMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor; onClicked: orderMenu.open() }
                        Popup {
                            id: orderMenu
                            y: orderBtn.height + 4; x: orderBtn.width - width
                            width: 280; padding: 4
                            background: Rectangle { color: c.card; radius: 6; border.color: c.popupLine; border.width: 1 }
                            contentItem: Column {
                                Repeater {
                                    model: [{ k: "auto", t: qsTr("Automatic"), d: qsTr("Online first, then by name") },
                                            { k: "custom", t: qsTr("Custom"), d: prefs.sortMode === "custom" ? qsTr("Choose again to rearrange") : qsTr("Your own order. Choose to arrange") }]
                                    delegate: Rectangle {
                                        width: 272; height: Math.max(52, orderCol.implicitHeight + 14); radius: 4
                                        color: prefs.sortMode === modelData.k ? c.accentSoft : (om2.containsMouse ? c.floor : "transparent")
                                        Column {
                                            id: orderCol
                                            x: 12; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 24
                                            Text { width: parent.width; wrapMode: Text.Wrap; text: modelData.t; font.family: c.sans; font.pixelSize: 14; font.weight: prefs.sortMode === modelData.k ? Font.DemiBold : Font.Normal; color: c.text }
                                            Text { width: parent.width; wrapMode: Text.Wrap; text: modelData.d; font.family: c.sans; font.pixelSize: 12; color: c.text3 }
                                        }
                                        MouseArea { id: om2; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor
                                                    onClicked: { root.setSortMode(modelData.k); orderMenu.close() } }
                                    }
                                }
                            }
                        }
                    }
                    Rectangle {
                        width: 38; height: 38; radius: 4; color: c.card
                        border.width: 1; border.color: addMa.containsMouse ? c.text : c.control
                        anchors.verticalCenter: parent.verticalCenter
                        Rectangle { anchors.centerIn: parent; width: 16; height: 2; radius: 1; color: c.text }
                        Rectangle { anchors.centerIn: parent; width: 2; height: 16; radius: 1; color: c.text }
                        MouseArea { id: addMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor; onClicked: root.act("addHost", null) }
                        ToolTip {
                            id: addTip
                            visible: addMa.containsMouse
                            delay: 500
                            x: parent.width - width; y: parent.height + 6
                            text: qsTr("Add Computer")
                            padding: 8
                            contentItem: Text { text: addTip.text; font.family: c.sans; font.pixelSize: 13; color: c.text }
                            background: Rectangle { color: c.card; radius: 6; border.color: c.popupLine; border.width: 1 }
                        }
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("Add Computer")
                    }
                }
            }

            // Arranging (Custom order chosen in Order): what to do, and Done.
            Rectangle {
                visible: root.arranging && root.pairedHosts.length > 0
                width: parent.width
                height: Math.max(arrRow.implicitHeight, arrDone.implicitHeight) + 14
                radius: 6; color: c.accentSoft
                border.width: 1; border.color: c.accentLine
                Text {
                    anchors.left: parent.left; anchors.leftMargin: 14
                    anchors.right: arrDone.left; anchors.rightMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    id: arrRow
                    text: qsTr("Drag computers to arrange them.")
                    wrapMode: Text.Wrap
                    font.family: c.sans; font.pixelSize: 14; color: c.text
                }
                PButton {
                    id: arrDone
                    objectName: "pdArrangeDone"
                    anchors.right: parent.right; anchors.rightMargin: 8
                    anchors.verticalCenter: parent.verticalCenter
                    kind: "primary"
                    text: qsTr("Done")
                    onClicked: { root.endDrag(false); root.arranging = false }
                }
            }

            // Empty state
            Text {
                visible: root.pairedHosts.length === 0
                width: parent.width
                wrapMode: Text.WordWrap
                text: root.hosts.length === 0 ? qsTr("Looking for computers on this network…")
                                              : qsTr("No paired computers to show.")
                font.family: c.sans; font.pixelSize: 14; color: c.text3
            }

            // Cards
            Flow {
                id: cardFlow
                visible: prefs.layout === "cards"
                width: parent.width
                spacing: 14
                readonly property int cols: Math.max(1, Math.floor((width + spacing) / (root.cardMinW + spacing)))
                readonly property real cardW: (width - (cols - 1) * spacing) / cols
                // Every card is as tall as the tallest one, so the grid stays even whichever
                // buttons or notes a computer shows.
                property real cardH: 0
                function updateCardH() { Qt.callLater(cardFlow._measureCardH) }
                function _measureCardH() {
                    var tallest = 0
                    for (var i = 0; i < cardRepeater.count; i++) {
                        var item = cardRepeater.itemAt(i)
                        if (item) tallest = Math.max(tallest, item.naturalH)
                    }
                    cardH = tallest
                }
                move: Transition { NumberAnimation { properties: "x,y"; duration: 160; easing.type: Easing.OutCubic } }
                Repeater {
                    id: cardRepeater
                    model: pairedModel
                    onItemAdded: cardFlow.updateCardH()
                    onItemRemoved: cardFlow.updateCardH()
                    delegate: Rectangle {
                        id: card
                        width: cardFlow.cardW
                        // What this card's own content needs; the grid takes the tallest.
                        readonly property real naturalH: cardCol.implicitHeight + 32
                        onNaturalHChanged: cardFlow.updateCardH()
                        height: Math.max(naturalH, cardFlow.cardH)
                        radius: 6; color: c.card
                        readonly property var h: root.hostByUuid[model.uuid] || root._blankHost
                        readonly property bool dragged: root.dragUuid !== "" && root.dragUuid === model.uuid
                        readonly property bool here: root.openHere(h)
                        border.color: dragged ? c.accent : here ? c.accentLine : c.line; border.width: dragged ? 2 : 1
                        opacity: dragged ? 0.55 : 1
                        // A session of this computer is open in its own window: a thin accent edge.
                        Rectangle { visible: card.here; x: 0; y: 0; width: 3; height: parent.height; radius: 1.5; color: c.accent }
                        // Dragging starts on the card itself (its empty space or the name); the
                        // buttons on top keep their clicks.
                        DragArea { anchors.fill: parent; h: card.h; vertical: false }
                        Column {
                            id: cardCol
                            x: 16; y: 16; width: parent.width - 32
                            spacing: 4
                            NameRow { h: card.h; maxWidth: cardCol.width }
                            Row { spacing: 6; StatusDot { h: card.h; anchors.verticalCenter: parent.verticalCenter }
                                  Text { text: root.statusText(card.h); font.family: c.sans; font.pixelSize: 13; color: c.text2
                                         width: Math.min(implicitWidth, cardCol.width - 14); wrapMode: Text.Wrap } }
                            NetChip { h: card.h; maxWidth: cardCol.width }
                            Item { width: 1; height: 10 }
                            Row {
                                width: parent.width; spacing: 8
                                readonly property bool here: root.openHere(card.h)
                                readonly property string problem: root.problemOf(card.h)
                                readonly property bool ready: here || (card.h.online && card.h.paired)
                                readonly property bool running: here || card.h.busy
                                readonly property int nMain: problem !== "" ? 2 : ready ? ((running || root.vdFor(card.h)) ? 2 : 1) : (!card.h.online && card.h.wakeable ? 1 : 0)
                                readonly property bool hostApps: root.compatOn && problem === "" && ready
                                readonly property real mainW: nMain > 0 ? (width - 40 - 8 * nMain - (hostApps ? root.wHostApps + 8 : 0)) / nMain : 0
                                // After a connect that didn't get going: what can be done about it.
                                PButton { visible: parent.problem !== ""; enabled: card.h.online && card.h.paired; width: parent.mainW; height: 40; kind: "primary"; text: parent.problem === "confirm" ? qsTr("Close It and Connect") : root.retryText(card.h); onClicked: root.retryProblem(card.h, parent.problem === "confirm") }
                                PButton { visible: parent.problem !== ""; width: parent.mainW; height: 40; text: root.problemSecondText(card.h); onClicked: root.problemSecond(card.h) }
                                SplitButton { visible: parent.problem === "" && parent.ready; width: parent.mainW; height: 40; text: parent.here ? qsTr("Show Window") : card.h.busy ? qsTr("Resume") : qsTr("Open Desktop")
                                              showDrop: root.rmItems(card.h).length > 0; dropActive: rmMenu.opened && rmMenu.h.index === card.h.index
                                              onClicked: root.openDesktop(card.h); onDropClicked: root.openRmMenu(this, card.h) }
                                PButton { visible: parent.problem === "" && parent.ready && parent.running; width: parent.mainW; height: 40; text: (parent.here ? SessionWindows.isEnding(card.h.uuid) : root.isEnding(card.h)) ? qsTr("Ending…") : qsTr("End Session"); onClicked: root.endSession(card.h) }
                                PButton { visible: parent.problem === "" && parent.ready && !parent.running && root.vdFor(card.h); width: parent.mainW; height: 40; kind: "outline"; text: qsTr("Virtual Display"); onClicked: root.openVirtual(card.h) }
                                // Compatibility mode: everything the host application offers (PhaseHostApps).
                                HostAppsButton { visible: parent.hostApps; height: 40; onClicked: root.act("open", card.h) }
                                PButton { visible: parent.problem === "" && !card.h.online && card.h.wakeable; width: parent.mainW; height: 40; text: qsTr("Wake on LAN"); onClicked: root.act("wake", card.h) }
                                Item { visible: parent.nMain === 0; width: parent.width - 48; height: 40 }
                                DotsButton { width: 40; height: 40; active: hostMenu.opened && hostMenu.h.index === card.h.index; onClicked: root.openMenu(this, card.h) }
                            }
                            Item { visible: cardHostUpdate.visible; width: 1; height: 4 }
                            HostUpdateRow { id: cardHostUpdate; h: card.h; width: parent.width }
                            Text {
                                visible: text !== ""
                                width: parent.width; wrapMode: Text.WordWrap
                                text: root.hintText(card.h)
                                font.family: c.sans; font.pixelSize: 12; color: root.problemOf(card.h) !== "" ? c.danger : c.text3
                                topPadding: 4
                            }
                        }
                    }
                }
            }

            // List
            Rectangle {
                id: listBox
                visible: prefs.layout === "list" && root.pairedHosts.length > 0
                width: parent.width
                height: listCol.implicitHeight + 2
                radius: 6; color: c.card; border.color: c.line; border.width: 1
                readonly property real netW: 250
                // Columns drop out, network first and then status, before the name gets too narrow.
                readonly property bool mid: width - 32 - root.wActionsCol - netW >= 200
                readonly property bool wide: mid && width - 32 - root.wActionsCol - netW - root.wStatusCol >= 200
                Column {
                    id: listCol; x: 1; y: 1; width: parent.width - 2
                    move: Transition { NumberAnimation { properties: "y"; duration: 160; easing.type: Easing.OutCubic } }
                    Item {
                        width: parent.width; height: 38
                        Row {
                            x: 16; anchors.verticalCenter: parent.verticalCenter
                            Text { width: listBox.colName; text: qsTr("NAME"); font.family: c.sans; font.pixelSize: 12; font.weight: Font.DemiBold; font.letterSpacing: 1; color: c.text3 }
                            Text { visible: listBox.wide; width: root.wStatusCol; text: qsTr("STATUS"); font.family: c.sans; font.pixelSize: 12; font.weight: Font.DemiBold; font.letterSpacing: 1; color: c.text3 }
                            Text { visible: listBox.mid; width: listBox.netW; text: qsTr("NETWORK"); font.family: c.sans; font.pixelSize: 12; font.weight: Font.DemiBold; font.letterSpacing: 1; color: c.text3 }
                        }
                    }
                    Repeater {
                        model: pairedModel
                        delegate: Item {
                            id: row
                            // Taller by a line while a failed connect is explained under it.
                            readonly property real topH: Math.max(58, rowTop.height + 16)
                            readonly property real baseH: root.problemOf(h) !== "" ? topH + problemText.implicitHeight + 6 : topH
                            width: listCol.width; height: baseH + (rowHostUpdate.visible ? rowHostUpdate.height + 10 : 0)
                            readonly property var h: root.hostByUuid[model.uuid] || root._blankHost
                            readonly property bool dragged: root.dragUuid !== "" && root.dragUuid === model.uuid
                            opacity: dragged ? 0.55 : 1
                            Rectangle { anchors.fill: parent; color: row.dragged ? c.accentSoft : "transparent" }
                            Rectangle { visible: root.openHere(row.h); width: 3; height: parent.height; color: c.accent }
                            DragArea { anchors.fill: parent; h: row.h; vertical: true }
                            Rectangle { width: parent.width; height: 1; color: c.lineSoft }
                            Text {
                                id: problemText
                                visible: text !== ""
                                x: 16; y: row.topH - 4; width: parent.width - 32
                                text: root.problemMessage(row.h)
                                font.family: c.sans; font.pixelSize: 12; color: c.danger
                                wrapMode: Text.Wrap
                            }
                            HostUpdateRow { id: rowHostUpdate; h: row.h; x: 16; y: row.baseH - 2; width: parent.width - 32 }
                            Row {
                                id: rowTop
                                x: 16; y: Math.round((row.topH - height) / 2)
                                Row {
                                    width: listBox.colName; spacing: 8; anchors.verticalCenter: parent.verticalCenter
                                    StatusDot { visible: !listBox.wide; h: row.h; anchors.verticalCenter: parent.verticalCenter }
                                    NameRow { h: row.h; size: 15; maxWidth: listBox.colName - 24; anchors.verticalCenter: parent.verticalCenter }
                                }
                                Row { visible: listBox.wide; width: root.wStatusCol; spacing: 6; anchors.verticalCenter: parent.verticalCenter
                                    StatusDot { h: row.h; anchors.verticalCenter: parent.verticalCenter }
                                    Text { text: root.statusText(row.h); font.family: c.sans; font.pixelSize: 14; color: c.text2 } }
                                NetChip { visible: listBox.mid; width: listBox.netW; maxWidth: listBox.netW - 10; h: row.h; anchors.verticalCenter: parent.verticalCenter }
                                Row {
                                    width: root.wActionsCol; spacing: 6; anchors.verticalCenter: parent.verticalCenter
                                    readonly property bool here: root.openHere(row.h)
                                    readonly property string problem: root.problemOf(row.h)
                                    readonly property bool ready: here || (row.h.online && row.h.paired)
                                    readonly property bool running: here || row.h.busy
                                    PButton { visible: parent.problem !== ""; enabled: row.h.online && row.h.paired; width: root.wSplitBtn; kind: "primary"; text: parent.problem === "confirm" ? qsTr("Close It and Connect") : root.retryText(row.h); onClicked: root.retryProblem(row.h, parent.problem === "confirm") }
                                    PButton { visible: parent.problem !== ""; width: root.wSecondBtn; text: root.problemSecondText(row.h); onClicked: root.problemSecond(row.h) }
                                    SplitButton { visible: parent.problem === "" && parent.ready; width: root.wSplitBtn; text: parent.here ? qsTr("Show Window") : row.h.busy ? qsTr("Resume") : qsTr("Open Desktop")
                                                  showDrop: root.rmItems(row.h).length > 0; dropActive: rmMenu.opened && rmMenu.h.index === row.h.index
                                                  onClicked: root.openDesktop(row.h); onDropClicked: root.openRmMenu(this, row.h) }
                                    PButton { visible: parent.problem === "" && parent.ready && parent.running; width: root.wSecondBtn; text: (parent.here ? SessionWindows.isEnding(row.h.uuid) : root.isEnding(row.h)) ? qsTr("Ending…") : qsTr("End Session"); onClicked: root.endSession(row.h) }
                                    PButton { visible: parent.problem === "" && parent.ready && !parent.running && root.vdFor(row.h); width: root.wSecondBtn; kind: "outline"; text: qsTr("Virtual Display"); onClicked: root.openVirtual(row.h) }
                                    HostAppsButton { visible: root.compatOn && parent.problem === "" && parent.ready; onClicked: root.act("open", row.h) }
                                    PButton { visible: parent.problem === "" && !parent.ready && !row.h.online && row.h.wakeable; width: root.wSplitBtn; text: qsTr("Wake on LAN"); onClicked: root.act("wake", row.h) }
                                    // Fixed slots, so every row's buttons line up under each other.
                                    Item { visible: parent.problem === "" && !parent.ready && !(!row.h.online && row.h.wakeable); width: root.wSplitBtn; height: 1 }
                                    Item { visible: parent.problem === "" && !(parent.ready && (parent.running || root.vdFor(row.h))); width: root.wSecondBtn; height: 1 }
                                    Item { visible: root.compatOn && !(parent.problem === "" && parent.ready); width: root.wHostApps; height: 1 }
                                    DotsButton { active: hostMenu.opened && hostMenu.h.index === row.h.index; onClicked: root.openMenu(this, row.h) }
                                }
                            }
                        }
                    }
                }
                readonly property real colName: width - 32 - root.wActionsCol - (wide ? root.wStatusCol : 0) - (mid ? netW : 0)
            }

            // Found on this network
            Column {
                width: parent.width
                spacing: 10
                topPadding: 8
                Item {
                    width: parent.width; height: 22
                    Row {
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 8
                        Text { anchors.verticalCenter: parent.verticalCenter; text: qsTr("FOUND ON THIS NETWORK"); font.family: c.sans; font.pixelSize: 13; font.weight: Font.DemiBold; font.letterSpacing: 1; color: c.text3 }
                        // About how computers are found: shown on hover (and on focus, for the keyboard).
                        Rectangle {
                            id: infoIcon
                            objectName: "pdInfoIcon"
                            anchors.verticalCenter: parent.verticalCenter
                            width: 18; height: 18; radius: 9
                            color: infoMa.containsMouse || activeFocus ? c.chip : "transparent"
                            border.width: 1; border.color: infoMa.containsMouse || activeFocus ? c.text2 : c.text3
                            activeFocusOnTab: true
                            Accessible.role: Accessible.StaticText
                            Accessible.name: infoTip.text
                            Text { anchors.centerIn: parent; text: "i"; font.family: c.sans; font.pixelSize: 12; font.weight: Font.DemiBold
                                   color: infoMa.containsMouse || infoIcon.activeFocus ? c.text : c.text2 }
                            MouseArea { id: infoMa; anchors.fill: parent; hoverEnabled: true }
                            ToolTip {
                                id: infoTip
                                visible: infoMa.containsMouse || infoIcon.activeFocus
                                delay: 150
                                x: 0; y: parent.height + 6
                                width: Math.min(360, root.width - 48)
                                text: qsTr("Computers running a Moonlight-compatible host application are found automatically. Pairing uses a one-time PIN.")
                                padding: 10
                                contentItem: Text { text: infoTip.text; wrapMode: Text.WordWrap; font.family: c.sans; font.pixelSize: 13; color: c.text }
                                background: Rectangle { color: c.card; radius: 6; border.color: c.popupLine; border.width: 1 }
                            }
                        }
                    }
                    // One toggle with the same words either way; the arrow says whether they show.
                    Item {
                        id: hidToggle
                        visible: root.hiddenCount > 0
                        anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                        width: hidRow.width; height: hidRow.height
                        activeFocusOnTab: true
                        Accessible.role: Accessible.CheckBox
                        Accessible.name: hidT.text
                        Accessible.checked: root.showHidden
                        Keys.onSpacePressed: root.showHidden = !root.showHidden
                        Keys.onReturnPressed: root.showHidden = !root.showHidden
                      Row {
                        id: hidRow
                        spacing: 6
                        Canvas {
                            width: 10; height: 10; anchors.verticalCenter: parent.verticalCenter
                            property bool open: root.showHidden
                            property color col: c.accentText
                            onOpenChanged: requestPaint()
                            onColChanged: requestPaint()
                            onPaint: { var g = getContext("2d"); g.reset(); g.strokeStyle = col; g.lineWidth = 1.6; g.lineCap = "round"; g.lineJoin = "round"
                                       g.beginPath(); if (open) { g.moveTo(1, 3); g.lineTo(5, 7); g.lineTo(9, 3) } else { g.moveTo(3, 1); g.lineTo(7, 5); g.lineTo(3, 9) } g.stroke() }
                        }
                        Text {
                            id: hidT
                            anchors.verticalCenter: parent.verticalCenter
                            text: qsTr("Hidden Computers (%1)").arg(root.hiddenCount)
                            font.family: c.sans; font.pixelSize: 13; font.weight: Font.Medium; font.underline: hidMa.containsMouse || hidToggle.activeFocus
                            color: c.accentText
                        }
                      }
                        MouseArea { id: hidMa; anchors.fill: parent; anchors.margins: -4; hoverEnabled: true; cursorShape: Qt.ArrowCursor
                                    onClicked: root.showHidden = !root.showHidden }
                    }
                }
                Text {
                    visible: root.foundHosts.length === 0
                    text: root.hiddenCount > 0 ? qsTr("Only hidden computers were found.") : qsTr("No other computers found yet.")
                    font.family: c.sans; font.pixelSize: 14; color: c.text2
                }
                Flow {
                    id: foundFlow
                    width: parent.width; spacing: 14
                    readonly property int cols: Math.max(1, Math.floor((width + spacing) / (300 + spacing)))
                    readonly property real cardW: (width - (cols - 1) * spacing) / cols
                    Repeater {
                        model: root.foundHosts
                        delegate: Rectangle {
                            id: fcard
                            width: foundFlow.cardW; height: fcol.implicitHeight + 32
                            radius: 6; color: c.card; border.color: c.control; border.width: 1
                            readonly property var h: modelData
                            readonly property bool hiddenOne: root.isHidden(modelData)
                            opacity: hiddenOne ? 0.7 : 1
                            Column {
                                id: fcol; x: 16; y: 16; width: parent.width - 32; spacing: 4
                                Text { text: fcard.h.name; width: parent.width; wrapMode: Text.WrapAtWordBoundaryOrAnywhere; font.family: c.sans; font.pixelSize: 17; font.weight: Font.DemiBold; color: c.text }
                                Row { spacing: 6; StatusDot { h: fcard.h; anchors.verticalCenter: parent.verticalCenter }
                                      Text { text: fcard.hiddenOne ? qsTr("Not paired · Hidden") : qsTr("Not paired"); font.family: c.sans; font.pixelSize: 13; color: c.text2 } }
                                NetChip { h: fcard.h; maxWidth: fcol.width }
                                Item { width: 1; height: 10 }
                                Row {
                                    width: parent.width; spacing: 8
                                    PButton { width: parent.width - 48; height: 40; kind: "primary"; text: qsTr("Pair…"); onClicked: root.act("pair", fcard.h) }
                                    DotsButton { width: 40; height: 40; onClicked: root.openFoundMenu(this, fcard.h) }
                                }
                            }
                        }
                    }
                }
            }

        }
    }
}
