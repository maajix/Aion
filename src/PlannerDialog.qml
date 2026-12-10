import QtQuick
import QtQuick.Controls

Dialog {
    id: dialog
    modal: true
    padding: 20

    background: Rectangle {
        color: dialog.palette.window.hslLightness < 0.5 ? dialog.palette.alternateBase : "#ffffff"
        border.color: dialog.palette.window.hslLightness < 0.5 ? dialog.palette.mid : "#14000000"
        radius: 12
    }

    readonly property bool animate: !(Overlay.overlay && Overlay.overlay.Window.window
        && Overlay.overlay.Window.window.reduceMotion)

    // Below this dialog width a side panel beside the content would push the main
    // column past the dialog edge, so dialogs stack the panel under the content.
    readonly property int narrowBodyWidth: 720

    Overlay.modal: Rectangle {
        color: "#a0000000"
        Behavior on opacity { enabled: dialog.animate; NumberAnimation { duration: 140 } }
    }

    enter: Transition {
        enabled: dialog.animate
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 180; easing.type: Easing.BezierSpline; easing.bezierCurve: [0.23, 1, 0.32, 1, 1, 1] }
            NumberAnimation { property: "scale"; from: 0.96; to: 1; duration: 180; easing.type: Easing.BezierSpline; easing.bezierCurve: [0.23, 1, 0.32, 1, 1, 1] }
        }
    }
    exit: Transition {
        enabled: dialog.animate
        NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 100; easing.type: Easing.BezierSpline; easing.bezierCurve: [0.23, 1, 0.32, 1, 1, 1] }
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
