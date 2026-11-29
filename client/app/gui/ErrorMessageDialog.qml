import QtQuick 2.0
import QtQuick.Controls 2.2

import SystemProperties 1.0

NavigableMessageDialog {
    headerText: qsTr("Error")
    // No Help button: Phase Desk has no help pages to open.
    standardButtons: Dialog.Ok
}
