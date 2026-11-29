import Theme 1.0
import QtQuick 2.0
import QtQuick.Controls 2.5
import QtQuick.Layouts 1.3

NavigableDialog {
    id: dialog

    // ── Public API (preserved from legacy version) ────────────────────────────
    property string text: ""
    property alias  showSpinner: spinner.visible
    property string helpText
    property string helpTextSeparator: " "

    // Default Troubleshooting URL; ErrorMessageDialog override per-case via the
    // helpUrl property inherited from NavigableDialog.
    helpUrl: ""

    // ── New API ───────────────────────────────────────────────────────────────
    // Eyebrow uppercase label above the body. Named `headerText` (not `header`)
    // to avoid colliding with Dialog's built-in `header: Item` slot.
    property string headerText: ""

    onOpened: {
        // Move keyboard focus onto the last button so keyboard / gamepad
        // navigation works as it used to with the legacy implementation.
        if (dialog.footer && dialog.footer.count > 0) {
            dialog.footer.itemAt(dialog.footer.count - 1).forceActiveFocus(Qt.TabFocus)
        }
    }

    // Phase Desk: a title, then the message. headerText may arrive in capitals; it is shown
    // as a title.
    function _title(t) {
        if (!t) return ""
        if (t !== t.toUpperCase()) return t
        var small = ["a", "an", "and", "of", "on", "the", "to", "with", "for", "in"]
        var keep = ["LAN", "PC", "IP", "VPN", "HDR", "PIN"]
        return t.toLowerCase().split(" ").map(function (w, i) {
            if (keep.indexOf(w.toUpperCase()) >= 0) return w.toUpperCase()
            if (i > 0 && small.indexOf(w) >= 0) return w
            return w.charAt(0).toUpperCase() + w.slice(1)
        }).join(" ")
    }

    contentItem: ColumnLayout {
        spacing: 12
        Label {
            visible: dialog.headerText.length > 0
            text: dialog._title(dialog.headerText)
            font.family: Theme.family
            font.pixelSize: 18
            font.weight: Font.DemiBold
            color: Theme.text
            Layout.maximumWidth: 440
        }
        Spinner {
            id: spinner
            visible: false
            running: visible
            implicitWidth: 40
            implicitHeight: 40
            Layout.alignment: Qt.AlignHCenter
        }
        Label {
            id: bodyLabel
            text: dialog.text + ((dialog.helpText && (dialog.standardButtons & Dialog.Help))
                                  ? (dialog.helpTextSeparator + dialog.helpText)
                                  : "")
            font.family: Theme.family
            font.pixelSize: 14
            lineHeight: 1.15
            color: Theme.text2
            wrapMode: Text.Wrap
            Layout.preferredWidth: Math.min(440, Math.max(280, implicitWidth))
            Layout.maximumWidth: 440
        }
    }
}
