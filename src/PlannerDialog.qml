import QtQuick
import QtQuick.Controls
import aion

Dialog {
    id: dialog
    modal: true
    padding: 20

    background: Rectangle {
        color: Theme.dark ? Theme.surfaceRaised : Theme.surface
        border.color: Theme.dark ? Theme.border : Theme.borderHairline
        radius: 12
    }

    // Below this dialog width a side panel beside the content would push the main
    // column past the dialog edge, so dialogs stack the panel under the content.

    Overlay.modal: Rectangle {
        color: Theme.scrimStrong
        Behavior on opacity { NumberAnimation { duration: Motion.fast; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut } }
    }

    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Motion.enter; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut }
            NumberAnimation { property: "scale"; from: Motion.enterScale; to: 1; duration: Motion.enter; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut }
        }
    }
    exit: Transition {
        NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Motion.exit; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut }
    }

    // The Basic style places the header and footer outside the dialog's padding,
    // so the default button row needs its own inset to match the content column.
    footer: DialogButtonBox {
        visible: count > 0
        leftPadding: 20
        rightPadding: 20
        bottomPadding: 20
        topPadding: 4
        spacing: 8
        alignment: Qt.AlignRight
    }

    header: Label {
        text: dialog.title
        color: dialog.palette.windowText
        font.pixelSize: 17
        font.weight: Font.DemiBold
        padding: 20
        topPadding: 22
        bottomPadding: 8
        wrapMode: Text.WordWrap
    }
}
