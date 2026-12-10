import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ListView {
    id: board
    required property var shell
    signal editTask(var task, var source)
    readonly property string firstDay: planner.shiftDay(planner.today, -366)
    readonly property real step: shell.planColumnWidth + spacing
    readonly property int centerIndex: Math.max(0, Math.min(count - 1,
        Math.floor((contentX + width / 2) / step)))
    readonly property string centerDay: planner.shiftDay(firstDay, centerIndex)

    property var otherClosed: ({})
    model: 733
    orientation: ListView.Horizontal
    spacing: 12
    boundsBehavior: Flickable.StopAtBounds
    flickDeceleration: shell.reduceMotion ? 7500 : 1500
    ScrollBar.horizontal: ScrollBar {
        policy: ScrollBar.AlwaysOn
        minimumSize: 0.08
        height: 8
        padding: 1
        contentItem: Rectangle { color: board.shell.dark ? "#27272d" : "#cfc9c1"; radius: 3 }
    }
    clip: true

    onCenterDayChanged: if (visible) repeatWindow.restart()
    onVisibleChanged: if (visible) repeatWindow.restart()
    Timer {
        id: repeatWindow
        interval: 110
        onTriggered: if (board.visible)
            planner.scheduleRepeats(planner.shiftDay(board.centerDay, 7))
    }

    function reveal(day) {
        const index = Math.round((Date.parse(day) - Date.parse(firstDay)) / 86400000)
        if (index >= 0 && index < count) {
            positionViewAtIndex(index, ListView.Center)
        }
    }

    delegate: Rectangle {
        id: dayColumn
        required property int index
        readonly property string day: planner.shiftDay(board.firstDay, index)
        readonly property var tasks: board.shell.allTasks.filter(task => task.day === day
            && (day >= planner.today || task.done || !task.repeat) && board.shell.includesTask(task))
        readonly property var goalTasks: tasks.filter(task => !!task.goal)
        readonly property var otherTasks: tasks.filter(task => !task.goal)
        readonly property bool otherOpen: !board.otherClosed[day]
        width: board.shell.planColumnWidth
        height: board.height - 16
        color: drop.containsDrag ? board.shell.palette.button : board.shell.color
        border.color: board.shell.dark ? "#0affffff" : "#12000000"
        radius: 8

        DropArea {
            id: drop
            anchors.fill: parent
            keys: ["planner-task"]
            onDropped: event => {
                if (event.source.task.day !== dayColumn.day && planner.moveTask(event.source.task.id, dayColumn.day))
                    event.accept()
            }
        }

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 8
            spacing: 6
            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: 34
                Row {
                    anchors.left: parent.left
                    anchors.top: parent.top
                    spacing: 6
                    Label {
                        text: planner.localDayLabel(planner.localeRevision, dayColumn.day, "ddd")
                        font.pixelSize: 15
                        font.weight: Font.Medium
                        color: dayColumn.day === planner.today ? board.shell.ink : board.shell.muted
                    }
                    Label {
                        anchors.baseline: undefined
                        text: planner.localDayLabel(planner.localeRevision, dayColumn.day, "d")
                        font.pixelSize: 13
                        y: 2
                        color: dayColumn.day === planner.today ? board.shell.accent : board.shell.faint
                    }
                }
                Rectangle {
                    anchors.bottom: parent.bottom
                    width: parent.width
                    height: dayColumn.day === planner.today ? 2 : 1
                    color: dayColumn.day === planner.today ? board.shell.accent : board.shell.edge
                }
            }
            QuickCapture {
                visible: dayColumn.day >= planner.today
                Layout.fillWidth: true
                compact: true
                dark: board.shell.dark
                day: dayColumn.day
                goal: board.shell.captureGoal()
            }

            ScrollView {
                id: stack
                Layout.fillWidth: true
                Layout.fillHeight: true
                contentWidth: availableWidth
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                clip: true

                ColumnLayout {
                    width: stack.availableWidth
                    spacing: 7
                    Repeater {
                        model: dayColumn.goalTasks
                        delegate: TaskCard {
                            required property var modelData
                            Layout.fillWidth: true
                            shell: board.shell
                            task: modelData
                            compact: true
                            reorderEnabled: true
                            onEditRequested: source => board.editTask(task, source)
                        }
                    }
                    Item {
                        visible: dayColumn.otherTasks.length > 0
                        Layout.fillWidth: true
                        Layout.topMargin: 1
                        Layout.preferredHeight: 26
                        Row {
                            anchors.verticalCenter: parent.verticalCenter
                            x: 4
                            spacing: 6
                            LineIcon {
                                anchors.verticalCenter: parent.verticalCenter
                                width: 13; height: 13
                                name: dayColumn.otherOpen ? "chevron-down" : "chevron-right"
                                ink: otherArea.containsMouse ? board.shell.muted : board.shell.faint
                            }
                            Label { text: qsTr("Other"); font.pixelSize: 11; font.weight: Font.Medium; color: otherArea.containsMouse ? board.shell.muted : board.shell.faint }
                            Label { text: dayColumn.otherTasks.length; font.pixelSize: 11; font.weight: Font.Medium; color: otherArea.containsMouse ? board.shell.muted : board.shell.faint }
                        }
                        MouseArea {
                            id: otherArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                const next = Object.assign({}, board.otherClosed)
                                next[dayColumn.day] = dayColumn.otherOpen
                                board.otherClosed = next
                            }
                        }
                    }
                    Repeater {
                        model: dayColumn.otherOpen ? dayColumn.otherTasks : []
                        delegate: TaskCard {
                            required property var modelData
                            Layout.fillWidth: true
                            shell: board.shell
                            task: modelData
                            compact: true
                            reorderEnabled: true
                            onEditRequested: source => board.editTask(task, source)
                        }
                    }
                }
            }
        }
    }
}
