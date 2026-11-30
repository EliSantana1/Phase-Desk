import QtQuick
import QtQuick.Controls
import AppUpdate 1.0
import SessionWindows 1.0

// Phase Desk: the window's content. Three pages and nothing else:
//   0  Computers   (PhaseHome — the list of computers, and every dialog that acts on one)
//   1  Host Apps   (PhaseHostApps — only reachable from a computer's menu, and only when
//                   Settings → About → Compatibility Options → "Show additional host
//                   features" is on)
//   2  Settings    (PhaseSettings)
// Sessions (connecting, the stream itself, ending) are pushed above this by main.qml's
// StackView and always come back here, to whichever page was showing.
FocusScope {
    id: appShell
    focus: true

    property int currentPage: 0
    property int _settingsReturnPage: 0

    // Host Apps: the computer, by uuid (rows move when computers are renamed or found).
    property string _appsUuid: ""
    property var    _appsModel: null
    property string _appsHostName: ""

    // Kept for the dialogs and screens that read it; the window has a normal title bar.
    readonly property real titleInset: 0

    readonly property var c: PdC
    Rectangle { anchors.fill: parent; color: c.floor }

    // ── Navigation ──────────────────────────────────────────────────────────────────────
    function showHome() { currentPage = 0 }

    function openSettings() {
        if (currentPage !== 2) _settingsReturnPage = currentPage
        currentPage = 2
    }
    function closeSettings() { currentPage = _settingsReturnPage === 2 ? 0 : _settingsReturnPage }

    function openHostApps(computerIndex, computerModel, hostName) {
        if (!computerModel) return
        _appsModel = computerModel
        _appsUuid = computerModel.uuidAt(computerIndex)
        _appsHostName = hostName || ""
        currentPage = 1
    }

    // Older code paths that used to open StreamLight's library or host section: in Phase
    // Desk every one of them lands on Computers.
    function showApps() { currentPage = 0 }
    function openHostSection() { currentPage = 0 }

    function openAddPc() {
        currentPage = 0
        if (homeLoader.item) homeLoader.item.openAddPc()
    }

    // No-ops kept so shared code (dialogs, the launch screen) can call them safely.
    function noteStreamEnded() {}
    function takeOverBar(owner) {}
    function releaseBar(owner) {}

    function _goBack() {
        if (currentPage === 2) { closeSettings(); return true }
        if (currentPage === 1) { currentPage = 0; return true }
        return false
    }
    Keys.onEscapePressed: function (event) { event.accepted = _goBack() }
    Keys.onBackPressed:   function (event) { event.accepted = _goBack() }

    onCurrentPageChanged: {
        if      (currentPage === 0 && homeLoader.item)     homeLoader.item.forceActiveFocus()
        else if (currentPage === 1 && appsLoader.item)     appsLoader.item.forceActiveFocus()
        else if (currentPage === 2 && settingsLoader.item) settingsLoader.item.forceActiveFocus()
    }

    // ── Pages ───────────────────────────────────────────────────────────────────────────
    // Computers stays loaded the whole time: it owns the computer list and the polling.
    Loader {
        id: homeLoader
        anchors.fill: parent
        visible: appShell.currentPage === 0
        focus: appShell.currentPage === 0
        source: "qrc:/gui/PhaseHome.qml"
        onLoaded: {
            item.appShell = appShell
            if (appShell.currentPage === 0) item.forceActiveFocus()
        }
    }

    Loader {
        id: appsLoader
        anchors.fill: parent
        active: appShell.currentPage === 1
        visible: active
        focus: active
        source: "qrc:/gui/PhaseHostApps.qml"
        onLoaded: {
            item.appShell = appShell
            item.home = homeLoader.item
            item.computerModel = appShell._appsModel
            item.hostUuid = appShell._appsUuid
            item.hostName = appShell._appsHostName
            item.forceActiveFocus()
        }
    }

    Loader {
        id: settingsLoader
        anchors.fill: parent
        active: appShell.currentPage === 2
        visible: active
        focus: active
        source: "qrc:/gui/PhaseSettings.qml"
        onLoaded: {
            item.appShell = appShell
            item.forceActiveFocus()
        }
    }

    // ── Short notices ───────────────────────────────────────────────────────────────────
    function notice(text, ms) {
        noticeText.text = text
        noticeBox.opacity = 1
        noticeTimer.interval = ms || 4000
        noticeTimer.restart()
    }
    Rectangle {
        id: noticeBox
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom; anchors.bottomMargin: updateBar.visible ? updateBar.height + 36 : 24
        width: Math.min(noticeText.implicitWidth + 32, parent.width - 32)
        height: noticeText.implicitHeight + 20
        radius: 6
        color: c.text
        opacity: 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 180 } }
        Text {
            id: noticeText
            anchors.centerIn: parent
            width: Math.min(implicitWidth, appShell.width - 64)
            wrapMode: Text.WordWrap
            font.family: c.sans; font.pixelSize: 14
            color: c.floor
        }
        Timer { id: noticeTimer; onTriggered: noticeBox.opacity = 0 }
    }

    // ── Update notice (AppUpdate: a newer Phase Desk release on GitHub) ─────────────────
    Component.onCompleted: AppUpdate.check()
    component UpdBtn: Rectangle {
        id: ub
        property string text: ""
        property bool primary: false
        signal clicked()
        height: 32; width: ubT.implicitWidth + 24; radius: 4
        color: primary ? c.accent : c.card
        border.width: primary ? 0 : 1; border.color: ubMa.containsMouse ? c.text : c.control
        Text { id: ubT; anchors.centerIn: parent; text: ub.text; font.family: c.sans; font.pixelSize: 13; font.weight: Font.Medium; color: ub.primary ? c.textOnAccent : c.text }
        MouseArea { id: ubMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor; onClicked: ub.clicked() }
        Accessible.role: Accessible.Button
        Accessible.name: text
    }
    Rectangle {
        id: updateBar
        visible: (AppUpdate.available !== "" || AppUpdate.busy) && appShell.currentPage === 0
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom; anchors.bottomMargin: 24
        // As wide as its content on one line; in a narrow window the buttons go under the text.
        readonly property real naturalW: updText.implicitWidth + 16
                                         + (AppUpdate.busy ? 0 : updNow.width + updIgnore.width + updLater.width + 30)
        width: Math.min(naturalW + 32, parent.width - 32)
        height: updFlow.implicitHeight + 20; radius: 6
        color: c.card; border.color: c.line; border.width: 1
        Flow {
            id: updFlow
            x: 16; y: 10; width: parent.width - 32
            spacing: 10
            Text {
                id: updText
                text: AppUpdate.status !== "" ? AppUpdate.status : qsTr("Phase Desk %1 is available").arg(AppUpdate.available)
                width: Math.min(implicitWidth + 6, updFlow.width); height: Math.max(32, contentHeight)
                verticalAlignment: Text.AlignVCenter; wrapMode: Text.Wrap
                font.family: c.sans; font.pixelSize: 14; color: c.text
            }
            UpdBtn {
                id: updNow; visible: !AppUpdate.busy; text: qsTr("Update Now"); primary: true
                onClicked: SessionWindows.anyOpen() ? appShell.notice(qsTr("Close your open sessions first, then update."), 5000)
                                                    : AppUpdate.install()
            }
            UpdBtn { id: updIgnore; visible: !AppUpdate.busy; text: qsTr("Ignore This Version"); onClicked: AppUpdate.ignore() }
            UpdBtn { id: updLater; visible: !AppUpdate.busy; text: qsTr("Not Now"); onClicked: AppUpdate.dismiss() }
        }
    }
}
