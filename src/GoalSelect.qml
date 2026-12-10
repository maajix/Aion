import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window

ComboBox {
    id: select
    // Re-applies the wanted index after the model is replaced (language change resets ComboBox).
    property int desiredIndex: -1
    Binding {
        target: select
        property: "currentIndex"
        value: select.desiredIndex
        when: select.desiredIndex >= 0
        restoreMode: Binding.RestoreNone
    }
    onModelChanged: if (desiredIndex >= 0) Qt.callLater(() => { select.currentIndex = select.desiredIndex })
    implicitHeight: 36
    leftPadding: 11
    rightPadding: 30
    topPadding: 1
    bottomPadding: 1

    contentItem: Text {
        text: select.displayText
        textFormat: Text.PlainText
        font: select.font
        color: select.enabled ? select.palette.windowText : select.palette.midlight
        elide: Text.ElideRight
        verticalAlignment: Text.AlignVCenter
    }

    indicator: LineIcon {
        x: select.width - width - 10
        anchors.verticalCenter: parent.verticalCenter
        width: 14; height: 14
        name: "chevron"
        ink: select.enabled ? select.palette.midlight : select.palette.mid
    }

    background: Rectangle {
        radius: 6
        color: select.palette.base
        border.width: 1
        border.color: select.activeFocus || select.popup.visible ? select.palette.highlight : select.palette.mid
        Behavior on border.color { ColorAnimation { duration: 150 } }
    }

    delegate: ItemDelegate {
        id: row
        required property int index
        width: ListView.view ? ListView.view.width : select.width
        height: 32
        horizontalPadding: 8
        verticalPadding: 0
        highlighted: select.highlightedIndex === index
        text: select.textAt(index)
        background: Rectangle {
            radius: 6
            color: row.highlighted ? (select.palette.window.hslLightness < 0.5 ? "#232329" : "#f1f0ee")
                : "transparent"
            Behavior on color { ColorAnimation { duration: 120; easing.type: Easing.OutCubic } }
        }
        contentItem: RowLayout {
            spacing: 8
            Text {
                Layout.fillWidth: true
                text: row.text
                textFormat: Text.PlainText
                font: select.font
                color: row.highlighted ? select.palette.windowText : select.palette.midlight
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
            }
            LineIcon {
                visible: select.currentIndex === index
                Layout.preferredWidth: 14; Layout.preferredHeight: 14
                name: "check"
                ink: select.palette.highlight
            }
        }
    }

    popup: Popup {
        id: menu
        y: select.height + 4
        width: select.width
        padding: 4
        implicitHeight: Math.min(280, options.contentHeight + 8)
        enter: Transition {
            enabled: !(Overlay.overlay && Overlay.overlay.Window.window && Overlay.overlay.Window.window.reduceMotion)
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 150; easing.type: Easing.BezierSpline; easing.bezierCurve: [0.23, 1, 0.32, 1] }
        }
        exit: Transition {
            enabled: !(Overlay.overlay && Overlay.overlay.Window.window && Overlay.overlay.Window.window.reduceMotion)
            NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 100; easing.type: Easing.BezierSpline; easing.bezierCurve: [0.23, 1, 0.32, 1] }
        }
        background: Rectangle {
            radius: 8
            color: select.palette.alternateBase
            border.width: 1
            border.color: select.palette.window.hslLightness < 0.5 ? "#26ffffff" : "#22000000"
        }
        contentItem: ListView {
            id: options
            clip: true
            implicitHeight: contentHeight
            model: select.delegateModel
            currentIndex: select.highlightedIndex
            ScrollBar.vertical: ScrollBar {}
        }
    }
}
