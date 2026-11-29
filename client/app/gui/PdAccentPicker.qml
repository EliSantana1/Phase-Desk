import QtQuick
import QtQuick.Controls
import Theme 1.0

// Settings → Appearance → Accent color. One swatch shows the colour in use; a click opens the
// choices: nine named colours and Custom, where any colour can be picked or typed.
Item {
    id: ap
    readonly property var c: PdC
    implicitWidth: 40
    implicitHeight: 40

    function labelFor(k) {
        switch (k) {
        case "teal": return qsTr("Teal")
        case "blue": return qsTr("Blue")
        case "indigo": return qsTr("Indigo")
        case "purple": return qsTr("Purple")
        case "rose": return qsTr("Rose")
        case "red": return qsTr("Red")
        case "orange": return qsTr("Orange")
        case "green": return qsTr("Green")
        case "graphite": return qsTr("Graphite")
        case "custom": return qsTr("Custom")
        }
        return k
    }
    readonly property string currentLabel: Theme.accentKey === "custom"
                                           ? qsTr("Custom (%1)").arg(String(Theme.customAccent).toUpperCase())
                                           : labelFor(Theme.accentKey)

    // ── The swatch in the settings row ──────────────────────────────────────────────────
    Rectangle {
        id: sw
        anchors.fill: parent
        radius: width / 2
        color: c.accent
        border.width: 2
        border.color: swMa.containsMouse || pop.opened || activeFocus ? c.text : c.card
        activeFocusOnTab: true
        Accessible.role: Accessible.Button
        Accessible.name: qsTr("Accent color: %1").arg(ap.currentLabel)
        Keys.onSpacePressed: pop.open()
        Keys.onReturnPressed: pop.open()
        Rectangle { anchors.fill: parent; anchors.margins: -3; radius: width / 2; color: "transparent"; border.width: 1; border.color: c.line }
        MouseArea { id: swMa; objectName: "pdAccentSwatch"; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor; onClicked: pop.open() }
        ToolTip.visible: swMa.containsMouse && !pop.opened
        ToolTip.text: ap.currentLabel
        ToolTip.delay: 400
    }

    // ── The choices ─────────────────────────────────────────────────────────────────────
    Popup {
        id: pop
        x: ap.width - width
        y: ap.height + 8
        width: 312
        padding: 16
        focus: true
        background: Rectangle { color: c.card; radius: 8; border.color: c.popupLine; border.width: 1 }

        property bool custom: false
        property real hue: 0
        property real sat: 1
        property real val: 0.5
        readonly property color picked: Qt.hsva(hue, sat, val, 1)
        property string hovered: ""

        function loadColor(col) {
            col = Qt.color(col)
            hue = col.hsvHue < 0 ? 0 : col.hsvHue
            sat = col.hsvSaturation
            val = col.hsvValue
            hexField.text = String(Qt.hsva(hue, sat, val, 1)).toUpperCase()
        }
        onOpened: {
            custom = Theme.accentKey === "custom"
            loadColor(Theme.accentKey === "custom" ? Theme.customAccent : c.accent)
        }
        onPickedChanged: if (!hexField.activeFocus) hexField.text = String(picked).toUpperCase()

        contentItem: Column {
            spacing: 12

            Text { text: qsTr("Accent Color"); font.family: c.sans; font.pixelSize: 15; font.weight: Font.DemiBold; color: c.text }

            Grid {
                columns: 5
                spacing: 12
                Repeater {
                    model: Theme.pdAccents
                    delegate: Rectangle {
                        readonly property bool chosen: Theme.accentKey === modelData.key
                        width: 44; height: 44; radius: 22
                        color: Theme.light ? modelData.light : modelData.dark
                        border.width: chosen ? 3 : 0
                        border.color: c.card
                        Rectangle { anchors.fill: parent; anchors.margins: -3; radius: width / 2; color: "transparent"
                                    border.width: parent.chosen || swatchMa.containsMouse ? 2 : 0; border.color: c.text }
                        MouseArea {
                            id: swatchMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor
                            onEntered: pop.hovered = modelData.key
                            onExited: if (pop.hovered === modelData.key) pop.hovered = ""
                            onClicked: { Theme.setAccentChoice(modelData.key); pop.custom = false; pop.close() }
                        }
                        Accessible.role: Accessible.Button
                        Accessible.name: ap.labelFor(modelData.key)
                    }
                }
                // Custom: a colour wheel ring, or the custom colour itself once there is one.
                Rectangle {
                    readonly property bool chosen: Theme.accentKey === "custom"
                    width: 44; height: 44; radius: 22
                    color: chosen ? Theme.customAccent : c.card
                    border.width: chosen ? 3 : 1
                    border.color: chosen ? c.card : c.control
                    Rectangle { anchors.fill: parent; anchors.margins: -3; radius: width / 2; color: "transparent"
                                border.width: parent.chosen || customMa.containsMouse || pop.custom ? 2 : 0; border.color: c.text }
                    Canvas {
                        visible: !parent.chosen
                        anchors.centerIn: parent; width: 26; height: 26
                        onPaint: {
                            var g = getContext("2d"); g.reset()
                            for (var i = 0; i < 12; ++i) {
                                g.beginPath(); g.moveTo(13, 13)
                                g.arc(13, 13, 12, i * Math.PI / 6, (i + 1) * Math.PI / 6)
                                g.closePath()
                                g.fillStyle = Qt.hsva(i / 12, 0.75, 0.9, 1); g.fill()
                            }
                        }
                    }
                    MouseArea {
                        id: customMa; objectName: "pdAccentCustom"; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor
                        onEntered: pop.hovered = "custom"
                        onExited: if (pop.hovered === "custom") pop.hovered = ""
                        onClicked: pop.custom = !pop.custom
                    }
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Custom color")
                }
            }

            Text {
                width: parent.width
                text: pop.hovered !== "" ? ap.labelFor(pop.hovered) : ap.currentLabel
                font.family: c.sans; font.pixelSize: 13; color: c.text2
            }

            // ── Custom ──────────────────────────────────────────────────────────────────
            Column {
                visible: pop.custom
                width: parent.width
                spacing: 10

                Rectangle { width: parent.width; height: 1; color: c.lineSoft }

                // Saturation (across) and brightness (down) for the hue below.
                Rectangle {
                    id: svBox
                    width: parent.width; height: 140; radius: 4
                    color: Qt.hsva(pop.hue, 1, 1, 1)
                    Rectangle {
                        anchors.fill: parent; radius: 4
                        gradient: Gradient { orientation: Gradient.Horizontal
                            GradientStop { position: 0; color: "#FFFFFFFF" } GradientStop { position: 1; color: "#00FFFFFF" } }
                    }
                    Rectangle {
                        anchors.fill: parent; radius: 4
                        gradient: Gradient {
                            GradientStop { position: 0; color: "#00000000" } GradientStop { position: 1; color: "#FF000000" } }
                    }
                    Rectangle {
                        x: pop.sat * svBox.width - 7; y: (1 - pop.val) * svBox.height - 7
                        width: 14; height: 14; radius: 7; color: "transparent"
                        border.width: 2; border.color: pop.val > 0.5 && pop.sat < 0.5 ? "#000000" : "#FFFFFF"
                    }
                    MouseArea {
                        anchors.fill: parent; cursorShape: Qt.CrossCursor; preventStealing: true
                        function setAt(m) { pop.sat = Math.max(0, Math.min(1, m.x / width)); pop.val = Math.max(0, Math.min(1, 1 - m.y / height)) }
                        onPressed: function (m) { setAt(m) }
                        onPositionChanged: function (m) { if (pressed) setAt(m) }
                    }
                }

                // Hue.
                Rectangle {
                    id: hueBar
                    width: parent.width; height: 14; radius: 7
                    gradient: Gradient { orientation: Gradient.Horizontal
                        GradientStop { position: 0.000; color: "#FF0000" } GradientStop { position: 0.167; color: "#FFFF00" }
                        GradientStop { position: 0.333; color: "#00FF00" } GradientStop { position: 0.500; color: "#00FFFF" }
                        GradientStop { position: 0.667; color: "#0000FF" } GradientStop { position: 0.833; color: "#FF00FF" }
                        GradientStop { position: 1.000; color: "#FF0000" } }
                    Rectangle {
                        x: pop.hue * hueBar.width - 8; y: -2
                        width: 16; height: 18; radius: 4; color: Qt.hsva(pop.hue, 1, 1, 1)
                        border.width: 2; border.color: "#FFFFFF"
                    }
                    MouseArea {
                        anchors.fill: parent; anchors.margins: -6; cursorShape: Qt.ArrowCursor; preventStealing: true
                        function setAt(m) { pop.hue = Math.max(0, Math.min(0.9999, (m.x - 6) / hueBar.width)) }
                        onPressed: function (m) { setAt(m) }
                        onPositionChanged: function (m) { if (pressed) setAt(m) }
                    }
                }

                Row {
                    spacing: 10
                    Rectangle { width: 40; height: 40; radius: 20; color: pop.picked; border.width: 1; border.color: c.line }
                    PdField {
                        id: hexField
                        width: 110
                        font.family: c.mono
                        maximumLength: 7
                        validator: RegularExpressionValidator { regularExpression: /#?[0-9A-Fa-f]{0,6}/ }
                        onTextEdited: {
                            var t = text.replace("#", "")
                            if (t.length === 6) pop.loadColorKeepText("#" + t)
                        }
                        Accessible.name: qsTr("Hex color code")
                    }
                    PdButton {
                        primary: true
                        text: qsTr("Use Color")
                        onClicked: { Theme.setAccentChoice("custom", pop.picked); pop.close() }
                    }
                }
                Text {
                    width: parent.width; wrapMode: Text.WordWrap
                    text: qsTr("Text on buttons switches between white and dark to stay readable.")
                    font.family: c.sans; font.pixelSize: 12; color: c.text3
                }
            }
        }

        function loadColorKeepText(col) {
            col = Qt.color(col)
            hue = col.hsvHue < 0 ? hue : col.hsvHue
            sat = col.hsvSaturation
            val = col.hsvValue
        }
    }
}
