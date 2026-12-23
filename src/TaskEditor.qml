import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "GoalToken.mjs" as Token
import aion

PlannerDialog {
    id: editor
    required property var shell
    property var task: ({})
    property bool anchored: false
    property point anchorPosition
    property var repeatRule: ({})
    property bool expanded: false
    readonly property bool compact: anchored && !expanded
    readonly property bool modalMode: !compact && !!task.id
    // Issue #90: steps ("Schritte") are edited only for top-level, non-repeating
    // tasks. Drafts keep the stored ids so a kept row survives its done state; an
    // empty title is dropped on save. Edits never autosave — one save, one undo.
    property var stepDrafts: []
    property bool stepsDirty: false
    readonly property bool stepsAvailable: modalMode && !task.parent && !(repeatRule.repeat || task.repeat)
    readonly property bool taskDetailsChanged: !!task.id
        && (taskName.text.trim() !== task.title || (goal.currentValue || 0) !== (task.goal || 0) || stepsDirty)
    readonly property bool editingRecurringTitle: !!task.id && (!!task.repeat || !!task.previous)
        && (modalMode ? titleM.activeFocus : taskName.activeFocus) && taskName.text.trim() !== task.title
    property bool loading: false
    property var deletingTask: ({})
    readonly property bool deleting: deleteDialog.visible || pastDelete.visible
    readonly property var choices: [{id: 0, title: qsTr("No goal"), color: "#65656d"}].concat(
        planner.goals.filter(goal => !goal.archived || goal.id === task.goal))
    readonly property var units: [qsTr("day"), qsTr("week"), qsTr("month"), qsTr("year")]
    readonly property var unitKeys: ["day", "week", "month", "year"]
    readonly property var recentLogs: !!task.id && visible ? planner.loggedSessions(task.id) : []
    signal focusRequested(int taskId)
    signal logRequested(var task)

    title: compact ? "" : task.id ? qsTr("Edit task") : qsTr("New task")
    modal: !compact
    anchors.centerIn: compact ? null : parent
    width: Math.min(compact ? 270 : modalMode ? 900 : 480, parent.width - 28)
    height: Math.min(modalMode ? 523 : implicitHeight, parent.height - 20)
    padding: modalMode ? 0 : compact ? 12 : 20
    x: compact ? Math.max(8, Math.min(parent.width - width - 8, anchorPosition.x)) : 0
    y: compact ? Math.max(8, Math.min(parent.height - height - 8, anchorPosition.y)) : 0
    header: Item {
        implicitHeight: editor.modalMode ? 58 : headerLabel.implicitHeight
        visible: !editor.compact
        Label {
            id: headerLabel
            visible: !editor.modalMode
            text: editor.title
            font.pixelSize: 19
            color: editor.palette.windowText
            padding: 19
            bottomPadding: 0
        }
        Item {
            visible: editor.modalMode
            anchors.fill: parent
            Label {
                x: 25
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("TASK")
                font.pixelSize: 12
                font.letterSpacing: 1.2
                font.weight: Font.Medium
                color: editor.palette.midlight
            }
            Label {
                anchors.right: closeButton.left
                anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                text: planner.error ? "" : qsTr("Saved")
                font.pixelSize: 11
                color: editor.palette.midlight
            }
            PlannerButton {
                id: closeButton
                anchors.right: parent.right
                anchors.rightMargin: 24
                anchors.verticalCenter: parent.verticalCenter
                implicitWidth: 28
                implicitHeight: 28
                padding: 0
                topPadding: 0
                bottomPadding: 0
                iconName: "close"
                Accessible.name: qsTr("Close")
                onClicked: if (editor.taskDetailsChanged || autoSave.running) editor.save(); else editor.close()
            }
            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.borderHairline }
        }
    }

    function showTask(item, scheduledDay, source) {
        planner.clearError()
        anchored = !!source
        if (source) anchorPosition = source.mapToItem(parent, source.width + 2, 0)
        expanded = false
        task = item || {}
        taskName.text = task.title || ""
        loading = true
        notes.text = planner.noteHtml(task.notes || "")
        notesM.text = notes.text
        titleM.text = task.title || ""
        day.text = task.day || scheduledDay || ""
        dayM.text = day.text
        time.text = task.clock || ""
        estimate.value = task.estimate || 0
        priority.checked = !!task.priority
        goal.currentIndex = Math.max(0, choices.findIndex(item => item.id === task.goal))
        repeatRule = {
            repeat: task.repeat || 0, repeat_unit: task.repeat_unit || "day",
            repeat_until: task.repeat_until || "", repeat_limit: task.repeat_limit || 0,
            repeat_pin: task.repeat_pin || 0
        }
        loadSteps()
        open()
        Qt.callLater(() => editor.loading = false)
    }

    function addStep() {
        stepDrafts = stepDrafts.concat([{id: 0, title: ""}])
        stepsDirty = true
    }
    function removeStep(index) {
        const next = stepDrafts.slice()
        next.splice(index, 1)
        stepDrafts = next
        stepsDirty = true
    }
    // Reads the stored children back into drafts, ordered as the planner lists them.
    function loadSteps() {
        const parent = task.id || 0
        stepDrafts = planner.tasks.filter(item => item.parent === parent)
            .sort((a, b) => (a.sort_key || 0) - (b.sort_key || 0) || a.id - b.id)
            .map(item => ({id: item.id, title: item.title}))
        stepsDirty = false
    }

    function save(closeEditor = true, resolveToken = true, afterSave = null) {
        if (shell.taskScopeOpen) return false
        autoSave.stop()
        if (resolveToken) {
            const resolved = Token.resolve(taskName.text, planner.goals, 0)
            if (resolved.goal && resolved.title) {
                taskName.text = resolved.title
                titleM.text = resolved.title
                goal.currentIndex = Math.max(0, choices.findIndex(item => item.id === resolved.goal))
            }
        }
        const data = Object.assign({}, repeatRule, {
            title: taskName.text, notes: modalMode ? notesM.text : notes.text, goal: goal.currentValue,
            day: day.text, clock: day.text ? time.text : "", estimate: estimate.value,
            priority: priority.checked, first: !!task.first
        })
        // Issue #90: only an edited step list rides along — untouched tasks keep the
        // payload (and the undo log) exactly as before.
        if (stepsAvailable && stepsDirty)
            data.steps = stepDrafts.filter(step => step.title.trim())
                .map(step => (step.id ? {id: step.id, title: step.title} : {title: step.title}))
        const commit = scope => {
            data.detail_scope = scope
            if (!planner.saveTask(task.id || 0, data)) return false
            repeatRule.replace_future = false
            if (task.id) {
                delete repeatRule.repeat_schedule
                task = planner.tasks.find(item => item.id === task.id) || task
                loadSteps()
            }
            if (closeEditor) close()
            if (afterSave) afterSave()
            return true
        }
        if (task.id && (data.title.trim() !== task.title || (data.goal || 0) !== (task.goal || 0))) {
            return shell.askTaskEdit(task, commit, () => {
                taskName.text = task.title
                titleM.text = task.title
                goal.currentIndex = Math.max(0, choices.findIndex(item => item.id === task.goal))
                if (visible) queueSave()
                else save(false, false)
            })
        }
        return commit(0)
    }

    readonly property var dayNames: [qsTr("Mon"), qsTr("Tue"), qsTr("Wed"), qsTr("Thu"), qsTr("Fri"), qsTr("Sat"), qsTr("Sun")]
    readonly property var monthWeeks: [qsTr("First"), qsTr("Second"), qsTr("Third"), qsTr("Fourth"), qsTr("Fifth"), qsTr("Last")]
    readonly property var fullDayNames: [qsTr("Monday"), qsTr("Tuesday"), qsTr("Wednesday"), qsTr("Thursday"), qsTr("Friday"), qsTr("Saturday"), qsTr("Sunday")]
    property var weekDays: [false, false, false, false, false, false, false]
    component RepeatTimingRow: RowLayout {
        required property string label
        property alias clock: startTime.text
        property alias minutes: duration.text
        property string defaultClock: ""
        property string defaultMinutes: ""
        readonly property bool valid: (!clock || startTime.acceptableInput)
            && (!minutes || (duration.acceptableInput && Number(minutes) <= 1440))
        spacing: 12

        Label {
            Layout.preferredWidth: repeatDialog.labelW
            text: label
            font.pixelSize: 13
            wrapMode: Text.WordWrap
            color: editor.palette.midlight
            verticalAlignment: Text.AlignVCenter
        }
        GoalField {
            id: startTime
            Layout.fillWidth: true
            Layout.preferredHeight: 34
            placeholderText: defaultClock || qsTr("HH:MM")
            Accessible.name: qsTr("%1 start time in HH:MM").arg(label)
            validator: RegularExpressionValidator { regularExpression: /([01]?[0-9]|2[0-3]):[0-5][0-9]/ }
        }
        GoalField {
            id: duration
            Layout.fillWidth: true
            Layout.preferredHeight: 34
            placeholderText: defaultMinutes || qsTr("Minutes")
            Accessible.name: qsTr("%1 duration in minutes").arg(label)
            validator: RegularExpressionValidator { regularExpression: /[0-9]{1,4}/ }
        }
        function timing(useDefaults) {
            const result = {}
            if (clock || useDefaults) result.clock = clock ? clock.padStart(5, "0") : ""
            if (minutes || useDefaults) result.estimate = Number(minutes)
            return result
        }
    }

    function unitIndexOf(key) { return Math.max(0, unitKeys.indexOf(String(key || "day").split(":")[0])) }
    function ruleLabel(rule) {
        const key = String(rule.repeat_unit || "day")
        let text = qsTr("Every %1 %2").arg(rule.repeat).arg(units[unitIndexOf(key)])
        if (key.startsWith("week:"))
            text += " · " + key.slice(5).split("").map(d => dayNames[Number(d) - 1]).join(", ")
        else if (key === "month:last")
            text += " · " + qsTr("Last day")
        else if (key.startsWith("month:")) {
            const parts = key.split(":")
            text += " · " + monthWeeks[parts[1] === "L" ? 5 : Number(parts[1]) - 1] + " " + fullDayNames[Number(parts[2]) - 1]
        }
        return text
    }
    property int pendingGoal: -1
    function pickGoal(index) {
        if (index === goal.currentIndex) return
        if (task.id && planner.hasPastTime(task.id)) { pendingGoal = index; reattribute.open(); return }
        goal.currentIndex = index
        queueSave()
    }
    function editRecurrence() {
        if (taskDetailsChanged) save(false, true, openRepeat)
        else openRepeat()
    }
    function openRepeat() {
        planner.clearError()
        interval.value = repeatRule.repeat || 1
        unit.currentIndex = unitIndexOf(repeatRule.repeat_unit)
        const picked = String(repeatRule.repeat_unit || "").startsWith("week:") ? repeatRule.repeat_unit.slice(5) : ""
        weekDays = [1, 2, 3, 4, 5, 6, 7].map(d => picked.includes(String(d)))
        const mu = String(repeatRule.repeat_unit || "")
        monthMode.currentIndex = mu === "month:last" ? 1 : mu.startsWith("month:") ? 2 : 0
        if (mu.startsWith("month:") && mu !== "month:last") {
            const mp = mu.split(":")
            monthWeek.currentIndex = mp[1] === "L" ? 5 : Number(mp[1]) - 1
            monthDay.currentIndex = Number(mp[2]) - 1
        }
        pin.currentIndex = (repeatRule.repeat_pin || 0) + 1
        starts.text = day.text || planner.today
        ending.currentIndex = repeatRule.repeat_until ? 1 : 0
        until.text = repeatRule.repeat_until || ""
        const schedule = JSON.parse(repeatRule.repeat_schedule || task.repeat_schedule || "{}")
        seriesTiming.clock = schedule[0]?.clock ?? time.text
        const minutes = schedule[0]?.estimate ?? estimate.value
        seriesTiming.minutes = minutes ? String(minutes) : ""
        customWeekdays.checked = Object.keys(schedule).some(key => key !== "0")
        for (let i = 0; i < weekdayTiming.count; ++i) {
            const row = weekdayTiming.itemAt(i)
            row.clock = schedule[i + 1]?.clock ?? ""
            row.minutes = String(schedule[i + 1]?.estimate ?? "")
        }
        repeatDialog.originalTiming = JSON.stringify(repeatDialog.timing())
        repeatDialog.open()
    }

    Timer {
        id: autoSave
        interval: 350
        onTriggered: if (!editor.editingRecurringTitle && taskName.text.trim()) editor.save(false)
    }
    function queueSave() {
        if (visible && !loading && (compact || modalMode)) autoSave.restart()
    }

    onOpened: (modalMode ? titleM : taskName).forceActiveFocus()
    onAboutToHide: {
        if (autoSave.running || taskDetailsChanged) {
            autoSave.stop()
            if ((compact || modalMode) && taskName.text.trim() && planner.tasks.some(item => item.id === task.id))
                save(false, true)
        }
    }
    onClosed: planner.clearError()

    contentItem: Item {
      implicitHeight: editor.modalMode ? 465 : form.implicitHeight + taskFooter.implicitHeight + (editor.compact ? 9 : 11)
      ScrollView {
        id: taskScroll
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        // Issue #98: the action bar sits OUTSIDE the scroll area, pinned to the dialog's
        // bottom edge, so Cancel/Save/Delete stay reachable at any window height while
        // only the form fields scroll. (Was: last items of the scrolled column.)
        anchors.bottom: taskFooter.top
        anchors.bottomMargin: editor.compact ? 9 : 11
        visible: !editor.modalMode
        contentWidth: availableWidth
        clip: true
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

        ColumnLayout {
            id: form
            width: taskScroll.availableWidth
            spacing: editor.compact ? 9 : 11

            GoalField {
                id: taskName
                Layout.fillWidth: true
                placeholderText: qsTr("Task title")
                Accessible.name: placeholderText
                onTextEdited: editor.queueSave()
                onAccepted: editor.save(!editor.compact)
                onActiveFocusChanged: if (!activeFocus && editor.visible && text.trim() !== editor.task.title) editor.queueSave()
                Keys.onEscapePressed: if (editor.task.id) editor.save(); else editor.close()
            }

            Label { Layout.topMargin: 4; text: qsTr("DATE"); font.pixelSize: 11; font.letterSpacing: 1.2; font.weight: Font.Medium; color: editor.palette.midlight }
            RowLayout {
                Layout.fillWidth: true
                DateField { id: day; Layout.fillWidth: true; onCommitted: editor.queueSave() }
                GoalField {
                    visible: !editor.compact
                    id: time
                    Layout.preferredWidth: 100
                    placeholderText: qsTr("HH:MM")
                    Accessible.name: qsTr("Start time in HH:MM")
                    enabled: day.text.length > 0
                }
            }

            Label { Layout.topMargin: 4; text: qsTr("REPEAT"); font.pixelSize: 11; font.letterSpacing: 1.2; font.weight: Font.Medium; color: editor.palette.midlight }
            ItemDelegate {
                Layout.fillWidth: true
                implicitHeight: 34
                horizontalPadding: 10
                verticalPadding: 0
                background: Rectangle { radius: 6; color: parent.hovered ? Theme.fillSelected : "transparent" }
                contentItem: RowLayout {
                    spacing: 9
                    LineIcon { Layout.preferredWidth: 15; Layout.preferredHeight: 15; name: "repeat"; ink: Theme.textSecondary }
                    Label {
                        Layout.fillWidth: true
                        font.pixelSize: 13
                        color: editor.palette.midlight
                        text: editor.repeatRule.repeat
                            ? editor.ruleLabel(editor.repeatRule)
                            : qsTr("Does not repeat")
                    }
                    LineIcon { Layout.preferredWidth: 14; Layout.preferredHeight: 14; name: "chevron-right"; ink: Theme.textTertiary }
                }
                onClicked: editor.editRecurrence()
            }

            Label { Layout.topMargin: 4; text: qsTr("GOAL"); font.pixelSize: 11; font.letterSpacing: 1.2; font.weight: Font.Medium; color: editor.palette.midlight }
            GoalSelect {
                id: goal
                objectName: "goalSelect"
                visible: !editor.compact
                Layout.fillWidth: true
                model: editor.choices
                textRole: "title"
                valueRole: "id"
                Accessible.name: qsTr("Goal")
            }
            Repeater {
                id: compactGoalRows
                property int hoverCount: 0 // rows currently under the pointer
                model: editor.compact ? editor.choices : []
                delegate: ItemDelegate {
                    objectName: "goalChoiceRow"
                    required property var modelData
                    required property int index
                    Layout.fillWidth: true
                    implicitHeight: 31
                    horizontalPadding: 10
                    verticalPadding: 0
                    // One highlight at a time (issue #55): hover and the arrow-key selection are
                    // separate states, so paint only while nothing is hovered — otherwise just
                    // the hovered rows light up, never both.
                    onHoveredChanged: compactGoalRows.hoverCount += hovered ? 1 : -1
                    Component.onDestruction: if (hovered) compactGoalRows.hoverCount -= 1
                    background: Rectangle {
                        radius: 6
                        color: parent.hovered
                               || (compactGoalRows.hoverCount === 0 && goal.currentIndex === index)
                               ? Theme.fillSelected : "transparent"
                    }
                    contentItem: RowLayout {
                        spacing: 10
                        Rectangle { Layout.leftMargin: 2; width: 7; height: 7; radius: 4; color: modelData.color }
                        Label { Layout.fillWidth: true; text: modelData.title; color: goal.currentIndex === index ? editor.palette.windowText : editor.palette.midlight; elide: Text.ElideRight; font.pixelSize: 13 }
                        LineIcon { visible: goal.currentIndex === index; Layout.preferredWidth: 14; Layout.preferredHeight: 14; name: "check"; ink: editor.palette.midlight }
                    }
                    onClicked: editor.pickGoal(index)
                }
            }

            RichNotes {
                visible: !editor.compact && !editor.modalMode
                id: notes
                Layout.fillWidth: true
                Layout.preferredHeight: 140
                onEscapePressed: if (taskName.text.trim()) editor.save(); else editor.close()
            }
            RowLayout {
                visible: !editor.compact
                Layout.fillWidth: true
                Label { text: qsTr("Estimate (min)") }
                SpinBox { id: estimate; from: 0; to: 1440; editable: true; Accessible.name: qsTr("Estimated minutes") }
                CheckBox { id: priority; text: qsTr("Priority") }
            }

            Rectangle {
                visible: editor.compact && editor.recentLogs.length > 0
                Layout.fillWidth: true
                Layout.topMargin: 4
                Layout.preferredHeight: 1
                color: Theme.scrimSoft
            }
            RowLayout {
                visible: editor.compact && editor.recentLogs.length > 0
                Layout.fillWidth: true
                Layout.topMargin: 5
                Label {
                    Layout.fillWidth: true
                    text: qsTr("LOGGED TIME")
                    font.pixelSize: 10
                    font.letterSpacing: 1
                    color: Theme.quietInk
                }
                Label {
                    text: qsTr("%1h total").arg(Math.round((editor.task.seconds || 0) / 360) / 10)
                    color: Theme.textTertiary
                    font.pixelSize: 10
                }
            }
            Repeater {
                model: editor.compact ? editor.recentLogs.slice(0, 4) : []
                delegate: Item {
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.topMargin: 2
                    implicitHeight: logColumn.implicitHeight
                    ColumnLayout {
                        id: logColumn
                        anchors.left: parent.left
                        spacing: 3
                        Label { text: modelData.day; color: Theme.textTertiary; font.pixelSize: 11 }
                        Label { text: modelData.label; color: Theme.textSecondary; font.pixelSize: 12 }
                    }
                    Label {
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        text: Math.round((modelData.ended - modelData.started) / 360) / 10 + "h"
                        color: Theme.glyphIdle
                        font.pixelSize: 12
                    }
                }
            }
        }
      }

      // Issue #98: the action bar is pinned below the scroll area (see taskScroll), so it
      // stays visible and clickable at any window height; only the fields above scroll.
      ColumnLayout {
          id: taskFooter
          objectName: "taskFormFooter"
          visible: !editor.modalMode
          anchors.left: parent.left
          anchors.right: parent.right
          anchors.bottom: parent.bottom
          spacing: editor.compact ? 9 : 11

          RowLayout {
              Layout.fillWidth: true
              visible: !!editor.task.id
              PlannerButton {
                  text: editor.compact ? qsTr("Details") : qsTr("Focus")
                  quiet: true
                  visible: editor.compact || !editor.task.done
                  onClicked: {
                      if (editor.compact) editor.expanded = true
                      else editor.save(true, true, () => editor.focusRequested(editor.task.id))
                  }
              }
              PlannerButton {
                  visible: !editor.compact
                  text: qsTr("Log work")
                  quiet: true
                  onClicked: editor.save(true, true, () => editor.logRequested(editor.task))
              }
              Item { Layout.fillWidth: true }
              PlannerButton {
                  iconName: "trash"
                  text: editor.compact ? qsTr("Delete task") : qsTr("Delete…")
                  tone: "danger"
                  font.pixelSize: 13
                  onClicked: editor.requestDelete()
              }
          }
          Label {
              Layout.fillWidth: true
              visible: text.length > 0
              text: planner.error
              wrapMode: Text.WordWrap
              color: Theme.danger
          }
          Label { visible: editor.compact && !planner.error; text: qsTr("Saved"); color: Theme.textTertiary; font.pixelSize: 11 }
          RowLayout {
              visible: !editor.compact
              Layout.fillWidth: true
              Item { Layout.fillWidth: true }
              PlannerButton { text: qsTr("Cancel"); quiet: true; onClicked: editor.close() }
              PlannerButton { text: qsTr("Save"); primary: true; onClicked: editor.save() }
          }
      }

      GridLayout {
        id: modalBody
        visible: editor.modalMode
        anchors.fill: parent
        // Below this width a fixed-width rail would push the notes column past the
        // dialog edge, so the details scroll column drops under the notes instead of beside them.
        readonly property bool stacked: editor.width < Theme.dialogStackWidth
        columns: stacked ? 1 : 2
        columnSpacing: 0
        rowSpacing: 0
        // The notes and the hairline stay one grid cell, so the two-column row keeps
        // its divider and stacking only moves the details column under the content.
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.leftMargin: 28
                Layout.rightMargin: 28
                Layout.topMargin: 22
                Layout.bottomMargin: 20
                spacing: 18
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 16
                    Rectangle {
                        Layout.preferredWidth: 20; Layout.preferredHeight: 20
                        radius: 10
                        color: editor.task.done ? editor.palette.button : "transparent"
                        border.color: editor.palette.mid
                        LineIcon { anchors.centerIn: parent; width: 12; height: 12; name: "check"; ink: editor.palette.midlight }
                        TapHandler {
                            onTapped: {
                                planner.setDone(editor.task.id, !editor.task.done)
                                editor.task = Object.assign({}, editor.task, {done: !editor.task.done})
                            }
                        }
                        Accessible.role: Accessible.CheckBox
                        Accessible.name: qsTr("Mark done")
                    }
                    TextField {
                        id: titleM
                        Layout.fillWidth: true
                        background: null
                        padding: 0
                        font.pixelSize: 22
                        color: editor.palette.windowText
                        placeholderText: qsTr("Task title")
                        Accessible.name: placeholderText
                        onTextEdited: { taskName.text = text; editor.queueSave() }
                        onAccepted: editor.save(false)
                        onActiveFocusChanged: if (!activeFocus && editor.visible && text.trim() !== editor.task.title) editor.queueSave()
                        Keys.onEscapePressed: editor.save()
                    }
                }
                RichNotes {
                    id: notesM
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    onEscapePressed: editor.save()
                }
                Connections {
                    target: notesM.editor
                    function onTextChanged() { editor.queueSave() }
                }
            }
            Rectangle { visible: !modalBody.stacked; Layout.fillHeight: true; Layout.preferredWidth: 1; color: Theme.borderHairline }
        }
        // Issue #98: the rail's delete action is pinned below its scroll area, so it stays
        // visible and clickable at any window height; only the details themselves scroll.
        ColumnLayout {
            id: modalRail
            objectName: "modalDetailsRail"
            Layout.preferredWidth: 230
            Layout.fillWidth: modalBody.stacked
            Layout.fillHeight: true
            Layout.leftMargin: modalBody.stacked ? 28 : 16
            Layout.rightMargin: modalBody.stacked ? 28 : 16
            Layout.topMargin: modalBody.stacked ? 4 : 18
            Layout.bottomMargin: 12
            spacing: 0
            ScrollView {
                id: modalDetails
                Layout.fillWidth: true
                Layout.fillHeight: true
                contentWidth: availableWidth
                clip: true
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                ColumnLayout {
                    width: modalDetails.availableWidth
                    height: Math.max(implicitHeight, modalDetails.availableHeight)
                    spacing: 4
                    Label { text: qsTr("DATE"); font.pixelSize: 11; font.letterSpacing: 1.2; font.weight: Font.Medium; color: editor.palette.midlight }
                    DateField { id: dayM; Layout.fillWidth: true; onCommitted: { day.text = text; editor.queueSave() } }
                    Label { Layout.topMargin: 12; text: qsTr("REPEAT"); font.pixelSize: 11; font.letterSpacing: 1.2; font.weight: Font.Medium; color: editor.palette.midlight }
                    ItemDelegate {
                        Layout.fillWidth: true
                        implicitHeight: 32
                        horizontalPadding: 10
                        verticalPadding: 0
                        background: Rectangle { radius: 6; color: parent.hovered ? (Theme.fillSelected) : "transparent" }
                        contentItem: RowLayout {
                            spacing: 9
                            LineIcon { Layout.preferredWidth: 15; Layout.preferredHeight: 15; name: "repeat"; ink: editor.palette.midlight }
                            Label {
                                Layout.fillWidth: true
                                font.pixelSize: 13
                                color: editor.palette.midlight
                                text: editor.repeatRule.repeat
                                    ? editor.ruleLabel(editor.repeatRule)
                                    : qsTr("Does not repeat")
                            }
                            LineIcon { Layout.preferredWidth: 14; Layout.preferredHeight: 14; name: "chevron-right"; ink: editor.palette.midlight }
                        }
                        onClicked: editor.editRecurrence()
                    }
                    Label { Layout.topMargin: 12; text: qsTr("GOAL"); font.pixelSize: 11; font.letterSpacing: 1.2; font.weight: Font.Medium; color: editor.palette.midlight }
                    Repeater {
                        id: modalGoalRows
                        property int hoverCount: 0 // rows currently under the pointer
                        model: editor.modalMode ? editor.choices : []
                        delegate: ItemDelegate {
                            required property var modelData
                            required property int index
                            id: choiceRow
                            objectName: "goalChoiceRow"
                            Layout.fillWidth: true
                            implicitHeight: 32
                            horizontalPadding: 10
                            verticalPadding: 0
                            // One highlight at a time (issue #55) — see the compact rows above.
                            onHoveredChanged: modalGoalRows.hoverCount += hovered ? 1 : -1
                            Component.onDestruction: if (hovered) modalGoalRows.hoverCount -= 1
                            background: Rectangle {
                                radius: 6
                                color: parent.hovered
                                       || (modalGoalRows.hoverCount === 0 && goal.currentIndex === index)
                                       ? Theme.fillSelected : "transparent"
                            }
                            contentItem: RowLayout {
                                spacing: 10
                                Rectangle { Layout.leftMargin: 2; width: 7; height: 7; radius: 4; color: modelData.color }
                                Label {
                                    id: choiceLabel
                                    Layout.fillWidth: true
                                    text: modelData.title
                                    color: goal.currentIndex === index ? editor.palette.windowText : editor.palette.midlight
                                    elide: Text.ElideRight
                                    font.pixelSize: 13
                                }
                                LineIcon { visible: goal.currentIndex === index; Layout.preferredWidth: 14; Layout.preferredHeight: 14; name: "check"; ink: editor.palette.midlight }
                            }
                            onClicked: editor.pickGoal(index)
                            // Names truncate in the narrow rail, and it clips its children, so the
                            // full title lives in an overlay tooltip (docs/ui-guidelines.md).
                            ToolTip {
                                id: choiceTip
                                parent: Overlay.overlay
                                visible: choiceRow.visible && choiceRow.hovered && choiceLabel.width < choiceLabel.implicitWidth
                                delay: 350
                                padding: 8
                                text: modelData.title
                                // Two traps (docs/ui-guidelines.md): a mapToItem inside a binding
                                // evaluates once — here mid dialog enter — and never follows scroll or
                                // dialog moves; and without instance-level x/y the style's own
                                // ToolTip.qml bindings re-assert on every relayout and undo imperative
                                // writes. So keep pass-through bindings fed only by place().
                                property point placed: Qt.point(0, 0)
                                x: placed.x
                                y: placed.y
                                function place() {
                                    if (!visible || !Overlay.overlay)
                                        return
                                    apply()
                                    // Triggers fire mid-propagation; re-read once the current layout
                                    // pass has fully propagated (Qt.callLater coalesces bursts).
                                    Qt.callLater(apply)
                                }
                                function apply() {
                                    if (!visible || !Overlay.overlay)
                                        return
                                    placed = choiceRow.mapToItem(Overlay.overlay, 0, choiceRow.height + 6)
                                }
                                onVisibleChanged: if (visible) place()
                                // Rail scrolling is a contentY change (also clamped ones); the row and
                                // its column can additionally shift at polish time...
                                Connections {
                                    target: modalDetails.contentItem
                                    function onContentYChanged() { choiceTip.place() }
                                }
                                Connections {
                                    target: choiceRow
                                    function onXChanged() { choiceTip.place() }
                                    function onYChanged() { choiceTip.place() }
                                    function onHeightChanged() { choiceTip.place() }
                                }
                                // ...while grid re-splits move the rail itself, and window changes or
                                // the enter scale move the whole dialog.
                                Connections {
                                    target: modalDetails
                                    function onXChanged() { choiceTip.place() }
                                    function onYChanged() { choiceTip.place() }
                                    function onWidthChanged() { choiceTip.place() }
                                    function onHeightChanged() { choiceTip.place() }
                                }
                                Connections {
                                    target: editor
                                    function onXChanged() { choiceTip.place() }
                                    function onYChanged() { choiceTip.place() }
                                    function onWidthChanged() { choiceTip.place() }
                                    function onHeightChanged() { choiceTip.place() }
                                    function onScaleChanged() { choiceTip.place() }
                                }
                                background: Rectangle {
                                    radius: 6
                                    color: Theme.surfaceRaised
                                    border.color: Theme.border
                                }
                                contentItem: Label {
                                    text: choiceTip.text
                                    textFormat: Text.PlainText
                                    color: Theme.textPrimary
                                    font.pixelSize: 12
                                }
                            }
                        }
                    }
                    // Issue #90: "Schritte" — one row per step, editable in place. The
                    // section is absent for series and child rows (stepsAvailable).
                    ColumnLayout {
                        id: stepsSection
                        objectName: "stepsSection"
                        visible: editor.stepsAvailable
                        Layout.fillWidth: true
                        Layout.topMargin: 12
                        spacing: 4
                        Label { text: qsTr("STEPS"); font.pixelSize: 11; font.letterSpacing: 1.2; font.weight: Font.Medium; color: editor.palette.midlight }
                        Repeater {
                            model: editor.modalMode ? editor.stepDrafts : []
                            delegate: RowLayout {
                                objectName: "stepEditorRow"
                                required property var modelData
                                required property int index
                                Layout.fillWidth: true
                                spacing: 6
                                TextField {
                                    id: stepField
                                    Layout.fillWidth: true
                                    text: modelData.title
                                    placeholderText: qsTr("Step")
                                    Accessible.name: qsTr("Step title")
                                    font.pixelSize: 13
                                    color: editor.palette.windowText
                                    onTextChanged: {
                                        if (editor.loading) return
                                        editor.stepDrafts[index].title = text
                                        editor.stepsDirty = true
                                    }
                                }
                                AbstractButton {
                                    Layout.preferredWidth: 24
                                    Layout.preferredHeight: 24
                                    Accessible.name: qsTr("Remove step")
                                    onClicked: editor.removeStep(index)
                                    background: Rectangle { radius: 5; color: parent.hovered ? Theme.fillSelected : "transparent" }
                                    LineIcon { anchors.centerIn: parent; width: 13; height: 13; name: "close"; ink: editor.palette.midlight }
                                }
                            }
                        }
                        PlannerButton {
                            objectName: "addStepButton"
                            Layout.alignment: Qt.AlignLeft
                            quiet: true
                            iconName: "plus"
                            text: qsTr("Add step")
                            font.pixelSize: 13
                            onClicked: editor.addStep()
                        }
                    }
                    Rectangle { Layout.fillWidth: true; Layout.topMargin: 8; Layout.preferredHeight: 1; color: Theme.borderHairline }
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.topMargin: 6
                        Label { Layout.fillWidth: true; text: qsTr("LOGGED TIME"); font.pixelSize: 11; font.letterSpacing: 1.2; font.weight: Font.Medium; color: editor.palette.midlight }
                        Label { text: qsTr("%1h total").arg(Math.round((editor.task.seconds || 0) / 360) / 10); color: editor.palette.midlight; font.pixelSize: 11 }
                    }
                    Repeater {
                        model: editor.modalMode ? editor.recentLogs.slice(0, 2) : []
                        delegate: Item {
                            required property var modelData
                            Layout.fillWidth: true
                            implicitHeight: logCol.implicitHeight
                            ColumnLayout {
                                id: logCol
                                spacing: 2
                                Label { text: modelData.day; color: editor.palette.midlight; font.pixelSize: 11 }
                                Label { text: modelData.label; color: editor.palette.windowText; font.pixelSize: 13 }
                            }
                            Label {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                text: Math.round((modelData.ended - modelData.started) / 360) / 10 + "h"
                                color: editor.palette.midlight
                                font.pixelSize: 12
                            }
                        }
                    }
                }
            }
            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.borderHairline }
            Label { Layout.fillWidth: true; visible: text.length > 0; text: planner.error; wrapMode: Text.WordWrap; color: Theme.alert; font.pixelSize: 12 }
            PlannerButton {
                objectName: "modalDeleteTask"
                iconName: "trash"
                text: qsTr("Delete task")
                tone: "danger"
                font.pixelSize: 13
                Layout.topMargin: 8
                onClicked: editor.requestDelete()
            }
        }
      }
    }

    PlannerDialog {
        id: repeatDialog
        anchors.centerIn: Overlay.overlay
        width: Math.min(440, (Overlay.overlay ? Overlay.overlay.width : 464) - 24)
        height: Math.min(implicitHeight, (Overlay.overlay ? Overlay.overlay.height : 700) - 24)
        title: qsTr("Repeat")
        property string originalTiming
        readonly property bool showWeekdayTiming: unit.currentIndex === 1 && editor.weekDays.some(d => d)
        // Label column sized to the longest translated field label (incl. German), min gap kept via row spacing.
        FontMetrics { id: repeatLabelFM; font.pixelSize: 13 }
        readonly property var fieldLabels: [qsTr("Every"), qsTr("Pin"), qsTr("Starts"), qsTr("Ends"),
            qsTr("Timezone"), qsTr("Default")].concat(editor.dayNames)
        readonly property int labelW: {
            let widest = 64
            for (const s of fieldLabels)
                widest = Math.max(widest, Math.ceil(repeatLabelFM.advanceWidth(s)))
            return Math.min(widest, 132)
        }
        function timing() {
            const schedule = {0: seriesTiming.timing(true)}
            if (showWeekdayTiming && customWeekdays.checked) {
                editor.weekDays.forEach((selected, i) => {
                    if (!selected) return
                    const row = weekdayTiming.itemAt(i).timing(false)
                    if (Object.keys(row).length) schedule[i + 1] = row
                })
            }
            return schedule
        }
        header: Item {
            implicitHeight: 64
            RowLayout {
                anchors.left: parent.left
                anchors.leftMargin: 20
                anchors.right: parent.right
                anchors.rightMargin: 20
                anchors.verticalCenter: parent.verticalCenter
                spacing: 12
                Rectangle {
                    Layout.preferredWidth: 30; Layout.preferredHeight: 30
                    radius: 8
                    color: Qt.alpha(editor.palette.highlight, 0.14)
                    border.color: Qt.alpha(editor.palette.highlight, 0.45)
                    LineIcon { anchors.centerIn: parent; width: 17; height: 17; name: "repeat"; ink: editor.palette.highlight }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 3
                    Label { text: qsTr("Repeat"); font.pixelSize: 16; font.weight: Font.DemiBold; color: editor.palette.windowText }
                    Label {
                        Layout.fillWidth: true
                        text: taskName.text
                        color: editor.palette.midlight
                        elide: Text.ElideRight
                        font.pixelSize: 12
                    }
                }
            }
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 12
            ScrollView {
                id: repeatScroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                implicitHeight: repeatFields.implicitHeight
                contentWidth: availableWidth
                contentHeight: repeatFields.implicitHeight
                clip: true
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                ColumnLayout {
                    id: repeatFields
                    width: repeatScroll.availableWidth
                    spacing: 12
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        Label { text: qsTr("Every"); Layout.preferredWidth: repeatDialog.labelW; font.pixelSize: 13; wrapMode: Text.WordWrap; color: editor.palette.midlight; verticalAlignment: Text.AlignVCenter }
                        IntervalStepper { id: interval; Layout.preferredWidth: 84; from: 1; to: 365; editable: true }
                        GoalSelect { id: unit; Layout.fillWidth: true; model: editor.units }
                    }
                    RowLayout {
                        visible: unit.currentIndex === 2
                        Layout.fillWidth: true
                        spacing: 12
                        Label { text: qsTr("Monthly pattern"); Layout.preferredWidth: repeatDialog.labelW; font.pixelSize: 13; color: editor.palette.midlight; wrapMode: Text.WordWrap; verticalAlignment: Text.AlignVCenter }
                        GoalSelect { id: monthMode; Layout.fillWidth: true; model: [qsTr("Day of the month"), qsTr("Last day"), qsTr("Weekday of the month")] }
                    }
                    RowLayout {
                        visible: unit.currentIndex === 2 && monthMode.currentIndex === 2
                        Layout.fillWidth: true
                        spacing: 12
                        Item { Layout.preferredWidth: repeatDialog.labelW }
                        GoalSelect { id: monthWeek; Layout.fillWidth: true; model: editor.monthWeeks; Accessible.name: qsTr("Week of the month") }
                        GoalSelect { id: monthDay; Layout.fillWidth: true; model: editor.fullDayNames; Accessible.name: qsTr("Weekday of the month") }
                    }
                    RowLayout {
                        visible: unit.currentIndex === 1
                        Layout.fillWidth: true
                        Layout.leftMargin: repeatDialog.labelW + 12
                        spacing: 5
                        Repeater {
                            model: editor.dayNames
                            delegate: PlannerButton {
                                required property string modelData
                                required property int index
                                Layout.fillWidth: true
                                Layout.preferredHeight: 30
                                leftPadding: 2
                                rightPadding: 2
                                text: modelData
                                selected: editor.weekDays[index]
                                font.pixelSize: 12
                                background: Rectangle {
                                    radius: 6
                                    color: parent.selected ? Qt.alpha(parent.palette.highlight, 0.18)
                                        : parent.hovered ? Qt.alpha(parent.palette.windowText, 0.05) : "transparent"
                                    border.width: 1
                                    border.color: parent.selected ? Qt.alpha(parent.palette.highlight, 0.7) : parent.palette.mid
                                    Behavior on color { ColorAnimation { duration: Motion.fast; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut } }
                                    Behavior on border.color { ColorAnimation { duration: Motion.fast; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut } }
                                }
                                onClicked: {
                                    const copy = editor.weekDays.slice()
                                    copy[index] = !copy[index]
                                    editor.weekDays = copy
                                }
                            }
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        Item { Layout.preferredWidth: repeatDialog.labelW }
                        Text { Layout.fillWidth: true; text: qsTr("Start time"); font.pixelSize: 11; font.letterSpacing: 0.6; color: editor.palette.midlight }
                        Text { Layout.fillWidth: true; text: qsTr("Duration (min)"); font.pixelSize: 11; font.letterSpacing: 0.6; color: editor.palette.midlight }
                    }
                    RepeatTimingRow {
                        id: seriesTiming
                        Layout.fillWidth: true
                        label: qsTr("Default")
                    }
                    PlannerCheckBox {
                        id: customWeekdays
                        visible: repeatDialog.showWeekdayTiming
                        text: qsTr("Customize weekdays")
                    }
                    Repeater {
                        id: weekdayTiming
                        model: editor.dayNames
                        delegate: RepeatTimingRow {
                            required property int index
                            required property string modelData
                            Layout.fillWidth: true
                            visible: repeatDialog.showWeekdayTiming && customWeekdays.checked && editor.weekDays[index]
                            label: modelData
                            defaultClock: seriesTiming.clock
                            defaultMinutes: seriesTiming.minutes
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        Label { text: qsTr("Pin"); Layout.preferredWidth: repeatDialog.labelW; font.pixelSize: 13; wrapMode: Text.WordWrap; color: editor.palette.midlight; verticalAlignment: Text.AlignVCenter }
                        GoalSelect { id: pin; Layout.fillWidth: true; model: [qsTr("Top"), qsTr("None"), qsTr("Bottom")] }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        Label { text: qsTr("Starts"); Layout.preferredWidth: repeatDialog.labelW; font.pixelSize: 13; wrapMode: Text.WordWrap; color: editor.palette.midlight; verticalAlignment: Text.AlignVCenter }
                        DateField { id: starts; Layout.fillWidth: true }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        Label { text: qsTr("Ends"); Layout.preferredWidth: repeatDialog.labelW; font.pixelSize: 13; wrapMode: Text.WordWrap; color: editor.palette.midlight; verticalAlignment: Text.AlignVCenter }
                        GoalSelect { id: ending; Layout.fillWidth: true; model: [qsTr("Never"), qsTr("On date")] }
                    }
                    RowLayout {
                        visible: ending.currentIndex === 1
                        Layout.fillWidth: true
                        spacing: 12
                        Item { Layout.preferredWidth: repeatDialog.labelW }
                        DateField { id: until; Layout.fillWidth: true }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        Label { text: qsTr("Timezone"); Layout.preferredWidth: repeatDialog.labelW; font.pixelSize: 13; wrapMode: Text.WordWrap; color: editor.palette.midlight; verticalAlignment: Text.AlignVCenter }
                        GoalField {
                            Layout.fillWidth: true
                            text: planner.systemTimeZone
                            readOnly: true
                            Accessible.name: qsTr("Series timezone")
                            LineIcon {
                                x: parent.width - width - 10
                                anchors.verticalCenter: parent.verticalCenter
                                width: 14; height: 14
                                name: "clock"
                                ink: editor.palette.midlight
                            }
                        }
                    }
                }
            }
            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: editor.palette.mid }
            Label {
                Layout.fillWidth: true
                visible: !!text
                text: planner.error
                color: Theme.dangerText
                wrapMode: Text.Wrap
            }
            RowLayout {
                spacing: 8
                PlannerButton {
                    visible: !!editor.repeatRule.repeat
                    text: qsTr("Stop repeating")
                    tone: "danger"
                    onClicked: {
                        if (!editor.task.id || planner.stopRepeating(editor.task.id)) {
                            editor.repeatRule = {repeat: 0}
                            repeatDialog.close()
                            editor.queueSave()
                        }
                    }
                }
                Item { Layout.fillWidth: true }
                PlannerButton { text: qsTr("Cancel"); quiet: true; onClicked: repeatDialog.close() }
                PlannerButton {
                    text: qsTr("Save")
                    primary: true
                    enabled: seriesTiming.valid && editor.weekDays.every((selected, i) => {
                        const row = weekdayTiming.itemAt(i)
                        return !selected || !row || !row.visible || row.valid
                    })
                    onClicked: {
                        const oldRule = editor.repeatRule
                        const nextRule = {
                            repeat: interval.value,
                            repeat_unit: unit.currentIndex === 1 && editor.weekDays.some(d => d)
                                ? "week:" + editor.weekDays.map((d, i) => d ? String(i + 1) : "").join("")
                                : unit.currentIndex === 2 && monthMode.currentIndex === 1 ? "month:last"
                                : unit.currentIndex === 2 && monthMode.currentIndex === 2
                                    ? "month:" + (monthWeek.currentIndex === 5 ? "L" : String(monthWeek.currentIndex + 1)) + ":" + (monthDay.currentIndex + 1)
                                : editor.unitKeys[unit.currentIndex],
                            repeat_until: ending.currentIndex === 1 ? until.text : "",
                            repeat_limit: ending.currentIndex === 1 ? 0 : oldRule.repeat_limit || 0,
                            repeat_pin: pin.currentIndex - 1
                        }
                        nextRule.replace_future = !!oldRule.replace_future || (!!oldRule.repeat
                            && (oldRule.repeat !== nextRule.repeat || oldRule.repeat_unit !== nextRule.repeat_unit
                                || oldRule.repeat_until !== nextRule.repeat_until || day.text !== starts.text))
                        const timing = JSON.stringify(repeatDialog.timing())
                        const timingEdited = timing !== repeatDialog.originalTiming
                        const savedTiming = oldRule.repeat_schedule || editor.task.repeat_schedule
                        if (!oldRule.repeat || timingEdited || (nextRule.replace_future && savedTiming))
                            nextRule.repeat_schedule = timing
                        else if (oldRule.repeat_schedule)
                            nextRule.repeat_schedule = oldRule.repeat_schedule
                        if (editor.task.id && oldRule.repeat && !nextRule.replace_future
                            && !timingEdited && oldRule.repeat_pin !== nextRule.repeat_pin) {
                            if (!planner.setRepeatPin(editor.task.id, nextRule.repeat_pin)) return
                            editor.repeatRule = nextRule
                            editor.task = planner.tasks.find(item => item.id === editor.task.id) || editor.task
                            repeatDialog.close()
                            return
                        }
                        const oldDay = day.text
                        editor.repeatRule = nextRule
                        day.text = starts.text
                        if (editor.task.id && !editor.save(false, false)) {
                            editor.repeatRule = oldRule
                            day.text = oldDay
                            return
                        }
                        if (editor.task.id) {
                            day.text = editor.task.day || ""
                            time.text = editor.task.clock || ""
                            estimate.value = editor.task.estimate || 0
                        }
                        dayM.text = day.text
                        repeatDialog.close()
                    }
                }
            }
        }
    }

    PlannerDialog {
        id: reattribute
        anchors.centerIn: Overlay.overlay
        implicitWidth: 400
        width: Math.min(implicitWidth, parent.width - 28)
        title: qsTr("Re-attribute past hours?")
        contentItem: ColumnLayout {
            Label {
                Layout.fillWidth: true
                text: qsTr("This task has time logged in previous weeks. Changing its goal re-attributes those goal hours too.")
                wrapMode: Text.WordWrap
                color: editor.palette.midlight
                font.pixelSize: 13
            }
        }
        footer: ColumnLayout {
            spacing: 12
            Rectangle {
                Layout.fillWidth: true
                Layout.leftMargin: 20
                Layout.rightMargin: 20
                Layout.preferredHeight: 1
                color: reattribute.palette.mid
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 20
                Layout.rightMargin: 20
                Layout.bottomMargin: 20
                spacing: 8
                Item { Layout.fillWidth: true }
                PlannerButton { text: qsTr("Cancel"); quiet: true; onClicked: reattribute.reject() }
                PlannerButton {
                    id: reattributeOk
                    text: qsTr("Re-attribute")
                    primary: true
                    onClicked: reattribute.accept()
                }
            }
        }
        onOpened: reattributeOk.forceActiveFocus()
        onAccepted: { goal.currentIndex = editor.pendingGoal; editor.queueSave() }
    }

    function removeNow(scope) {
        autoSave.stop()
        if (!planner.removeTask(deletingTask.id, scope)) return false
        if (visible) editor.close()
        return true
    }
    function requestDelete(item = task) {
        deletingTask = item
        const recurring = !!item.repeat || !!item.previous
        if (recurring) { deleteDialog.currentIndex = 0; deleteDialog.open() }
        else confirmDelete(0)
    }
    function confirmDelete(scope) {
        if (planner.hasPastTime(deletingTask.id, scope)) {
            pastDelete.scope = scope
            pastDelete.open()
        } else removeNow(scope)
    }
    function completeInstead() {
        const id = deletingTask.id
        const complete = () => {
            if (!planner.setDone(id, true)) return
            pastDelete.close()
            if (visible) editor.close()
        }
        if (visible && task.id === id && (autoSave.running || taskDetailsChanged)) save(false, true, complete)
        else complete()
    }

    PlannerDialog {
        id: pastDelete
        parent: editor.shell.popupOverlay
        anchors.centerIn: parent
        implicitWidth: 448
        width: Math.min(implicitWidth, parent.width - 28)
        padding: 20
        property int scope: 0
        title: qsTr("Delete work from a previous week?")
        contentItem: ColumnLayout {
            spacing: 16
            Label {
                Layout.fillWidth: true
                text: qsTr("Deleting these tasks removes their logged time from previous weeks.")
                wrapMode: Text.WordWrap
                color: pastDelete.palette.midlight
                font.pixelSize: 13
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                spacing: 8
                PlannerButton {
                    id: cancelPastDelete
                    text: qsTr("Cancel")
                    quiet: true
                    implicitHeight: 36
                    onClicked: pastDelete.reject()
                    Keys.onReturnPressed: pastDelete.reject()
                }
                PlannerButton {
                    visible: !editor.deletingTask.done
                    text: qsTr("Complete task")
                    implicitHeight: 36
                    onClicked: editor.completeInstead()
                }
                PlannerButton {
                    text: qsTr("Delete")
                    tone: "dangerSolid"
                    implicitHeight: 36
                    onClicked: if (editor.removeNow(pastDelete.scope)) pastDelete.close()
                    Keys.onReturnPressed: if (editor.removeNow(pastDelete.scope)) pastDelete.close()
                }
            }
            Label {
                Layout.fillWidth: true
                visible: !!text
                text: planner.error
                font.pixelSize: 13
                wrapMode: Text.Wrap
                color: Theme.dangerText
            }
        }
        onOpened: cancelPastDelete.forceActiveFocus()
    }

    PlannerDialog {
        id: deleteDialog
        parent: editor.shell.popupOverlay
        anchors.centerIn: parent
        implicitWidth: 400
        width: Math.min(implicitWidth, parent.width - 28)
        title: qsTr("Delete recurring task")
        property int currentIndex: 0

        contentItem: ColumnLayout {
            spacing: 8
            Label {
                Layout.fillWidth: true
                text: qsTr("Time logged to deleted occurrences is removed too.")
                font.pixelSize: 12
                wrapMode: Text.WordWrap
                color: deleteDialog.palette.midlight
            }
            ButtonGroup { id: deleteScopeGroup }
            Repeater {
                model: [qsTr("This occurrence"), qsTr("This and future occurrences"), qsTr("All occurrences")]
                delegate: RadioButton {
                    id: scopeOption
                    required property int index
                    required property string modelData
                    Layout.fillWidth: true
                    Layout.preferredHeight: 42
                    padding: 0
                    leftPadding: 42
                    rightPadding: 12
                    checked: deleteDialog.currentIndex === index
                    onToggled: if (checked) deleteDialog.currentIndex = index
                    ButtonGroup.group: deleteScopeGroup
                    Accessible.name: modelData
                    background: Rectangle {
                        radius: 6
                        color: scopeOption.checked ? Qt.alpha(deleteDialog.palette.highlight, 0.08)
                            : scopeOption.hovered ? Qt.alpha(deleteDialog.palette.windowText, 0.04) : "transparent"
                        border.width: 1
                        border.color: scopeOption.checked ? Qt.alpha(deleteDialog.palette.highlight, 0.65) : deleteDialog.palette.mid
                        Behavior on color { ColorAnimation { duration: Motion.fast; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut } }
                        Behavior on border.color { ColorAnimation { duration: Motion.fast; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut } }
                    }
                    indicator: Rectangle {
                        x: 12
                        anchors.verticalCenter: parent.verticalCenter
                        width: 18; height: 18
                        radius: 9
                        color: "transparent"
                        border.width: 2
                        border.color: scopeOption.checked ? deleteDialog.palette.highlight : deleteDialog.palette.mid
                        Behavior on border.color { ColorAnimation { duration: Motion.fast; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut } }
                        Rectangle {
                            anchors.centerIn: parent
                            width: 8; height: 8
                            radius: 4
                            color: deleteDialog.palette.highlight
                            opacity: scopeOption.checked ? 1 : 0
                            Behavior on opacity { NumberAnimation { duration: Motion.fast; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut } }
                        }
                    }
                    contentItem: Text {
                        text: scopeOption.modelData
                        textFormat: Text.PlainText
                        font: scopeOption.font
                        color: deleteDialog.palette.windowText
                        elide: Text.ElideRight
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
            Label {
                Layout.fillWidth: true
                visible: !!text
                text: planner.error
                font.pixelSize: 13
                wrapMode: Text.Wrap
                color: Theme.dangerText
            }
        }
        footer: ColumnLayout {
            // Basic Dialog ignores the dialog's padding for header/footer, so inset
            // the footer explicitly to match the content column.
            spacing: 12
            Rectangle {
                Layout.fillWidth: true
                Layout.leftMargin: 20
                Layout.rightMargin: 20
                Layout.preferredHeight: 1
                color: deleteDialog.palette.mid
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Layout.rightMargin: 20
                Layout.bottomMargin: 20
                spacing: 8
                PlannerButton { text: qsTr("Cancel"); quiet: true; onClicked: deleteDialog.reject() }
                PlannerButton {
                    id: deleteConfirm
                    text: qsTr("Delete")
                    tone: "dangerSolid"
                    onClicked: {
                        const scope = deleteDialog.currentIndex
                        deleteDialog.close()
                        editor.confirmDelete(scope)
                    }
                }
            }
        }
        onOpened: deleteConfirm.forceActiveFocus()
    }
}
