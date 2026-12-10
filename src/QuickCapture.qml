import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Shapes
import "GoalToken.mjs" as Token

Item {
    id: capture
    required property string day
    property int goal: 0
    property bool compact: false
    property bool dark: true
    readonly property var shell: Window.window
    readonly property bool addFirst: shell ? shell.addFirst : false
    property alias field: input
    property string hint: qsTr("Add a task…")
    property bool goalWork: false
    signal taskDropped(var task)
    property bool dropTarget: false
    implicitHeight: 42
    implicitWidth: 160
    transform: Translate { id: shakeShift }
    SequentialAnimation {
        id: shake
        NumberAnimation { target: shakeShift; property: "x"; to: -4; duration: 72 }
        NumberAnimation { target: shakeShift; property: "x"; to: 4; duration: 72 }
        NumberAnimation { target: shakeShift; property: "x"; to: -4; duration: 72 }
        NumberAnimation { target: shakeShift; property: "x"; to: 4; duration: 72 }
        NumberAnimation { target: shakeShift; property: "x"; to: 0; duration: 72 }
    }

    property bool dismissed: false
    property int highlighted: 0
    property bool choosingGoal: false
    readonly property var tokenQuery: Token.query(input.text)
    readonly property var suggestions: tokenQuery === null || dismissed ? [] : Token.suggestions(planner.goals, tokenQuery)
    function pick(goal) {
        if (choosingGoal) {
            save(input.text.slice(0, input.text.lastIndexOf("#")).trim(), goal.id)
            return
        }
        input.text = Token.complete(input.text, goal)
        dismissed = true
        highlighted = 0
        input.forceActiveFocus()
    }
    function save(title, goalId) {
        if (title && planner.saveTask(0, {title: title, day: capture.day, goal: goalId, first: addFirst})) {
            choosingGoal = false
            input.clear()
        }
        input.forceActiveFocus()
    }
    function add(first) {
        if (!shell.setTaskInsertion(first)) return
        if (!input.text.trim()) {
            if (!(Window.window && Window.window.reduceMotion)) shake.restart()
            input.forceActiveFocus()
            return
        }
        const resolved = Token.resolve(input.text, planner.goals, capture.goal)
        const title = resolved.title
        const taggedGoal = resolved.goal
        if (title && goalWork && !taggedGoal) {
            if (tokenQuery === null) input.text = title + " #"
            input.cursorPosition = input.length
            choosingGoal = true
            dismissed = false
            highlighted = 0
            input.forceActiveFocus()
            return
        }
        save(title, taggedGoal)
    }

    DropArea {
        enabled: capture.dropTarget
        keys: ["planner-task"]
        width: capture.width
        height: capture.height + 240
        onDropped: event => { capture.taskDropped(event.source.task); event.accept() }
    }

    Shape {
        anchors.fill: parent
        ShapePath {
            strokeWidth: 1
            strokeColor: capture.dark ? "#2c2c30" : "#d8d4d8"
            fillColor: capture.dark ? "#151517" : "#ffffff"
            strokeStyle: ShapePath.DashLine
            dashPattern: [3, 2]
            joinStyle: ShapePath.RoundJoin
            startX: 7; startY: 0.5
            PathLine { x: capture.width - 7; y: 0.5 }
            PathQuad { x: capture.width - 0.5; y: 7; controlX: capture.width - 0.5; controlY: 0.5 }
            PathLine { x: capture.width - 0.5; y: capture.height - 7 }
            PathQuad { x: capture.width - 7; y: capture.height - 0.5; controlX: capture.width - 0.5; controlY: capture.height - 0.5 }
            PathLine { x: 7; y: capture.height - 0.5 }
            PathQuad { x: 0.5; y: capture.height - 7; controlX: 0.5; controlY: capture.height - 0.5 }
            PathLine { x: 0.5; y: 7 }
            PathQuad { x: 7; y: 0.5; controlX: 0.5; controlY: 0.5 }
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 2
        anchors.rightMargin: 6
        spacing: 1

        GoalField {
            id: input
            Layout.fillWidth: true
            Layout.minimumWidth: 40
            bordered: false
            placeholderTextColor: capture.dark ? "#535359" : "#8d877f"
            font.pixelSize: 13
            placeholderText: capture.hint
            Accessible.name: placeholderText
            onTextEdited: {
                if (capture.tokenQuery === null) capture.choosingGoal = false
                capture.dismissed = false
                capture.highlighted = 0
            }
            onAccepted: {
                if (capture.suggestions.length) capture.pick(capture.suggestions[Math.min(capture.highlighted, capture.suggestions.length - 1)])
                else capture.add(capture.addFirst)
            }
            Keys.onPressed: event => {
                if (event.key === Qt.Key_Escape) {
                    if (suggestMenu.visible) capture.dismissed = true
                    else focus = false
                    event.accepted = true
                    return
                }
                if (!capture.suggestions.length) return
                if (event.key === Qt.Key_Down) { capture.highlighted = Math.min(capture.suggestions.length - 1, capture.highlighted + 1); event.accepted = true }
                else if (event.key === Qt.Key_Up) { capture.highlighted = Math.max(0, capture.highlighted - 1); event.accepted = true }
                else if (event.key === Qt.Key_Tab) { capture.pick(capture.suggestions[Math.min(capture.highlighted, capture.suggestions.length - 1)]); event.accepted = true }
            }
        }
        Rectangle {
            Layout.alignment: Qt.AlignVCenter
            implicitWidth: toggles.implicitWidth + 4
            implicitHeight: 28
            radius: 6
            color: "transparent"
            border.color: capture.palette.mid
            Row {
                id: toggles
                anchors.centerIn: parent
                spacing: 2
                Repeater {
                    model: [{icon: "bar-up", label: qsTr("Top"), first: true}, {icon: "bar-down", label: qsTr("Bottom"), first: false}]
                    delegate: Rectangle {
                        required property var modelData
                        readonly property bool on: capture.addFirst === modelData.first
                        width: chip.implicitWidth + (capture.compact ? 12 : 16)
                        height: 22
                        radius: 4
                        color: on ? capture.palette.button : "transparent"
                        border.width: on || activeFocus ? 1 : 0
                        border.color: activeFocus ? capture.palette.highlight : capture.palette.mid
                        activeFocusOnTab: true
                        Row {
                            id: chip
                            anchors.centerIn: parent
                            spacing: 4
                            LineIcon { width: 10; height: 10; anchors.verticalCenter: parent.verticalCenter; name: modelData.icon; ink: on ? capture.palette.windowText : capture.palette.midlight }
                            Text {
                                visible: !capture.compact
                                text: modelData.label
                                font.pixelSize: 11
                                color: on ? capture.palette.windowText : capture.palette.midlight
                            }
                        }
                        Accessible.role: Accessible.Button
                        Accessible.name: modelData.first ? qsTr("Add to top") : qsTr("Add to bottom")
                        Accessible.onPressAction: capture.add(modelData.first)
                        Keys.onSpacePressed: capture.add(modelData.first)
                        Keys.onReturnPressed: capture.add(modelData.first)
                        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: capture.add(modelData.first) }
                    }
                }
            }
        }
    }

    Popup {
        id: suggestMenu
        readonly property bool noActiveGoals: capture.choosingGoal && capture.tokenQuery === "" && !capture.suggestions.length
        parent: capture
        y: capture.height + 4
        width: capture.width
        padding: 5
        visible: input.activeFocus && !capture.dismissed && (capture.suggestions.length > 0 || noActiveGoals)
        closePolicy: Popup.NoAutoClose
        focus: false
        background: Rectangle { color: capture.dark ? "#222228" : "#ffffff"; border.color: capture.palette.mid; radius: 8 }
        contentItem: ColumnLayout {
            spacing: 0
            Label {
                visible: suggestMenu.noActiveGoals
                Layout.fillWidth: true
                padding: 8
                text: qsTr("No active goals — create one on the Goals screen.")
                color: capture.palette.midlight
                wrapMode: Text.WordWrap
            }
            ListView {
                id: suggestionList
                visible: count > 0
                Layout.fillWidth: true
                Layout.preferredHeight: Math.max(0, Math.min(count, 8) * 33 - 1)
                clip: true
                spacing: 1
                model: capture.suggestions
                currentIndex: capture.highlighted
                onCurrentIndexChanged: if (currentIndex >= 0) positionViewAtIndex(currentIndex, ListView.Contain)
                ScrollBar.vertical: ScrollBar {}
                delegate: Rectangle {
                    required property var modelData
                    required property int index
                    width: suggestionList.width
                    height: 32
                    radius: 5
                    color: capture.highlighted === index ? (capture.dark ? "#2c2c33" : "#f1f0ee") : "transparent"
                    Row {
                        anchors.verticalCenter: parent.verticalCenter
                        x: 8
                        spacing: 8
                        Rectangle { width: 8; height: 8; radius: 4; anchors.verticalCenter: parent.verticalCenter; color: modelData.color || "#606067" }
                        Label {
                            width: Math.max(0, parent.parent.width - 32)
                            text: modelData.title
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                            color: capture.palette.windowText
                            font.pixelSize: 13
                        }
                    }
                    Accessible.role: Accessible.ListItem
                    Accessible.name: modelData.title
                    Accessible.onPressAction: capture.pick(modelData)
                    MouseArea {
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onEntered: capture.highlighted = index
                        onClicked: capture.pick(modelData)
                    }
                }
            }
        }
    }
}
