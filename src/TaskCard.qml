import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Shapes

Rectangle {
    id: card
    required property var task
    required property var shell
    property bool compact: false
    property bool reorderEnabled: false
    property bool homeDrag: false
    property int completedStackCount: 0
    property bool completedStackExpanded: false
    readonly property int stackDepth: completedStackExpanded ? 0 : Math.max(0, Math.min(2, completedStackCount - 1))
    signal editRequested(var source)
    signal toggleCompleted()
    property bool editing: false
    readonly property bool done: !!card.task.done
    readonly property color goalInk: card.task.goalColor || shell.faint
    readonly property color hairline: shell.dark ? "#3a3a40" : "#d6d0c9"
    readonly property color hairlineHover: shell.dark ? "#62626b" : "#8d877f"
    readonly property color checkIdleInk: shell.dark ? "#3e3e44" : "#b8b2aa"
    implicitHeight: body.implicitHeight + 20
    color: hover.hovered ? shell.palette.button : shell.panel
    border.color: shell.active.task === task.id ? "#71583a" : shell.edge
    radius: 6
    opacity: 0
    transform: Translate { id: rise; y: 10 }
    Component.onCompleted: if (shell.reduceMotion) { opacity = 1; rise.y = 0 } else riseIn.start()
    ParallelAnimation {
        id: riseIn
        NumberAnimation { target: card; property: "opacity"; to: 1; duration: 220; easing.type: Easing.OutCubic }
        NumberAnimation { target: rise; property: "y"; to: 0; duration: 220; easing.type: Easing.OutCubic }
    }
    Repeater {
        model: card.stackDepth
        delegate: Rectangle {
            required property int index
            x: (index + 1) * 6
            y: x
            z: -index - 1
            width: card.width - 2 * x
            height: card.height
            radius: card.radius
            color: card.shell.panel
            border.color: card.shell.edge
        }
    }

    DropArea {
        id: orderTarget
        enabled: card.reorderEnabled
        anchors.fill: parent
        anchors.topMargin: -4
        anchors.bottomMargin: -4
        keys: ["planner-task"]
        onDropped: event => {
            if (event.source === card) return
            const after = event.y >= height / 2
            if (card.homeDrag) {
                card.shell.homeDrop(event.source.task, card.task, "", after)
                event.accept()
                return
            }
            const moved = event.source.task
            if ((moved.repeat || moved.previous) && !moved.done && moved.day === card.task.day) {
                card.shell.askRecurringOrder(moved, card.task.id, after)
                event.accept()
            } else if (planner.moveTask(moved.id, card.task.day, card.task.id, after))
                event.accept()
        }
    }
    Rectangle {
        visible: orderTarget.containsDrag && orderTarget.drag.source !== card
        y: orderTarget.drag.y >= orderTarget.height / 2 ? parent.height - height : 0
        width: parent.width
        height: 2
        color: card.shell.accent
        z: 2
    }

    HoverHandler {
        id: hover
        onHoveredChanged: {
            if (hovered) card.shell.hoveredTask = card.task.id
            else if (card.shell.hoveredTask === card.task.id) card.shell.hoveredTask = 0
        }
    }
    DragHandler {
        id: handler
        enabled: card.compact || card.homeDrag
        target: null
        cursorShape: Qt.ClosedHandCursor
        onActiveChanged: {
            if (!active) return
            // The task's scroll view clips anything drawn inside it.
            ghost.parent = card.Window.contentItem
            ghost.Drag.hotSpot = centroid.pressPosition
            ghost.follow(centroid.scenePosition)
            ghost.Drag.active = true
        }
        onCentroidChanged: if (active && ghost.Drag.active) ghost.follow(centroid.scenePosition)
        onGrabChanged: (transition, point) => {
            if (transition === PointerDevice.UngrabExclusive && ghost.Drag.active) {
                ghost.follow(point.scenePosition)
                ghost.Drag.drop()
            } else if (transition === PointerDevice.CancelGrabExclusive) {
                ghost.Drag.cancel()
            }
        }
    }
    Rectangle {
        id: ghost
        visible: Drag.active
        z: 100
        width: card.width
        height: card.height
        radius: card.radius
        color: card.color
        border.color: card.shell.accent
        opacity: 0.92
        Drag.keys: ["planner-task"]
        Drag.source: card
        Drag.onActiveChanged: if (!Drag.active) parent = card

        function follow(position) {
            const local = parent.mapFromItem(null, position)
            x = local.x - Drag.hotSpot.x
            y = local.y - Drag.hotSpot.y
        }

        Label {
            x: 14
            y: 7
            width: parent.width - 28
            text: card.task.title
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: card.shell.ink
            font.pixelSize: 13
        }
    }
    Rectangle {
        x: 0
        y: 9
        width: 2.5
        height: parent.height - 18
        radius: 3
        color: card.task.goalColor || "transparent"
        opacity: card.done ? .5 : 1
    }
    TapHandler {
        enabled: !card.compact && !card.homeDrag
        onTapped: card.editRequested(card)
    }

    ColumnLayout {
        id: body
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.leftMargin: 14
        anchors.rightMargin: 14
        anchors.topMargin: 10
        spacing: 8
        opacity: card.done ? 0.6 : 1

        Item {
            id: titleBox
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(titleText.implicitHeight, 17)
            // The scheduled time sits in the top-right corner instead of on a line of its own, so
            // recurring cards are as tall as every other card. Reserve room for it (plus the hover
            // menu that bleeds in from the padding) so neither overlaps the title.
            readonly property real trailing: timeText.visible ? Math.min(timeText.implicitWidth + 28, parent.width * 0.45) : 24
            Label {
                id: titleText
                visible: !card.editing
                width: Math.max(40, parent.width - parent.trailing)
                color: card.done ? card.shell.faint : card.shell.ink
                font.pixelSize: 13
                lineHeight: 1.3
                lineHeightMode: Text.ProportionalHeight
                font.strikeout: card.done
                text: card.task.title
                textFormat: Text.PlainText
                wrapMode: card.compact ? Text.Wrap : Text.NoWrap
                elide: card.compact ? Text.ElideNone : Text.ElideRight
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.IBeamCursor
                    onClicked: card.beginEdit()
                }
            }
            TextField {
                id: titleEdit
                visible: card.editing
                width: Math.max(40, parent.width - titleBox.trailing)
                padding: 0
                topPadding: 0
                bottomPadding: 0
                leftPadding: 0
                rightPadding: 0
                color: card.shell.ink
                font.pixelSize: 13
                selectByMouse: true
                background: null
                onAccepted: card.finishEdit(true)
                Keys.onEscapePressed: card.finishEdit(false)
                onActiveFocusChanged: if (!activeFocus && card.editing) card.finishEdit(true)
            }
            Label {
                id: timeText
                anchors.right: parent.right
                anchors.rightMargin: 20
                anchors.baseline: titleText.baseline
                visible: !card.editing && !!text
                color: card.shell.muted
                font.pixelSize: 12
                text: {
                    if (!card.task.clock && !card.task.repeat_schedule) return ""
                    const minutes = card.task.estimate ? qsTr("%1 min").arg(card.task.estimate) : ""
                    if (!card.task.clock) return minutes
                    const [hour, minute] = card.task.clock.split(":").map(Number)
                    const start = card.shell.hourLabel(hour, minute)
                    return minutes ? qsTr("%1 · %2").arg(start).arg(minutes) : start
                }
            }
            Rectangle {
                id: moreButton
                x: parent.width - width + 8
                y: -4
                width: 24
                height: 24
                radius: 3
                color: moreArea.containsMouse ? card.shell.palette.button : "transparent"
                opacity: hover.hovered || moreArea.activeFocus || card.editing === false && moreArea.containsMouse ? 1 : 0
                Behavior on opacity { NumberAnimation { duration: 120 } }
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Task actions")
                LineIcon {
                    anchors.centerIn: parent
                    width: 16
                    height: 16
                    name: "more-horizontal"
                    ink: moreArea.containsMouse ? card.shell.ink : card.shell.faint
                }
                MouseArea {
                    id: moreArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: card.editRequested(card)
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: card.completedStackCount > 1 ? 24 : 20
            spacing: 10

            AbstractButton {
                id: check
                Layout.preferredWidth: 19
                Layout.preferredHeight: 19
                checked: card.done
                Accessible.name: card.done ? qsTr("Mark not done") : qsTr("Mark done")
                onClicked: planner.setDone(card.task.id, !card.done)
                background: Rectangle {
                    radius: 10
                    color: card.done ? card.goalInk : "transparent"
                    border.width: 1.5
                    border.color: card.done ? card.goalInk : (check.hovered ? card.hairlineHover : card.hairline)
                    Behavior on color { ColorAnimation { duration: 150 } }
                }
                contentItem: LineIcon {
                    width: 12
                    height: 12
                    name: "check"
                    ink: card.done ? (card.shell.dark ? "#141416" : "#ffffff") : (check.hovered ? card.shell.muted : card.checkIdleInk)
                }
            }

            Item {
                id: chip
                readonly property bool linked: !!card.task.goalTitle
                readonly property int cap: card.compact
                    ? Math.max(32, card.width - 99 - (card.shell.active.task === card.task.id ? 72 : 0)
                        - (card.task.hasNextOccurrence ? 23 : 0))
                    : 195
                // A goal name that would only fit as "Publis…" reads as noise: show the
                // colour dot alone and reveal the full title in a tooltip.
                readonly property bool dotOnly: linked && chipLabel.implicitWidth > cap - 28
                Layout.preferredWidth: dotOnly ? 24 : Math.min(chipLabel.implicitWidth + 28, cap)
                Layout.preferredHeight: 20
                // The card sits inside a clipped flickable, so the tooltip lives in the
                // overlay and is positioned from the chip; style matches the goal picker.
                ToolTip {
                    id: chipTip
                    parent: Overlay.overlay
                    visible: chipArea.containsMouse && chip.dotOnly
                    delay: 350
                    padding: 8
                    text: card.task.goalTitle || ""
                    readonly property point origin: chipArea.containsMouse
                        ? chip.mapToItem(Overlay.overlay, 0, chip.height + 6) : Qt.point(0, 0)
                    x: origin.x
                    y: origin.y
                    background: Rectangle {
                        radius: 6
                        color: card.shell.palette.alternateBase
                        border.color: card.shell.edge
                    }
                    contentItem: Label {
                        text: chipTip.text
                        textFormat: Text.PlainText
                        color: card.shell.ink
                        font.pixelSize: 12
                    }
                }
                Rectangle {
                    anchors.fill: parent
                    radius: 10
                    visible: chip.linked
                    color: chipArea.containsMouse ? card.shell.palette.button : "transparent"
                    border.color: card.shell.edge
                }
                Shape {
                    visible: !chip.linked
                    anchors.fill: parent
                    ShapePath {
                        strokeWidth: 1
                        strokeColor: chipArea.containsMouse ? card.hairlineHover : card.hairline
                        fillColor: "transparent"
                        strokeStyle: ShapePath.DashLine
                        dashPattern: [3, 2]
                        startX: 10; startY: 0.5
                        PathLine { x: chip.width - 10; y: 0.5 }
                        PathArc { x: chip.width - 10; y: 19.5; radiusX: 9.5; radiusY: 9.5 }
                        PathLine { x: 10; y: 19.5 }
                        PathArc { x: 10; y: 0.5; radiusX: 9.5; radiusY: 9.5 }
                    }
                }
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 6
                    spacing: 6
                    Rectangle { Layout.preferredWidth: 7; Layout.preferredHeight: 7; radius: 4; color: chip.linked ? (card.task.goalColor || card.shell.faint) : card.shell.faint }
                    Label {
                        id: chipLabel
                        visible: !chip.dotOnly
                        Layout.fillWidth: true
                        text: chip.linked ? card.task.goalTitle : qsTr("Add goal")
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        color: chip.linked ? card.shell.muted : card.shell.faint
                        font.pixelSize: 10
                    }
                }
                MouseArea {
                    id: chipArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    Accessible.role: Accessible.Button
                    Accessible.name: chip.linked
                        ? qsTr("Goal: %1. Assign goal").arg(card.task.goalTitle || "")
                        : qsTr("Add goal")
                    onClicked: { goalMenu.y = chip.height + 4; goalMenu.open() }
                }
                Popup {
                    id: goalMenu
                    padding: 4
                    width: 224
                    margins: 8
                    height: Math.min(goalList.contentHeight + 2 * padding, card.shell.height - 2 * margins)
                    background: Rectangle {
                        color: card.shell.palette.alternateBase
                        border.color: card.shell.dark ? "#26ffffff" : "#22000000"
                        radius: 8
                    }
                    enter: Transition {
                        enabled: !card.shell.reduceMotion
                        NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 150; easing.type: Easing.BezierSpline; easing.bezierCurve: [0.23, 1, 0.32, 1] }
                    }
                    exit: Transition {
                        enabled: !card.shell.reduceMotion
                        NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 100; easing.type: Easing.BezierSpline; easing.bezierCurve: [0.23, 1, 0.32, 1] }
                    }
                    contentItem: ListView {
                        id: goalList
                        clip: true
                        spacing: 2
                        ScrollBar.vertical: ScrollBar {}
                        model: [{id: 0, title: qsTr("No goal"), color: card.shell.faint}].concat(planner.goals.filter(goal => !goal.archived))
                        delegate: ItemDelegate {
                            id: goalRow
                            required property var modelData
                            readonly property bool selected: (modelData.id || 0) === (card.task.goal || 0)
                            width: goalList.width
                            height: 30
                            padding: 8
                            Accessible.name: modelData.title
                            background: Rectangle {
                                radius: 5
                                color: goalRow.selected || goalRow.hovered || goalRow.activeFocus ? card.shell.palette.button : "transparent"
                            }
                            contentItem: RowLayout {
                                spacing: 8
                                Rectangle { Layout.preferredWidth: 7; Layout.preferredHeight: 7; radius: 4; color: modelData.color }
                                Label { Layout.fillWidth: true; text: modelData.title; elide: Text.ElideRight; color: goalRow.selected ? card.shell.ink : card.shell.muted; font.pixelSize: 12 }
                                LineIcon { visible: goalRow.selected; width: 13; height: 13; name: "check"; ink: card.shell.faint }
                            }
                            onClicked: { goalMenu.close(); card.shell.assignTaskGoal(card.task, modelData.id) }
                        }
                    }
                }
            }

            LineIcon {
                visible: !!card.task.hasNextOccurrence
                Layout.preferredWidth: 13
                Layout.preferredHeight: 13
                name: "repeat"
                ink: card.shell.faint
            }

            Item { Layout.fillWidth: true }

            Rectangle {
                id: liveDot
                visible: card.shell.active.task === card.task.id
                Layout.preferredWidth: 7
                Layout.preferredHeight: 7
                radius: 4
                color: card.shell.accent
                SequentialAnimation on opacity {
                    running: liveDot.visible && !card.shell.reduceMotion
                    loops: Animation.Infinite
                    NumberAnimation { to: 0.35; duration: 900; easing.type: Easing.InOutSine }
                    NumberAnimation { to: 1; duration: 900; easing.type: Easing.InOutSine }
                }
            }
            Label {
                visible: card.shell.active.task === card.task.id || (!!card.task.seconds && !card.compact)
                text: card.shell.taskElapsed(card.task)
                color: card.shell.muted
                font.pixelSize: 12
            }
            PlannerButton {
                visible: card.completedStackCount > 1
                text: card.completedStackExpanded ? qsTr("Show less") : qsTr("Show all")
                trailingIcon: card.completedStackExpanded ? "chevron-up" : "chevron-down"
                quiet: true
                implicitHeight: 24
                padding: 0
                font.pixelSize: 12
                Accessible.name: card.completedStackExpanded ? qsTr("Collapse completed tasks")
                    : qsTr("Show all %1 completed tasks").arg(card.completedStackCount)
                onClicked: card.toggleCompleted()
            }
            PlannerButton {
                visible: !card.done && (hover.hovered || card.shell.active.task === card.task.id || activeFocus)
                quiet: true
                iconName: card.shell.active.task === card.task.id ? "pause" : "play"
                implicitHeight: 22
                implicitWidth: 22
                padding: 0
                Accessible.name: card.shell.active.task === card.task.id ? qsTr("Pause timer") : qsTr("Start timer")
                onClicked: {
                    if (card.shell.active.task === card.task.id) planner.stopFocus(false)
                    else planner.startFocus(card.task.id)
                }
            }
        }
    }

    function beginEdit() {
        titleEdit.text = card.task.title
        card.editing = true
        titleEdit.forceActiveFocus()
        titleEdit.cursorPosition = titleEdit.text.length
    }
    function finishEdit(save) {
        if (!card.editing) return
        card.editing = false
        const title = titleEdit.text.trim()
        if (save && title && title !== card.task.title)
            card.shell.renameTask(card.task, title)
    }
}
