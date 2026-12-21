import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Shapes
import aion

Rectangle {
    id: card
    required property var task
    required property var shell
    property bool compact: false
    // Shows the Inbox triage buttons ("Today" / "Tomorrow") on hover (issue #21).
    property bool triage: false
    property bool reorderEnabled: false
    property bool homeDrag: false
    property int completedStackCount: 0
    property bool completedStackExpanded: false
    readonly property int stackDepth: completedStackExpanded ? 0 : Math.max(0, Math.min(2, completedStackCount - 1))
    signal editRequested(var source)
    signal toggleCompleted()
    property bool editing: false
    readonly property bool done: !!card.task.done
    // Issue #90: step rows render as a checklist inside this card — they are never
    // standalone cards. The progress chip reads "done/total" beside the title; the
    // list is open by default up to four rows, longer trees fold behind the chip.
    // `rank` order is used deliberately: planner.tasks() sinks done rows, and a step
    // that jumped to the bottom on every tick would make the list unreadable.
    readonly property var steps: (card.shell.allTasks || [])
        .filter(step => step.parent === card.task.id)
        .sort((a, b) => (a.rank || 0) - (b.rank || 0) || a.id - b.id)
    readonly property int stepsDone: card.steps.filter(step => !!step.done).length
    readonly property bool hasSteps: card.steps.length > 0
    readonly property bool stepsOverflow: card.steps.length > 4
    property bool stepsExpanded: false
    readonly property bool stepsShown: card.hasSteps && !card.compact && (card.stepsExpanded || !card.stepsOverflow)
    readonly property color goalInk: card.task.goalColor || Theme.textTertiary
    // Issue #84: the priority signal shows on open cards only — a finished priority goes quiet.
    readonly property bool priorityShown: !!card.task.priority && !card.done
    implicitHeight: body.implicitHeight + 20
    color: hover.hovered ? shell.palette.button : shell.panel
    border.color: shell.active.task === task.id ? Theme.taskActiveBorder : shell.edge
    radius: 6
    opacity: 0
    transform: Translate { id: rise; y: Motion.riseOffset }
    Component.onCompleted: {
        riseIn.start()
        // Issue #82: the overdue jump line finds its target through this map.
        card.shell.registerCard(card.task.id, card)
    }
    Component.onDestruction: card.shell.unregisterCard(card.task.id, card)
    ParallelAnimation {
        id: riseIn
        NumberAnimation { target: card; property: "opacity"; to: 1; duration: Motion.enter; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut }
        NumberAnimation { target: rise; property: "y"; to: 0; duration: Motion.enter; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut }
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
    // Issue #77: the selection checkbox, shown beside every card while a selection is
    // active; checked cards carry the accent tick. The body shifts right to make room.
    Rectangle {
        id: selectMark
        visible: card.shell.selectionCount > 0
        x: 9
        y: 12
        width: 15
        height: 15
        radius: 4
        color: "transparent"
        border.width: 1.5
        border.color: card.selected ? Theme.accent : Theme.borderStrong
        LineIcon {
            anchors.centerIn: parent
            visible: card.selected
            width: 11
            height: 11
            name: "check"
            ink: Theme.accent
        }
    }
    TapHandler {
        enabled: !card.compact && !card.homeDrag
        onTapped: {
            // A Shift+click is a selection, not an edit request (see selectTap above).
            if (card.shell.shiftTapPending) return
            card.editRequested(card)
        }
    }

    // Issue #77: Shift+click toggles this card into the multi-selection. Handler emission
    // order is the reverse of declaration, so this last-declared tap runs first; it sets
    // shell.shiftTapPending (see Main.qml) and the edit tap above skips that same click —
    // TapHandler signal arguments carry no keyboard modifiers in this Qt build.
    readonly property bool selected: card.shell.selectionCount > 0 && (card.shell.selectedIds || []).indexOf(card.task.id) >= 0
    TapHandler {
        id: selectTap
        acceptedButtons: Qt.LeftButton
        acceptedModifiers: Qt.ShiftModifier
        onTapped: card.shell.handleShiftSelect(card.task.id)
    }

    // Issue #82: right-click offers the same two moves as the hover buttons —
    // on overdue cards only, so the gate matches the hover actions exactly.
    TapHandler {
        objectName: "cardMoveMenuTap"
        acceptedButtons: Qt.RightButton
        enabled: !card.compact && planner.isOverdue(card.task)
        onTapped: (point) => card.shell.openTaskMoveMenu(card.task.id, card.mapToItem(null, point.position))
    }

    ColumnLayout {
        id: body
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.leftMargin: card.shell.selectionCount > 0 ? 32 : 14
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
            readonly property real trailing: (timeText.visible ? Math.min(timeText.implicitWidth + 28, parent.width * 0.45) : 24)
                + (stepProgressChip.visible ? stepProgressChip.width + 10 : 0)
            // Issue #84: the priority marker — a filled dot before the title in the theme accent.
            // Its slot is reserved on every card (the title always starts behind it), so toggling
            // priority fades the dot and never moves text or changes the card's height. Compact
            // cards render it quiet in text ink (see below); completed priorities hide it through
            // card.priorityShown.
            readonly property real markerSize: 6
            readonly property real leading: markerSize + 6
            // One-line height of the title's own font and wrapping — the dot centres on it.
            Text {
                id: markerRuler
                visible: false
                font: titleText.font
                lineHeight: titleText.lineHeight
                lineHeightMode: titleText.lineHeightMode
                text: "M"
            }
            Rectangle {
                id: priorityDot
                objectName: "priorityDot"
                x: 0
                // Aligned to the FIRST line, not the block centre: compact columns wrap long
                // titles, and a block-centred dot would read as prefixing some middle line.
                // The ruler measures one wrapped-height-free line of the title's own font.
                y: (markerRuler.height - height) / 2
                width: titleBox.markerSize
                height: titleBox.markerSize
                radius: titleBox.markerSize / 2
                // Compact columns dim the marker — but a dimmed non-text signal must still reach
                // WCAG 3:1 against the card surface, and opacity blends toward that surface: the
                // accent at 0.45 measured only 2.23:1 light / 2.58:1 dark (issue #84 review).
                // So the quiet state is text ink at half strength — 3.4:1 light / 5.0:1 dark,
                // and still 3.2:1 / 4.7:1 on the hover fill — while full size keeps the accent.
                color: card.compact ? Theme.textPrimary : Theme.accent
                opacity: card.priorityShown ? (card.compact ? 0.5 : 1) : 0
                Behavior on opacity { NumberAnimation { duration: Motion.fast } }
                // Not colour alone: the dot names itself to screen readers and explains itself on hover.
                Accessible.role: Accessible.StaticText
                Accessible.name: card.priorityShown ? qsTr("Priority") : ""
            }
            // Hover surface for the marker — wider than the 6 px dot so the explanation is
            // reachable; it takes no click, which keeps falling through to the card's edit tap.
            Item {
                id: markerSlot
                anchors.left: parent.left
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: titleBox.leading
                HoverHandler { id: markerHover }
            }
            // Cards sit inside clipped flickables, so the tooltip lives in the overlay and is
            // positioned from the dot — the same route as GoalChip's truncation hint.
            ToolTip {
                id: priorityTip
                parent: Overlay.overlay
                visible: card.priorityShown && markerHover.hovered
                delay: 350
                padding: 8
                text: qsTr("Priority")
                // markerHover.hovered is in this binding on purpose: mapToItem tracks nothing,
                // so without it the origin would stay frozen at pre-layout coordinates (the
                // GoalChip pattern self-heals via chip.visible toggling; a Home card never hides).
                readonly property point origin: card.visible && markerHover.hovered
                    ? priorityDot.mapToItem(Overlay.overlay, 0, priorityDot.height + 6) : Qt.point(0, 0)
                x: origin.x
                y: origin.y
                background: Rectangle {
                    radius: 6
                    color: Theme.surfaceRaised
                    border.color: Theme.border
                }
                contentItem: Label {
                    text: priorityTip.text
                    textFormat: Text.PlainText
                    color: Theme.textPrimary
                    font.pixelSize: 12
                }
            }
            Label {
                id: titleText
                visible: !card.editing
                x: titleBox.leading
                width: Math.max(40, parent.width - titleBox.leading - parent.trailing)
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
                x: titleBox.leading
                width: Math.max(40, parent.width - titleBox.leading - titleBox.trailing)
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
            // Issue #90: the parent's progress chip sits left of the scheduled time and
            // doubles as the toggle for longer checklists — clicking it folds or opens
            // the list, so overflow trees stay short on screen.
            Rectangle {
                id: stepProgressChip
                objectName: "stepProgressChip"
                anchors.right: timeText.visible ? timeText.left : parent.right
                anchors.rightMargin: timeText.visible ? 10 : 20
                // Centred on the title's FIRST line — the same ruler the priority dot uses.
                y: (markerRuler.height - height) / 2
                visible: card.hasSteps && !card.editing
                readonly property string text: card.stepsDone + "/" + card.steps.length
                width: stepProgressLabel.implicitWidth + 12
                height: 17
                radius: 8
                color: Theme.surfaceRaised
                border.color: Theme.border
                Label {
                    id: stepProgressLabel
                    anchors.centerIn: parent
                    text: stepProgressChip.text
                    color: card.stepsDone === card.steps.length ? card.goalInk : card.shell.muted
                    font.pixelSize: 10
                    font.weight: Font.Medium
                }
                MouseArea {
                    anchors.fill: parent
                    enabled: card.stepsOverflow
                    cursorShape: card.stepsOverflow ? Qt.PointingHandCursor : Qt.ArrowCursor
                    onClicked: card.stepsExpanded = !card.stepsExpanded
                }
                Accessible.role: Accessible.StaticText
                Accessible.name: qsTr("%1 of %2 steps done").arg(card.stepsDone).arg(card.steps.length)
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
                Behavior on opacity { NumberAnimation { duration: Motion.fast } }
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

        // Issue #82: the overdue marker — text, not just colour. Compact WeekBoard
        // columns are too narrow for it; Home carries the requirement and its own
        // count line.
        Rectangle {
            objectName: "overdueChip"
            visible: !card.compact && planner.isOverdue(card.task)
            Layout.alignment: Qt.AlignLeft
            radius: 4
            color: Theme.dangerSoft
            implicitWidth: overdueChipLabel.implicitWidth + 12
            implicitHeight: overdueChipLabel.implicitHeight + 6
            Label {
                id: overdueChipLabel
                anchors.centerIn: parent
                text: qsTr("Overdue · %1").arg(planner.dayLabel(card.task.day, "ddd"))
                color: Theme.danger
                font.pixelSize: 10
                font.weight: Font.Medium
                font.letterSpacing: 0.4
            }
        }

        // Issue #90: the checklist. Step rows render only here — never as standalone
        // cards — with their own checkbox; ticking one is a single Done step (one
        // undo, no time booked). Trees longer than four rows fold behind the chip.
        Repeater {
            objectName: "subtaskSteps"
            model: card.stepsShown ? card.steps : []
            delegate: Item {
                id: stepRow
                objectName: "subtaskStepRow"
                Layout.fillWidth: true
                Layout.preferredHeight: Math.max(stepLabel.implicitHeight, 16)
                required property var modelData
                readonly property bool stepDone: !!modelData.done
                AbstractButton {
                    id: stepCheck
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    width: 15
                    height: 15
                    checked: stepRow.stepDone
                    Accessible.name: stepRow.stepDone ? qsTr("Mark step not done") : qsTr("Mark step done")
                    onClicked: planner.setDone(stepRow.modelData.id, !stepRow.stepDone)
                    background: Rectangle {
                        radius: 8
                        color: stepCheck.checked ? card.goalInk : "transparent"
                        border.width: 1.5
                        border.color: stepCheck.checked ? card.goalInk
                            : (stepCheck.hovered ? Theme.checkBorderHover : Theme.borderStrong)
                    }
                    LineIcon {
                        anchors.centerIn: parent
                        width: 9
                        height: 9
                        visible: stepCheck.checked
                        name: "check"
                        ink: Theme.textPrimary
                    }
                }
                Label {
                    id: stepLabel
                    anchors.left: stepCheck.right
                    anchors.leftMargin: 8
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    text: stepRow.modelData.title
                    textFormat: Text.PlainText
                    color: stepRow.stepDone ? card.shell.faint : card.shell.muted
                    font.pixelSize: 12
                    font.strikeout: stepRow.stepDone
                    elide: Text.ElideRight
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
                    border.color: card.done ? card.goalInk : (check.hovered ? Theme.checkBorderHover : Theme.borderStrong)
                    Behavior on color { ColorAnimation { duration: Motion.fast } }
                }
                contentItem: LineIcon {
                    width: 12
                    height: 12
                    name: "check"
                    ink: card.done ? (Theme.surfaceInset) : (check.hovered ? card.shell.muted : Theme.checkIdle)
                }
            }

            FocusScope {
                id: chip
                readonly property bool linked: !!card.task.goalTitle
                readonly property int cap: card.compact
                    ? Math.max(32, card.width - 99 - (card.shell.active.task === card.task.id ? 72 : 0)
                        - (card.task.hasNextOccurrence ? 23 : 0))
                    : 195
                // The width ladder (full name → word-boundary elision → dot only)
                // lives in GoalChip; the pill is its content plus horizontal padding.
                Layout.preferredWidth: chip.linked
                    ? Math.min(goalChip.implicitWidth + 14, cap)
                    : Math.min(addGoalLabel.implicitWidth + 28, cap)
                Layout.preferredHeight: 20
                // The chip opens the goal menu, so make it keyboard-reachable; that is
                // also where GoalChip's truncation tooltip can appear on focus.
                activeFocusOnTab: true
                Keys.onReturnPressed: goalMenu.open()
                Keys.onSpacePressed: goalMenu.open()
                Rectangle {
                    anchors.fill: parent
                    radius: 10
                    visible: chip.linked
                    color: chipArea.containsMouse ? card.shell.palette.button : "transparent"
                    border.color: chip.activeFocus ? Theme.accent : card.shell.edge
                }
                Shape {
                    visible: !chip.linked
                    anchors.fill: parent
                    ShapePath {
                        strokeWidth: 1
                        strokeColor: chipArea.containsMouse ? Theme.checkBorderHover : Theme.borderStrong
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
                GoalChip {
                    id: goalChip
                    visible: chip.linked
                    x: 8
                    anchors.verticalCenter: parent.verticalCenter
                    goalName: card.task.goalTitle || ""
                    dotColor: card.task.goalColor || card.shell.faint
                    textColor: card.shell.muted
                    textSize: 10
                    maxWidth: Math.max(20, chip.cap - 14)
                    hovered: chipArea.containsMouse
                    focused: chip.activeFocus
                }
                RowLayout {
                    visible: !chip.linked
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 6
                    spacing: 6
                    Rectangle { Layout.preferredWidth: 7; Layout.preferredHeight: 7; radius: 4; color: card.shell.faint }
                    Label {
                        id: addGoalLabel
                        Layout.fillWidth: true
                        text: qsTr("Add goal")
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        color: card.shell.faint
                        font.pixelSize: 10
                    }
                }
                MouseArea {
                    id: chipArea
                    anchors.fill: parent
                    hoverEnabled: true
                    focus: true // a click puts keyboard focus on the chip, like any button
                    cursorShape: Qt.PointingHandCursor
                    Accessible.role: Accessible.Button
                    Accessible.name: chip.linked
                        ? qsTr("Goal: %1. Assign goal").arg(card.task.goalTitle || "")
                        : qsTr("Add goal")
                    onClicked: goalMenu.open()
                }
                PlannerPopup {
                    id: goalMenu
                    trigger: chip
                    gap: 4
                    width: 224
                    contentItem: ListView {
                        id: goalList
                        clip: true
                        spacing: 0
                        implicitHeight: contentHeight
                        ScrollBar.vertical: ScrollBar {}
                        model: [{id: 0, title: qsTr("No goal"), color: card.shell.faint}].concat(planner.goals.filter(goal => !goal.archived))
                        delegate: PlannerMenuItem {
                            required property var modelData
                            label: modelData.title
                            dotColor: String(modelData.color || "transparent")
                            selected: (modelData.id || 0) === (card.task.goal || 0)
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
                    running: liveDot.visible && !Motion.reduceMotion
                    loops: Animation.Infinite
                    NumberAnimation { to: 0.35; duration: Motion.pulse; easing.type: Easing.InOutSine }
                    NumberAnimation { to: 1; duration: Motion.pulse; easing.type: Easing.InOutSine }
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
                visible: card.triage && !card.done && (hover.hovered || activeFocus)
                text: qsTr("Today")
                quiet: true
                implicitHeight: 22
                padding: 4
                font.pixelSize: 12
                Accessible.name: qsTr("Move to today")
                onClicked: card.shell.triageTask(card.task.id, 0)
            }
            PlannerButton {
                visible: card.triage && !card.done && (hover.hovered || activeFocus)
                text: qsTr("Tomorrow")
                quiet: true
                implicitHeight: 22
                padding: 4
                font.pixelSize: 12
                Accessible.name: qsTr("Move to tomorrow")
                onClicked: card.shell.triageTask(card.task.id, 1)
            }
            PlannerButton {
                objectName: "moveTodayButton"
                // Issue #82: a direct step out of the overdue state — same moveTask
                // routine as the "T" shortcut and the bulk menu, no second path.
                visible: !card.compact && planner.isOverdue(card.task) && (hover.hovered || activeFocus)
                text: qsTr("Today")
                quiet: true
                implicitHeight: 22
                padding: 4
                font.pixelSize: 12
                Accessible.name: qsTr("Move to today")
                onClicked: card.shell.triageTask(card.task.id, 0)
            }
            PlannerButton {
                objectName: "moveTomorrowButton"
                visible: !card.compact && planner.isOverdue(card.task) && (hover.hovered || activeFocus)
                text: qsTr("Tomorrow")
                quiet: true
                implicitHeight: 22
                padding: 4
                font.pixelSize: 12
                Accessible.name: qsTr("Move to tomorrow")
                onClicked: card.shell.triageTask(card.task.id, 1)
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
