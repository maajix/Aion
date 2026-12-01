import QtQuick
import QtQuick.Controls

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
    leftPadding: 10
    rightPadding: 29
    topPadding: 1
    bottomPadding: 1

    contentItem: Text {
        text: select.displayText
        textFormat: Text.PlainText
        font: select.font
        color: select.palette.windowText
        elide: Text.ElideRight
        verticalAlignment: Text.AlignVCenter
    }

    indicator: LineIcon {
        x: select.width - width - 7
        anchors.verticalCenter: parent.verticalCenter
        name: "chevron"
        ink: select.enabled ? select.palette.windowText : select.palette.midlight
    }

    background: Rectangle {
        radius: 5
        color: select.palette.base
        border.color: select.activeFocus || select.popup.visible ? select.palette.highlight : select.palette.mid
    }

    delegate: ItemDelegate {
        required property int index
        width: ListView.view ? ListView.view.width : select.width
        height: 26
        horizontalPadding: 10
        verticalPadding: 0
        highlighted: select.highlightedIndex === index
        text: select.textAt(index)
        contentItem: Text {
            text: parent.text
            textFormat: Text.PlainText
            font: select.font
            color: parent.highlighted ? select.palette.highlightedText : select.palette.windowText
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
        background: Rectangle { color: parent.highlighted ? select.palette.highlight : select.palette.base }
    }

    popup: Popup {
        y: select.height
        width: select.width
        padding: 1
        implicitHeight: Math.min(255, options.contentHeight + 2)
        background: Rectangle { color: select.palette.base; border.color: select.palette.mid }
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
