import QtQuick
import WindowChrome 1.0

// Phase Desk: the bar along the top of every page — the app's mark and name on the left,
// Computers / Settings on the right. `current` is the page it sits on.
Rectangle {
    id: bar
    property var shell: null
    property string current: "computers"     // computers | settings | none
    readonly property var c: PdC
    height: 56
    color: c.header
    Rectangle { anchors { left: parent.left; right: parent.right; bottom: parent.bottom } height: 1; color: c.line }
    Row {
        anchors { left: parent.left; leftMargin: 24; verticalCenter: parent.verticalCenter }
        spacing: 10
        Image { source: "qrc:/res/local.phasedesk.PhaseDesk.svg"; width: 34; height: 34; sourceSize: Qt.size(68, 68); anchors.verticalCenter: parent.verticalCenter }
        Text { visible: bar.width >= 420; text: "Phase Desk"; font.family: c.sans; font.pixelSize: 21; font.weight: Font.DemiBold; color: c.text; anchors.verticalCenter: parent.verticalCenter }
    }
    Row {
        // Clear of minimize, maximize and close where the app draws them (Windows).
            anchors { right: parent.right; rightMargin: 24 + (WindowChrome.inset > 0 ? WindowChrome.buttonWidth * 3 : 0); verticalCenter: parent.verticalCenter }
        spacing: 4
        Repeater {
            model: [{ k: "computers", t: qsTr("Computers") }, { k: "settings", t: qsTr("Settings") }]
            delegate: Rectangle {
                readonly property bool on: bar.current === modelData.k
                height: 38; width: navT.implicitWidth + 28; radius: 4
                color: on ? c.chip : (navMa.containsMouse ? c.lineSoft : "transparent")
                Text { id: navT; anchors.centerIn: parent; text: modelData.t; font.family: c.sans; font.pixelSize: 15
                       font.weight: parent.on ? Font.Medium : Font.Normal; color: parent.on ? c.text : c.text2 }
                MouseArea {
                    id: navMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor
                    onClicked: {
                        if (parent.on || !bar.shell) return
                        if (modelData.k === "settings") bar.shell.openSettings()
                        else bar.shell.showHome()
                    }
                }
            }
        }
    }
}
