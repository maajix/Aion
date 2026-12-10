import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "IconPaths.mjs" as Icons

PlannerDialog {
    id: editor
    anchors.centerIn: Overlay.overlay
    width: Math.min(900, parent.width - 64)
    padding: 0
    property var item: ({})
    property color goalColor: "#a8c866"
    property string goalIcon: ""
    readonly property var colors: ["#e3686a", "#e68d62", "#a8c866", "#62bf86",
        "#43b9b0", "#53b1d6", "#6090ea", "#8382e6", "#ae82df", "#d57abb"]
    property bool loading: true
    property bool saved: false
    signal showTasks(int goalId)

    // The right-hand rail, section labels and helper text were dark-mode-only hexes.
    readonly property bool isDark: palette.window.hslLightness < 0.5
    readonly property color quietInk: isDark ? "#85858d" : "#6b6560"
    readonly property color faintInk: isDark ? "#6a6a72" : "#716c68"
    readonly property color railFill: isDark ? "#151517" : "#f6f4f1"
    readonly property color hairline: isDark ? "#1fffffff" : "#14000000"
    readonly property color dangerInk: isDark ? "#c98a7c" : "#963d34"

    Timer {
        id: autoSave
        interval: 450
        onTriggered: if (editor.item.id && goalTitle.text.trim()
            && planner.saveGoal(editor.item.id, goalTitle.text, goalNotes.text, String(editor.goalColor), editor.goalIcon))
            editor.saved = true
    }
    function queueSave(userEdit) {
        if ((loading && !userEdit) || !item.id) return
        saved = false
        autoSave.restart()
    }
    function chooseIcon(value) {
        goalIcon = value
        queueSave(true)
        iconMenu.close()
    }
    onGoalColorChanged: queueSave()
    Connections { target: goalNotes.editor; function onTextChanged() { editor.queueSave() } }

    function edit(goal) {
        planner.clearError()
        loading = true
        saved = false
        item = goal || {}
        goalTitle.text = item.title || ""
        goalNotes.text = planner.noteHtml(item.notes || "")
        goalColor = item.color || colors[planner.goals.length % colors.length]
        goalIcon = item.icon || ""
        loading = false
        open()
    }

    function save() {
        autoSave.stop()
        if (planner.saveGoal(item.id || 0, goalTitle.text, goalNotes.text, String(goalColor), goalIcon))
            close()
    }

    onOpened: goalTitle.forceActiveFocus()
    onAboutToHide: if (autoSave.running) { autoSave.stop(); autoSave.triggered() }
    onClosed: planner.clearError()

    header: Rectangle {
        implicitHeight: 58
        color: "transparent"
        Rectangle { width: parent.width; height: 1; anchors.bottom: parent.bottom; color: editor.hairline }
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 24
            anchors.rightMargin: 17
            Label {
                text: editor.item.id ? qsTr("EDIT GOAL") : qsTr("NEW GOAL")
                Layout.fillWidth: true
                color: editor.quietInk
                font.pixelSize: 11
                font.letterSpacing: 1.2
                font.weight: Font.Medium
            }
            Label {
                visible: !!editor.item.id && editor.saved
                text: qsTr("Saved")
                color: editor.faintInk
                font.pixelSize: 14
                Layout.rightMargin: 6
            }
            PlannerButton {
                iconName: "close"
                quiet: true
                Accessible.name: qsTr("Close")
                onClicked: if (editor.item.id && autoSave.running) editor.save(); else editor.close()
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        GridLayout {
            id: editorBody
            // Below this width a fixed-width rail would push the notes column past the
            // dialog edge, so the colour card drops under the notes instead of beside them.
            readonly property bool stacked: editor.width < editor.narrowBodyWidth
            columns: stacked ? 1 : 2
            columnSpacing: 0
            rowSpacing: 0
            Layout.fillWidth: true
            Layout.preferredHeight: 338
            // The title spans both columns so the notes and the colour card below it share
            // one top edge.
            RowLayout {
                Layout.fillWidth: true
                Layout.columnSpan: editorBody.stacked ? 1 : 2
                Layout.leftMargin: 24
                Layout.rightMargin: 24
                Layout.topMargin: 16
                spacing: 13
                PlannerButton {
                    id: iconButton
                    text: iconName ? "" : editor.goalIcon
                    iconName: Icons.goalIconName(editor.goalIcon)
                    font.pixelSize: 23
                    ink: editor.goalColor
                    quiet: true
                    Accessible.name: qsTr("Choose goal icon")
                    onClicked: iconMenu.open()
                }
                GoalField {
                    id: goalTitle
                    Layout.fillWidth: true
                    bordered: false
                    background: null
                    font.pixelSize: 24
                    font.weight: Font.Medium
                    placeholderText: qsTr("e.g. Ship the MVP")
                    Accessible.name: qsTr("Goal name")
                    onTextEdited: editor.queueSave()
                    onAccepted: editor.save()
                }
            }
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.leftMargin: 24
                Layout.rightMargin: 24
                Layout.bottomMargin: 14
                RichNotes {
                    id: goalNotes
                    onEscapePressed: if (goalTitle.text.trim()) editor.save(); else editor.close()
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                }
            }
            // A card of its own: inset from the dialog edges and rounded on all four corners,
            // sized to what it holds. Stretching it to the row's height left a tall empty panel
            // with one rounded corner floating against the dialog's own radius.
            Rectangle {
                id: colorRail
                // 32px of padding plus the swatch grid's own width (6 × 28 + 5 × 8).
                Layout.preferredWidth: 240
                Layout.fillWidth: editorBody.stacked
                Layout.alignment: Qt.AlignTop | (editorBody.stacked ? Qt.AlignLeft : Qt.AlignRight)
                Layout.leftMargin: editorBody.stacked ? 24 : 0
                Layout.rightMargin: 24
                Layout.topMargin: editorBody.stacked ? 10 : 0
                Layout.bottomMargin: editorBody.stacked ? 14 : 0
                implicitHeight: railContent.implicitHeight + 32
                color: editor.railFill
                border.width: 1
                border.color: editor.hairline
                radius: 12
                ColumnLayout {
                    id: railContent
                    anchors.fill: parent
                    anchors.margins: 16
                    spacing: 10
                    Label { text: qsTr("COLOR"); font.pixelSize: 11; font.letterSpacing: 1; color: editor.quietInk }
                    // Fixed six-column grid of equal cells; the row is left aligned rather than
                    // stretched, so the grid keeps its size when the card spans the full width.
                    GridLayout {
                        columns: 6
                        columnSpacing: 8
                        rowSpacing: 8
                        Repeater {
                            model: editor.colors
                            delegate: AbstractButton {
                                id: swatch
                                required property string modelData
                                Layout.preferredWidth: 28
                                Layout.preferredHeight: 28
                                Accessible.name: qsTr("Goal color %1").arg(modelData)
                                onClicked: editor.goalColor = modelData
                                background: Rectangle {
                                    radius: 14
                                    color: "transparent"
                                    border.width: swatch.modelData === String(editor.goalColor) ? 2 : 0
                                    border.color: swatch.palette.highlight
                                    // The disc keeps its size when selected; the ring sits around it
                                    // with a two pixel offset.
                                    Rectangle {
                                        anchors.centerIn: parent
                                        width: 20
                                        height: 20
                                        radius: 10
                                        color: swatch.modelData
                                    }
                                }
                            }
                        }
                        PlannerButton {
                            text: "+"
                            implicitHeight: 28
                            implicitWidth: 28
                            padding: 3
                            pill: true
                            Accessible.name: qsTr("Custom goal color")
                            onClicked: { hex.text = String(editor.goalColor); colorDialog.open() }
                        }
                    }
                    ColumnLayout {
                        id: tagBox
                        visible: !!Window.window && Window.window.namedColors
                        Layout.fillWidth: true
                        spacing: 6
                        Label { text: qsTr("Color tag name"); font.pixelSize: 11; color: editor.quietInk }
                        GoalField {
                            id: tagName
                            Layout.fillWidth: true
                            placeholderText: qsTr("Name this color…")
                            maximumLength: 40
                            text: planner.colorTags[String(editor.goalColor).toLowerCase()] || ""
                            Accessible.name: qsTr("Color tag name")
                            onEditingFinished: planner.setColorTag(String(editor.goalColor), text)
                        }
                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            font.pixelSize: 11
                            color: editor.faintInk
                            text: qsTr("Give this color a name, like Work or Personal. Goals with this color will share it.")
                        }
                    }
                    PlannerButton {
                        visible: !!editor.item.id
                        Layout.fillWidth: true
                        iconName: editor.item.archived ? "" : "check"
                        ink: editor.palette.windowText
                        text: editor.item.archived ? qsTr("Reopen goal") : qsTr("Complete goal")
                        onClicked: {
                            if (planner.saveGoal(editor.item.id, goalTitle.text, goalNotes.text, String(editor.goalColor), editor.goalIcon)
                                && planner.archiveGoal(editor.item.id, !editor.item.archived)) {
                                const wasOpen = !editor.item.archived
                                const id = editor.item.id
                                editor.close()
                                if (wasOpen) Window.window.celebrate(id)
                            }
                        }
                    }
                    PlannerButton {
                        visible: !!editor.item.id
                        iconName: "trash"
                        ink: editor.dangerInk
                        text: qsTr("Delete")
                        quiet: true
                        palette.midlight: editor.dangerInk
                        onClicked: deleteDialog.open()
                    }
                }
            }
        }
        Rectangle { visible: !editor.item.id; Layout.fillWidth: true; Layout.preferredHeight: 1; color: editor.hairline }
        Label {
            visible: !!planner.error
            Layout.fillWidth: true
            Layout.leftMargin: 23
            text: planner.error
            color: editor.dangerInk
            wrapMode: Text.WordWrap
        }
        RowLayout {
            visible: !editor.item.id
            Layout.fillWidth: true
            Layout.preferredHeight: 64
            Layout.leftMargin: 14
            Layout.rightMargin: 23
            PlannerButton {
                visible: !!editor.item.id
                text: qsTr("Tasks")
                quiet: true
                onClicked: { editor.showTasks(editor.item.id); editor.close() }
            }
            Item { Layout.fillWidth: true }
            PlannerButton { text: qsTr("Cancel"); quiet: true; onClicked: editor.close() }
            PlannerButton {
                text: editor.item.id ? qsTr("Save goal") : qsTr("Create goal")
                primary: true
                enabled: !!goalTitle.text.trim()
                onClicked: editor.save()
            }
        }
    }

    Popup {
        id: iconMenu
        parent: iconButton
        y: iconButton.height + 4
        width: 280
        padding: 8
        focus: true
        background: Rectangle { radius: 8; color: iconMenu.palette.alternateBase; border.color: iconMenu.palette.mid }
        contentItem: ColumnLayout {
            GridLayout {
                Layout.fillWidth: true
                columns: 2
                Repeater {
                    model: [
                        {name: "rocket", label: qsTr("Rocket")},
                        {name: "run", label: qsTr("Run")},
                        {name: "book", label: qsTr("Book")},
                        {name: "video", label: qsTr("Video")},
                        {name: "target", label: qsTr("Target")},
                        {name: "flame", label: qsTr("Flame")},
                        {name: "trophy", label: qsTr("Trophy")},
                        {name: "sparkles", label: qsTr("Sparkles")}
                    ]
                    delegate: PlannerButton {
                        required property var modelData
                        Layout.fillWidth: true
                        iconName: modelData.name
                        text: modelData.label
                        ink: editor.goalColor
                        quiet: true
                        selected: iconButton.iconName === iconName
                        onClicked: editor.chooseIcon(iconName)
                    }
                }
            }
            Rectangle { Layout.fillWidth: true; height: 1; color: iconMenu.palette.mid }
            RowLayout {
                Layout.fillWidth: true
                Repeater {
                    model: ["⭐", "🎯", "📚", "⚡", "♥"]
                    delegate: PlannerButton {
                        required property string modelData
                        Layout.fillWidth: true
                        text: modelData
                        quiet: true
                        padding: 5
                        selected: modelData === editor.goalIcon
                        onClicked: editor.chooseIcon(modelData)
                    }
                }
            }
            GoalField {
                Layout.fillWidth: true
                placeholderText: qsTr("Type an emoji")
                function keepLatestIcon() {
                    const latest = planner.lastIconGrapheme(text)
                    if (text !== latest) text = latest
                }
                onTextEdited: if (!inputMethodComposing) keepLatestIcon()
                onInputMethodComposingChanged: if (!inputMethodComposing) keepLatestIcon()
                onAccepted: {
                    if (text.trim()) editor.chooseIcon(planner.lastIconGrapheme(text))
                    clear()
                }
            }
        }
    }

    PlannerDialog {
        id: colorDialog
        anchors.centerIn: Overlay.overlay
        title: qsTr("Goal color")
        ColumnLayout {
            GoalField { id: hex; placeholderText: "#a8c866"; Accessible.name: qsTr("Hex color") }
            PlannerButton {
                text: qsTr("Use color")
                primary: true
                enabled: /^#[0-9A-Fa-f]{6}$/.test(hex.text)
                onClicked: { editor.goalColor = hex.text; colorDialog.close() }
            }
        }
    }

    PlannerDialog {
        id: deleteDialog
        anchors.centerIn: Overlay.overlay
        width: Math.min(440, (Overlay.overlay ? Overlay.overlay.width : 464) - 24)
        title: qsTr("Delete goal")
        readonly property var others: planner.goals.filter(goal => !goal.archived && goal.id !== editor.item.id)
        readonly property bool hasPast: !!editor.item.id && planner.pastWeekSeconds(editor.item.id) > 0
        onAboutToShow: { move.checked = others.length > 0; unassign.checked = others.length === 0; createNew.checked = false; newTitle.clear(); pastWeeks.checked = false; destination.currentIndex = 0 }
        ColumnLayout {
            width: parent.width
            spacing: 10
            Label { text: qsTr("Your tasks and logged time will be kept."); color: editor.palette.midlight; Layout.fillWidth: true; wrapMode: Text.WordWrap }
            Label { text: qsTr("Where should this goal’s tasks go?"); color: deleteDialog.palette.windowText; Layout.fillWidth: true; wrapMode: Text.WordWrap }
            RadioButton {
                id: move
                visible: deleteDialog.others.length > 0
                text: qsTr("Move to another goal")
                onClicked: { unassign.checked = false; createNew.checked = false }
            }
            Label {
                visible: move.visible && move.checked
                Layout.leftMargin: 26
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: editor.faintInk
                font.pixelSize: 12
                text: qsTr("All tasks move together. Their logged hours count toward the destination goal.")
            }
            GoalSelect {
                id: destination
                visible: move.visible && move.checked
                Layout.leftMargin: 26
                Layout.fillWidth: true
                model: deleteDialog.others
                textRole: "title"
                valueRole: "id"
                Accessible.name: qsTr("Destination goal")
            }
            RadioButton {
                id: unassign
                text: qsTr("Leave tasks unassigned")
                onClicked: { move.checked = false; createNew.checked = false }
            }
            RadioButton {
                id: createNew
                text: qsTr("Create a new goal")
                onClicked: { move.checked = false; unassign.checked = false }
            }
            GoalField {
                id: newTitle
                visible: createNew.checked
                Layout.leftMargin: 26
                Layout.fillWidth: true
                Layout.preferredHeight: 40
                placeholderText: qsTr("What’s your next objective?")
                Accessible.name: qsTr("New goal title")
            }
            Label {
                visible: unassign.checked
                Layout.leftMargin: 26
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: editor.faintInk
                font.pixelSize: 12
                text: qsTr("Keep every task without a goal. Their logged time becomes non-goal hours.")
            }
            Label {
                visible: deleteDialog.hasPast
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: editor.faintInk
                font.pixelSize: 12
                text: qsTr("This goal has hours in previous weeks. This choice also updates how those hours appear in your past reports.")
            }
            CheckBox {
                id: pastWeeks
                visible: deleteDialog.hasPast
                text: qsTr("Also update hours in previous weeks")
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 6
                Label { text: qsTr("You can undo this."); color: editor.faintInk; font.pixelSize: 12 }
                Item { Layout.fillWidth: true }
                PlannerButton { text: qsTr("Cancel deletion"); quiet: true; onClicked: deleteDialog.close() }
                PlannerButton {
                    text: qsTr("Delete goal")
                    primary: true
                    enabled: (!move.visible || !move.checked || destination.currentValue > 0) && (!createNew.checked || !!newTitle.text.trim()) && (!deleteDialog.hasPast || pastWeeks.checked)
                    onClicked: {
                        let target = move.visible && move.checked ? destination.currentValue : 0
                        if (createNew.checked) {
                            if (!planner.saveGoal(0, newTitle.text, "", String(editor.goalColor), editor.goalIcon)) return
                            target = planner.goals.filter(goal => goal.title === newTitle.text.trim()).reduce((a, goal) => Math.max(a, goal.id), 0)
                        }
                        if (planner.removeGoal(editor.item.id, target, true)) {
                            deleteDialog.close()
                            editor.close()
                        }
                    }
                }
            }
        }
    }
}
