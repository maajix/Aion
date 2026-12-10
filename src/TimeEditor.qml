import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "GoalToken.mjs" as Token

PlannerDialog {
    id: editor
    parent: Overlay.overlay
    x: (parent.width - width) / 2
    y: Math.max(12, Math.min(parent.height * .14, parent.height - height - 12))
    width: Math.min(entry.id ? 448 : 512, parent.width - 28)
    padding: 24
    title: entry.id ? qsTr("Edit time entry") : qsTr("Log work")
    required property var shell
    signal openTaskRequested(var task)
    property var entry: ({})
    property int taskId: 0
    property int goalId: 0
    property bool choosingTask: false
    readonly property var taskChoices: planner.tasks
    readonly property var selectedTask: taskChoices.find(task => task.id === taskId)
    readonly property var shownChoices: taskChoices.filter(task => selectedTask || !taskSearch.text.trim()
        || task.title.toLocaleLowerCase().includes(taskSearch.text.trim().toLocaleLowerCase()))
    readonly property var goals: [{id: 0, title: qsTr("No goal"), color: "#606067"}].concat(planner.goals)
    readonly property var selectedGoal: goals.find(goal => goal.id === goalId) || goals[0]
    readonly property bool preserveTime: !!entry.id && date.text === entry.entryDay
        && start.text === entry.entryClock && end.text === entry.entryEnd
        && nextDay.checked === entry.endsNextDay
    readonly property int duration: {
        const fromMinute = toMinute(start.text)
        const to = toMinute(end.text)
        if (fromMinute < 0 || to < 0) return 0
        if (preserveTime)
            return Math.max(1, Math.ceil((entry.ended - entry.started) / 60))
        return to + (nextDay.checked ? 1440 : 0) - fromMinute
    }
    readonly property bool validDuration: preserveTime || (duration > 0 && duration <= 1440)

    component FieldLabel: Label {
        font.pixelSize: 10
        font.letterSpacing: 1.1
        color: editor.shell.muted
    }

    header: Label {
        text: editor.title
        color: editor.palette.windowText
        font.pixelSize: 18
        font.weight: Font.Medium
        padding: 24
        bottomPadding: 0
    }

    function toMinute(value) {
        if (!/^([01][0-9]|2[0-3]):[0-5][0-9]$/.test(value)) return -1
        return Number(value.slice(0, 2)) * 60 + Number(value.slice(3, 5))
    }
    function toClock(minute) {
        return String(Math.floor(minute % 1440 / 60)).padStart(2, "0") + ":"
            + String(minute % 60).padStart(2, "0")
    }
    function chooseTask(task) {
        taskId = task.id
        taskSearch.text = task.title
        goalId = task.goal || 0
        choosingTask = false
        taskMenu.close()
    }
    function edit(item, defaultDay, defaultTime, defaultMinutes) {
        planner.clearError()
        entry = item || {}
        choosingTask = false
        date.text = entry.entryDay || defaultDay
        const minute = planner.localMinute(Math.floor(Date.now() / 1000))
        const startMinute = defaultTime ? toMinute(defaultTime) : Math.floor(minute / 60) * 60
        start.text = entry.entryClock || toClock(startMinute)
        const length = defaultMinutes || 15
        end.text = entry.entryEnd || toClock(startMinute + length)
        nextDay.checked = !!entry.endsNextDay || (!entry.id && startMinute + length >= 1440)
        taskId = entry.task || 0
        goalId = entry.goal || 0
        taskSearch.text = entry.title || (taskChoices.find(task => task.id === taskId) || {}).title || ""
        open()
    }
    function isPastWeek(day) { return !!day && day < planner.weekStart(planner.today) }
    function doSave() {
        const resolved = taskId ? {title: taskSearch.text, goal: goalId} : Token.resolve(taskSearch.text, planner.goals, goalId)
        if (!resolved.title) return
        const commit = scope => {
            if (!planner.saveTime(entry.id || 0, taskId, resolved.title, date.text, start.text, duration,
                                  resolved.goal, preserveTime, scope)) return false
            close()
            return true
        }
        if (selectedTask && (selectedTask.goal || 0) !== resolved.goal) shell.askTaskEdit(selectedTask, commit)
        else commit(0)
    }
    property var pendingMove: null
    function applyMove(move) {
        planner.clearError()
        planner.saveTime(move.entry.id, move.entry.task, "", move.entry.entryDay, toClock(move.start), move.minutes, -1)
    }
    function reschedule(item, startMinute, minutes) {
        const move = {entry: item, start: startMinute, minutes: minutes}
        if (isPastWeek(item.entryDay)) { pendingMove = move; pastWeek.open() }
        else applyMove(move)
    }
    function save() {
        if (isPastWeek(date.text) || isPastWeek(entry.entryDay)) pastWeek.open()
        else doSave()
    }

    onOpened: if (!entry.id) taskSearch.forceActiveFocus()
    onClosed: planner.clearError()

    ColumnLayout {
        anchors.fill: parent
        spacing: 11
        RowLayout {
            Layout.fillWidth: true
            visible: !!editor.entry.id && !editor.choosingTask
            PlannerButton {
                Layout.maximumWidth: Math.max(0, editor.availableWidth - 48)
                text: taskSearch.text
                trailingIcon: "chevron-down"
                Accessible.name: qsTr("Choose a task") + " · " + taskSearch.text
                quiet: true
                onClicked: {
                    editor.choosingTask = true
                    taskSearch.forceActiveFocus()
                    taskSearch.selectAll()
                    if (editor.shownChoices.length) taskMenu.open()
                }
            }
            Item { Layout.fillWidth: true }
            PlannerButton {
                iconName: "arrow-up-right"
                quiet: true
                enabled: !!editor.selectedTask
                Accessible.name: qsTr("Open task")
                onClicked: {
                    const task = editor.selectedTask
                    editor.close()
                    editor.openTaskRequested(task)
                }
            }
        }
        FieldLabel { visible: !editor.entry.id; text: qsTr("TASK") }
        GoalField {
            id: taskSearch
            visible: !editor.entry.id || editor.choosingTask
            Layout.fillWidth: true
            Layout.preferredHeight: 45
            placeholderText: qsTr("Search or create a task…")
            Accessible.name: qsTr("Search or create a task")
            onTextEdited: {
                if (text !== editor.selectedTask?.title)
                    editor.taskId = 0
                if ((text.trim() || editor.choosingTask) && editor.shownChoices.length) taskMenu.open()
                else taskMenu.close()
            }
            onAccepted: {
                if (taskMenu.opened && editor.shownChoices.length) editor.chooseTask(editor.shownChoices[0])
                else start.forceActiveFocus()
            }
        }
        Label {
            visible: !editor.entry.id
            text: qsTr("Choose an existing task or create a completed task.")
            color: editor.shell.faint
            font.pixelSize: 11
        }

        GridLayout {
            Layout.fillWidth: true
            Layout.topMargin: 14
            columns: 2
            columnSpacing: 12
            rowSpacing: 12
            ColumnLayout {
                Layout.row: editor.entry.id ? 1 : 0
                Layout.column: 0
                Layout.columnSpan: editor.entry.id ? 2 : 1
                Layout.fillWidth: true
                spacing: 9
                FieldLabel { text: qsTr("DATE") }
                DateField { id: date; Layout.fillWidth: true; Layout.preferredHeight: 44 }
            }
            ColumnLayout {
                Layout.row: editor.entry.id ? 2 : 0
                Layout.column: editor.entry.id ? 0 : 1
                Layout.columnSpan: editor.entry.id ? 2 : 1
                Layout.fillWidth: !!editor.entry.id
                spacing: 9
                FieldLabel { visible: !!editor.entry.id; text: qsTr("TIME") }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 9
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 9
                        FieldLabel { visible: !editor.entry.id; text: qsTr("START") }
                        GoalField {
                            id: start
                            Layout.fillWidth: true
                            Layout.preferredWidth: 128
                            Layout.preferredHeight: 44
                            Accessible.name: qsTr("Start time, HH:MM")
                        }
                    }
                    Label { visible: !!editor.entry.id; text: "–"; color: editor.palette.midlight }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 9
                        FieldLabel { visible: !editor.entry.id; text: qsTr("END") }
                        GoalField {
                            id: end
                            Layout.fillWidth: true
                            Layout.preferredWidth: 128
                            Layout.preferredHeight: 44
                            Accessible.name: qsTr("End time, HH:MM")
                        }
                    }
                }
            }
            ColumnLayout {
                visible: !!editor.entry.id
                Layout.row: 0
                Layout.column: 0
                Layout.columnSpan: 2
                Layout.fillWidth: true
                spacing: 9
                FieldLabel { text: qsTr("GOAL") }
                Flow {
                    Layout.fillWidth: true
                    Layout.preferredHeight: implicitHeight
                    spacing: 7
                    Repeater {
                        model: editor.entry.id ? editor.goals : []
                        delegate: PlannerButton {
                            id: goalChip
                            required property var modelData
                            width: Math.min(implicitWidth, editor.availableWidth)
                            text: modelData.title
                            selected: editor.goalId === modelData.id
                            quiet: true
                            pill: true
                            implicitHeight: 26
                            font.pixelSize: 11
                            contentItem: RowLayout {
                                spacing: 5
                                Rectangle {
                                    Layout.preferredWidth: 7
                                    Layout.preferredHeight: 7
                                    radius: 4
                                    color: goalChip.modelData.color
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: goalChip.text
                                    font: goalChip.font
                                    textFormat: Text.PlainText
                                    elide: Text.ElideRight
                                    color: goalChip.selected || goalChip.hovered ? editor.palette.windowText : editor.palette.midlight
                                }
                            }
                            background: Rectangle {
                                radius: height / 2
                                color: goalChip.selected || goalChip.hovered ? editor.palette.button : "transparent"
                                border.color: goalChip.visualFocus ? editor.palette.highlight : editor.palette.mid
                            }
                            onClicked: editor.goalId = modelData.id
                        }
                    }
                }
            }
        }
        CheckBox {
            id: nextDay
            visible: !!editor.entry.id || checked || editor.duration < 0
            text: qsTr("Ends on a different day")
        }
        Label {
            visible: !!editor.entry.id || editor.duration <= 0
            text: editor.validDuration
                ? qsTr("Duration %1").arg(editor.shell.clockHours(editor.preserveTime
                    ? editor.entry.ended - editor.entry.started : editor.duration * 60))
                : qsTr("Enter an end time after the start.")
            color: editor.shell.faint
            font.pixelSize: 11
        }
        FieldLabel { visible: !editor.entry.id; Layout.topMargin: 9; text: qsTr("GOAL") }
        PlannerButton {
            id: addGoal
            visible: !editor.entry.id
            Layout.maximumWidth: editor.availableWidth
            text: editor.goalId ? editor.selectedGoal.title : qsTr("●  Add goal")
            quiet: true
            implicitHeight: 23
            font.pixelSize: 10
            background: Rectangle {
                radius: height / 2
                color: addGoal.hovered || goalMenu.visible ? editor.palette.button : "transparent"
                border.color: addGoal.visualFocus ? editor.palette.highlight : editor.palette.mid
            }
            onClicked: goalMenu.open()
        }
        Label {
            Layout.fillWidth: true
            visible: text.length > 0
            text: planner.error
            wrapMode: Text.WordWrap
            color: editor.shell.danger
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 12
            spacing: 12
            PlannerButton {
                id: deleteButton
                visible: !!editor.entry.id
                text: qsTr("Delete")
                implicitHeight: 36
                palette.windowText: editor.shell.dark ? "#e3998f" : "#963d34"
                background: Rectangle {
                    radius: 5
                    color: deleteButton.hovered ? Qt.alpha(deleteButton.palette.windowText, 0.20)
                        : Qt.alpha(deleteButton.palette.windowText, 0.12)
                    border.color: deleteButton.visualFocus ? editor.palette.highlight : "transparent"
                }
                onClicked: deleteEntry.open()
            }
            Item { Layout.fillWidth: true }
            PlannerButton { text: qsTr("Cancel"); quiet: true; onClicked: editor.close() }
            PlannerButton {
                text: editor.entry.id ? qsTr("Save") : qsTr("Log work")
                primary: true
                implicitHeight: 36
                enabled: editor.validDuration && (!!editor.taskId || !!taskSearch.text.trim())
                onClicked: editor.save()
            }
        }
    }

    Popup {
        id: taskMenu
        parent: taskSearch
        y: taskSearch.height + 5
        width: taskSearch.width
        padding: 5
        background: Rectangle { color: editor.palette.alternateBase; border.color: editor.palette.mid; radius: 6 }
        contentItem: ColumnLayout {
            Repeater {
                model: editor.shownChoices.slice(0, 7)
                delegate: ItemDelegate {
                    required property var modelData
                    Layout.fillWidth: true
                    text: modelData.title
                    onClicked: editor.chooseTask(modelData)
                }
            }
        }
    }

    Popup {
        id: goalMenu
        parent: addGoal
        y: addGoal.height + 5
        width: 210
        padding: 5
        focus: true
        onOpened: {
            goalOptions.currentIndex = Math.max(0, editor.goals.findIndex(goal => goal.id === editor.goalId))
            goalOptions.forceActiveFocus()
        }
        background: Rectangle { color: editor.palette.alternateBase; border.color: editor.palette.mid; radius: 6 }
        contentItem: ListView {
            id: goalOptions
            implicitHeight: Math.min(count, 6) * 44
            clip: true
            model: editor.goals
            Keys.onReturnPressed: currentItem?.clicked()
            Keys.onSpacePressed: currentItem?.clicked()
            ScrollBar.vertical: ScrollBar {}
            delegate: ItemDelegate {
                id: goalOption
                required property var modelData
                width: goalOptions.width
                height: 44
                text: modelData.title
                contentItem: Label {
                    text: parent.text
                    textFormat: Text.PlainText
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                }
                background: Rectangle {
                    radius: 4
                    color: goalOption.hovered || goalOption.down ? editor.palette.button : "transparent"
                    border.color: goalOption.ListView.isCurrentItem && goalOptions.activeFocus
                        ? editor.palette.midlight : "transparent"
                }
                onClicked: { editor.goalId = modelData.id; goalMenu.close() }
            }
        }
    }

    PlannerDialog {
        id: pastWeek
        anchors.centerIn: Overlay.overlay
        implicitWidth: 400
        width: Math.min(implicitWidth, parent.width - 28)
        readonly property string mode: editor.pendingMove ? "edit" : editor.entry.id ? "edit" : "create"
        title: mode === "create" ? qsTr("Log work in a previous week?") : qsTr("Change a previous week?")
        standardButtons: Dialog.Ok | Dialog.Cancel
        onAboutToShow: standardButton(Dialog.Ok).text = mode === "create" ? qsTr("Log work") : qsTr("Update")
        contentItem: ColumnLayout {
            Label {
                Layout.fillWidth: true
                text: pastWeek.mode === "create" ? qsTr("This adds logged time to a previous week, updating its hours.")
                    : qsTr("This block is in a previous week. Changing it updates that week's goal hours.")
                wrapMode: Text.WordWrap
                color: editor.palette.midlight
            }
        }
        onAccepted: {
            if (editor.pendingMove) editor.applyMove(editor.pendingMove)
            else editor.doSave()
            editor.pendingMove = null
        }
        onRejected: editor.pendingMove = null
    }

    PlannerDialog {
        id: deleteEntry
        anchors.centerIn: Overlay.overlay
        implicitWidth: 400
        width: Math.min(implicitWidth, parent.width - 28)
        title: editor.isPastWeek(editor.entry.entryDay) ? qsTr("Delete from a previous week?") : qsTr("Delete this time entry?")
        standardButtons: Dialog.Yes | Dialog.Cancel
        contentItem: ColumnLayout {
            Label {
                Layout.fillWidth: true
                visible: editor.isPastWeek(editor.entry.entryDay)
                text: qsTr("This log is in a previous week. Deleting it lowers that week's goal hours.")
                wrapMode: Text.WordWrap
                color: editor.palette.midlight
            }
        }
        onAccepted: if (planner.removeTime(editor.entry.id)) editor.close()
    }
}
