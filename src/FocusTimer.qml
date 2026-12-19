import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: timer
    objectName: "focusTimer"
    title: "Aion Focus Timer"
    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint
    color: "transparent"
    width: Math.round(334 * scaleFactor)
    height: Math.round(50 * scaleFactor)
    minimumWidth: width
    maximumWidth: width
    minimumHeight: height
    maximumHeight: height

    required property var task
    required property int sessionId
    required property string elapsed
    // Focus intervals (issue #74): the phase countdown and its name, both empty
    // outside an interval run, so the plain timer reads exactly as before.
    property string intervalText: ""
    property string phaseLabel: ""
    readonly property real scaleFactor: font.pixelSize / 14
    readonly property bool running: sessionId > 0
    readonly property color accent: task.goalColor || palette.highlight
    signal restoreRequested()

    onClosing: restoreRequested()

    component TimerButton: PlannerButton {
        quiet: true
        pill: true
        Layout.preferredWidth: timer.height - 12
        Layout.preferredHeight: timer.height - 12
        ink: hovered || visualFocus ? palette.windowText : palette.midlight
        palette.button: Qt.tint(timer.palette.base, Qt.alpha(timer.palette.windowText, down ? 0.16 : 0.08))
        ToolTip.visible: hovered
        ToolTip.delay: 350
        ToolTip.text: Accessible.name
    }

    background: Rectangle {
        radius: height / 2
        color: Qt.tint(timer.palette.base, Qt.alpha(timer.accent, timer.running ? 0.17 : 0.06))
        border.color: Qt.alpha(timer.accent, timer.running ? 0.55 : 0.24)
        Rectangle {
            anchors.fill: parent
            anchors.margins: 2
            radius: height / 2
            color: timer.palette.base
            border.color: timer.palette.mid
        }
    }

    RowLayout {
        id: controls
        anchors.fill: parent
        anchors.leftMargin: 13
        anchors.rightMargin: 6
        spacing: 3

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            RowLayout {
                anchors.fill: parent
                spacing: 8
                LineIcon {
                    Layout.preferredWidth: 14
                    Layout.preferredHeight: 14
                    name: "grip"
                    ink: timer.palette.midlight
                }
                Rectangle {
                    visible: !!timer.task.id
                    Layout.preferredWidth: 7
                    Layout.preferredHeight: 7
                    radius: width / 2
                    color: timer.running ? timer.accent : "transparent"
                    border.color: timer.running ? timer.accent : timer.palette.midlight
                }
                Label {
                    objectName: "timerTaskTitle"
                    Layout.fillWidth: true
                    text: timer.task.title || qsTr("No active timer")
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    font.weight: Font.Medium
                    color: timer.task.id ? timer.palette.windowText : timer.palette.midlight
                }
                Label {
                    visible: !!timer.task.id
                    Layout.rightMargin: 6
                    text: timer.intervalText || timer.elapsed
                    font.weight: Font.DemiBold
                    font.features: { "tnum": 1 }
                    color: timer.running ? timer.palette.windowText : timer.palette.midlight
                    Accessible.description: timer.phaseLabel
                        ? timer.phaseLabel
                        : (timer.running ? qsTr("RUNNING") : qsTr("PAUSED"))
                }
            }
            HoverHandler { cursorShape: Qt.OpenHandCursor }
            DragHandler {
                objectName: "timerDrag"
                target: null
                onActiveChanged: if (active) timer.startSystemMove()
            }
        }

        TimerButton {
            objectName: "timerPauseResume"
            visible: !!timer.task.id
            iconName: timer.running ? "pause" : "play"
            Accessible.name: timer.running ? qsTr("Pause") : qsTr("Resume")
            onClicked: {
                const saved = timer.running ? planner.stopCurrentFocus(timer.sessionId)
                    : planner.startFocus(timer.task.id)
                if (!saved) actionError.show(planner.error, 5000)
            }
        }
        TimerButton {
            objectName: "timerComplete"
            visible: !!timer.task.id
            iconName: "check"
            Accessible.name: qsTr("Complete")
            onClicked: {
                // In an interval run the task is completed through Stop, so the part
                // of the interval already worked is booked (issue #74).
                const saved = planner.focusIntervals.active ? planner.stopFocus(true)
                    : planner.setDone(timer.task.id, true)
                if (!saved) actionError.show(planner.error, 5000)
            }
        }
        TimerButton {
            objectName: "timerRestore"
            iconName: "maximize-2"
            Accessible.name: qsTr("Restore Focus window")
            onClicked: timer.restoreRequested()
        }
    }

    ToolTip {
        id: actionError
        parent: controls
        popupType: Popup.Window
        contentItem: Label { text: actionError.text; textFormat: Text.PlainText }
    }
}
