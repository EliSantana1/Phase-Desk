import QtQuick
import QtQuick.Controls
import ShortcutManager 1.0

// Rebind a keyboard shortcut as toggleable modifiers + a single key. Modifiers
// are toggles (Ctrl/Alt/Shift, at least two required) rather than physically
// held, and the key is captured on its own — so there's no live-combo modifier
// race and Shift never mutates digits/punctuation. The key binds by hardware
// scan code, so it works on any keyboard layout.
Popup {
    id: pop

    property int action: -1
    property string actionName: ""

    signal captured(int action, int modifiers, int sdlKey, int sdlScan, string label)

    // modifier toggles
    property bool _ctrl: true
    property bool _alt: true
    property bool _shift: true
    // selected key
    property bool _haveKey: false
    property int _key: 0
    property int _scan: 0
    property string _label: ""
    // key-capture state
    property bool _keyListening: false
    property string _err: ""
    property int _conflict: -1
    property string _conflictName: ""

    readonly property int _mods:
          (_ctrl  ? ShortcutManager.SMOD_CTRL  : 0)
        | (_alt   ? ShortcutManager.SMOD_ALT   : 0)
        | (_shift ? ShortcutManager.SMOD_SHIFT : 0)
    function _modCount() { return (_ctrl ? 1 : 0) + (_alt ? 1 : 0) + (_shift ? 1 : 0) }
    readonly property bool _canSave: _modCount() >= 2 && _haveKey && _conflict < 0

    function _isModifierKey(k) {
        return k === Qt.Key_Control || k === Qt.Key_Alt || k === Qt.Key_Shift
            || k === Qt.Key_Meta || k === Qt.Key_AltGr
            || k === Qt.Key_Super_L || k === Qt.Key_Super_R
    }
    // ⚠️ By id, never by position: the model lists rows in display order (Pause sits under
    // Quit), so keyboardModel()[id] is some other action's row.
    function _rowFor(id) {
        var rows = ShortcutManager.keyboardModel()
        for (var i = 0; i < rows.length; i++) {
            if (rows[i].action === id) return rows[i]
        }
        return null
    }
    function _recheck() {
        pop._conflict = pop._haveKey ? ShortcutManager.keyboardConflict(pop.action, pop._mods, pop._key, pop._scan) : -1
        var other = pop._conflict >= 0 ? pop._rowFor(pop._conflict) : null
        pop._conflictName = other ? other.name : ""
    }
    // Turning a modifier off is blocked when it would drop below two.
    function _toggle(which) {
        if (which === "ctrl")  { if (pop._ctrl  && pop._modCount() <= 2) return; pop._ctrl  = !pop._ctrl }
        if (which === "alt")   { if (pop._alt   && pop._modCount() <= 2) return; pop._alt   = !pop._alt }
        if (which === "shift") { if (pop._shift && pop._modCount() <= 2) return; pop._shift = !pop._shift }
        pop._recheck()
    }

    modal: true
    focus: true
    parent: Overlay.overlay
    anchors.centerIn: Overlay.overlay
    width: Math.min(460, (Overlay.overlay ? Overlay.overlay.width : 460) - 32)
    padding: 24
    closePolicy: Popup.CloseOnEscape

    readonly property var c: PdC
    background: Rectangle { color: c.card; radius: 8; border.color: c.popupLine; border.width: 1 }
    Overlay.modal: Rectangle { color: c.scrim }

    component ModToggle: Rectangle {
        id: mt
        property string lbl: ""
        property bool on: false
        signal flip()
        activeFocusOnTab: true
        width: 88; height: 36; radius: 4
        color: on ? c.accentSoft : c.card
        border.width: activeFocus ? 2 : 1
        border.color: activeFocus ? c.text : (on ? c.accentLine : c.control)
        Text { anchors.centerIn: parent; text: mt.lbl; font.family: c.sans; font.pixelSize: 14
               font.weight: mt.on ? Font.Medium : Font.Normal; color: mt.on ? c.accentText : c.text2 }
        MouseArea { anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.ArrowCursor; onClicked: mt.flip() }
        Keys.onReturnPressed: flip()
        Keys.onEnterPressed:  flip()
        Keys.onSpacePressed:  flip()
    }

    contentItem: Column {
        spacing: 14

        Text { text: qsTr("Change Shortcut"); font.family: c.sans; font.pixelSize: 18; font.weight: Font.DemiBold; color: c.text }
        Text { width: parent.width; text: pop.actionName; wrapMode: Text.WordWrap; font.family: c.sans; font.pixelSize: 14; color: c.text2 }

        Text { text: qsTr("Modifiers"); font.family: c.sans; font.pixelSize: 13; font.weight: Font.Medium; color: c.text }
        Row {
            spacing: 8
            ModToggle { id: ctrlTg;  lbl: "Ctrl";  on: pop._ctrl;  onFlip: pop._toggle("ctrl") }
            ModToggle { id: altTg;   lbl: "Alt";   on: pop._alt;   onFlip: pop._toggle("alt") }
            ModToggle { id: shiftTg; lbl: "Shift"; on: pop._shift; onFlip: pop._toggle("shift") }
        }

        Text { text: qsTr("Key"); font.family: c.sans; font.pixelSize: 13; font.weight: Font.Medium; color: c.text }
        Rectangle {
            id: keyBtn
            width: parent.width; height: 44; radius: 4
            activeFocusOnTab: true
            focus: true
            color: pop._keyListening ? c.accentSoft : c.card
            border.width: (pop._keyListening || activeFocus) ? 2 : 1
            border.color: pop._keyListening ? c.accent : (activeFocus ? c.text : c.control)

            function _start() { pop._err = ""; pop._keyListening = true }
            MouseArea { anchors.fill: parent; cursorShape: Qt.ArrowCursor; onClicked: { keyBtn.forceActiveFocus(); if (!pop._keyListening) keyBtn._start() } }
            Keys.onPressed: function(event) {
                if (!pop._keyListening) {
                    if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Space) { _start(); event.accepted = true }
                    return
                }
                event.accepted = true
                if (event.isAutoRepeat) return
                if (event.key === Qt.Key_Escape) { pop._keyListening = false; return }
                if (pop._isModifierKey(event.key)) return // modifiers come from the toggles

                var t = ShortcutManager.translateQtKey(event.key, event.nativeScanCode)
                if (!t.ok) { pop._err = qsTr("That key can't be used. Try a letter, number, punctuation or function key."); return }
                pop._key = t.sdlKey; pop._scan = t.sdlScan; pop._label = t.label
                pop._haveKey = true; pop._err = ""
                pop._keyListening = false
                pop._recheck()
            }
            Text {
                anchors.centerIn: parent
                text: pop._keyListening ? qsTr("Press the key…") : (pop._haveKey ? pop._label : qsTr("Click, then press a key"))
                font.family: pop._haveKey && !pop._keyListening ? c.mono : c.sans
                font.pixelSize: 14
                color: pop._keyListening ? c.accentText : (pop._haveKey ? c.text : c.text3)
            }
        }

        Row {
            spacing: 6
            Text { text: qsTr("Shortcut:"); anchors.verticalCenter: parent.verticalCenter; font.family: c.sans; font.pixelSize: 13; color: c.text2 }
            Repeater {
                model: {
                    var a = []
                    if (pop._ctrl)  a.push("Ctrl")
                    if (pop._alt)   a.push("Alt")
                    if (pop._shift) a.push("Shift")
                    if (pop._haveKey) a.push(pop._label)
                    return a
                }
                delegate: Rectangle {
                    width: pvl.implicitWidth + 14; height: 24; radius: 3
                    color: c.chip; border.color: c.line; border.width: 1
                    Text { id: pvl; anchors.centerIn: parent; text: modelData; font.family: c.mono; font.pixelSize: 12; color: c.text }
                }
            }
        }

        Text {
            width: parent.width; wrapMode: Text.WordWrap
            visible: text !== ""
            text: pop._err !== "" ? pop._err
                : pop._modCount() < 2 ? qsTr("Keep at least two modifiers.")
                : pop._conflict >= 0 ? qsTr("Already used by “%1”. Choose a different combination.").arg(pop._conflictName)
                : ""
            font.family: c.sans; font.pixelSize: 13; color: c.danger
        }

        Row {
            anchors.right: parent.right
            spacing: 8
            PdButton { id: cancelBtn; text: qsTr("Cancel"); onClicked: pop.close() }
            PdButton { id: saveBtn; primary: true; text: qsTr("Save"); enabledState: pop._canSave; onClicked: pop._commit() }
        }
    }

    function _commit() {
        if (!_canSave) return
        pop.captured(action, _mods, _key, _scan, _label)
        pop.close()
    }

    onOpened: {
        // Pre-fill from the current binding.
        var row = _rowFor(action)
        if (row) {
            _ctrl  = (row.modifiers & ShortcutManager.SMOD_CTRL)  !== 0
            _alt   = (row.modifiers & ShortcutManager.SMOD_ALT)   !== 0
            _shift = (row.modifiers & ShortcutManager.SMOD_SHIFT) !== 0
            _haveKey = true
            _key = row.key; _scan = row.scan; _label = row.label
        } else {
            _ctrl = true; _alt = true; _shift = true
            _haveKey = false; _key = 0; _scan = 0; _label = ""
        }
        _keyListening = false; _err = ""
        _recheck()
        keyBtn.forceActiveFocus()
    }
}
