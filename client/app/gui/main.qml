import Theme 1.0
import QtQuick 2.9
import QtQuick.Controls 2.2
import QtQuick.Window 2.2
import QtQuick.Controls.Material 2.2

import ComputerManager 1.0
import StreamingPreferences 1.0
import SystemProperties 1.0
import SdlGamepadKeyNavigation 1.0
import SignInLaunch 1.0
import WindowChrome 1.0
import QtCore

ApplicationWindow {
    property bool pollingActive: false
    // A session window looks only for its own computer (ComputerSeeker); the computer list
    // and its polling belong to the main window.
    readonly property bool pollsComputers: !sessionChild

    // Debounce after a stream session pops: drops stale gamepad/keyboard
    // events that survive the StreamSegue and would otherwise re-trigger an
    // immediate resume on the focused running app.
    property bool _streamJustEnded: false
    Timer {
        id: _streamEndDebounceTimer
        interval: 3000
        onTriggered: window._streamJustEnded = false
    }
    function markStreamJustEnded() {
        window._streamJustEnded = true
        window._streamLaunching = false
        _streamEndDebounceTimer.restart()
    }

    // Guard against a queued second launch when the user double-taps A:
    // Session::start() in C++ serialises via a semaphore, so the second
    // create+push would auto-fire when the first session ends, looking
    // exactly like an unwanted auto-resume.
    property bool _streamLaunching: false
    Timer {
        id: _streamLaunchTimer
        interval: 5000
        onTriggered: window._streamLaunching = false
    }
    function markStreamLaunching() {
        window._streamLaunching = true
        _streamLaunchTimer.restart()
    }

    // Single quit funnel. Closing the window while it is in fullscreen tears
    // down the D3D11 swapchain in independent-flip/MPO state, which can hang
    // the GPU/display on AMD and NVIDIA (whole-system freeze, no crash dump
    // because no CPU exception is raised). Leaving fullscreen first puts the
    // swapchain back into a plain windowed state, so its destruction at exit
    // is benign. Qt.callLater defers the actual quit by one event-loop tick so
    // the windowed transition is applied before teardown begins.
    property bool _quitting: false
    // The only screen can be away for a moment (unplugged, or its mode is being changed as a
    // full-screen session ends). Qt then has nothing to put a window on, and showNormal() crashes.
    function _hasScreen() { return Qt.application.screens.length > 0 }
    function quitApp() {
        if (_quitting) return
        _quitting = true
        if (window.visibility === Window.FullScreen && _hasScreen())
            window.showNormal()
        Qt.callLater(Qt.quit)
    }

    // Alt+F4 / window close button. Don't let Qt destroy the fullscreen window
    // directly — bounce through quitApp() so we drop out of fullscreen first.
    onClosing: function(close) {
        if (!_quitting && window.visibility === Window.FullScreen) {
            close.accepted = false
            quitApp()
        }
    }

    // Hiding and re-showing the window around a stream session is not symmetric under a shell
    // that hands out exclusive full screen — the Xbox full screen experience on handhelds. The
    // stream window takes that slot for the length of the session and the Qt window's
    // composition binding does not survive it: on return Qt keeps presenting at full rate,
    // exposed, foreground, not cloaked and correctly sized, while nothing reaches the display.
    // It reads as a grey page with perfectly clean logs. That binding belongs to the HWND,
    // which is why show(), raise(), requestActivate() and leaving and re-entering full screen
    // all change nothing — every one of them keeps the same HWND. Rebuilding the native window
    // is what fixes it; measured on an Ally, 03/08/2026. Full-screen path only.
    //
    // NB: showNormal() + showFullScreen() below was called redundant here, on the grounds
    // that recreateNativeWindow() re-applied the visibility itself. ⚠️ That call is gone in
    // this build, so the pair is no longer redundant on that reasoning — it is now the only
    // thing putting the window back into full screen, and it stays.
    //
    // (Measured separately on 29/08: after visible=false → visible=true the window already
    // reports FullScreen, so the pair may still be redundant for a different reason. Not
    // acted on — that measurement was taken on a normal desktop, not under the Xbox shell,
    // which is the only place any of this matters.)
    property int _preStreamVisibility: Window.Windowed

    /*
     * ⚠️ THE ANSWER, 01/09/2026. The diagnostic build that stood here tried curing the grey
     * screen with graphics persistence alone — releasing the window's graphics resources,
     * swap chain included, without touching the HWND — on the theory that the 5.0.0 note
     * ("only a new HWND gets a new swap chain and a fresh binding") had fused two things
     * that nobody had separated.
     *
     * Tested on the Ally, under the Xbox full screen experience, from the installed build:
     * the grey screen came back, identical. And the mechanism itself was not at fault — it
     * had been measured working beforehand (sceneGraphInvalidated 5/5 on hide with
     * persistence off, 0/5 with Qt's default). So the resources are genuinely released and
     * rebuilt, and it changes nothing.
     *
     * That separates the two halves and names the guilty one: what does not survive the
     * shell taking exclusive full screen is bound to the HWND, not to the graphics
     * resources. The demolition stays.
     *
     * setGraphicsPersistence() was written and measured for that experiment and removed in
     * the same release: it had no callers left, and a Qt call kept "in case" is a call
     * nobody can date. It is in the 5.5.0 history if the idea is ever worth reopening.
     *
     * And it no longer runs everywhere. It used to fire on EVERY full-screen exit, including
     * on ordinary desktops where the grey screen never happens. It is now gated on
     * isGamingPostureDevice: this machine is set up for the Xbox experience.
     *
     * ⚠️ Do NOT read this as a fix for the exit trouble on issue #11 — an earlier version of
     * this comment did, and it was wrong twice over. That issue reports a freeze at the START
     * of a stream, and the separate exit symptom @Soladus describes ("the GUI stays in full
     * screen and doesn't switch to windowed") turned up on a 4.5.1 rebuild, which does not
     * contain recreateNativeWindow at all — checked against the tag. Whatever the exit
     * trouble is, this is not the thing causing it.
     *
     * ⚠️ That gate is per DEVICE, not per session, because four measured cases showed the two
     * shells are indistinguishable from inside the process — see the note on the property in
     * systemproperties.h. So on a handheld the rebuild also runs in desktop mode. That is the
     * deliberate direction of the error: a hitch where it was not needed, never a grey screen
     * where it was.
     */
    function hideForStream() {
        _preStreamVisibility = window.visibility
        window.visible = false
    }

    function restoreAfterStream() {
        window.visible = true

        if (_preStreamVisibility === Window.FullScreen && _hasScreen()) {
            // Full-screen path only: this is the only path where the binding is lost.
            if (SystemProperties.isGamingPostureDevice) {
                SystemProperties.recreateNativeWindow()
            }

            window.showNormal()
            // Deferred by one event-loop tick on purpose: applied in the same tick, Qt
            // coalesces the two state changes into one.
            Qt.callLater(function() {
                if (window._hasScreen()) window.showFullScreen()
            })
        }
    }

    id: window
    // compactView (pair and quit from the command line): a small window of fixed size, the
    // size of the one page it holds, with no maximize button (Qt shows none on a fixed-size
    // window, on Windows and KWin alike). 16777215 is Qt's "no maximum".
    readonly property int _compactHeight: compactView && stackView.currentItem
                                          ? Math.max(120, Math.ceil(stackView.currentItem.implicitHeight)) : 200
    width: compactView ? 480 : 1280
    height: compactView ? _compactHeight : 800
    minimumWidth: compactView ? 480 : 560
    minimumHeight: compactView ? _compactHeight : 480
    maximumWidth: compactView ? 480 : 16777215
    maximumHeight: compactView ? _compactHeight : 16777215

    // ── Window size and place, kept between runs ──────────────────────────────
    // The normal (not maximized) size is saved, and the position too where the platform lets
    // an app place its own window (Windows). On Wayland the desktop decides where windows
    // go, so only the size and the maximized state are restored there.
    Settings {
        id: winPrefs
        category: "phasedeskWindow"
        property int w: 0
        property int h: 0
        property int x: 0
        property int y: 0
        property bool hasPos: false
        property bool maximized: false
    }
    readonly property bool _wayland: Qt.platform.pluginName.indexOf("wayland") === 0
    property bool _geometryReady: false
    Timer { id: winSave; interval: 400; onTriggered: window._saveGeometry() }
    onWidthChanged: if (_geometryReady) winSave.restart()
    onHeightChanged: if (_geometryReady) winSave.restart()
    onXChanged: if (_geometryReady) winSave.restart()
    onYChanged: if (_geometryReady) winSave.restart()
    onVisibilityChanged: if (_geometryReady) winSave.restart()
    function _saveGeometry() {
        if (!visible) return    // hidden during a session: nothing to learn from that
        if (sessionChild) return    // a session's own window: the main window's size is not its to keep
        if (compactView) return     // the pair / quit window: its size is its page's, not the app's
        if (visibility === Window.Windowed) {
            winPrefs.w = width; winPrefs.h = height
            if (!_wayland) { winPrefs.x = x; winPrefs.y = y; winPrefs.hasPos = true }
            winPrefs.maximized = false
        } else if (visibility === Window.Maximized) {
            if (!_maximizedToFit) winPrefs.maximized = true
        }
    }
    // The size it would open with does not fit this screen: a 1920 × 1080 laptop at 150 % has
    // room for 1280 × 720, and the window reached below the taskbar. The desktop knows what is
    // free (Wayland does not tell the app), so it opens maximized there. Not remembered as a
    // choice: on a larger screen it is a window again.
    property bool _maximizedToFit: false
    function _tooBigForScreen() {
        var w = winPrefs.w > 0 ? winPrefs.w : width, h = winPrefs.h > 0 ? winPrefs.h : height
        var availW = Screen.desktopAvailableWidth > 0 ? Math.min(Screen.width, Screen.desktopAvailableWidth) : Screen.width
        var availH = Screen.desktopAvailableHeight > 0 ? Math.min(Screen.height, Screen.desktopAvailableHeight) : Screen.height
        return availW > 0 && availH > 0 && (w > availW || h > availH - 32)
    }
    // The saved size, shrunk to fit the screen it opens on; the saved place only if it is
    // still on a screen (a monitor may have been unplugged since).
    function _restoreGeometry() {
        if (winPrefs.w <= 0 || winPrefs.h <= 0) return
        var screens = Qt.application.screens
        var target = null
        if (!_wayland && winPrefs.hasPos) {
            var cx = winPrefs.x + winPrefs.w / 2, cy = winPrefs.y + winPrefs.h / 2
            for (var i = 0; i < screens.length; ++i) {
                var sc = screens[i]
                if (cx >= sc.virtualX && cx < sc.virtualX + sc.width && cy >= sc.virtualY && cy < sc.virtualY + sc.height) { target = sc; break }
            }
        }
        // The window's own screen (attached Screen) when the saved place is not on any screen.
        var ref = target || { width: Screen.width, height: Screen.height, virtualX: Screen.virtualX, virtualY: Screen.virtualY,
                              desktopAvailableWidth: Screen.desktopAvailableWidth, desktopAvailableHeight: Screen.desktopAvailableHeight }
        var maxW = (ref.desktopAvailableWidth > 0 ? Math.min(ref.width, ref.desktopAvailableWidth) : ref.width) - 32
        var maxH = (ref.desktopAvailableHeight > 0 ? Math.min(ref.height, ref.desktopAvailableHeight) : ref.height) - 32
        if (!(maxW > 0) || !(maxH > 0)) { maxW = winPrefs.w; maxH = winPrefs.h }
        width = Math.max(minimumWidth, Math.min(winPrefs.w, maxW))
        height = Math.max(minimumHeight, Math.min(winPrefs.h, maxH))
        if (!_wayland) {
            if (target) { x = winPrefs.x; y = winPrefs.y }
            else if (ref.width > 0) { x = ref.virtualX + (ref.width - width) / 2; y = ref.virtualY + (ref.height - height) / 2 }
        }
    }
    title: "Phase Desk"
    font.family: Theme.family

    // ── Embedded UI fonts (matches StreamTweak) ───────────────────────────────
    FontLoader { source: "qrc:/res/fonts/IBMPlexSans-Regular.ttf" }
    FontLoader { source: "qrc:/res/fonts/IBMPlexSans-Medium.ttf" }
    FontLoader { source: "qrc:/res/fonts/IBMPlexSans-SemiBold.ttf" }
    FontLoader { source: "qrc:/res/fonts/IBMPlexMono-Regular.ttf" }
    FontLoader { source: "qrc:/res/fonts/IBMPlexMono-Medium.ttf" }

    /*
     * ── The palette that used to be declared here ─────────────────────────────
     *
     * Twenty tokens — clrBg, clrBg1…clrBg3, clrBorder, clrText, clrTextDim, clrGreen and the
     * rest — plus a monoFont. Every one of them was read ZERO times, in this file and in every
     * other. They were the original design system, and Theme replaced them; what was left was
     * the definition without a single caller.
     *
     * ⚠️ They did real damage while sitting here doing nothing. AppShell carried seven of them
     * copied out by hand, with a comment saying they were "mirrored from main.qml"; Settings
     * carried the same seven again as _bg2/_border/_text/_textDim/_textMut. So the app had
     * three parallel vocabularies for one palette, and only one of them — Theme — was the one
     * a user's accent could reach. This block was the thing they were all mirroring, and it
     * had already stopped being used.
     *
     * The palette is theme.h. There is no second copy of it anywhere now; keep it that way.
     */

    /*
     * Material's accent, pushed onto the WINDOW.
     *
     * ⚠️ This function has to live here, on the root, and every caller has to go through it.
     * `Material.accent` is an attached property, and which object it attaches to is decided
     * by the *scope* of the code doing the assignment — so the same line written inside a
     * `Connections` block attaches to the Connections object, which is not in the item tree
     * and propagates to nothing. It fails completely silently: the assignment succeeds, the
     * theme never hears about it.
     *
     * That is exactly what happened. Everything the app paints itself followed the new accent
     * while everything the Material style paints — the switches, the TabBar indicator, the
     * sliders — kept the colour the app had started with. Note the TabBar case in particular:
     * the underline under the current tab is drawn by Material's own contentItem
     * (`color: control.Material.accentColor`), not by the per-tab background this app
     * overrides, which is why overriding the backgrounds did not cover it.
     */
    function applyAccentToMaterial() {
        // ink, not accent (7.0.0): what Material paints with it — the tab underline, switches,
        // sliders — are lines on a card, and in Light the raw accent can vanish on white.
        Material.accent = Theme.ink
        Material.primary = Theme.ink
        Material.theme = Theme.light ? Material.Light : Material.Dark
        Material.background = Theme.ground
        // 8.3.0 (#48): what Windows still draws of the frame — the border, the window menu —
        // follows the app's theme instead of Windows'. On the window itself, not through
        // Qt.styleHints.colorScheme: that override hid Windows' own setting from Match System.
        WindowChrome.setDarkFrame(!Theme.light)
    }

    // This function runs prior to creation of the initial StackView item
    function doEarlyInit() {
        // Background and Dark/Light are set with the accent now (7.0.0), so that a theme
        // change reaches Material through the same one place.
        window.applyAccentToMaterial()

        SdlGamepadKeyNavigation.enable()
    }

    // Re-assigned rather than bound: attached properties set from a function are a one-time
    // copy that never hears about a later change.
    Connections {
        target: Theme
        function onChanged() { window.applyAccentToMaterial() }
    }

    // Minimize, maximize and close on the app's floor, with no title bar under them (8.3.0, #48).
    CaptionButtons { }

    Component.onCompleted: {
        // The pair / quit window keeps Windows' own title bar: CaptionButtons would offer a
        // maximize that a fixed-size window has no use for. Shown at its own size, centred on
        // its screen where the app may place its windows (not on Wayland).
        if (compactView) {
            if (!_wayland && Screen.width > 0) {
                x = Screen.virtualX + (Screen.width - width) / 2
                y = Screen.virtualY + (Screen.height - height) / 2
            }
            window.show()
            Qt.callLater(function() {
                stackView.forceActiveFocus()
                var page = stackView.currentItem
                if (page && page.forceActiveFocus) page.forceActiveFocus()
            })
            return
        }

        // Before the window is shown: from here on Windows' caption belongs to the page.
        WindowChrome.attach(window)

        // Honor the GUI mode preference (default on first launch: maximised).
        if (SystemProperties.hasDesktopEnvironment) {
            if (StreamingPreferences.uiDisplayMode === StreamingPreferences.UI_MAXIMIZED) {
                window._restoreGeometry()   // the size it returns to when un-maximized
                window.showMaximized()
            } else if (StreamingPreferences.uiDisplayMode === StreamingPreferences.UI_FULLSCREEN) {
                window.showFullScreen()
            } else {
                // "In a window": the size (and, on Windows, the place) it had last time, and
                // maximized again if it was closed maximized.
                window._maximizedToFit = !winPrefs.maximized && window._tooBigForScreen()
                window._restoreGeometry()
                if (winPrefs.maximized || window._maximizedToFit) window.showMaximized()
                else window.show()
            }
            Qt.callLater(function () { window._geometryReady = true })
        } else {
            window.showFullScreen()
        }

        if (isGuiLaunch) {
            // Display any modal dialogs for configuration warnings
            if (StreamingPreferences.configurationWarnings) {
                // (The "wrong architecture" prompt that opened here on an ARM64 machine was
                //  removed in 6.3.1: it named a build and opened a page of another product.)

                // Hardware acceleration and unmapped gamepads are checked asynchronously
                SystemProperties.hasHardwareAccelerationChanged.connect(hasHardwareAccelerationChanged)
                SystemProperties.unmappedGamepadsChanged.connect(hasUnmappedGamepadsChanged)
            }

            // We still need to load the remaining properties even if config warnings are disabled,
            // since some of them are used by the SettingsView to enable/disable certain options.
            SystemProperties.startAsyncLoad()
        }

        // Drive the activeFocus chain all the way down to the gamepad-driven
        // grid AFTER the window is shown and the StackView has its initial
        // item. Using Qt.callLater avoids a race with Loader instantiation.
        Qt.callLater(function() {
            stackView.forceActiveFocus()
            var top = stackView.currentItem
            if (top && top.forceActiveFocus) top.forceActiveFocus()
        })
    }

    function hasHardwareAccelerationChanged() {
        if (!SystemProperties.hasHardwareAcceleration && StreamingPreferences.videoDecoderSelection !== StreamingPreferences.VDS_FORCE_SOFTWARE) {
            noHwDecoderDialog.open()
        }
    }

    // Controllers are a Compatibility Options matter: without them on, a device that merely
    // looks like one is not worth a dialog.
    Settings { id: pdCompat; category: "phasedesk"; property bool compat: false }
    function hasUnmappedGamepadsChanged() {
        if (pdCompat.compat && SystemProperties.unmappedGamepads) {
            unmappedGamepadDialog.unmappedGamepads = SystemProperties.unmappedGamepads
            unmappedGamepadDialog.open()
        }
    }

    StackView {
        id: stackView
        anchors.fill: parent
        focus: true

        // ── Transitions (7.0.0) ──────────────────────────────────────────────
        // Above AppShell this stack only ever holds the curtains — launch, quit, the CLI ones —
        // and they make their own entrance: the page underneath fades to black, then the curtain
        // rises out of it. A push therefore only keeps that page up for as long as the curtain
        // asks. ⚠️ Read from this property and not from currentItem: the curtain sets it when it
        // is CREATED, i.e. before the push, so nothing depends on whether the StackView has
        // switched currentItem by the time the transition starts.
        property int entranceHoldMs: 0

        pushEnter: Transition {}
        pushExit: Transition {
            PauseAnimation { duration: stackView.entranceHoldMs }
        }
        // Leaving a curtain fades it away over the page it returns to.
        popEnter: Transition {}
        popExit: Transition {
            NumberAnimation {
                property: "opacity"; from: 1; to: 0
                duration: Theme.reduceAnimations ? 0 : 450
                easing.type: Easing.OutCubic
            }
        }
        // One curtain replacing another — a retry, new settings, the next game after a quit —
        // cross-fades in place.
        replaceEnter: Transition {
            NumberAnimation {
                property: "opacity"; from: 0; to: 1
                duration: Theme.reduceAnimations ? 0 : 350
                easing.type: Easing.OutCubic
            }
        }
        replaceExit: Transition {
            NumberAnimation {
                property: "opacity"; from: 1; to: 0
                duration: Theme.reduceAnimations ? 0 : 350
                easing.type: Easing.OutCubic
            }
        }

        Component.onCompleted: {
            // Perform our early initialization before constructing the
            // initial view and pushing it to the StackView.
            doEarlyInit()

            // AppShell is the base; CLI modes layer their segue on top. A session window is
            // only ever its session: it loads none of the main window's pages.
            // The pair / quit window holds only its own page.
            if (!compactView && (!sessionChild || !initialView || initialView.length === 0))
                push("qrc:/gui/PhaseShell.qml")
            if (initialView && initialView.length > 0) {
                push(initialView)
            }
        }

        onCurrentItemChanged: {
            // Ensure focus travels to the next view when going back
            if (currentItem) {
                currentItem.forceActiveFocus()
            }
        }

        // Esc and Back belong to the page (PhaseShell.qml). Moonlight's handlers here asked for a
        // tool bar Phase Desk does not have.

        // ⚠️ No Keys.onMenuPressed (8.0.0). Moonlight opened Settings on an X nobody took, so X
        // opened Settings wherever a page has no use for it (the StreamTweak section) and no
        // prompt said so. Settings is Y, below — the one the status bar prints.

        // This is a keypress we've reserved for letting the
        // SdlGamepadKeyNavigation object tell us to show settings
        // when Menu is consumed by a focused control.
        Keys.onHangupPressed: {
            var item = stackView.currentItem
            if (item && item.openSettings) item.openSettings()
        }
    }

    // This timer keeps us polling for 5 minutes of inactivity
    // to allow the user to work with Moonlight on a second display
    // while dealing with configuration issues. This will ensure
    // machines come online even if the input focus isn't on Moonlight.
    Timer {
        id: inactivityTimer
        interval: 5 * 60000
        onTriggered: {
            if (!active && pollingActive) {
                ComputerManager.stopPollingAsync()
                pollingActive = false
            }
        }
    }

    onVisibleChanged: {
        // Polling is only managed from the window for a normal GUI launch;
        // CLI commands (stream/quit/pair) manage it via the ComputerSeeker.
        if (isGuiLaunch) {
            // When we become invisible while streaming is going on,
            // stop polling immediately.
            if (!visible) {
                inactivityTimer.stop()

                if (pollingActive) {
                    ComputerManager.stopPollingAsync()
                    pollingActive = false
                }
            }
            else if (active) {
                // When we become visible and active again, start polling
                inactivityTimer.stop()

                // Restart polling if it was stopped
                if (pollsComputers && !pollingActive && !SignInLaunch.holding) {
                    ComputerManager.startPolling()
                    pollingActive = true
                }
            }
        }

        // Poll for gamepad input only when the window is in focus
        SdlGamepadKeyNavigation.notifyWindowFocus(visible && active)
    }

    // 8.2.0: started at sign-in, polling waits for the user to pick StreamLight — a host whose
    // NIC wakes on any directed packet would otherwise be woken for someone going to the desktop.
    Connections {
        target: SignInLaunch
        function onHoldingChanged() {
            if (window.pollsComputers && !SignInLaunch.holding && window.visible && window.active && !window.pollingActive) {
                ComputerManager.startPolling()
                window.pollingActive = true
            }
        }
    }

    onActiveChanged: {
        // Polling is only managed from the window for a normal GUI launch;
        // CLI commands (stream/quit/pair) manage it via the ComputerSeeker.
        if (isGuiLaunch) {
            if (active) {
                // Stop the inactivity timer
                inactivityTimer.stop()

                // Restart polling if it was stopped
                if (pollsComputers && !pollingActive && !SignInLaunch.holding) {
                    ComputerManager.startPolling()
                    pollingActive = true
                }
            }
            else {
                // Start the inactivity timer to stop polling
                // if focus does not return within a few minutes.
                inactivityTimer.restart()
            }
        }

        // Poll for gamepad input only when the window is in focus
        SdlGamepadKeyNavigation.notifyWindowFocus(visible && active)
    }

    // Keyboard shortcuts preserved from the old toolbar
    Shortcut {
        sequence: StandardKey.Preferences
        onActivated: {
            var item = stackView.currentItem
            if (item && item.openSettings) item.openSettings()
        }
    }

    // sequences, not sequence: since Qt 6.12 New and HelpContents carry a second binding (the
    // dedicated New and Help keys), and sequence binds only the first and warns about the rest.
    Shortcut {
        sequences: [ StandardKey.New ]
        onActivated: {
            var item = stackView.currentItem
            if (item && item.openAddPc) item.openAddPc()
        }
    }

    ErrorMessageDialog {
        id: noHwDecoderDialog
        headerText: qsTr("Hardware Decoding")
        text: qsTr("No functioning hardware accelerated video decoder was detected by Phase Desk. " +
                   "Your streaming performance may be severely degraded in this configuration.")
    }

    ErrorMessageDialog {
        id: xWaylandDialog
        headerText: qsTr("Display Server")
        text: qsTr("Phase Desk is running under XWayland, where hardware video decoding does not work and sessions may stutter. " +
                   "It is meant to run natively on Wayland: remove any QT_QPA_PLATFORM=xcb setting and start it again.")
    }

    ErrorMessageDialog {
        id: unmappedGamepadDialog
        headerText: qsTr("Unrecognized Controller")
        property string unmappedGamepads : ""
        text: qsTr("Phase Desk detected controllers without a mapping:") + "\n" + unmappedGamepads
    }

    // HACK: This belongs in StreamSegue but keeping a dialog around after the parent
    // dies can trigger bugs in Qt 5.12 that cause the app to crash. For now, we will
    // host this dialog in a QML component that is never destroyed.
    //
    // To repro: Start a stream, cut the network connection to trigger the "Connection
    // terminated" dialog, wait until the app grid times out back to the PC grid, then
    // try to dismiss the dialog.
    ErrorMessageDialog {
        id: streamSegueErrorDialog
        headerText: qsTr("Session Error")

        property bool quitAfter: false

        onClosed: {
            if (quitAfter) {
                quitApp()
            }

            // StreamSegue assumes its dialog will be re-created each time we
            // start streaming, so fake it by wiping out the text each time.
            text = ""
        }
    }

}
