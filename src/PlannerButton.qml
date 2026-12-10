import QtQuick
import QtQuick.Controls
import QtQuick.Window

Button {
    id: control
    property bool primary: false
    property bool selected: false
    property bool quiet: false
    property bool pill: false
    property bool danger: false
    readonly property bool darkTheme: palette.window.hslLightness < 0.5
    readonly property color dangerInk: darkTheme ? "#e68e83" : "#963d34"
    readonly property color dangerFill: darkTheme ? "#c98a7c" : "#963d34"
    readonly property color dangerButtonInk: darkTheme ? "#251413" : "#ffffff"
    property string iconName: ""
    property string trailingIcon: ""
    property color ink: "#73737a"
    padding: 10
    readonly property bool motion: !(Window.window && Window.window.reduceMotion)
    scale: control.down && motion ? 0.97 : 1
    Behavior on scale { enabled: control.motion; NumberAnimation { duration: 140; easing.type: Easing.BezierSpline; easing.bezierCurve: [0.23, 1, 0.32, 1, 1, 1] } }
    Accessible.role: Accessible.Button
    Accessible.name: control.text !== "" ? control.text : control.iconName
    topPadding: 5
    bottomPadding: 5
    spacing: 5
    implicitHeight: Math.max(32, implicitContentHeight + topPadding + bottomPadding)
    contentItem: Item {
        implicitWidth: (control.iconName ? 16 : 0) + (control.iconName && control.text ? control.spacing + 3 : 0)
            + Math.ceil(captionMetrics.advanceWidth) + (control.trailingIcon ? 14 + control.spacing + 3 : 0)
        implicitHeight: control.text ? caption.implicitHeight : 16
        TextMetrics { id: captionMetrics; text: control.text; font: control.font }
        Text {
            id: caption
            x: control.iconName ? 16 + control.spacing + 3 : 0
            width: Math.max(0, parent.width - x - (control.trailingIcon ? 14 + control.spacing + 3 : 0))
            height: parent.height
            visible: control.text !== ""
            text: control.text
            textFormat: Text.PlainText
            font: control.font
            horizontalAlignment: control.iconName ? Text.AlignLeft : Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            color: control.primary ? control.palette.highlightedText
                : !control.enabled ? "#606068"
                : control.danger ? control.dangerButtonInk
                : control.hovered || control.selected ? control.palette.windowText
                : control.quiet ? control.palette.midlight : control.palette.windowText
        }
        LineIcon {
            anchors.verticalCenter: parent.verticalCenter
            x: caption.x + caption.width + control.spacing + 3
            width: 14; height: 14
            visible: control.trailingIcon !== ""
            name: control.trailingIcon
            ink: caption.color
        }
        LineIcon {
            anchors.verticalCenter: parent.verticalCenter
            x: control.text ? 0 : (parent.width - width) / 2
            visible: control.iconName !== ""
            name: control.iconName
            ink: control.ink
        }
    }
    background: Rectangle {
        Behavior on color { ColorAnimation { duration: 130; easing.type: Easing.OutCubic } }
        Behavior on border.color { ColorAnimation { duration: 130; easing.type: Easing.OutCubic } }
        Rectangle {
            visible: control.visualFocus
            anchors.fill: parent
            anchors.margins: -3
            radius: parent.radius + 3
            color: "transparent"
            border.width: 2
            border.color: control.danger ? Qt.alpha(control.dangerInk, 0.75) : Qt.alpha(control.palette.highlight, 0.65)
        }
        color: control.primary ? control.palette.highlight
            : control.danger ? (control.down ? Qt.darker(control.dangerFill, 1.10) : control.hovered ? Qt.lighter(control.dangerFill, 1.07) : control.dangerFill)
            : control.selected && !control.darkTheme ? "#ffffff"
            : control.down || control.hovered || control.selected ? control.palette.button
            : control.quiet ? "transparent" : control.palette.base
        radius: control.pill ? height / 2 : 5
        border.width: control.danger ? 1
            : (!control.quiet && !control.primary) || (control.selected && !control.darkTheme) ? 1 : 0
        border.color: control.danger ? Qt.alpha(control.dangerInk, 0.5)
            : control.selected && !control.darkTheme ? "#14000000" : (control.darkTheme ? "#1fffffff" : "#29000000")
        opacity: control.enabled ? 1 : .58
    }
}
