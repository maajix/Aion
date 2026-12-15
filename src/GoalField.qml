import QtQuick
import QtQuick.Controls
import aion

TextField {
    id: control
    property bool bordered: true
    implicitHeight: 36
    color: palette.windowText
    // The role, not an alpha of the text ink: a fixed 0.32 over `base` measured 2.05:1 in
    // light, below the 4.5:1 placeholder floor (issue #37). Theme.placeholderText answers
    // for both themes; call sites keep their own overrides where they have them.
    placeholderTextColor: Theme.placeholderText
    selectionColor: palette.highlight
    selectedTextColor: palette.highlightedText
    leftPadding: 10
    rightPadding: 10
    topPadding: 4
    bottomPadding: 4
    background: Rectangle {
        color: control.bordered ? control.palette.base : "transparent"
        radius: 6
        border.width: control.bordered ? 1 : 0
        border.color: control.activeFocus ? control.palette.highlight : control.palette.mid
        Behavior on border.color { ColorAnimation { duration: Motion.fast } }
    }
}
