import Theme 1.0
import QtQuick 2.0
import QtQuick.Controls 2.5

Dialog {
    id: navDialog

    // 7.0.0: the shared spring in and quick out (PopEnter/PopExit), off with Reduce animations.
    enter: PopEnter {}
    exit: PopExit {}

    modal: true
    anchors.centerIn: Overlay.overlay

    // Theme.scrim over the page, like every dialog opened on one (6.3.1, §80.9). This used to
    // be `Item {}` — no dim at all — so a confirmation or an error sat on a fully lit page while
    // Power, Update and Options darkened theirs. The rule now (option A, chosen by Marcello on
    // 24/09/2026): a scrim when a dialog opens on a page; none on the small editors that open
    // over another dialog or over Settings — the profile name, the custom resolution and frame
    // rate, the rebinding dialogs — so nothing is ever darkened twice. Every message and
    // confirmation built on this opens on a page.
    Overlay.modal: Rectangle { color: Theme.scrim }
    Overlay.modeless: Item {}

    // When true the affirmative button (Ok / Yes) is rendered in danger red
    // instead of accent green. Inherited by NavigableMessageDialog.
    property bool affirmativeIsDanger: false

    // Help URL opened when DialogButtonBox emits helpRequested (Dialog.Help in
    // standardButtons). Empty by default; subclasses or call sites set it.
    property string helpUrl: ""

    // The window scale every other dialog is drawn at (6.3.1). This one — and with it every
    // error and confirmation in the app, which are all built on it — was still in fixed
    // pixels, so on a large screen it opened visibly smaller than the page behind it.
    // Hairlines stay 1 px, as everywhere else.
    readonly property real _u: Theme.uiScale
    function _px(n) { return Math.round(n * _u) }

    padding: 24

    // Phase Desk: custom labels for the standard buttons ("Remove" instead of "Yes").
    property string affirmativeText: ""
    property string negativeText: ""
    onAboutToShow: {
        var f = navDialog.footer
        if (!f) return
        var yes = f.standardButton(Dialog.Yes) || f.standardButton(Dialog.Ok)
        var no = f.standardButton(Dialog.No) || f.standardButton(Dialog.Cancel)
        if (yes && affirmativeText !== "") yes.text = affirmativeText
        if (no && negativeText !== "") no.text = negativeText
    }

    background: Rectangle {
        color: Theme.card
        border.color: Theme.lineHigh
        border.width: 1
        radius: 8
    }

    footer: DialogButtonBox {
        id: dialogButtonBox
        standardButtons: navDialog.standardButtons
        buttonLayout: DialogButtonBox.GnomeLayout
        alignment: Qt.AlignRight
        spacing: 8
        padding: 24
        topPadding: 4
        background: Rectangle { color: "transparent" }
        delegate: Button {
            id: btn
            readonly property int role: DialogButtonBox.buttonRole
            readonly property bool isAffirmative: role === DialogButtonBox.AcceptRole
                                                  || role === DialogButtonBox.YesRole
            readonly property bool isDanger: isAffirmative && navDialog.affirmativeIsDanger
            readonly property color _fill: isDanger ? Theme.danger : Theme.accentFill
            Keys.onReturnPressed: clicked()
            Keys.onEnterPressed:  clicked()
            Keys.onRightPressed:  nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocus)
            Keys.onLeftPressed:   nextItemInFocusChain(false).forceActiveFocus(Qt.TabFocus)
            background: Rectangle {
                implicitWidth: Math.max(96, btnLabel.implicitWidth + 32)
                implicitHeight: 36
                radius: 4
                color: btn.isAffirmative ? (btn.hovered ? Qt.darker(btn._fill, 1.12) : btn._fill) : Theme.card
                border.color: btn.activeFocus ? Theme.text : (btn.isAffirmative ? "transparent" : (btn.hovered ? Theme.text : Theme.lineHigh))
                border.width: btn.activeFocus ? 2 : 1
            }
            contentItem: Label {
                id: btnLabel
                text: btn.text
                color: btn.isAffirmative ? Theme.onColor(btn._fill) : Theme.text
                font.family: Theme.family
                font.pixelSize: 14
                font.weight: Font.Medium
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
        }

        onHelpRequested: {
            if (navDialog.helpUrl) {
                Qt.openUrlExternally(navDialog.helpUrl)
            }
            close()
        }
    }

    /*
     * The focus goes back to where it was when the dialog opened (8.0.0), and only failing that
     * to the stack. It used to go to the stack always: a confirmation opened over another popup
     * (Remove profile in Host profiles) handed the focus to the page BEHIND that popup, and the
     * D-pad drove Home while the profile dialog stayed on screen — B on the page went back, or
     * offered to quit.
     *
     * Connections and not onAboutToShow / onClosed: an instance that writes its own onClosed
     * (HomeScreen's dialogs, the profile confirmation) replaces a handler declared here, and
     * the restore must run for every one of them. A beat later (callLater), after Qt's own
     * focus hand-over at the end of the exit.
     */
    property Item _focusBefore: null
    // False for an instance that places the focus itself on closing (the profile confirmation:
    // the chip the focus came from may have just been removed).
    property bool restoreFocus: true
    Connections {
        target: navDialog
        function onAboutToShow() {
            navDialog._focusBefore = (typeof window !== "undefined" && window) ? window.activeFocusItem : null
        }
        function onClosed() {
            if (!navDialog.restoreFocus) return
            var f = navDialog._focusBefore
            navDialog._focusBefore = null
            Qt.callLater(function() {
                if (f && f.visible && f.enabled) f.forceActiveFocus()
                else if (typeof stackView !== "undefined" && stackView) stackView.forceActiveFocus()
            })
        }
    }
}
