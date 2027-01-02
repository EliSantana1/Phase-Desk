import QtQuick
import QtQuick.Controls
import QtCore
import StreamingPreferences 1.0
import ComputerManager 1.0
import SystemProperties 1.0
import ShortcutManager 1.0
import Theme 1.0
import UiSound 1.0
import SignInLaunch 1.0
import LogsAndCache 1.0
import AppUpdate 1.0
import WindowScale 1.0
import WindowChrome 1.0

// Phase Desk: the Settings screen. Every row writes straight to the same settings objects
// StreamLight's own screen used (StreamingPreferences, Theme, UiSound, ShortcutManager).
Rectangle {
    id: root
    color: c.floor
    focus: true

    // Set by AppShell's loader (kept so the loader's assignments stay valid).
    property var appShell: null
    property var activeProfileOverride: null
    property string activeProfileName: ""
    property var hostModel: null
    property string hostName: ""
    property int hostIndex: -1

    property string tab: "Display"
    property bool compatView: false

    Keys.onEscapePressed: goHome()
    // The shortcut as Settings, Shortcuts has it now; nothing where it is switched off.
    function withKeys(text, action) {
        const keys = root.kbRev >= 0 ? ShortcutManager.bindingText(action) : ""
        return keys !== "" ? text + " " + qsTr("%1 switches it during a session").arg(keys) : text
    }
    function goHome() { if (appShell) appShell.closeSettings() }

    readonly property var c: PdC

    Settings {
        id: pd
        category: "phasedesk"
        property bool compat: false
        property bool virtualDisplay: true
    }

    function save() { StreamingPreferences.save() }

    // ── Controls ────────────────────────────────────────────────────────────────────────
    component PSwitch: Rectangle {
        id: sw
        property bool checked: false
        property bool enabledState: true
        signal toggled(bool value)
        width: 44; height: 24; radius: 12
        opacity: enabledState ? 1 : 0.45
        color: checked ? c.accent : c.control
        Rectangle { x: sw.checked ? 23 : 3; y: 3; width: 18; height: 18; radius: 9; color: c.textOnAccent; Behavior on x { NumberAnimation { duration: 120 } } }
        MouseArea { anchors.fill: parent; enabled: sw.enabledState; cursorShape: Qt.ArrowCursor; onClicked: sw.toggled(!sw.checked) }
        Accessible.role: Accessible.CheckBox
        Accessible.checked: checked
    }

    component PSeg: Rectangle {
        id: seg
        property var options: []        // [{ t, v }]
        property var value
        signal picked(var v)
        height: 36; width: segRow.width + 2; radius: 4
        color: c.card; border.color: c.control; border.width: 1; clip: true
        Row {
            id: segRow; x: 1; y: 1
            Repeater {
                model: seg.options
                delegate: Rectangle {
                    height: 34; width: st.implicitWidth + 24
                    color: modelData.v === seg.value ? c.accent : c.card
                    Rectangle { visible: index > 0; width: 1; height: parent.height; color: c.line }
                    Text { id: st; anchors.centerIn: parent; text: modelData.t; font.family: c.sans; font.pixelSize: 13
                           color: modelData.v === seg.value ? c.textOnAccent : c.text }
                    MouseArea { anchors.fill: parent; cursorShape: Qt.ArrowCursor; onClicked: seg.picked(modelData.v) }
                }
            }
        }
    }

    // The app's one drop-down (PdDrop.qml), so a fix to it reaches every screen.
    component PDrop: PdDrop { }

    component PBtn: Rectangle {
        id: pb
        property string text: ""
        property bool primary: false
        signal clicked()
        height: 34; width: pbT.implicitWidth + 24; radius: 4
        color: primary ? c.accent : c.card
        border.width: primary ? 0 : 1; border.color: pbMa.containsMouse ? c.text : c.control
        Text { id: pbT; anchors.centerIn: parent; text: pb.text; font.family: c.sans; font.pixelSize: 13; font.weight: Font.Medium; color: pb.primary ? c.textOnAccent : c.text }
        MouseArea { id: pbMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor; onClicked: pb.clicked() }
    }

    // A settings row: label and description on the left, the control on the right.
    component SRow: Item {
        id: sr
        property string label: ""
        property string desc: ""
        property bool extra: false
        property bool first: false
        default property alias control: slot.data
        width: parent ? parent.width : 0
        // In a narrow window the control moves under the text instead of squeezing it.
        readonly property bool stacked: width - slot.width - 48 < 220
        height: stacked ? txt.implicitHeight + slot.height + 34 : Math.max(52, txt.implicitHeight + 24)
        Rectangle { visible: !sr.first; width: parent.width; height: 1; color: c.lineSoft }
        Column {
            id: txt
            x: 16
            y: sr.stacked ? 12 : (sr.height - implicitHeight) / 2
            width: sr.stacked ? sr.width - 32 : sr.width - slot.width - 48
            spacing: 2
            Row {
                spacing: 8
                width: parent.width
                Text { id: lblT; text: sr.label; font.family: c.sans; font.pixelSize: 14; color: c.text
                       width: Math.min(implicitWidth, parent.width - (sr.extra ? exBadge.width + 8 : 0)); wrapMode: Text.WordWrap }
                Rectangle { id: exBadge; visible: sr.extra; height: 18; width: exT.implicitWidth + 12; radius: 3; color: c.accentSoft; border.color: c.accentLine; border.width: 1
                    anchors.verticalCenter: parent.verticalCenter
                    Text { id: exT; anchors.centerIn: parent; text: qsTr("Additional"); font.family: c.sans; font.pixelSize: 11; font.weight: Font.Medium; color: c.accentText } }
            }
            Text { visible: sr.desc !== ""; width: parent.width; text: sr.desc; wrapMode: Text.WordWrap; font.family: c.sans; font.pixelSize: 13; color: c.text3; lineHeight: 1.15 }
        }
        Item {
            id: slot
            x: sr.stacked ? 16 : sr.width - width - 16
            y: sr.stacked ? txt.y + txt.implicitHeight + 10 : (sr.height - height) / 2
            width: childrenRect.width; height: childrenRect.height
        }
    }

    component SSection: Column {
        id: ss
        property string title: ""
        default property alias rows: box.data
        width: parent ? parent.width : 0
        spacing: 10
        Text { text: ss.title.toUpperCase(); font.family: c.sans; font.pixelSize: 13; font.weight: Font.DemiBold; font.letterSpacing: 1; color: c.text3 }
        Rectangle {
            width: parent.width; height: box.implicitHeight; radius: 6
            color: c.card; border.color: c.line; border.width: 1
            Column { id: box; width: parent.width }
        }
    }

    // ── Header ──────────────────────────────────────────────────────────────────────────
    Rectangle {
        id: header
        anchors { left: parent.left; right: parent.right; top: parent.top }
        height: 56; color: c.header; z: 5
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
                model: [{ t: qsTr("Computers"), on: false }, { t: qsTr("Settings"), on: true }]
                delegate: Rectangle {
                    height: 38; width: navT.implicitWidth + 28; radius: 4
                    color: modelData.on ? c.chip : (navMa.containsMouse ? c.lineSoft : "transparent")
                    Text { id: navT; anchors.centerIn: parent; text: modelData.t; font.family: c.sans; font.pixelSize: 15; font.weight: modelData.on ? Font.Medium : Font.Normal; color: modelData.on ? c.text : c.text2 }
                    MouseArea { id: navMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor; onClicked: if (!modelData.on) root.goHome() }
                }
            }
        }
    }

    readonly property var tabs: ["Display", "Video", "Audio", "Input Devices", "Shortcuts", "Network", "Session",
                                 "Appearance", "Statistics Overlay", "About"]
    readonly property bool narrow: width < 760

    // ── Side bar ────────────────────────────────────────────────────────────────────────
    Column {
        id: side
        visible: !root.narrow
        x: 24; y: header.height + 20
        width: 200
        spacing: 2
        Text { text: qsTr("Settings"); font.family: c.sans; font.pixelSize: 22; font.weight: Font.Medium; color: c.text; bottomPadding: 10 }
        Repeater {
            model: root.tabs
            delegate: Rectangle {
                width: side.width; height: 38; radius: 4
                readonly property bool on: !root.compatView ? root.tab === modelData : modelData === "About"
                color: on ? c.chip : (tm.containsMouse ? c.lineSoft : "transparent")
                Text { anchors.verticalCenter: parent.verticalCenter; x: 12; text: qsTr(modelData); font.family: c.sans; font.pixelSize: 14
                       font.weight: parent.on ? Font.Medium : Font.Normal; color: parent.on ? c.text : c.text2 }
                MouseArea { id: tm; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor
                    onClicked: { root.tab = modelData; root.compatView = false; content.contentY = 0 } }
            }
        }
    }

    // ── Content ─────────────────────────────────────────────────────────────────────────
    Flickable {
        id: content
        anchors { left: root.narrow ? parent.left : side.right; leftMargin: root.narrow ? 16 : 28
                  right: parent.right; rightMargin: 4
                  top: header.bottom; bottom: parent.bottom }
        contentHeight: pageCol.implicitHeight + 40
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: PdScrollBar { handleColor: c.controlHigh }

        Column {
            id: pageCol
            y: 20; width: content.width - (root.narrow ? 12 : 20)
            spacing: 22

            PDrop {
                visible: root.narrow
                width: parent.width
                options: root.tabs.map(function (t) { return { t: t, v: t } })
                value: root.tab
                onPicked: function (v) { root.tab = v; root.compatView = false }
            }

            Text {
                text: root.compatView ? qsTr("Compatibility Options") : qsTr(root.tab)
                font.family: c.sans; font.pixelSize: 20; font.weight: Font.Medium; color: c.text
            }

            Loader {
                width: parent.width
                sourceComponent: root.compatView ? compatPage : ({
                    "Display": displayPage, "Video": videoPage, "Audio": audioPage, "Input Devices": inputPage,
                    "Shortcuts": shortcutsPage, "Network": networkPage, "Session": sessionPage,
                    "Appearance": appearancePage, "Statistics Overlay": overlayPage, "About": aboutPage
                })[root.tab]
            }
        }
    }

    // ── Pages ───────────────────────────────────────────────────────────────────────────
    readonly property size _native: StreamingPreferences.screenNativeSize()
    function screenW() { return _native.width }
    function screenH() { return _native.height }
    property int screenHz: 60
    function effW() { return StreamingPreferences.matchScreenResolution ? screenW() : StreamingPreferences.width }
    function effH() { return StreamingPreferences.matchScreenResolution ? screenH() : StreamingPreferences.height }
    function effFps() { return StreamingPreferences.matchScreenRefresh ? screenHz : StreamingPreferences.fps }
    function effectiveKbps() {
        if (!StreamingPreferences.autoAdjustBitrate) return StreamingPreferences.bitrateKbps
        // PyroWave has its own default (and ceiling): it needs hundreds of Mbps.
        return StreamingPreferences.videoCodecConfig === StreamingPreferences.VCC_FORCE_PYROWAVE
               ? StreamingPreferences.getDefaultPyroWaveBitrate(effW(), effH(), effFps(), StreamingPreferences.enableYUV444, StreamingPreferences.enableHdr)
               : StreamingPreferences.getDefaultBitrate(effW(), effH(), effFps(), StreamingPreferences.enableYUV444)
    }
    Component.onCompleted: screenHz = StreamingPreferences.screenMaxRefresh()
    function setResolution(v) {
        if (v === "match") {
            StreamingPreferences.matchScreenResolution = true
            StreamingPreferences.width = screenW(); StreamingPreferences.height = screenH()
        } else {
            var p = v.split("x")
            StreamingPreferences.matchScreenResolution = false
            StreamingPreferences.width = parseInt(p[0]); StreamingPreferences.height = parseInt(p[1])
        }
        if (StreamingPreferences.autoAdjustBitrate)
            StreamingPreferences.bitrateKbps = effectiveKbps()
        save()
    }
    function setFps(f) {
        if (f === 0) {
            StreamingPreferences.matchScreenRefresh = true
            StreamingPreferences.fps = screenHz
        } else {
            StreamingPreferences.matchScreenRefresh = false
            StreamingPreferences.fps = f
        }
        if (StreamingPreferences.autoAdjustBitrate)
            StreamingPreferences.bitrateKbps = effectiveKbps()
        save()
    }

    Component {
        id: displayPage
        Column {
            width: parent ? parent.width : 0; spacing: 22
            SSection {
                title: qsTr("Stream")
                SRow { first: true; label: qsTr("Resolution"); desc: qsTr("Match this screen follows the screen the app is on")
                    PDrop {
                        readonly property string cur: StreamingPreferences.matchScreenResolution ? "match"
                                                      : StreamingPreferences.width + "x" + StreamingPreferences.height
                        options: {
                            var me = root.screenW() + "x" + root.screenH()
                            var l = [{ t: qsTr("Match this screen (%1 × %2)").arg(root.screenW()).arg(root.screenH()), v: "match" }]
                            var std = ["3840x2160", "2560x1600", "2560x1440", "1920x1200", "1920x1080", "1280x720"]
                            for (var i = 0; i < std.length; ++i) l.push({ t: std[i].replace("x", " × "), v: std[i] })
                            var found = false; for (var j = 0; j < l.length; ++j) if (l[j].v === cur) found = true
                            if (!found) l.push({ t: qsTr("Custom (%1)").arg(cur.replace("x", " × ")), v: cur })
                            return l
                        }
                        value: cur
                        onPicked: function (v) { root.setResolution(v) }
                    }
                }
                SRow { label: qsTr("Frame rate"); desc: qsTr("Match this screen uses its highest refresh rate")
                    PDrop {
                        readonly property int maxHz: root.screenHz
                        options: {
                            var l = [{ t: qsTr("Match this screen (%1 fps)").arg(maxHz), v: 0 }], r = [30, 60, 90, 120, 144, 165, 240]
                            for (var i = 0; i < r.length; ++i) l.push({ t: r[i] + " fps", v: r[i] })
                            if (!StreamingPreferences.matchScreenRefresh && r.indexOf(StreamingPreferences.fps) < 0)
                                l.push({ t: StreamingPreferences.fps + " fps", v: StreamingPreferences.fps })
                            return l
                        }
                        value: StreamingPreferences.matchScreenRefresh ? 0 : StreamingPreferences.fps
                        onPicked: function (v) { root.setFps(v) }
                    }
                }
                SRow { label: qsTr("Window mode"); desc: qsTr("Full screen gives the best performance")
                    PDrop {
                        options: [{ t: qsTr("Full screen"), v: StreamingPreferences.WM_FULLSCREEN },
                                  { t: qsTr("Borderless window"), v: StreamingPreferences.WM_FULLSCREEN_DESKTOP },
                                  { t: qsTr("Window"), v: StreamingPreferences.WM_WINDOWED }]
                        value: StreamingPreferences.windowMode
                        onPicked: function (v) { StreamingPreferences.windowMode = v; root.save() }
                    }
                }
            }
            SSection {
                title: qsTr("Virtual Display")
                SRow { first: true; label: qsTr("Virtual display"); desc: qsTr("Adds a Virtual Display button to each computer whose host can create one. It creates a display on the host with the resolution set above")
                    PSwitch { checked: pd.virtualDisplay; onToggled: function (v) { pd.virtualDisplay = v } } }
                SRow {
                    id: hostScaleRow
                    // The system's scaling for this screen, as its display settings show it, and the
                    // value a host gets for it (the nearest scale Windows offers).
                    WindowScale { id: winScale; window: hostScaleRow.Window.window }
                    readonly property int screenScale: winScale.percent
                    readonly property int matched: StreamingPreferences.nearestHostScale(screenScale / 100.0)
                    readonly property bool offStep: !StreamingPreferences.isHostScaleValue(screenScale)
                    label: qsTr("Host scaling")
                    desc: qsTr("Scaling of the display the host creates for a Virtual Display or Remote Monitor window. Match this screen uses the scaling of the screen the window opens on. Applies from the next connection, on hosts that support it (Phase Desk Host); others use their own setting")
                          + (offStep && StreamingPreferences.hostScale === StreamingPreferences.HS_MATCH
                             ? "\n" + qsTr("This screen is at %1%, which is not a scale Windows offers. The host is set to %2%, the nearest one.").arg(screenScale).arg(matched) : "")
                    PDrop {
                        options: {
                            var m = hostScaleRow.offStep ? qsTr("Match this screen (%1% → %2%)").arg(hostScaleRow.screenScale).arg(hostScaleRow.matched)
                                                         : qsTr("Match this screen (%1%)").arg(hostScaleRow.matched)
                            var l = [{ t: m, v: StreamingPreferences.HS_MATCH }]
                            var p = StreamingPreferences.hostScaleValues()
                            for (var i = 0; i < p.length; ++i) l.push({ t: p[i] + "%", v: p[i] })
                            l.push({ t: qsTr("Host's own setting"), v: StreamingPreferences.HS_HOST })
                            return l
                        }
                        value: StreamingPreferences.hostScale
                        onPicked: function (v) { StreamingPreferences.hostScale = v; root.save() }
                    }
                }
            }
            SSection {
                title: qsTr("Smoothness")
                SRow { first: true; label: qsTr("V-Sync"); desc: qsTr("Off lowers latency but may cause tearing")
                    PSwitch { checked: StreamingPreferences.enableVsync; onToggled: function (v) { StreamingPreferences.enableVsync = v; root.save() } } }
                SRow { label: qsTr("Frame pacing"); desc: qsTr("Spaces frames out evenly. Needs V-Sync")
                    PSwitch { checked: StreamingPreferences.framePacingMode === StreamingPreferences.FP_ON
                              onToggled: function (v) { StreamingPreferences.framePacingMode = v ? StreamingPreferences.FP_ON : StreamingPreferences.FP_OFF; root.save() } } }
                SRow { label: qsTr("Fractional V-Sync (experimental)"); desc: qsTr("Shows each frame for a whole number of refreshes, e.g. 60 fps on a 120 Hz screen")
                    PSwitch { checked: StreamingPreferences.fractionalVsync; onToggled: function (v) { StreamingPreferences.fractionalVsync = v; root.save() } } }
                SRow { label: qsTr("Variable refresh rate (experimental)"); desc: qsTr("For screens with VRR. Needs V-Sync")
                    PSwitch { checked: StreamingPreferences.enableVrr; onToggled: function (v) { StreamingPreferences.enableVrr = v; root.save() } } }
                SRow { visible: StreamingPreferences.enableVrr; label: qsTr("VRR timing"); desc: qsTr("Latency against smoothness")
                    PSeg { options: [{ t: qsTr("Low latency"), v: StreamingPreferences.VLM_LOW_LATENCY }, { t: qsTr("Balanced"), v: StreamingPreferences.VLM_BALANCED_TARGET }, { t: qsTr("Smooth"), v: StreamingPreferences.VLM_SMOOTH }]
                           value: StreamingPreferences.vrrLatencyMode; onPicked: function (v) { StreamingPreferences.vrrLatencyMode = v; root.save() } } }
                SRow { visible: StreamingPreferences.enableVrr; label: qsTr("Reduce judder"); desc: qsTr("Evens out uneven frame timing")
                    PSwitch { checked: StreamingPreferences.smoothVrrFrameTiming; onToggled: function (v) { StreamingPreferences.smoothVrrFrameTiming = v; root.save() } } }
            }
        }
    }

    Component {
        id: videoPage
        Column {
            width: parent ? parent.width : 0; spacing: 22
            SSection {
                title: qsTr("Picture")
                SRow { first: true; label: qsTr("Video codec")
                       // Automatic: what each computer's first stream found (backend/codectest.h).
                       // Read when the page opens; a stream that decides meanwhile shows next time.
                       readonly property string codecResults: ComputerManager.codecTestSummary()
                       desc: StreamingPreferences.videoCodecConfig === StreamingPreferences.VCC_FORCE_PYROWAVE
                             ? qsTr("PyroWave Link Test, in each computer's … menu, finds the best bandwidth for it")
                             : StreamingPreferences.videoCodecConfig === StreamingPreferences.VCC_AUTO
                               ? qsTr("Automatic tests each computer on its first stream and keeps the newest codec it keeps up with. Test Codecs Again, in each computer's … menu, starts over.")
                                 + (codecResults !== "" ? "\n" + codecResults : "")
                               : qsTr("Automatic picks the best one both sides support")
                    PDrop {
                        options: {
                            var l = [{ t: qsTr("Automatic"), v: StreamingPreferences.VCC_AUTO }, { t: "H.264", v: StreamingPreferences.VCC_FORCE_H264 },
                                     { t: "HEVC (H.265)", v: StreamingPreferences.VCC_FORCE_HEVC }, { t: "AV1", v: StreamingPreferences.VCC_FORCE_AV1 }]
                            if (SystemProperties.hasPyroWave) l.push({ t: qsTr("PyroWave (wired networks only)"), v: StreamingPreferences.VCC_FORCE_PYROWAVE })
                            return l
                        }
                        value: StreamingPreferences.videoCodecConfig
                        onPicked: function (v) {
                            if (v === StreamingPreferences.videoCodecConfig) return
                            var wasPw = StreamingPreferences.videoCodecConfig === StreamingPreferences.VCC_FORCE_PYROWAVE
                            var isPw = v === StreamingPreferences.VCC_FORCE_PYROWAVE
                            root.save()     // keeps the bandwidth of the codec being left
                            StreamingPreferences.videoCodecConfig = v
                            // Each codec has its own bandwidth: the one it had last time, or on its
                            // first use, the recommended one for this resolution and frame rate.
                            if (!StreamingPreferences.restoreCodecBitrate(v)) {
                                var a = StreamingPreferences.autoAdjustBitrate
                                StreamingPreferences.autoAdjustBitrate = true
                                StreamingPreferences.bitrateKbps = root.effectiveKbps()
                                StreamingPreferences.autoAdjustBitrate = a
                            } else if (StreamingPreferences.autoAdjustBitrate) {
                                StreamingPreferences.bitrateKbps = root.effectiveKbps()
                            }
                            var maxKbps = StreamingPreferences.getMaxBitrate(v)
                            if (StreamingPreferences.bitrateKbps > maxKbps) StreamingPreferences.bitrateKbps = maxKbps
                            root.save()
                            if (isPw && !wasPw) pyroWaveNotice.open()
                        }
                    }
                }
                SRow { label: qsTr("HDR"); desc: qsTr("Needs an HDR screen here and on the host")
                    PSwitch { checked: StreamingPreferences.enableHdr; onToggled: function (v) { StreamingPreferences.enableHdr = v; root.save() } } }
                SRow { label: qsTr("YUV 4:4:4 (experimental)"); desc: qsTr("Sharper text and fine lines; uses more bandwidth")
                    PSwitch { checked: StreamingPreferences.enableYUV444; onToggled: function (v) { StreamingPreferences.enableYUV444 = v; root.save() } } }
            }
            SSection {
                title: qsTr("Bandwidth")
                SRow { first: true; label: qsTr("Bandwidth"); desc: qsTr("Above 150 Mbps needs a wired network")
                    Row {
                        spacing: 12
                        Slider {
                            id: br; width: 260; from: 1; to: Math.round(StreamingPreferences.getMaxBitrate(StreamingPreferences.videoCodecConfig) / 1000); stepSize: 1
                            value: Math.round(root.effectiveKbps() / 1000)
                            onMoved: { StreamingPreferences.bitrateKbps = Math.round(value) * 1000; StreamingPreferences.autoAdjustBitrate = false; root.save() }
                        }
                        Text { width: 76; horizontalAlignment: Text.AlignRight; anchors.verticalCenter: parent.verticalCenter
                               text: Math.round(br.value) + " Mbps"; font.family: c.mono; font.pixelSize: 13; color: c.text2 }
                    }
                }
                SRow { label: qsTr("Set bandwidth automatically"); desc: qsTr("Picks the bandwidth from the resolution and frame rate. Moving the slider turns this off")
                    PSwitch { checked: StreamingPreferences.autoAdjustBitrate
                              onToggled: function (v) { StreamingPreferences.autoAdjustBitrate = v; if (v) StreamingPreferences.bitrateKbps = root.effectiveKbps(); root.save() } } }
            }
            SSection {
                title: qsTr("Decoding")
                SRow { first: true; label: qsTr("Video decoder"); desc: qsTr("Hardware decoding uses less power")
                    PDrop { options: [{ t: qsTr("Automatic"), v: StreamingPreferences.VDS_AUTO }, { t: qsTr("Hardware only"), v: StreamingPreferences.VDS_FORCE_HARDWARE }, { t: qsTr("Software only"), v: StreamingPreferences.VDS_FORCE_SOFTWARE }]
                            value: StreamingPreferences.videoDecoderSelection; onPicked: function (v) { StreamingPreferences.videoDecoderSelection = v; root.save() } } }
            }
        }
    }

    Component {
        id: audioPage
        Column {
            width: parent ? parent.width : 0; spacing: 22
            SSection {
                title: qsTr("Sound")
                SRow { first: true; label: qsTr("Speaker setup")
                    PSeg { options: [{ t: qsTr("Stereo"), v: StreamingPreferences.AC_STEREO }, { t: qsTr("5.1 surround"), v: StreamingPreferences.AC_51_SURROUND }, { t: qsTr("7.1 surround"), v: StreamingPreferences.AC_71_SURROUND }]
                           value: StreamingPreferences.audioConfig; onPicked: function (v) { StreamingPreferences.audioConfig = v; root.save() } } }
                SRow { label: qsTr("Mute the host's speakers during a session"); desc: qsTr("Sound plays on this computer only")
                    PSwitch { checked: !StreamingPreferences.playAudioOnHost; onToggled: function (v) { StreamingPreferences.playAudioOnHost = !v; root.save() } } }
                SRow { label: qsTr("Mute when this window is in the background")
                    PSwitch { checked: StreamingPreferences.muteOnFocusLoss; onToggled: function (v) { StreamingPreferences.muteOnFocusLoss = v; root.save() } } }
            }
        }
    }

    Component {
        id: inputPage
        Column {
            width: parent ? parent.width : 0; spacing: 22
            SSection {
                title: qsTr("Mouse and Keyboard")
                SRow { first: true; label: qsTr("Remote desktop mouse mode"); desc: root.withKeys(qsTr("The pointer moves freely in and out of the session window. Touchpads work best with it on."), ShortcutManager.KB_MOUSEMODE)
                    PSwitch { checked: StreamingPreferences.absoluteMouseMode; onToggled: function (v) { StreamingPreferences.absoluteMouseMode = v; root.save() } } }
                SRow { visible: StreamingPreferences.absoluteMouseMode; label: qsTr("Show this computer's cursor"); desc: root.withKeys(qsTr("In remote desktop mouse mode, this computer's pointer shows over the session as well as the host's."), ShortcutManager.KB_CURSORHIDE)
                    PSwitch { checked: StreamingPreferences.showLocalCursor; onToggled: function (v) { StreamingPreferences.showLocalCursor = v; root.save() } } }
                SRow { visible: StreamingPreferences.absoluteMouseMode; label: qsTr("Capture the mouse automatically when an app takes control of the pointer"); desc: qsTr("When an app on the host takes over the pointer, the mouse switches to captured mode, and back to remote desktop mode when the app shows its pointer again (menus, the desktop). Needs a Phase Desk host. The session menu changes it too")
                    PSwitch { checked: StreamingPreferences.autoCaptureMouse; onToggled: function (v) { StreamingPreferences.autoCaptureMouse = v; root.save() } } }
                SRow { label: qsTr("Keep the pointer inside the window"); desc: qsTr("So it can't slide onto another screen at the edge of the remote desktop. The session menu and its shortcut change it too")
                    PSeg { options: [{ t: qsTr("In full screen"), v: StreamingPreferences.PLM_AUTO }, { t: qsTr("Always"), v: StreamingPreferences.PLM_ALWAYS }, { t: qsTr("Never"), v: StreamingPreferences.PLM_NEVER }]
                           value: StreamingPreferences.pointerLockMode; onPicked: function (v) { StreamingPreferences.pointerLockMode = v; root.save() } } }
                SRow { label: qsTr("Swap left and right mouse buttons")
                    PSwitch { checked: StreamingPreferences.swapMouseButtons; onToggled: function (v) { StreamingPreferences.swapMouseButtons = v; root.save() } } }
                SRow { label: qsTr("Reverse scroll direction")
                    PSwitch { checked: StreamingPreferences.reverseScrollDirection; onToggled: function (v) { StreamingPreferences.reverseScrollDirection = v; root.save() } } }
                SRow { label: qsTr("Send system shortcuts to the host"); desc: qsTr("Alt+Tab, the Super (Windows) key and similar. Ctrl+Alt+Del always stays on this computer")
                    PDrop { options: [{ t: qsTr("In full screen only"), v: StreamingPreferences.CSK_FULLSCREEN }, { t: qsTr("Always"), v: StreamingPreferences.CSK_ALWAYS }, { t: qsTr("Never"), v: StreamingPreferences.CSK_OFF }]
                            value: StreamingPreferences.captureSysKeysMode; onPicked: function (v) { StreamingPreferences.captureSysKeysMode = v; root.save() } } }
            }
            SSection {
                title: qsTr("Touch")
                SRow { first: true; label: qsTr("Use touchscreen as a trackpad"); desc: qsTr("Off: touch and pen reach the host directly")
                    PSwitch { checked: !StreamingPreferences.absoluteTouchMode; onToggled: function (v) { StreamingPreferences.absoluteTouchMode = !v; root.save() } } }
            }
            SSection {
                visible: pd.compat
                title: qsTr("Controllers")
                SRow { first: true; extra: true; label: qsTr("Swap A/B and X/Y buttons")
                    PSwitch { checked: StreamingPreferences.swapFaceButtons; onToggled: function (v) { StreamingPreferences.swapFaceButtons = v; root.save() } } }
                SRow { extra: true; label: qsTr("Keep controller 1 always connected"); desc: qsTr("For host apps that need a controller present")
                    PSwitch { checked: !StreamingPreferences.multiController; onToggled: function (v) { StreamingPreferences.multiController = !v; root.save() } } }
                SRow { extra: true; label: qsTr("Use a controller as a mouse"); desc: qsTr("Hold Start to switch")
                    PSwitch { checked: StreamingPreferences.gamepadMouse; onToggled: function (v) { StreamingPreferences.gamepadMouse = v; root.save() } } }
                SRow { extra: true; label: qsTr("Read controller input in the background"); desc: qsTr("Also when this window is not focused")
                    PSwitch { checked: StreamingPreferences.backgroundGamepad; onToggled: function (v) { StreamingPreferences.backgroundGamepad = v; root.save() } } }
            }
        }
    }

    property int kbRev: 0
    // Remote-desktop wording for the shortcut actions StreamLight names.
    readonly property var actionNames: ({
        "Quit session": qsTr("End session"),
        "Pause session": qsTr("Disconnect"),
        "Ungrab keyboard / mouse": qsTr("Release mouse and keyboard"),
        "Toggle fullscreen": qsTr("Full screen on or off"),
        "Toggle performance overlay": qsTr("Statistics overlay"),
        "Toggle mouse mode": qsTr("Switch mouse mode"),
        "Show / hide cursor": qsTr("Show or hide the pointer"),
        "Minimize window": qsTr("Minimize the session"),
        "Paste clipboard text to host": qsTr("Type clipboard text on the host"),
        "Lock pointer to window region": qsTr("Keep the pointer inside the window"),
        "Open stream settings": qsTr("Session menu")
    })
    function actionName(n) { return actionNames[n] !== undefined ? actionNames[n] : qsTr(n) }
    Connections { target: ShortcutManager; ignoreUnknownSignals: true; function onChanged() { root.kbRev++ } }

    Component {
        id: shortcutsPage
        Column {
            width: parent ? parent.width : 0; spacing: 22
            SSection {
                title: qsTr("Keyboard")
                Repeater {
                    model: { root.kbRev; return ShortcutManager.keyboardModel() }
                    delegate: SRow {
                        first: index === 0
                        label: root.actionName(modelData.name)
                        desc: (ShortcutManager.modifierLabel(modelData.modifiers) + " + " + modelData.label)
                        Row { spacing: 8
                            PBtn { text: qsTr("Change"); onClicked: { kbCapture.action = modelData.action; kbCapture.actionName = root.actionName(modelData.name); kbCapture.open() } }
                            PBtn { text: qsTr("Reset"); onClicked: { ShortcutManager.resetKeyboard(modelData.action); root.kbRev++ } } }
                    }
                }
            }
            SSection {
                visible: pd.compat
                title: qsTr("Controller")
                Repeater {
                    model: { root.kbRev; return pd.compat ? ShortcutManager.gamepadModel() : [] }
                    delegate: SRow {
                        first: index === 0; extra: true
                        label: root.actionName(modelData.name)
                        desc: { var d = ShortcutManager.describeGamepadMask(modelData.mask); var s = []; for (var i = 0; i < d.length; ++i) s.push(d[i].label || d[i].name || d[i]); return s.join(" + ") }
                        Row { spacing: 8
                            PBtn { text: qsTr("Change"); onClicked: padCapture.openFor(modelData.action, root.actionName(modelData.name), modelData.mask) }
                            PBtn { text: qsTr("Reset"); onClicked: { ShortcutManager.resetGamepad(modelData.action); root.kbRev++ } } }
                    }
                }
            }
        }
    }

    Component {
        id: networkPage
        Column {
            width: parent ? parent.width : 0; spacing: 22
            SSection {
                title: qsTr("Finding Computers")
                SRow { first: true; label: qsTr("Find computers on this network automatically")
                    PSwitch { checked: StreamingPreferences.enableMdns; onToggled: function (v) { StreamingPreferences.enableMdns = v; root.save() } } }
                SRow { label: qsTr("Detect blocked connections"); desc: qsTr("When a connection fails, checks the ports a session needs against a public test server on the internet")
                    PSwitch { checked: StreamingPreferences.detectNetworkBlocking; onToggled: function (v) { StreamingPreferences.detectNetworkBlocking = v; root.save() } } }
                SRow { label: qsTr("Reconnect if the host is slow to start"); desc: qsTr("Useful when the host creates a virtual display")
                    PSwitch { checked: StreamingPreferences.autoReconnectNoVideo; onToggled: function (v) { StreamingPreferences.autoReconnectNoVideo = v; root.save() } } }
            }
            SSection {
                visible: Qt.platform.os === "windows"
                title: qsTr("Remote Access")
                SRow { first: true; label: qsTr("Start Tailscale when the app opens"); desc: qsTr("So computers can be reached away from home")
                    PSwitch { checked: StreamingPreferences.tailscaleAutoStart; onToggled: function (v) { StreamingPreferences.tailscaleAutoStart = v; root.save() } } }
            }
        }
    }

    Component {
        id: sessionPage
        Column {
            width: parent ? parent.width : 0; spacing: 22
            SSection {
                title: qsTr("During a Session")
                SRow { first: true; label: qsTr("Keep this screen awake"); desc: qsTr("Prevents the screen saver and sleep")
                    PSwitch { checked: StreamingPreferences.keepAwake; onToggled: function (v) { StreamingPreferences.keepAwake = v; root.save() } } }
                SRow { label: qsTr("End the session when its window is closed"); desc: qsTr("Off: it stays open on the host, and Resume goes back to it. Disconnect always leaves it open")
                    PSwitch { checked: StreamingPreferences.quitAppAfter; onToggled: function (v) { StreamingPreferences.quitAppAfter = v; root.save() } } }
                SRow { label: qsTr("Share the clipboard"); desc: qsTr("Copied text moves between this computer and the host. The host must allow it for this computer")
                    PSwitch { objectName: "pdShareClipboard"; checked: StreamingPreferences.shareClipboard; onToggled: function (v) { StreamingPreferences.shareClipboard = v; root.save() } } }
                SRow { visible: pd.compat; extra: true; label: qsTr("Let host apps adjust their settings for streaming")
                    PSwitch { checked: StreamingPreferences.gameOptimizations; onToggled: function (v) { StreamingPreferences.gameOptimizations = v; root.save() } } }
            }
            SSection {
                id: sbSection
                title: qsTr("Session Button")
                // The menu's own shortcut, as Shortcuts has it: with the button off, it is the way in.
                property int keysRev: 0
                readonly property string menuKeys: keysRev >= 0 ? ShortcutManager.bindingText(ShortcutManager.KB_STREAM_SETTINGS) : ""
                Connections { target: ShortcutManager; function onShortcutsChanged() { sbSection.keysRev++ } }
                SRow { first: true; label: qsTr("Session button")
                       desc: sbSection.menuKeys !== "" ? qsTr("The app icon on screen during a session. It opens the session menu. Turned off, %1 still opens it").arg(sbSection.menuKeys)
                                                    : qsTr("The app icon on screen during a session. It opens the session menu. With it off, set a shortcut for the menu in Shortcuts")
                    PSwitch { objectName: "pdSessionButton"; checked: StreamingPreferences.sessionButton; onToggled: function (v) { StreamingPreferences.sessionButton = v; root.save() } } }
                SRow { visible: StreamingPreferences.sessionButton; label: qsTr("Show it")
                       desc: qsTr("On hover, it shows for a moment each time a session connects so you can see where it is. With remote desktop mouse mode off the pointer can't reach it: use the shortcut")
                    PSeg { options: [{ t: qsTr("Always"), v: 0 }, { t: qsTr("On hover or touch"), v: 1 }]
                           value: StreamingPreferences.sessionButtonShow; onPicked: function (v) { StreamingPreferences.sessionButtonShow = v; root.save() } } }
                SRow { visible: StreamingPreferences.sessionButton; label: qsTr("Size")
                    Row { spacing: 12
                        Slider { id: sbSize; width: 260; from: 24; to: 72; stepSize: 4; value: StreamingPreferences.sessionButtonSize; onMoved: { StreamingPreferences.sessionButtonSize = Math.round(value); root.save() } }
                        Text { width: 50; horizontalAlignment: Text.AlignRight; anchors.verticalCenter: parent.verticalCenter; text: Math.round(sbSize.value) + " px"; font.family: c.mono; font.pixelSize: 13; color: c.text2 } } }
                SRow { visible: StreamingPreferences.sessionButton; label: qsTr("Transparency"); desc: qsTr("While the pointer isn't on it")
                    Row { spacing: 12
                        Slider { id: sbTr; width: 260; from: 0; to: 90; stepSize: 5; value: StreamingPreferences.sessionButtonTransparency; onMoved: { StreamingPreferences.sessionButtonTransparency = Math.round(value); root.save() } }
                        Text { width: 50; horizontalAlignment: Text.AlignRight; anchors.verticalCenter: parent.verticalCenter; text: Math.round(sbTr.value) + "%"; font.family: c.mono; font.pixelSize: 13; color: c.text2 } } }
                SRow { visible: StreamingPreferences.sessionButton; label: qsTr("Position"); desc: qsTr("Drag the button during a session to move it. Reset puts it back at the top center")
                    PBtn { text: qsTr("Reset Position"); enabled: StreamingPreferences.sessionButtonMoved; opacity: enabled ? 1 : 0.5
                           onClicked: StreamingPreferences.resetSessionButtonPosition() } }
            }
            SSection {
                title: qsTr("Warnings")
                SRow { first: true; label: qsTr("Show connection quality warnings")
                    PSwitch { checked: StreamingPreferences.connectionWarnings; onToggled: function (v) { StreamingPreferences.connectionWarnings = v; root.save() } } }
                SRow { label: qsTr("Show configuration warnings")
                    PSwitch { checked: StreamingPreferences.configurationWarnings; onToggled: function (v) { StreamingPreferences.configurationWarnings = v; root.save() } } }
            }
        }
    }

    Component {
        id: appearancePage
        Column {
            width: parent ? parent.width : 0; spacing: 22
            SSection {
                title: qsTr("Theme")
                SRow { first: true; label: qsTr("Theme")
                    PSeg { options: [{ t: qsTr("Light"), v: 1 }, { t: qsTr("Dark"), v: 0 }, { t: qsTr("Match System"), v: 2 }]
                           value: Theme.mode === 3 ? 2 : Theme.mode; onPicked: function (v) { Theme.mode = v } } }
                SRow { label: qsTr("Accent color"); desc: qsTr("Used for buttons, switches and highlights")
                    PdAccentPicker { } }
            }
            SSection {
                title: qsTr("Window")
                SRow { first: true; label: qsTr("Open the app"); desc: qsTr("In a window, it opens at the size it had last time")
                    PDrop { options: [{ t: qsTr("In a window"), v: StreamingPreferences.UI_WINDOWED }, { t: qsTr("Maximized"), v: StreamingPreferences.UI_MAXIMIZED }, { t: qsTr("Full screen"), v: StreamingPreferences.UI_FULLSCREEN }]
                            value: StreamingPreferences.uiDisplayMode; onPicked: function (v) { StreamingPreferences.uiDisplayMode = v; root.save() } } }
                SRow { label: qsTr("Start at sign-in"); desc: SignInLaunch.lastError !== "" ? SignInLaunch.lastError : qsTr("Opens the app when you sign in to this computer")
                    PSwitch { checked: SignInLaunch.enabled; onToggled: function (v) { SignInLaunch.setEnabled(v) } } }
            }
            SSection {
                title: qsTr("Privacy")
                SRow { first: true; label: qsTr("Hide IP addresses"); desc: qsTr("Masks addresses everywhere in the app, for screenshots and screen sharing")
                    PSwitch { checked: StreamingPreferences.hideHostIps; onToggled: function (v) { StreamingPreferences.hideHostIps = v; root.save() } } }
            }
        }
    }

    readonly property var overlayLines: [
        { t: qsTr("Video stream"), d: qsTr("Resolution, frame rate and codec"), f: StreamingPreferences.OI_VIDEO },
        { t: qsTr("Bitrate"), d: qsTr("How much video is arriving"), f: StreamingPreferences.OI_BITRATE },
        { t: qsTr("Frame rate breakdown"), d: qsTr("Frames received, decoded and shown"), f: StreamingPreferences.OI_FRAMERATES },
        { t: qsTr("Host processing latency"), d: qsTr("Time the host takes to capture and encode a frame"), f: StreamingPreferences.OI_HOST_LATENCY },
        { t: qsTr("Network frame drops"), d: qsTr("Frames lost on the way here"), f: StreamingPreferences.OI_NET_DROPS },
        { t: qsTr("Pacing frame drops"), d: qsTr("Frames this computer skipped to stay on time"), f: StreamingPreferences.OI_JITTER_DROPS },
        { t: qsTr("Network latency"), d: qsTr("Round trip to the host and how much it varies"), f: StreamingPreferences.OI_LATENCY },
        { t: qsTr("Decoding time"), d: "", f: StreamingPreferences.OI_DECODE_TIME },
        { t: qsTr("Frame queue delay"), d: "", f: StreamingPreferences.OI_QUEUE_DELAY },
        { t: qsTr("Rendering time"), d: "", f: StreamingPreferences.OI_RENDER_TIME },
        { t: qsTr("Presentation cadence"), d: "", f: StreamingPreferences.OI_CADENCE },
        { t: qsTr("VRR pacing"), d: "", f: StreamingPreferences.OI_VRR }
    ]

    Component {
        id: overlayPage
        Column {
            width: parent ? parent.width : 0; spacing: 22
            SSection {
                title: qsTr("Overlay")
                SRow { first: true; label: qsTr("Show statistics overlay"); desc: qsTr("Its shortcut shows and hides it during a session")
                    PSwitch { checked: StreamingPreferences.showPerfOverlay; onToggled: function (v) { StreamingPreferences.showPerfOverlay = v; root.save() } } }
                SRow { label: qsTr("Layout"); desc: qsTr("A box in a corner, or one line at the top")
                    PSeg { options: [{ t: qsTr("Card"), v: StreamingPreferences.OVL_CARD }, { t: qsTr("Bar"), v: StreamingPreferences.OVL_BAR }]
                           value: StreamingPreferences.overlayLayout; onPicked: function (v) { StreamingPreferences.overlayLayout = v; root.save() } } }
                SRow { visible: StreamingPreferences.overlayLayout === StreamingPreferences.OVL_CARD; label: qsTr("Position")
                    PSeg { options: [{ t: qsTr("Top left"), v: StreamingPreferences.OVP_TOP_LEFT }, { t: qsTr("Top right"), v: StreamingPreferences.OVP_TOP_RIGHT }]
                           value: StreamingPreferences.overlayPosition; onPicked: function (v) { StreamingPreferences.overlayPosition = v; root.save() } } }
                SRow { label: qsTr("Size")
                    PSeg { options: [{ t: qsTr("Small"), v: StreamingPreferences.OFS_SMALL }, { t: qsTr("Medium"), v: StreamingPreferences.OFS_MEDIUM }, { t: qsTr("Large"), v: StreamingPreferences.OFS_LARGE }]
                           value: StreamingPreferences.overlayFontSize; onPicked: function (v) { StreamingPreferences.overlayFontSize = v; root.save() } } }
                SRow { label: qsTr("Transparency")
                    Row { spacing: 12
                        Slider { id: tr; width: 260; from: 0; to: 100; stepSize: 5; value: StreamingPreferences.overlayTransparency; onMoved: { StreamingPreferences.overlayTransparency = Math.round(value); root.save() } }
                        Text { width: 50; horizontalAlignment: Text.AlignRight; anchors.verticalCenter: parent.verticalCenter; text: Math.round(tr.value) + "%"; font.family: c.mono; font.pixelSize: 13; color: c.text2 } } }
                SRow { label: qsTr("Show bitrate peak"); desc: qsTr("Adds the highest bitrate of the last few seconds")
                    PSwitch { checked: (StreamingPreferences.overlayItems & StreamingPreferences.OI_BITRATE_PEAK) !== 0
                              onToggled: function (v) { StreamingPreferences.overlayItems = v ? (StreamingPreferences.overlayItems | StreamingPreferences.OI_BITRATE_PEAK) : (StreamingPreferences.overlayItems & ~StreamingPreferences.OI_BITRATE_PEAK); root.save() } } }
            }
            SSection {
                title: qsTr("Lines")
                Repeater {
                    model: root.overlayLines
                    delegate: SRow {
                        first: index === 0; label: modelData.t; desc: modelData.d
                        PSwitch { checked: (StreamingPreferences.overlayItems & modelData.f) !== 0
                                  onToggled: function (v) { StreamingPreferences.overlayItems = v ? (StreamingPreferences.overlayItems | modelData.f) : (StreamingPreferences.overlayItems & ~modelData.f); root.save() } }
                    }
                }
            }
        }
    }

    Component {
        id: aboutPage
        Column {
            width: parent ? parent.width : 0; spacing: 22
            SSection {
                title: qsTr("This App")
                SRow { first: true; label: qsTr("Version"); desc: qsTr("Built on Moonlight and StreamLight")
                    Text { text: "Phase Desk · " + SystemProperties.versionString; font.family: c.mono; font.pixelSize: 13; color: c.text2 } }
                SRow { label: qsTr("License"); desc: qsTr("Free software under the GNU General Public License, version 3")
                    Text { text: "GPL v3"; font.family: c.mono; font.pixelSize: 13; color: c.text2 } }
                SRow { label: qsTr("Check for updates"); desc: qsTr("About once an hour, asks GitHub whether a newer Phase Desk is out. Sends no information about you or your computers.")
                    PSwitch { checked: AppUpdate.enabled; onToggled: function (v) { AppUpdate.enabled = v } } }
                SRow { label: qsTr("Check now")
                    desc: AppUpdate.checking ? qsTr("Asking GitHub…")
                          : AppUpdate.checkResult !== "" ? AppUpdate.checkResult
                          : qsTr("Asks GitHub right away whether a newer Phase Desk is out.")
                    PBtn { objectName: "pdCheckNow"; text: qsTr("Check Now"); onClicked: AppUpdate.checkNow() } }
            }
            // The projects Phase Desk is built on; CREDITS.md in the source code lists every
            // library and its license as well.
            SSection {
                title: qsTr("Credits")
                Repeater {
                    model: [
                        { name: "Moonlight", by: "The Moonlight project", url: "https://github.com/moonlight-stream/moonlight-qt" },
                        { name: "StreamLight", by: "FoggyBytes", url: "https://github.com/FoggyBytes/StreamLight" },
                        { name: qsTr("Nonary's Moonlight fork"), by: "Nonary", url: "https://github.com/Nonary/moonlight-qt" }
                    ]
                    SRow { first: index === 0; label: modelData.name; desc: qsTr("By %1 · GPL-3.0").arg(modelData.by)
                        PBtn { text: qsTr("Website"); onClicked: Qt.openUrlExternally(modelData.url) } }
                }
                SRow { label: qsTr("Open-source libraries"); desc: qsTr("Every library Phase Desk uses and its license is listed in CREDITS.md in the Phase Desk source code") }
            }
            SSection {
                title: qsTr("Troubleshooting")
                SRow { first: true; label: qsTr("Logs and crash dumps"); desc: LogsAndCache.logSummary
                    Row { spacing: 8
                        PBtn { text: qsTr("Open Folder"); onClicked: LogsAndCache.openLogFolder() }
                        PBtn { text: qsTr("Clear Logs"); onClicked: LogsAndCache.clearLogs() } } }
                SRow { label: qsTr("Reset settings"); desc: qsTr("Returns every setting to its default")
                    PBtn { text: qsTr("Reset Settings…"); onClicked: resetDialog.open() } }
            }
            SSection {
                title: qsTr("Advanced")
                SRow { first: true; label: qsTr("Compatibility options"); desc: qsTr("Extra options for hosts that offer more than a desktop")
                    PBtn { text: qsTr("Compatibility Options…"); onClicked: { root.compatView = true; content.contentY = 0 } } }
            }
            Component.onCompleted: LogsAndCache.refresh()
        }
    }

    Component {
        id: compatPage
        Column {
            width: parent ? parent.width : 0; spacing: 16
            PBtn { text: qsTr("‹ About"); onClicked: root.compatView = false }
            Text { width: parent.width; wrapMode: Text.WordWrap; text: qsTr("Most people never need these. They exist so the app works fully with every compatible host.")
                   font.family: c.sans; font.pixelSize: 14; color: c.text3 }
            SSection {
                title: ""
                SRow { first: true; label: qsTr("Show additional host features"); desc: qsTr("Extra options for hosts that offer more than a desktop. Nothing is removed while this is off; it is only hidden. Options it adds are marked “Additional”.")
                    PSwitch { checked: pd.compat; onToggled: function (v) { pd.compat = v } } }
            }
        }
    }

    // ── Dialogs ─────────────────────────────────────────────────────────────────────────
    ShortcutCaptureDialog {
        id: kbCapture
        onCaptured: function (action, modifiers, sdlKey, sdlScan, label) {
            ShortcutManager.setKeyboardBinding(action, modifiers, sdlKey, sdlScan, label); root.kbRev++
        }
    }
    GamepadCaptureDialog {
        id: padCapture
        onCaptured: function (action, mask) { ShortcutManager.setGamepadBinding(action, mask); root.kbRev++ }
    }
    // Reset settings: confirmed here, applied at the next start (main.cpp).
    Popup {
        id: pyroWaveNotice
        modal: true; focus: true
        anchors.centerIn: Overlay.overlay
        width: Math.min(460, root.width - 32); padding: 24
        background: Rectangle { color: c.card; radius: 8; border.color: c.popupLine; border.width: 1 }
        Overlay.modal: Rectangle { color: c.scrim }
        Column {
            width: parent.width; spacing: 14
            Text { text: qsTr("PyroWave"); font.family: c.sans; font.pixelSize: 18; font.weight: Font.DemiBold; color: c.text }
            Text { width: parent.width; wrapMode: Text.WordWrap; font.family: c.sans; font.pixelSize: 14; color: c.text2
                   text: qsTr("PyroWave is for a wired network with bandwidth to spare: it needs hundreds of Mbps for a clean picture. It needs a host that supports it, such as Phase Desk Host; with other hosts the session uses H.264.") }
            Text { width: parent.width; wrapMode: Text.WordWrap; font.family: c.sans; font.pixelSize: 14; color: c.text2
                   text: qsTr("To find the best bandwidth for a computer, use PyroWave Link Test in that computer's … menu on the Computers page.") }
            Row {
                anchors.right: parent.right
                PBtn { primary: true; text: qsTr("OK"); onClicked: pyroWaveNotice.close() }
            }
        }
    }

    Popup {
        id: resetDialog
        modal: true; focus: true
        anchors.centerIn: Overlay.overlay
        width: Math.min(440, root.width - 32); padding: 24
        background: Rectangle { color: c.card; radius: 8; border.color: c.popupLine; border.width: 1 }
        Overlay.modal: Rectangle { color: c.scrim }
        property bool done: false
        onOpened: done = false
        Column {
            width: parent.width; spacing: 14
            Text { text: resetDialog.done ? qsTr("Settings will be reset") : qsTr("Reset all settings?")
                   font.family: c.sans; font.pixelSize: 18; font.weight: Font.DemiBold; color: c.text }
            Text { width: parent.width; wrapMode: Text.WordWrap; font.family: c.sans; font.pixelSize: 14; color: c.text2
                   text: resetDialog.done
                         ? qsTr("Every setting goes back to its default the next time Phase Desk starts. Quit now to do it straight away.")
                         : qsTr("Every setting goes back to its default. Your computers, their pairing and your connection profiles are kept.") }
            Row {
                anchors.right: parent.right; spacing: 8
                PBtn { text: resetDialog.done ? qsTr("Later") : qsTr("Cancel"); onClicked: resetDialog.close() }
                PBtn { primary: true; text: resetDialog.done ? qsTr("Quit Now") : qsTr("Reset Settings")
                       onClicked: {
                           if (resetDialog.done) { resetDialog.close(); Qt.quit(); return }
                           SystemProperties.scheduleSettingsReset(); resetDialog.done = true
                       } }
            }
        }
    }
}
