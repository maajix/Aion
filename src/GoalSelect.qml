import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import aion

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
        Behavior on border.color { ColorAnimation { duration: Motion.fast } }
    }

    delegate: PlannerMenuItem {
        required property int index
        width: ListView.view ? ListView.view.width : select.width
        label: select.textAt(index)
        selected: select.currentIndex === index
        active: select.highlightedIndex === index
    }

    popup: PlannerPopup {
        id: menu
        trigger: select
        gap: 4
        matchWidth: true
        returnFocusOnClose: true
        contentItem: ListView {
            id: options
            clip: true
            // The shell caps this at what fits in the window and flips above when needed.
            implicitHeight: Math.min(272, contentHeight)
            model: select.delegateModel
            currentIndex: select.highlightedIndex
            ScrollBar.vertical: ScrollBar {}
        }
    }
}
