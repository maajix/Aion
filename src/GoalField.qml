import QtQuick
import QtQuick.Controls
import aion

TextField {
    id: control
    property bool bordered: true
    implicitHeight: 36
    color: palette.windowText
    placeholderTextColor: Qt.alpha(palette.windowText, 0.32)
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
