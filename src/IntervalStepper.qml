import QtQuick
import QtQuick.Controls

SpinBox {
    id: stepper
    implicitHeight: 36
    implicitWidth: 78
    editable: true

    background: Rectangle {
        color: stepper.palette.base
        border.width: 1
        border.color: stepper.activeFocus ? stepper.palette.highlight : stepper.palette.mid
        radius: 6
    }

    contentItem: TextInput {
        text: stepper.displayText
        font: stepper.font
        color: stepper.palette.windowText
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        leftPadding: 0
        rightPadding: 23
        selectByMouse: true
        readOnly: !stepper.editable
        validator: stepper.validator
    }

    up.indicator: Item {
        width: 25; height: stepper.height / 2
        x: stepper.width - width
        Rectangle { width: 1; height: parent.height; color: stepper.palette.mid }
        LineIcon {
            width: 12; height: 12
            anchors.centerIn: parent
            rotation: 180
            name: "chevron"
            ink: stepper.up.pressed ? stepper.palette.windowText : stepper.palette.midlight
        }
    }

    down.indicator: Item {
        width: 25; height: stepper.height / 2
        x: stepper.width - width
        y: height
        Rectangle { width: 1; height: parent.height; color: stepper.palette.mid }
        LineIcon {
            width: 12; height: 12
            anchors.centerIn: parent
            name: "chevron"
            ink: stepper.down.pressed ? stepper.palette.windowText : stepper.palette.midlight
        }
    }
}
