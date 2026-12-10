import QtQuick
import QtQuick.Controls
import aion

// `tone` carries the destructive variants so call sites never write their own
// danger colours (docs/ui-guidelines.md, "Colour and theming"):
//   ""             normal button
//   "danger"       destructive entry point — danger text and icon, no fill or
//                  border at rest, Theme.dangerSoft on hover/press
//   "dangerSolid"  solid Theme.dangerFill with Theme.dangerFillInk; only the
//                  confirm button of an irreversible confirmation dialog
Button {
    id: control
    property bool primary: false
    property bool selected: false
    property bool quiet: false
    property bool pill: false
    property string tone: ""
    readonly property bool dangerTextTone: tone === "danger"
    readonly property bool dangerSolidTone: tone === "dangerSolid"
    readonly property bool darkTheme: Theme.dark
    property string iconName: ""
    property string trailingIcon: ""
    property color ink: dangerTextTone ? Theme.dangerText : Theme.iconDefault
    padding: 10
    scale: control.down ? Motion.pressScale : 1
    Behavior on scale { NumberAnimation { duration: Motion.fast; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut } }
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
                : !control.enabled ? Theme.disabledInk
                : control.dangerSolidTone ? Theme.dangerFillInk
                : control.dangerTextTone ? Theme.dangerText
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
        Behavior on color { ColorAnimation { duration: Motion.fast; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut } }
        Behavior on border.color { ColorAnimation { duration: Motion.fast; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut } }
        Rectangle {
            visible: control.visualFocus
            anchors.fill: parent
            anchors.margins: -3
            radius: parent.radius + 3
            color: "transparent"
            border.width: 2
            // One ring, always the normal accent ring — destructive buttons do not
            // get a red focus ring on top of their own colouring.
            border.color: Qt.alpha(control.palette.highlight, 0.65)
        }
        color: control.primary ? control.palette.highlight
            : control.dangerSolidTone ? (control.down ? Qt.darker(Theme.dangerFill, 1.10) : control.hovered ? Qt.lighter(Theme.dangerFill, 1.07) : Theme.dangerFill)
            : control.dangerTextTone ? (control.down || control.hovered ? Theme.dangerSoft : "transparent")
            : control.selected && !control.darkTheme ? Theme.accentInk
            : control.down || control.hovered || control.selected ? control.palette.button
            : control.quiet ? "transparent" : control.palette.base
        radius: control.pill ? height / 2 : 5
        border.width: control.dangerSolidTone ? 1
            : control.dangerTextTone ? 0
            : (!control.quiet && !control.primary) || (control.selected && !control.darkTheme) ? 1 : 0
        border.color: control.dangerSolidTone ? Qt.alpha(Theme.dangerText, 0.5)
            : control.selected && !control.darkTheme ? Theme.borderHairline : Theme.borderElevated
        opacity: control.enabled ? 1 : .58
    }
}
