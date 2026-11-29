import QtQuick
import QtQuick.Controls

import StreamingPreferences 1.0
import SystemProperties 1.0

// Phase Desk: Connection Profiles for one computer. A profile is a named set of settings
// that replace the global ones for this computer while it is turned on — for example a
// "Desk" profile at 4K and a "Travel" profile at 1080p. At most one is on at a time.
Popup {
    id: dlg
    property var computerModel: null
    property int pcIndex: -1
    property string hostName: ""

    readonly property var c: PdC

    component SettingRow: Item {
        id: sr
        property string label: ""
        property var options: []
        property var value
        signal picked(var v)
        width: rows.width; height: 52
        Rectangle { width: parent.width; height: 1; color: c.lineSoft }
        Text { anchors.verticalCenter: parent.verticalCenter; text: sr.label; font.family: c.sans; font.pixelSize: 14; color: c.text }
        PdDrop {
            anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
            width: 300
            options: sr.options; value: sr.value
            onPicked: function (v) { sr.picked(v) }
        }
    }

    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    anchors.centerIn: Overlay.overlay
    width: Math.min(640, (Overlay.overlay ? Overlay.overlay.width : 640) - 32)
    height: Math.min(implicitHeight, (Overlay.overlay ? Overlay.overlay.height : 800) - 32)
    padding: 0
    background: Rectangle { color: c.card; radius: 8; border.color: c.popupLine; border.width: 1 }
    Overlay.modal: Rectangle { color: c.scrim }

    // State read from the model.
    property int count: 0
    property int active: -1
    property var names: []
    property var ov: ({})              // the active profile's settings
    property bool _naming: false

    // The codec this profile streams with: its own, or the one in Settings.
    function _effCodec(o) { return o.codec !== undefined ? o.codec : StreamingPreferences.videoCodecConfig }
    // Each codec keeps the profile's own bandwidth, stored in the profile itself
    // (codecBitrates), so choosing a codec again brings back what the profile had with it.
    function pickCodec(v) {
        var m = {}
        for (var k in ov) m[k] = ov[k]
        var cb = {}
        if (m.codecBitrates) for (var c in m.codecBitrates) cb[c] = m.codecBitrates[c]
        var oldEff = String(_effCodec(ov))
        if (ov.bitrate !== undefined) cb[oldEff] = ov.bitrate
        else delete cb[oldEff]
        if (v < 0) delete m.codec
        else m.codec = v
        var kept = cb[String(_effCodec(m))]
        if (kept !== undefined) m.bitrate = kept
        else delete m.bitrate
        m.codecBitrates = cb
        computerModel.setHostProfileSettings(pcIndex, active, m)
        reload()
    }
    // The bandwidth, remembered for the profile's current codec as well.
    function pickBitrate(v) {
        var m = {}
        for (var k in ov) m[k] = ov[k]
        var cb = {}
        if (m.codecBitrates) for (var c in m.codecBitrates) cb[c] = m.codecBitrates[c]
        var eff = String(_effCodec(ov))
        if (v < 0) { delete m.bitrate; delete cb[eff] }
        else { m.bitrate = v; cb[eff] = v }
        m.codecBitrates = cb
        computerModel.setHostProfileSettings(pcIndex, active, m)
        reload()
    }
    // What "Global setting" means for this profile's codec, in Mbps or "automatic".
    function _globalBandwidth() {
        var g = StreamingPreferences.codecBitrate(_effCodec(ov))
        return (!g.found || g.auto) ? qsTr("automatic") : Math.round(g.kbps / 1000) + " Mbps"
    }

    function reload() {
        if (!computerModel || pcIndex < 0) { count = 0; active = -1; names = []; ov = ({}); return }
        count = computerModel.hostProfileCount(pcIndex)
        active = computerModel.hostActiveProfile(pcIndex)
        var n = []
        for (var i = 0; i < count; ++i) n.push(computerModel.hostProfileName(pcIndex, i))
        names = n
        ov = active >= 0 ? computerModel.hostProfileSettings(pcIndex, active) : ({})
    }
    onAboutToShow: reload()

    function activate(slot) {
        computerModel.setHostActiveProfile(pcIndex, slot)
        reload()
    }
    function addProfile() {
        var slot = computerModel.addHostProfile(pcIndex)
        if (slot < 0) return
        computerModel.setHostProfileName(pcIndex, slot, qsTr("Profile %1").arg(slot + 1))
        computerModel.setHostActiveProfile(pcIndex, slot)
        reload()
        nameField.text = names[slot] || ""
        _naming = true
        nameField.forceActiveFocus(); nameField.selectAll()
    }
    function removeActive() {
        if (active < 0) return
        computerModel.removeHostProfile(pcIndex, active)
        reload()
    }
    function rename(t) {
        t = t.trim()
        if (active >= 0 && t !== "") computerModel.setHostProfileName(pcIndex, active, t)
        _naming = false
        reload()
    }
    // One setting: undefined removes it from the profile (back to the global setting).
    function setKey(keys, values) {
        var m = {}
        for (var k in ov) m[k] = ov[k]
        for (var i = 0; i < keys.length; ++i) {
            if (values === undefined) delete m[keys[i]]
            else m[keys[i]] = values[i]
        }
        computerModel.setHostProfileSettings(pcIndex, active, m)
        reload()
    }

    // ── Global values, for the "Global (…)" label of each row ──
    readonly property string _gRes: StreamingPreferences.matchScreenResolution ? qsTr("match this screen")
                                    : StreamingPreferences.width + " × " + StreamingPreferences.height
    readonly property string _gFps: StreamingPreferences.matchScreenRefresh ? qsTr("match this screen") : StreamingPreferences.fps + " fps"
    function _onOff(b) { return b ? qsTr("on") : qsTr("off") }
    function _codecName(v) {
        switch (v) {
        case StreamingPreferences.VCC_FORCE_H264: return "H.264"
        case StreamingPreferences.VCC_FORCE_HEVC: return "HEVC"
        case StreamingPreferences.VCC_FORCE_AV1: return "AV1"
        case StreamingPreferences.VCC_FORCE_PYROWAVE: return "PyroWave"
        default: return qsTr("automatic")
        }
    }
    function _windowName(v) {
        return v === StreamingPreferences.WM_FULLSCREEN ? qsTr("full screen")
             : v === StreamingPreferences.WM_WINDOWED ? qsTr("window") : qsTr("borderless window")
    }
    function _audioName(v) {
        return v === StreamingPreferences.AC_51_SURROUND ? qsTr("5.1 surround")
             : v === StreamingPreferences.AC_71_SURROUND ? qsTr("7.1 surround") : qsTr("stereo")
    }
    function _global(t) { return qsTr("Global setting (%1)").arg(t) }

    contentItem: Column {
        spacing: 0

        // Title
        Item {
            width: parent.width; height: 64
            Column {
                x: 24; anchors.verticalCenter: parent.verticalCenter
                Text { text: qsTr("Connection Profiles"); font.family: c.sans; font.pixelSize: 18; font.weight: Font.DemiBold; color: c.text }
                Text { text: dlg.hostName; font.family: c.sans; font.pixelSize: 13; color: c.text3 }
            }
        }
        Rectangle { width: parent.width; height: 1; color: c.lineSoft }

        // Profile chooser
        Flow {
            x: 24; width: parent.width - 48
            topPadding: 16; bottomPadding: 12
            spacing: 8
            Repeater {
                model: [{ slot: -1, t: qsTr("Off") }].concat(dlg.names.map(function (n, i) { return { slot: i, t: n } }))
                delegate: Rectangle {
                    readonly property bool on: modelData.slot === dlg.active
                    height: 34; width: chipT.implicitWidth + 28; radius: 17
                    color: on ? c.accent : (chipMa.containsMouse ? c.floor : c.card)
                    border.width: on ? 0 : 1; border.color: c.control
                    Text { id: chipT; anchors.centerIn: parent; text: modelData.t; font.family: c.sans; font.pixelSize: 14
                           font.weight: Font.Medium; color: parent.on ? c.textOnAccent : c.text }
                    MouseArea { id: chipMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor
                                onClicked: dlg.activate(modelData.slot) }
                }
            }
            PdButton { text: qsTr("Add Profile"); height: 34; onClicked: dlg.addProfile() }
        }

        Text {
            x: 24; width: parent.width - 48
            bottomPadding: 16
            wrapMode: Text.WordWrap
            font.family: c.sans; font.pixelSize: 13; color: c.text3
            text: dlg.active < 0
                  ? (dlg.count === 0 ? qsTr("No profiles yet. A profile is a set of settings used for this computer instead of the global ones, for example a “Desk” profile at 4K and a “Travel” profile at 1080p.")
                                     : qsTr("Off: this computer uses your global settings. Pick a profile to turn it on and edit it."))
                  : qsTr("On: this profile's settings replace the global ones when you connect to %1.").arg(dlg.hostName)
        }

        // The active profile
        Flickable {
            id: fl
            visible: dlg.active >= 0
            width: parent.width
            height: visible ? Math.min(rows.implicitHeight, (Overlay.overlay ? Overlay.overlay.height : 800) - 300) : 0
            contentHeight: rows.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: PdScrollBar { handleColor: c.controlHigh }
            Column {
                id: rows
                x: 24; width: fl.width - 48 - 8
                spacing: 0

                // Name
                Item {
                    width: parent.width; height: 52
                    Text { anchors.verticalCenter: parent.verticalCenter; text: qsTr("Name"); font.family: c.sans; font.pixelSize: 14; color: c.text }
                    Row {
                        anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                        spacing: 8
                        PdField {
                            id: nameField
                            width: 220
                            text: dlg.active >= 0 ? (dlg.names[dlg.active] || "") : ""
                            maximumLength: 24
                            onEditingFinished: dlg.rename(text)
                        }
                        PdButton { danger: true; text: qsTr("Remove"); onClicked: dlg.removeActive() }
                    }
                }

                SettingRow {
                    label: qsTr("Resolution")
                    options: {
                        var l = [{ t: dlg._global(dlg._gRes), v: "g" }]
                        var std = ["3840x2160", "2560x1600", "2560x1440", "1920x1200", "1920x1080", "1280x720"]
                        for (var i = 0; i < std.length; ++i) l.push({ t: std[i].replace("x", " × "), v: std[i] })
                        if (dlg.ov.width !== undefined && std.indexOf(dlg.ov.width + "x" + dlg.ov.height) < 0)
                            l.push({ t: dlg.ov.width + " × " + dlg.ov.height, v: dlg.ov.width + "x" + dlg.ov.height })
                        return l
                    }
                    value: dlg.ov.width !== undefined ? dlg.ov.width + "x" + dlg.ov.height : "g"
                    onPicked: function (v) {
                        if (v === "g") dlg.setKey(["width", "height"], undefined)
                        else { var p = v.split("x"); dlg.setKey(["width", "height"], [parseInt(p[0]), parseInt(p[1])]) }
                    }
                }
                SettingRow {
                    label: qsTr("Frame rate")
                    options: {
                        var l = [{ t: dlg._global(dlg._gFps), v: -1 }], r = [30, 60, 90, 120, 144, 165, 240]
                        for (var i = 0; i < r.length; ++i) l.push({ t: r[i] + " fps", v: r[i] })
                        return l
                    }
                    value: dlg.ov.fps !== undefined ? dlg.ov.fps : -1
                    onPicked: function (v) { if (v < 0) dlg.setKey(["fps"], undefined); else dlg.setKey(["fps"], [v]) }
                }
                SettingRow {
                    label: qsTr("Bandwidth")
                    options: {
                        var l = [{ t: dlg._global(dlg._globalBandwidth()), v: -1 }]
                        // Only what this profile's codec allows (PyroWave goes much higher).
                        var maxMbps = StreamingPreferences.getMaxBitrate(dlg._effCodec(dlg.ov)) / 1000
                        var r = [5, 10, 20, 30, 50, 80, 100, 150, 200, 300, 500, 800, 1000, 1500, 2000, 3000]
                        for (var i = 0; i < r.length; ++i) if (r[i] <= maxMbps) l.push({ t: r[i] + " Mbps", v: r[i] * 1000 })
                        if (dlg.ov.bitrate !== undefined && r.indexOf(dlg.ov.bitrate / 1000) < 0)
                            l.push({ t: Math.round(dlg.ov.bitrate / 1000) + " Mbps", v: dlg.ov.bitrate })
                        return l
                    }
                    value: dlg.ov.bitrate !== undefined ? dlg.ov.bitrate : -1
                    onPicked: function (v) { dlg.pickBitrate(v) }
                }
                SettingRow {
                    label: qsTr("Video codec")
                    options: {
                        var l = [{ t: dlg._global(dlg._codecName(StreamingPreferences.videoCodecConfig)), v: -1 },
                                 { t: qsTr("Automatic"), v: StreamingPreferences.VCC_AUTO }, { t: "H.264", v: StreamingPreferences.VCC_FORCE_H264 },
                                 { t: "HEVC (H.265)", v: StreamingPreferences.VCC_FORCE_HEVC }, { t: "AV1", v: StreamingPreferences.VCC_FORCE_AV1 }]
                        if (SystemProperties.hasPyroWave) l.push({ t: qsTr("PyroWave (wired networks only)"), v: StreamingPreferences.VCC_FORCE_PYROWAVE })
                        return l
                    }
                    value: dlg.ov.codec !== undefined ? dlg.ov.codec : -1
                    onPicked: function (v) { dlg.pickCodec(v) }
                }
                Text {
                    visible: dlg._effCodec(dlg.ov) === StreamingPreferences.VCC_FORCE_PYROWAVE
                    width: parent.width; wrapMode: Text.WordWrap; topPadding: 4; bottomPadding: 10
                    text: qsTr("PyroWave Link Test, in this computer's … menu, finds the best bandwidth for it.")
                    font.family: c.sans; font.pixelSize: 13; color: c.text2
                }
                SettingRow {
                    label: qsTr("HDR")
                    options: [{ t: dlg._global(dlg._onOff(StreamingPreferences.enableHdr)), v: -1 }, { t: qsTr("On"), v: 1 }, { t: qsTr("Off"), v: 0 }]
                    value: dlg.ov.hdr !== undefined ? (dlg.ov.hdr ? 1 : 0) : -1
                    onPicked: function (v) { if (v < 0) dlg.setKey(["hdr"], undefined); else dlg.setKey(["hdr"], [v === 1]) }
                }
                SettingRow {
                    label: qsTr("YUV 4:4:4")
                    options: [{ t: dlg._global(dlg._onOff(StreamingPreferences.enableYUV444)), v: -1 }, { t: qsTr("On"), v: 1 }, { t: qsTr("Off"), v: 0 }]
                    value: dlg.ov.yuv444 !== undefined ? (dlg.ov.yuv444 ? 1 : 0) : -1
                    onPicked: function (v) { if (v < 0) dlg.setKey(["yuv444"], undefined); else dlg.setKey(["yuv444"], [v === 1]) }
                }
                SettingRow {
                    label: qsTr("Host scaling")
                    function _scaleName(v) {
                        return v === StreamingPreferences.HS_MATCH ? qsTr("Match this screen")
                             : v === StreamingPreferences.HS_HOST ? qsTr("Host's own setting") : v + "%"
                    }
                    options: {
                        var l = [{ t: dlg._global(_scaleName(StreamingPreferences.hostScale)), v: -2 },
                                 { t: _scaleName(StreamingPreferences.HS_MATCH), v: StreamingPreferences.HS_MATCH }]
                        var p = StreamingPreferences.hostScaleValues()
                        for (var i = 0; i < p.length; ++i) l.push({ t: p[i] + "%", v: p[i] })
                        l.push({ t: _scaleName(StreamingPreferences.HS_HOST), v: StreamingPreferences.HS_HOST })
                        return l
                    }
                    value: dlg.ov.hostscale !== undefined ? dlg.ov.hostscale : -2
                    onPicked: function (v) { if (v === -2) dlg.setKey(["hostscale"], undefined); else dlg.setKey(["hostscale"], [v]) }
                }
                SettingRow {
                    label: qsTr("Window mode")
                    options: [{ t: dlg._global(dlg._windowName(StreamingPreferences.windowMode)), v: -1 },
                              { t: qsTr("Full screen"), v: StreamingPreferences.WM_FULLSCREEN },
                              { t: qsTr("Borderless window"), v: StreamingPreferences.WM_FULLSCREEN_DESKTOP },
                              { t: qsTr("Window"), v: StreamingPreferences.WM_WINDOWED }]
                    value: dlg.ov.displaymode !== undefined ? dlg.ov.displaymode : -1
                    onPicked: function (v) { if (v < 0) dlg.setKey(["displaymode"], undefined); else dlg.setKey(["displaymode"], [v]) }
                }
                SettingRow {
                    label: qsTr("V-Sync")
                    options: [{ t: dlg._global(dlg._onOff(StreamingPreferences.enableVsync)), v: -1 }, { t: qsTr("On"), v: 1 }, { t: qsTr("Off"), v: 0 }]
                    value: dlg.ov.vsync !== undefined ? (dlg.ov.vsync ? 1 : 0) : -1
                    onPicked: function (v) { if (v < 0) dlg.setKey(["vsync"], undefined); else dlg.setKey(["vsync"], [v === 1]) }
                }
                SettingRow {
                    label: qsTr("Frame pacing")
                    options: [{ t: dlg._global(dlg._onOff(StreamingPreferences.framePacingMode === StreamingPreferences.FP_ON)), v: -1 },
                              { t: qsTr("On"), v: StreamingPreferences.FP_ON }, { t: qsTr("Off"), v: StreamingPreferences.FP_OFF }]
                    value: dlg.ov.framepacing !== undefined ? dlg.ov.framepacing : -1
                    onPicked: function (v) { if (v < 0) dlg.setKey(["framepacing"], undefined); else dlg.setKey(["framepacing"], [v]) }
                }
                SettingRow {
                    label: qsTr("Speaker setup")
                    options: [{ t: dlg._global(dlg._audioName(StreamingPreferences.audioConfig)), v: -1 },
                              { t: qsTr("Stereo"), v: StreamingPreferences.AC_STEREO },
                              { t: qsTr("5.1 surround"), v: StreamingPreferences.AC_51_SURROUND },
                              { t: qsTr("7.1 surround"), v: StreamingPreferences.AC_71_SURROUND }]
                    value: dlg.ov.audio !== undefined ? dlg.ov.audio : -1
                    onPicked: function (v) { if (v < 0) dlg.setKey(["audio"], undefined); else dlg.setKey(["audio"], [v]) }
                }
                Item { width: 1; height: 8 }
            }
        }

        Rectangle { width: parent.width; height: 1; color: c.lineSoft }
        Item {
            width: parent.width; height: 68
            PdButton {
                id: doneBtn
                anchors.right: parent.right; anchors.rightMargin: 24; anchors.verticalCenter: parent.verticalCenter
                primary: true; text: qsTr("Done"); onClicked: dlg.close()
            }
        }
    }
}
