import QtQuick
import QtQuick.Controls
import QtQuick.Window

import AppModel 1.0
import ComputerManager 1.0

// Phase Desk: Host Apps — everything a computer's host application offers, with the covers
// it sends, as Moonlight shows it. Reached from the Host Apps button on a computer, only while
// the compatibility switch is on.
Rectangle {
    id: root
    color: c.floor
    focus: true

    property var appShell: null
    property var home: null
    property var computerModel: null
    property string hostUuid: ""
    property string hostName: ""

    readonly property var c: PdC

    readonly property int hostIndex: (computerModel && computerModel.layoutRevision >= 0 && hostUuid !== "")
                                     ? computerModel.indexOfUuid(hostUuid) : -1

    AppModel { id: apps }
    property bool _ready: false
    onHostIndexChanged: _init()
    onComputerModelChanged: _init()
    function _init() {
        if (_ready || !computerModel || hostIndex < 0) return
        apps.initialize(ComputerManager, hostIndex, false)
        _ready = true
    }

    Keys.onEscapePressed: if (appShell) appShell.showHome()

    function launchedBlocked() {
        return !!Window.window && (Window.window._streamJustEnded === true || Window.window._streamLaunching === true)
    }
    function openApp(row, name, running) {
        if (launchedBlocked()) return
        if (!running && apps.getRunningAppId() !== 0) {
            otherRunning.appName = apps.getRunningAppName()
            otherRunning.open()
            return
        }
        var session = apps.createSessionForApp(row)
        if (!session) return
        var comp = Qt.createComponent("StreamSegue.qml")
        if (comp.status !== Component.Ready) { console.warn("StreamSegue.qml not ready:", comp.errorString()); return }
        var segue = comp.createObject(stackView, { "appName": name, "hostName": root.hostName, "session": session, "isResume": running })
        if (Window.window) Window.window.markStreamLaunching()
        stackView.push(segue)
    }
    property bool ending: false
    function endRunning() {
        ending = true
        apps.quitRunningApp()
    }
    Connections {
        target: ComputerManager
        function onQuitAppCompleted(error) {
            if (!root.ending) return
            root.ending = false
            if (error && root.home) root.home.showError(String(error))
        }
    }

    component PButton: Rectangle {
        id: b
        property string text: ""
        property bool primary: false
        signal clicked()
        height: 34; width: bT.implicitWidth + 28; radius: 4
        color: primary ? (bMa.containsMouse ? c.accentHover : c.accent) : c.card
        border.width: primary ? 0 : 1
        border.color: bMa.containsMouse ? c.text : c.control
        Text { id: bT; anchors.centerIn: parent; text: b.text; font.family: c.sans; font.pixelSize: 13; font.weight: Font.Medium
               color: b.primary ? c.textOnAccent : c.text }
        MouseArea { id: bMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor; onClicked: b.clicked() }
    }

    PdHeader { id: header; anchors { left: parent.left; right: parent.right; top: parent.top } shell: root.appShell; current: "none" }

    Flickable {
        id: page
        anchors { left: parent.left; right: parent.right; top: header.bottom; bottom: parent.bottom; rightMargin: 4 }
        contentHeight: col.implicitHeight + 40
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: PdScrollBar { handleColor: c.controlHigh }

        Column {
            id: col
            x: 24; y: 20
            width: page.width - 24 - 20
            spacing: 16

            Row {
                spacing: 12
                // Back: an outlined button with a chevron made of two bars, as clear as the
                // other buttons (the canvas-drawn arrow came out nearly invisible).
                Rectangle {
                    width: 36; height: 36; radius: 4
                    color: backMa.containsMouse ? c.chip : c.card
                    border.width: 1; border.color: backMa.containsMouse ? c.text : c.control
                    anchors.verticalCenter: parent.verticalCenter
                    Item {
                        anchors.centerIn: parent; anchors.horizontalCenterOffset: -1
                        width: 10; height: 14
                        Rectangle { width: 9; height: 2; radius: 1; color: c.text; x: 1; y: 3.5; rotation: -45 }
                        Rectangle { width: 9; height: 2; radius: 1; color: c.text; x: 1; y: 8.5; rotation: 45 }
                    }
                    MouseArea { id: backMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor; onClicked: if (root.appShell) root.appShell.showHome() }
                    ToolTip.visible: backMa.containsMouse; ToolTip.text: qsTr("Back to Computers"); ToolTip.delay: 500
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Back to Computers")
                }
                Column {
                    anchors.verticalCenter: parent.verticalCenter
                    Text { text: qsTr("Host Apps"); font.family: c.sans; font.pixelSize: 22; font.weight: Font.Medium; color: c.text }
                    Text { text: qsTr("Offered by the host application on %1").arg(root.hostName); font.family: c.sans; font.pixelSize: 13; color: c.text3 }
                }
            }

            // The covers: as many columns as fit, each 3:4 like the host's box art.
            Flow {
                id: grid
                width: parent.width
                spacing: 18
                readonly property int cols: Math.max(2, Math.floor((width + spacing) / (170 + spacing)))
                readonly property real tileW: (width - (cols - 1) * spacing) / cols
                Repeater {
                    model: apps
                    delegate: Column {
                        id: tile
                        width: grid.tileW
                        spacing: 8
                        Rectangle {
                            id: cover
                            width: parent.width; height: Math.round(width * 4 / 3)
                            radius: 6; color: c.chip; clip: true
                            border.width: model.running ? 2 : 1
                            border.color: model.running ? c.accent : (coverMa.containsMouse ? c.text : c.line)
                            Text {
                                visible: art.status !== Image.Ready
                                anchors.centerIn: parent
                                text: model.name.length > 0 ? model.name.charAt(0).toUpperCase() : ""
                                font.family: c.sans; font.pixelSize: 44; font.weight: Font.DemiBold; color: c.text3
                            }
                            Image {
                                id: art
                                anchors.fill: parent; anchors.margins: cover.border.width
                                source: model.boxart
                                fillMode: Image.PreserveAspectCrop
                                asynchronous: true; cache: false
                                sourceSize.width: 400
                            }
                            Rectangle {
                                visible: model.running
                                x: 8; y: 8
                                height: 22; width: runT.implicitWidth + 14; radius: 3; color: c.accent
                                Text { id: runT; anchors.centerIn: parent; text: qsTr("Running"); font.family: c.sans; font.pixelSize: 12; font.weight: Font.Medium; color: c.textOnAccent }
                            }
                            MouseArea {
                                id: coverMa
                                anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor
                                onClicked: root.openApp(index, model.name, model.running)
                            }
                            ToolTip.visible: coverMa.containsMouse
                            ToolTip.text: model.running ? qsTr("Resume %1").arg(model.name) : qsTr("Open %1").arg(model.name)
                            ToolTip.delay: 600
                        }
                        Text {
                            width: parent.width
                            text: model.name
                            font.family: c.sans; font.pixelSize: 14; font.weight: Font.Medium; color: c.text
                            wrapMode: Text.Wrap; maximumLineCount: 2; elide: Text.ElideRight
                        }
                        Column {
                            visible: model.running
                            width: parent.width; spacing: 6
                            PButton { width: parent.width; primary: true; text: qsTr("Resume"); onClicked: root.openApp(index, model.name, true) }
                            PButton { width: parent.width; text: root.ending ? qsTr("Ending…") : qsTr("End Session"); onClicked: if (!root.ending) root.endRunning() }
                        }
                    }
                }
            }

            Text {
                visible: root._ready && apps.rowCount() === 0
                text: qsTr("The host application on %1 offers no apps.").arg(root.hostName)
                font.family: c.sans; font.pixelSize: 14; color: c.text2
            }
        }
    }

    Popup {
        id: otherRunning
        property string appName: ""
        modal: true; focus: true
        anchors.centerIn: Overlay.overlay
        width: Math.min(440, root.width - 32); padding: 24
        background: Rectangle { color: c.card; radius: 8; border.color: c.popupLine; border.width: 1 }
        Overlay.modal: Rectangle { color: c.scrim }
        Column {
            width: parent.width; spacing: 14
            Text { text: qsTr("A session is already running"); font.family: c.sans; font.pixelSize: 18; font.weight: Font.DemiBold; color: c.text }
            Text { width: parent.width; wrapMode: Text.WordWrap; font.family: c.sans; font.pixelSize: 14; color: c.text2
                   text: qsTr("%1 is running on %2. End that session before opening another app.").arg(otherRunning.appName).arg(root.hostName) }
            Row {
                anchors.right: parent.right; spacing: 8
                PButton { text: qsTr("Cancel"); onClicked: otherRunning.close() }
                PButton { primary: true; text: qsTr("End Session"); onClicked: { otherRunning.close(); root.endRunning() } }
            }
        }
    }
}
