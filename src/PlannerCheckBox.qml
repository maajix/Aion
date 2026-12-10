import QtQuick
import QtQuick.Controls
import aion

CheckBox {
    id: control
    spacing: 10
    padding: 0
    topPadding: 6
    bottomPadding: 6
    font.pixelSize: 13
    Accessible.role: Accessible.CheckBox
    Accessible.name: control.text

    indicator: Rectangle {
        x: control.leftPadding
        anchors.verticalCenter: parent.verticalCenter
        implicitWidth: 18
        implicitHeight: 18
        radius: 4
        color: control.checked ? control.palette.highlight : control.palette.button
        border.width: 1
        border.color: control.checked ? control.palette.highlight : control.palette.mid
        Behavior on color { ColorAnimation { duration: Motion.fast; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut } }
        Behavior on border.color { ColorAnimation { duration: Motion.fast; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut } }

        Rectangle {
            visible: control.activeFocus && !control.checked
            anchors.fill: parent
            anchors.margins: -3
            radius: parent.radius + 3
            color: "transparent"
            border.width: 2
            border.color: Qt.alpha(control.palette.highlight, 0.6)
        }

        LineIcon {
            anchors.centerIn: parent
            width: 12
            height: 12
            name: "check"
            strokeWidth: 2
            ink: control.palette.highlightedText
            opacity: control.checked ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: Motion.fast; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut } }
        }
    }

    contentItem: Label {
        text: control.text
        font: control.font
        leftPadding: control.indicator && !control.mirrored ? control.indicator.width + control.spacing : 0
        rightPadding: control.indicator && control.mirrored ? control.indicator.width + control.spacing : 0
        color: control.enabled ? control.palette.windowText : control.palette.midlight
        verticalAlignment: Text.AlignVCenter
    }
}
