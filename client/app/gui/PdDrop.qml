import QtQuick
import QtQuick.Controls

// Phase Desk drop-down list: options [{ t: label, v: value }].
Rectangle {
    id: dd
    readonly property var c: PdC
    property var options: []        // [{ t, v }]
    property var value
    signal picked(var v)
    width: 290; height: Math.max(38, ddLabel.implicitHeight + 16); radius: 4
    color: c.card; border.width: 1; border.color: ddMa.containsMouse ? c.text : c.control
    function open() { ddPop.open() }
    function _index() { for (var i = 0; i < options.length; ++i) if (options[i].v === value) return i; return 0 }
    function labelFor(v) { for (var i = 0; i < options.length; ++i) if (options[i].v === v) return options[i].t; return options.length ? options[0].t : "" }
    Text { id: ddLabel; anchors.left: parent.left; anchors.leftMargin: 12; anchors.right: chev.left; anchors.rightMargin: 8; anchors.verticalCenter: parent.verticalCenter
           text: dd.labelFor(dd.value); wrapMode: Text.Wrap; font.family: c.sans; font.pixelSize: 14; color: c.text }
    Text { id: chev; anchors.right: parent.right; anchors.rightMargin: 12; anchors.verticalCenter: parent.verticalCenter; text: "⌄"; font.pixelSize: 16; color: c.text2 }
    MouseArea { id: ddMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor; onClicked: ddPop.open() }
    Popup {
        id: ddPop
        width: dd.width; padding: 4
        // Always inside the window: below the box when the list fits there (or there is more
        // room below than above), otherwise above it; shortened to the room there is, and the
        // list scrolls. Worked out each time it opens, since the box may have moved.
        property real room: 260
        property bool above: false
        y: above ? -height - 4 : dd.height + 4
        height: Math.min(ddList.contentHeight + 8, 260, room)
        onAboutToShow: {
            var ov = dd.Window.window ? dd.Window.window.contentItem : null
            if (!ov) { above = false; room = 260; return }
            var top = dd.mapToItem(ov, 0, 0).y
            var below = ov.height - (top + dd.height) - 12
            var over = top - 12
            var want = Math.min(ddList.contentHeight + 8, 260)
            above = below < want && over > below
            room = Math.max(80, above ? over : below)
            ddList.positionViewAtIndex(Math.max(0, dd._index()), ListView.Contain)
        }
        background: Rectangle { color: c.card; radius: 6; border.color: c.popupLine; border.width: 1 }
        ListView {
            id: ddList
            anchors.fill: parent; clip: true; boundsBehavior: Flickable.StopAtBounds
            model: dd.options
            ScrollBar.vertical: PdScrollBar { id: ddSb; handleColor: c.controlHigh }
            delegate: Rectangle {
                width: ddList.width - (ddSb.visible && ddList.contentHeight > ddList.height ? 12 : 0); height: Math.max(36, optText.implicitHeight + 14); radius: 4
                color: modelData.v === dd.value ? c.accentSoft : (om.containsMouse ? c.floor : "transparent")
                Text { id: optText; anchors.verticalCenter: parent.verticalCenter; x: 10; width: parent.width - 20; wrapMode: Text.Wrap; text: modelData.t; font.family: c.sans; font.pixelSize: 14
                       font.weight: modelData.v === dd.value ? Font.DemiBold : Font.Normal; color: c.text }
                MouseArea { id: om; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor
                    onClicked: { dd.picked(modelData.v); ddPop.close() } }
            }
        }
    }
}
