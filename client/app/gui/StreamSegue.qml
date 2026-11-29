// Phase Desk: the screen shown while a session connects. It stays up until the host reports
// the session on screen, then the session's own window takes over.
import QtQuick 2.15
import QtQuick.Controls 2.5
import QtQuick.Window 2.2

import Theme 1.0
import SdlGamepadKeyNavigation 1.0
import Session 1.0
import ShortcutManager 1.0
import SystemProperties 1.0
import StreamingPreferences 1.0
import UiSound 1.0

Item {
    id: streamSegue

    // So Esc reaches us: it is the keyboard half of "show me the host now", the other half
    // being B on the pad. Nothing else on this screen takes focus.
    focus: true
    // Esc: show the session now, without waiting for the host to report it ready.
    Keys.onEscapePressed: {
        if (!session) return
        session.revealStreamWindow(true)
    }

    // X, both halves of it: from a controller it arrives as Key_Menu (that is what
    // SdlGamepadKeyNavigation makes of X while it still owns the pad), from a keyboard as the
    // letter. Nothing else on this screen takes focus, so both land here.
    Keys.onMenuPressed: function(event) { _cancelLaunch(); event.accepted = true }
    Keys.onPressed: function(event) {
        if (event.key === Qt.Key_X) { _cancelLaunch(); event.accepted = true }
    }

    property Session session
    property string appName
    property url boxArt
    // The computer's name, as the Computers page shows it.
    property string hostName : ""
    property string stageText : isResume ? qsTr("Resuming the session…") : qsTr("Connecting…")
    property bool isResume : false
    property bool quitAfter : false

    // Host link-speed matching (4.6.0). While the host renegotiates, linkMatchDetail holds
    // the change ("2.5 Gbps → 1 Gbps") and the main line says what's happening; afterwards
    // it is cleared, and linkWarning — if the attempt failed — is shown in its place while
    // the launch carries on regardless.
    property string linkMatchDetail : ""
    property string linkWarning : ""

    // A launch that is past the usual span without the host reporting a game on screen —
    // the shape of a title that opens its own launcher, where no game window is ever coming.
    // Set by launchSlowTimer, cleared by anything that ends the wait.
    property bool _launchSlow : false

    // Is this launch holding the stream back at all? Everything that talks about the wait —
    // the B prompt, the "taking longer than usual" line — is silent when it isn't, or it
    // describes a wait that is not happening.
    readonly property bool _waiting : session ? session.waitsForGame : false

    // ── The way out, and when it is worth offering ────────────────────────────
    // Bindings rather than imperative visible= assignments, because in unlock mode the hint
    // has to disappear by itself the moment the PIN pad takes over. Which device each prompt
    // is drawn for is ActionHint's business, not this screen's.
    property bool _revealed : false

    readonly property bool _exitHintOn: !_revealed && _waiting

    // "Give up" is worth offering on every launch, not only the ones holding a picture back:
    // the launches that need it most are the ones where nothing arrives at all. Held back a
    // few seconds by cancelHintTimer so an ordinary launch never shows it.
    property bool _cancelHintOn : false
    readonly property bool _giveUpHintOn:
        !_revealed && !_cancelRequested && _cancelHintOn

    function linkMatchStage(detail)
    {
        linkMatchDetail = detail
    }

    function linkMatchFinished(changed, warning)
    {
        linkMatchDetail = ""
        linkWarning = warning
        // Only now does anything touch the network: the adapter has settled (or we gave up),
        // so the launch can't be cut off by a renegotiation half-way through.
        //
        // 7.0.0: and not before the screen has gone black. session.initialize() runs on the GUI
        // thread and stalls it for a moment; on a black screen that is invisible, in the middle
        // of the fade it was a stutter. _atBlack() starts the loader if this came first.
        _linkReady = true
        if (_black) streamLoader.active = true
    }

    // How many transparent auto-retries remain for a transient "no video from
    // host" failure (host display/encoder still warming up on a cold start).
    // Gated by the user setting; the retry segue passes an explicit decremented
    // value so the cap is honoured regardless of the preference.
    property int noVideoRetries : StreamingPreferences.autoReconnectNoVideo ? 1 : 0

    // Called once, when a stream ends for real. Distinct from the deliberate-stop hook in
    // QuitSegue: this one also covers the game closing itself on the host, which is the
    // case where the host restores its link with nothing on the client to say so.
    property var onSessionEndedFn : null

    // 5.9.0. A launch the host answered with 410 — a finished host action, or a request to
    // confirm by launching again (see Session::launchNotice). Handed to the caller after this
    // screen pops, because only the host page can relaunch the same entry; without a caller the
    // message is shown plainly, never as an error.
    property var onLaunchNoticeFn : null
    property string _noticeText : ""
    property bool _noticeConfirm : false

    function launchNotice(text, needsConfirmation)
    {
        hostSlowTimer.stop()
        _endLaunchWait()
        if (_cancelRequested) return
        _noticeText = text
        _noticeConfirm = needsConfirmation
        streamSegueErrorDialog.text = ""
    }

    // Resume session captured during sessionFinished (while `session` is still
    // valid) and consumed by the delayed retry. `session` is nulled by
    // readyForDeletion before the retry timer fires, so we can't build it later.
    property var _pendingRetrySession : null

    function stageStarting(stage)
    {
        // Update the spinner text
        stageText = qsTr("Starting %1…").arg(stage)

        // Something moved, so the host is alive: give it another full window before
        // complaining. A slow-but-progressing connection must never be called stalled.
        hostSlowTimer.restart()
        _hostSlow = false
    }

    // Every way the wait can end: revealed, failed, over. Kept in one place so a path added
    // later cannot leave the hint on screen behind whatever comes next.
    function _endLaunchWait()
    {
        launchSlowTimer.stop()
        cancelHintTimer.stop()
        _launchSlow = false
    }

    // ── Giving up on a launch ─────────────────────────────────────────────────
    // X, from either device. Everything that follows — the stage failing, the connection
    // ending — is the consequence of this and not something to report, so the flag lives here
    // and every error path checks it.
    property bool _cancelRequested : false
    property bool _sessionStarted  : false

    function _cancelLaunch()
    {
        if (_cancelRequested || _revealed) return
        _cancelRequested = true

        _endLaunchWait()
        hostSlowTimer.stop()
        stageText = qsTr("Cancelling…")
        _override = stageText
        streamSegueErrorDialog.text = ""

        if (session && _sessionStarted) {
            // The session takes it from here: the teardown it triggers ends in
            // sessionFinished(), which is the one path that pops this screen.
            session.cancelLaunch()
        }
        else {
            // Pressed inside the fraction of a second before the session is started at all.
            // startSessionTimer sees the flag and never starts it, so nothing will end and
            // nothing will pop us — do it here.
            SdlGamepadKeyNavigation.enable()
            if (Window.window && Window.window.markStreamJustEnded) {
                Window.window.markStreamJustEnded()
            }
            stackView.pop()
        }
    }

    function stageFailed(stage, errorCode, failingPorts)
    {
        hostSlowTimer.stop()
        _endLaunchWait()

        // A launch the user called off does not get an error over it. Everything that failed
        // from here on failed because they asked it to.
        if (_cancelRequested) return

        // Display the error dialog after Session::exec() returns
        streamSegueErrorDialog.text = qsTr("Starting %1 failed: Error %2").arg(stage).arg(errorCode)

        if (failingPorts) {
            streamSegueErrorDialog.text += "\n\n" + qsTr("Check your firewall and port forwarding rules for port(s): %1").arg(failingPorts)
        }
    }

    function connectionStarted()
    {
        hostSlowTimer.stop()

        // A session window: the main window's card stops waiting for it (see SessionLink).
        if (typeof sessionLink !== "undefined" && sessionLink) sessionLink.report("connected", "", false)

        // The session's own input handler is live from here on, so GUI navigation steps aside
        // — see the note in the loader below for why it is only now and not earlier.
        SdlGamepadKeyNavigation.disable()

        // Nothing is hidden here any more. The stream has begun, but the host is still
        // opening the game and what it is sending meanwhile is a desktop mid-reconfiguration
        // — so this screen stays exactly as it is, and the stream window (created hidden)
        // waits behind it. streamWindowRevealed() is what ends this screen.
        //
        // Only armed when this launch is actually waiting: with the wait off the reveal comes
        // on the first frame, and "taking longer than usual" would be describing a wait that
        // isn't happening — it would only ever appear on a host that has failed to send a
        // picture at all, where it points at the wrong thing.
        if (_waiting) launchSlowTimer.start()
    }

    function streamWindowRevealed()
    {
        _endLaunchWait()

        // A session window: its first picture is on screen. If it goes away later, the main
        // window leaves the host's session alone (see SessionWindows::leftOnHost).
        if (typeof sessionLink !== "undefined" && sessionLink) sessionLink.report("shown", "", false)

        // The stream window is already up and in front of us, so this happens unseen. Hide
        // the contents first for the same reason the old code did: they must not flash back
        // into view when the StackView pops.
        _contentShown = false
        _revealed = true

        window.hideForStream()
    }

    function displayLaunchError(text)
    {
        hostSlowTimer.stop()
        _endLaunchWait()

        // See stageFailed(): a cancelled launch reports nothing.
        if (_cancelRequested) return

        // Display the error dialog after Session::exec() returns
        streamSegueErrorDialog.text = text
        console.error(text)
    }

    function quitStarting()
    {
        // ⚠️ Hand the session-end hook over. This screen is *replaced*, so its own
        // onSessionEndedFn will never run — and the QuitSegue built here used to carry nothing,
        // which meant quitting from inside the stream (the common way to stop) recorded nothing
        // at all. That is why the "put the host's link back?" prompt never appeared: it is armed
        // by a session having ended, and this path never said one had.
        var component = Qt.createComponent("QuitSegue.qml")
        // Avoid the push transition animation
        stackView.replace(stackView.currentItem,
                          component.createObject(stackView, {
                              "appName":           appName,
                              "boxArt":            boxArt,
                              "onQuitSucceededFn": onSessionEndedFn,
                              // From the stream: the window comes back on black, and the
                              // quit curtain rises out of it.
                              "entrance":          "rise",
                              "hostName":          streamSegue.hostName !== "" ? streamSegue.hostName : _hostName
                          }),
                          StackView.Immediate)

        // Show the Qt window again to show quit segue
        window.restoreAfterStream()
    }

    function sessionFinished(portTestResult)
    {
        // Before the early returns below: the reconfigure and no-video branches keep this
        // screen alive with a different message, and the hint must not outlive its launch.
        _endLaunchWait()

        // A cancelled launch must not be retried. The no-video branch below would otherwise
        // read the aborted handshake as a host that was slow to send a picture and bring the
        // whole thing straight back.
        if (_cancelRequested) {
            streamSegueErrorDialog.text = ""
            noVideoRetries = 0
        }

        // Live "Stream Settings" reconfigure (4.4.0): the user changed resolution/
        // fps/bitrate/HDR mid-stream, so the session was torn down on purpose to
        // resume with the new parameters. Build the resume session now (while
        // `session` is still valid) and re-launch — one brief reconnect blip.
        if (session && session.hasPendingReconfigure()) {
            _pendingRetrySession = session.createReconfiguredSession()
            if (_pendingRetrySession) {
                SdlGamepadKeyNavigation.enable()
                streamSegueErrorDialog.text = ""
                stageText = qsTr("Applying new settings…")
                _override = stageText
                _contentShown = true
                window.restoreAfterStream()
                reconfigureTimer.start()
                return
            }
            // Couldn't build the reconfigured session — fall through to normal end.
        }

        // Transient "no video from host" on a cold launch: the host's display/
        // encoder is still warming up (common with virtual displays + HDR/AV1).
        // The immediate resume reliably succeeds, so auto-retry once before
        // surfacing an error to the user.
        // A host that sent no picture in the codec it agreed to gets one retry per simpler
        // codec (AV1, then HEVC, then H.264), whatever the reconnect setting says: that is a
        // different request, not the same one again.
        const codecFallback = !_cancelRequested && session && session.codecFallbackAvailable()
        if (session && ((session.wasNoVideoTraffic() && noVideoRetries > 0) || codecFallback)) {
            // Build the resume session NOW, while `session` is still valid — it
            // gets nulled by readyForDeletion before the retry timer fires.
            _pendingRetrySession = session.createRetrySession()
            if (_pendingRetrySession) {
                SdlGamepadKeyNavigation.enable()

                // Suppress the "No video received" error that was queued.
                streamSegueErrorDialog.text = ""

                // ⚠️ The wording does not change. This retry exists to make one launch succeed,
                // so from the user's side it is still that launch — announcing "reconnecting"
                // told them about a failure they were never meant to see, and turned one smooth
                // wait into two visibly different ones. The line simply stays as it was, and
                // the replacement segue is seeded with it below so nothing flickers.
                _contentShown = true
                window.restoreAfterStream()

                noVideoRetryTimer.start()
                return
            }
            // Couldn't build a retry session — fall through to the normal
            // error-handling path below.
        }

        // Not when the failure was diagnosed as host-side: audio reached us, so a line about
        // this network blocking StreamLight contradicts the message it would be appended to.
        // It stays true in general — it just has nothing to do with this failure.
        if (portTestResult !== 0 && portTestResult !== -1 && streamSegueErrorDialog.text
                && !(session && session.hostSideVideoFailure())) {
            streamSegueErrorDialog.text += "\n\n" + qsTr("This network is blocking Phase Desk. Streaming over the Internet may not work while you are on it.")
        }

        // Past every early return above, so this is a genuine end — not a live-settings
        // reconfigure and not a no-video retry, both of which come straight back.
        if (onSessionEndedFn) {
            onSessionEndedFn()
        }

        // Re-enable GUI gamepad usage now
        SdlGamepadKeyNavigation.enable()

        // Suppress stale events + clear launch-guard flag so next launch is allowed.
        if (Window.window && Window.window.markStreamJustEnded) {
            Window.window.markStreamJustEnded()
        }

        // 7.0.2: Quit was accepted but the game is still running on the host (an app the host cannot close). Without this the host page shows it as running
        // again and it looks like the quit never happened. Read before the pop, while
        // `session` is still ours. Shown by AppShell, the base of the stack, and raised before
        // the pop so nothing runs on this screen after it has been taken down; it outlasts the
        // curtain coming off.
        if (!quitAfter && session && session.endedWithQuit()) {
            var shell = stackView.get(0)
            if (shell && shell.notice) {
                if (session.hostAppStillRunning())
                    shell.notice(qsTr("%1 is still running on the host").arg(appName), 6000)
                // The host said the game ended. The streaming server can be wrong about that
                // (an app it could not close): StreamTweak is asked a few seconds
                // from now, and AppShell says so if the game is still there.
                else if (shell.checkGameAfterQuit)
                    shell.checkGameAfterQuit(session.hostUuid(), appName)
            }
        }

        // Pop the StreamSegue off the stack if this is a GUI-based app launch
        if (!quitAfter) {
            stackView.pop()
        }

        // A launch the host answered with 410 and nobody to hand it to: it is the message.
        // Before the check below, which would otherwise quit with it unsaid.
        if (_noticeText && !onLaunchNoticeFn && !streamSegueErrorDialog.text)
            streamSegueErrorDialog.text = _noticeText

        // A session window: the main window's card shows what went wrong, with what can be done
        // about it, and this window closes. Shown here only when the main window isn't there.
        if (quitAfter && streamSegueErrorDialog.text && typeof sessionLink !== "undefined" && sessionLink
                && sessionLink.report("failed", streamSegueErrorDialog.text, _noticeText !== "" && _noticeConfirm)) {
            Qt.quit()
            return
        }

        if (quitAfter && !streamSegueErrorDialog.text) {
            // If this was a CLI launch without errors, exit now
            Qt.quit()
        }
        else {
            // Show the Qt window again after streaming.
            window.restoreAfterStream()

            if (_noticeText && onLaunchNoticeFn) onLaunchNoticeFn(_noticeText, _noticeConfirm)

            // Display any launch errors. We do this after
            // the Qt UI is visible again to prevent losing
            // focus on the dialog which would impact gamepad
            // users.
            if (streamSegueErrorDialog.text) {
                streamSegueErrorDialog.quitAfter = quitAfter
                streamSegueErrorDialog.open()
            }
        }
    }

    function sessionReadyForDeletion()
    {
        // Garbage collect the Session object since it's pretty heavyweight
        // and keeps other libraries (like SDL_TTF) around until it is deleted.
        session = null
        gc()
    }

    // Replace this segue with a fresh one that resumes the same app. Called a
    // short moment after a transient "no video from host" failure so the host's
    // display/encoder has time to finish warming up.
    function startNoVideoRetry()
    {
        var newSession = _pendingRetrySession
        _pendingRetrySession = null

        if (!newSession) {
            // Couldn't build a retry session — fall back to the normal error path.
            streamSegueErrorDialog.text = qsTr("No video received from host.")
            streamSegueErrorDialog.open()
            return
        }

        var component = Qt.createComponent("StreamSegue.qml")
        if (component.status !== Component.Ready) {
            console.warn("StreamSegue.qml not ready for retry:", component.errorString())
            streamSegueErrorDialog.text = qsTr("No video received from host.")
            streamSegueErrorDialog.open()
            return
        }

        var segue = component.createObject(stackView, {
            "appName":        appName,
            // Carried across, all three. This screen is replaced rather than reused, so
            // anything not handed over is simply lost: without the artwork the retry drew a
            // coverless curtain on the neutral default colours — a visibly different screen
            // for the same launch — without the callback nothing was left to notice the host
            // putting its link speed back when the session finally ended, and without the line
            // of text the wait restarted from "Resuming…" for a launch the user only ever
            // asked to start once.
            "boxArt":           boxArt,
            "onSessionEndedFn": onSessionEndedFn,
            "stageText":        stageText,
            "hostName":         hostName,
            "session":        newSession,
            "isResume":       true,
            "quitAfter":      quitAfter,
            "noVideoRetries": noVideoRetries - 1,
            "entrance":       "cross"
        })
        if (Window.window) Window.window.markStreamLaunching()
        stackView.replace(stackView.currentItem, segue)
    }

    // Replace this segue with a fresh resume carrying the reconfigured session
    // (live "Stream Settings"). Unlike the no-video retry, this is user-initiated
    // and gets a fresh no-video retry budget.
    function startReconfigureResume()
    {
        var newSession = _pendingRetrySession
        _pendingRetrySession = null
        if (!newSession) {
            streamSegueErrorDialog.text = qsTr("Could not apply the new settings.")
            streamSegueErrorDialog.open()
            return
        }

        var component = Qt.createComponent("StreamSegue.qml")
        if (component.status !== Component.Ready) {
            console.warn("StreamSegue.qml not ready for reconfigure:", component.errorString())
            streamSegueErrorDialog.text = qsTr("Could not apply the new settings.")
            streamSegueErrorDialog.open()
            return
        }

        var segue = component.createObject(stackView, {
            "appName":        appName,
            // Same hand-over as the retry above, for the same reason.
            "boxArt":           boxArt,
            "onSessionEndedFn": onSessionEndedFn,
            "hostName":       hostName,
            "session":        newSession,
            "isResume":       true,
            "quitAfter":      quitAfter,
            "noVideoRetries": StreamingPreferences.autoReconnectNoVideo ? 1 : 0,
            "entrance":       "cross"
        })
        if (Window.window) Window.window.markStreamLaunching()
        stackView.replace(stackView.currentItem, segue)
    }

    StackView.onDeactivating: {
        // (toolbar removed in 3.0 redesign — nothing to restore here)

        // Re-enable GUI gamepad usage now
        SdlGamepadKeyNavigation.enable()
    }

    // 7.0.0: from Activating, the START of the push. The page underneath stays up for the fade
    // to black (main.qml holds it for entranceHoldMs), and the link match should not wait for
    // that: it runs during the fade. Activated still calls this, for the paths that skip
    // Activating; the flag makes the second call a no-op.
    property bool _started: false
    StackView.onActivating: _start()
    StackView.onActivated: _start()

    function _start() {
        if (_started) return
        _started = true

        // The badges are latched, like the cover: the Session is released while this screen
        // can still be up (a no-video retry holds it for another second and a half).
        _hostName = session.hostName
        _badges = session.streamBadges

        // A launch's own sound. A launch started with A already has it — UiSound drops the
        // second within 200 ms — so this is for the click, and the one place both pass.
        if (entrance === "fade") UiSound.play(UiSound.Confirm)
        _beginEntrance()

        // Hook up our signals
        session.stageStarting.connect(stageStarting)
        session.stageFailed.connect(stageFailed)
        session.connectionStarted.connect(connectionStarted)
        session.streamWindowRevealed.connect(streamWindowRevealed)
        session.displayLaunchError.connect(displayLaunchError)
        session.launchNotice.connect(launchNotice)
        session.quitStarting.connect(quitStarting)
        session.sessionFinished.connect(sessionFinished)
        session.readyForDeletion.connect(sessionReadyForDeletion)
        session.linkMatchStage.connect(linkMatchStage)
        session.linkMatchFinished.connect(linkMatchFinished)

        // Ensure the SystemProperties async thread is finished,
        // since it may currently be using the SDL video subsystem
        SystemProperties.waitForAsyncLoad()

        // Hand the curtain the artwork before anything else has a chance to draw: the two
        // colours behind everything are derived from it, once, right here.
        if (session.curtain && boxArt.toString() !== "") {
            session.curtain.setCover(boxArt)
        }

        // Ask the host to match its link speed to ours *before* the loader runs, because
        // that's what calls session.initialize()/start(). Changing the adapter afterwards
        // would drop the link mid-handshake — the mistake the whole 4.6.0/8.1.0 pair exists
        // to undo. linkMatchFinished() sets streamLoader.active, and it always fires: on a
        // host that doesn't support it, on Wi-Fi, on failure, immediately when nothing is
        // needed. Connected above, so a synchronous "nothing to do" still gets through.
        session.beginLinkMatch()
    }

    Timer {
        id: noVideoRetryTimer

        // Brief delay so the host's display/encoder finishes warming up before
        // we resume. The cold attempt already gave it the full no-video timeout,
        // so this just covers RTSP teardown/settle of the failed session.
        interval: 1500
        onTriggered: startNoVideoRetry()
    }

    Timer {
        id: reconfigureTimer
        // Short settle for the intentional teardown before resuming with the new
        // stream parameters (live "Stream Settings" reconfigure).
        interval: 700
        onTriggered: startReconfigureResume()
    }

    Timer {
        id: hostSlowTimer

        // The /launch request has a two-minute timeout and, until now, said nothing while
        // it ran: a host that accepts the request and then stalls — Sunshine wedging in its
        // virtual-display setup, seen on 27/07 for 55 s — left the spinner on "Starting …"
        // with no indication that anything was wrong. Restarted on every stage, so this only
        // speaks up when nothing has moved at all.
        interval: 30000
        onTriggered: {
            stageText = qsTr("Still waiting for the host to answer…")
            streamSegue._hostSlow = true
        }
    }

    Timer {
        id: launchSlowTimer

        // From connectionStarted, because that is when the host begins opening the game —
        // the question this answers is "is the game coming?", and counting from anything
        // earlier would expire before it could be asked. Every healthy launch measured
        // reaches the host's "ready" between 9 and 27 s and reveals itself, and the host
        // gives up at 90 s, so this lands after a normal launch is already gone and long
        // before the wait ends on its own.
        //
        // 7.0.2: 20 s is now only the bar for a game never launched on this host. Each launch
        // that reaches the game records how long the host took, and the bar becomes the
        // slowest recent one plus a quarter (Session.slowLaunchAfterMs) — Gears of War: E-Day's
        // anti-cheat takes ~71 s, and was "taking longer than usual" on every good launch.
        // Counted from here, a second or two after the host's own clock started: late, never
        // early.
        interval: streamSegue.session ? streamSegue.session.slowLaunchAfterMs : 20000
        onTriggered: streamSegue._launchSlow = true
    }

    Timer {
        id: cancelHintTimer

        // Long enough that a launch which simply works never advertises a way out of itself —
        // the same objection that took the B prompt off the default path — and short enough
        // that anyone still looking at this screen and wondering has already been told.
        interval: 5000
        onTriggered: streamSegue._cancelHintOn = true
    }

    Timer {
        id: startSessionTimer
        onTriggered: {
            // Called off during the toast delay: there is nothing to start, and _cancelLaunch
            // has already popped this screen.
            if (streamSegue._cancelRequested) return

            // Garbage collect QML stuff before we start streaming,
            // since we'll probably be streaming for a while and we
            // won't be able to GC during the stream.
            gc()

            // Run the streaming session to completion
            streamSegue._sessionStarted = true
            session.start()
            cancelHintTimer.start()
        }
    }

    Loader {
        id: streamLoader
        active: false
        asynchronous: true

        // Arming the watchdog here, rather than at the one call site that first sets
        // active, covers every path that starts a session: the initial launch, the
        // no-video retry and the live-settings resume.
        onActiveChanged: active ? hostSlowTimer.restart() : hostSlowTimer.stop()

        onLoaded: {
            // ⚠️ GUI gamepad navigation is NOT stopped here — it is deferred to
            // connectionStarted(), for every launch and not just the unlock one.
            //
            // Nothing pumps SDL between here and there: the session's own event loop only
            // starts once the connection is up, so stopping GUI navigation now leaves the pad
            // dead for the entire wait. That is the state the 07/08 hang landed in — a /launch
            // that never answered, the launch screen up, and the pad doing nothing because
            // both halves of the handling were switched off — and it is why X could not be
            // offered as a way out at all.
            //
            // ⚠️ The price is that the gamecontroller subsystem is still held when the session
            // initializes, so SDL sends it no arrival events; SdlInputHandler makes up for
            // them in attachAlreadyConnectedGamepads(). Do not move the disable() back here
            // without reading that: the two are one mechanism.

            // Initialize the session and probe for host/client capabilities
            if (!session.initialize(window)) {
                sessionFinished(0);
                sessionReadyForDeletion();
                return;
            }

            // The stall is over: the curtain may rise now if it was waiting for it.
            if (streamSegue._riseAfterInit) {
                streamSegue._riseAfterInit = false
                Qt.callLater(streamSegue._startRise)
            }

            // Never held back for the toasts: they show over the connecting screen while the
            // connection is made (they used to delay it by 3.5 s each launch).
            startSessionTimer.interval = 0

            // Display the toasts together in a vertical centered arrangement
            var yOffset = 0
            for (var i = 0; i < session.launchWarnings.length; i++) {
                var text = session.launchWarnings[i]
                console.warn(text)

                // Show the tooltip for 3 seconds
                var toast = Qt.createQmlObject('import QtQuick.Controls 2.2; ToolTip {}', parent, '')
                toast.timeout = 3000
                toast.text = text
                toast.y += yOffset
                toast.visible = true

                // Offset the next toast below the previous one
                yOffset = toast.y + toast.padding + toast.height
            }

            startSessionTimer.start()
        }

        sourceComponent: Item {}
    }

    // ── The connecting screen (Phase Desk) ───────────────────────────────────────────────
    // Session.curtain reports the stage, title, detail and any warning; this screen only
    // shows them. The stream window is created hidden and appears once the host says the
    // session is on screen.
    readonly property var _c: streamSegue.session ? streamSegue.session.curtain : null
    property int    _stage: 0
    property string _hostName: ""
    property var    _badges: []
    Connections {
        target: streamSegue._c
        function onChanged() { if (streamSegue._c) streamSegue._stage = streamSegue._c.stage }
    }

    property string _override: ""
    property bool   _hostSlow: false
    property bool   _contentShown: true
    readonly property string _status: _override !== "" ? _override
                                    : (_c && _c.title !== "") ? _c.title : stageText
    readonly property var _segments: _waiting ? [qsTr("Connect"), qsTr("Start"), qsTr("Show")]
                                              : [qsTr("Connect"), qsTr("Start")]
    readonly property string _warning: _c && _c.warning !== "" ? _c.warning
                                     : linkWarning !== ""      ? linkWarning
                                     : _launchSlow             ? qsTr("Taking longer than usual")
                                     : _hostSlow               ? qsTr("Still waiting for the computer to answer")
                                     : ""
    readonly property bool _stalled: _c ? _c.stalled === true : false

    // No entrance animation: the screen is simply there, and the session starts at once.
    property string entrance: "cross"
    readonly property int entranceHoldMs: 0
    Component.onCompleted: stackView.entranceHoldMs = 0
    property bool _black: true
    property bool _linkReady: false
    property bool _riseAfterInit: false
    function _beginEntrance() {}
    function _startRise() {}

    readonly property var pc: PdC
    component SButton: Rectangle {
        id: sb
        property string text: ""
        property bool primary: false
        signal clicked()
        height: 36; width: sbT.implicitWidth + 28; radius: 4
        color: primary ? (sbMa.containsMouse ? pc.accentHover : pc.accent) : pc.card
        border.width: primary ? 0 : 1; border.color: sbMa.containsMouse ? pc.text : pc.control
        Text { id: sbT; anchors.centerIn: parent; text: sb.text; font.family: pc.sans; font.pixelSize: 13; font.weight: Font.Medium
               color: sb.primary ? pc.textOnAccent : pc.text }
        MouseArea { id: sbMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor; onClicked: sb.clicked() }
    }

    Rectangle {
        anchors.fill: parent
        color: pc.floor
    }

    Column {
        id: centre
        visible: streamSegue._contentShown
        anchors.centerIn: parent
        width: Math.min(460, streamSegue.width - 48)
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
            text: {
                var n = streamSegue.hostName !== "" ? streamSegue.hostName : streamSegue._hostName
                if (n === "") return streamSegue.isResume ? qsTr("Resuming the session") : qsTr("Connecting")
                return streamSegue.isResume ? qsTr("Resuming the session on %1").arg(n) : qsTr("Connecting to %1").arg(n)
            }
            font.family: pc.sans; font.pixelSize: 22; font.weight: Font.Medium; color: pc.text
        }
        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            visible: streamSegue.appName !== "" && streamSegue.appName.toLowerCase() !== "desktop"
            text: streamSegue.appName
            textFormat: Text.PlainText
            font.family: pc.sans; font.pixelSize: 14; color: pc.text2
        }

        // Steps
        Row {
            id: steps
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 8
            readonly property int n: streamSegue._segments.length
            readonly property real segW: (centre.width - (n - 1) * 8) / n
            Repeater {
                model: streamSegue._segments
                delegate: Column {
                    spacing: 6
                    width: steps.segW
                    readonly property bool done: index < streamSegue._stage
                    readonly property bool now: index === streamSegue._stage
                    Rectangle {
                        width: parent.width; height: 4; radius: 2
                        color: pc.lineSoft
                        Rectangle {
                            height: parent.height; radius: 2
                            color: streamSegue._stalled && now ? pc.danger : pc.accent
                            width: done ? parent.width : (now ? parent.width * pulse.p : 0)
                        }
                    }
                    Text {
                        text: modelData
                        font.family: pc.sans; font.pixelSize: 12
                        font.weight: now ? Font.Medium : Font.Normal
                        color: done || now ? pc.text2 : pc.text3
                    }
                }
            }
        }
        // The running step's bar breathes, so a long wait never looks frozen.
        QtObject {
            id: pulse
            property real p: 0.15
            property SequentialAnimation anim: SequentialAnimation {
                running: streamSegue._contentShown; loops: Animation.Infinite
                NumberAnimation { target: pulse; property: "p"; from: 0.15; to: 0.85; duration: 1100; easing.type: Easing.InOutSine }
                NumberAnimation { target: pulse; property: "p"; from: 0.85; to: 0.15; duration: 1100; easing.type: Easing.InOutSine }
            }
        }

        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: streamSegue._status
            font.family: pc.sans; font.pixelSize: 14; color: pc.text2
        }
        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            visible: text !== ""
            text: streamSegue._c ? streamSegue._c.detail : ""
            font.family: pc.mono; font.pixelSize: 12; color: pc.text3
        }
        Rectangle {
            visible: streamSegue._warning !== ""
            width: parent.width; height: warnT.implicitHeight + 16; radius: 4
            color: pc.dark ? "#3A2A12" : "#FBF1DE"
            border.color: pc.dark ? "#6B4A1A" : "#E6C98F"; border.width: 1
            Text { id: warnT; x: 12; y: 8; width: parent.width - 24; wrapMode: Text.WordWrap; horizontalAlignment: Text.AlignHCenter
                   text: streamSegue._warning; font.family: pc.sans; font.pixelSize: 13; color: pc.dark ? "#F2C77A" : "#7A4A06" }
        }

        Row {
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 8
            visible: streamSegue._exitHintOn || streamSegue._giveUpHintOn
            SButton { visible: streamSegue._giveUpHintOn; text: qsTr("Cancel"); onClicked: streamSegue._cancelLaunch() }
            SButton { visible: streamSegue._exitHintOn; primary: true; text: qsTr("Show Now")
                      onClicked: if (streamSegue.session) streamSegue.session.revealStreamWindow(true) }
        }
    }
}
