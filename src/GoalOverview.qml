import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "IconPaths.mjs" as Icons
import aion

ColumnLayout {
    id: overview
    required property var shell
    property bool completed: false
    signal editGoal(var goal)
    property int lastId: 0
    function restoreFocus() {
        for (let i = 0; i < goalRepeater.count; ++i) {
            const item = goalRepeater.itemAt(i)
            if (item && item.modelData.id === lastId) { item.forceActiveFocus(); return }
        }
    }
    signal tabChanged(bool completed)
    readonly property var goals: planner.goals
    readonly property int activeCount: goals.filter(goal => !goal.archived).length
    readonly property int completedCount: goals.length - activeCount
    spacing: 17

    Rectangle {
        Layout.fillWidth: true
        implicitHeight: 102
        radius: 16
        color: overview.shell.panel
        border.color: overview.shell.edge
        RowLayout {
            anchors.fill: parent
            spacing: 0
            Repeater {
                model: [
                    { label: qsTr("Goal hours · all time"), value: overview.shell.clockHours(overview.goals.reduce((sum, goal) => sum + goal.seconds, 0)) },
                    { label: qsTr("In progress"), value: String(overview.activeCount).padStart(2, "0") },
                    { label: qsTr("Goals completed"), value: String(overview.completedCount).padStart(2, "0") }
                ]
                delegate: Item {
                    required property var modelData
                    required property int index
                    Layout.fillWidth: true
                    Layout.preferredWidth: 160
                    Layout.fillHeight: true
                    Rectangle {
                        visible: index > 0
                        width: 1
                        height: parent.height
                        color: overview.shell.edge
                    }
                    Column {
                        anchors.left: parent.left
                        anchors.leftMargin: 24
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 12
                        Row {
                            spacing: 6
                            LineIcon { visible: index === 2; width: 16; height: 16; anchors.verticalCenter: parent.verticalCenter; name: "trophy"; ink: overview.shell.accent }
                            Label { text: modelData.label; color: overview.shell.faint; font.pixelSize: 12 }
                        }
                        Label { text: modelData.value; color: overview.shell.ink; font.pixelSize: 23; font.weight: Font.Medium; font.letterSpacing: -0.322 }
                    }
                }
            }
        }
    }

    Rectangle {
        id: celebration
        visible: !!overview.shell.celebration
        Layout.fillWidth: true
        Layout.topMargin: 12
        implicitHeight: celebRow.implicitHeight + 48 + (viewBtn.implicitHeight + 12) + 15
        radius: 12
        color: overview.shell.panel
        border.color: Qt.alpha(overview.shell.accent, 0.4)
        clip: true
        opacity: 0
        transform: Translate { id: celebShift; y: Motion.riseOffset }
        property bool sparkling: false
        onVisibleChanged: if (visible) {
            sparkling = !Motion.reduceMotion
            sparkTimer.restart()
            enter.restart()
        } else { opacity = 0; celebShift.y = Motion.riseOffset }
        ParallelAnimation {
            id: enter
            NumberAnimation { target: celebration; property: "opacity"; to: 1; duration: Motion.enter; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut }
            NumberAnimation { target: celebShift; property: "y"; to: 0; duration: Motion.enter; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut }
        }
        Timer { id: sparkTimer; interval: 1800; onTriggered: celebration.sparkling = false }
        Rectangle {
            anchors.fill: parent
            radius: parent.radius
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0; color: Qt.alpha(overview.shell.accent, 0.12) }
                GradientStop { position: 0.7; color: "transparent" }
            }
        }
        RowLayout {
            id: celebRow
            x: 24; y: 27
            width: parent.width - 72
            spacing: 16
            Rectangle {
                Layout.preferredWidth: 56; Layout.preferredHeight: 56
                radius: 28
                color: Qt.alpha(overview.shell.accent, 0.12)
                border.color: Qt.alpha(overview.shell.accent, 0.4)
                LineIcon { anchors.centerIn: parent; width: 25; height: 25; name: "trophy"; ink: overview.shell.accent }
                Repeater {
                    model: celebration.sparkling ? [0, 45, 90, 135, 180, 225, 270, 315] : []
                    delegate: Item {
                        id: spark
                        required property int modelData
                        x: 28; y: 28
                        rotation: modelData
                        Rectangle {
                            id: bar
                            width: 3; height: 7; radius: 2
                            x: -1.5
                            color: modelData % 90 && overview.shell.celebration ? overview.shell.celebration.color : overview.shell.accent
                            opacity: 0
                            y: -16 - 3.5
                            scale: 0.5
                            ParallelAnimation {
                                running: true
                                NumberAnimation { target: bar; property: "y"; from: -19.5; to: -50.5; duration: Motion.sparkleRise; easing.type: Easing.OutCubic }
                                NumberAnimation { target: bar; property: "scale"; from: 0.5; to: 0.4; duration: Motion.sparkleRise }
                                SequentialAnimation {
                                    NumberAnimation { target: bar; property: "opacity"; from: 0; to: 0.9; duration: Motion.sparkleIn }
                                    NumberAnimation { target: bar; property: "opacity"; to: 0; duration: Motion.sparkleOut }
                                }
                            }
                        }
                    }
                }
            }
            Column {
                Layout.fillWidth: true
                spacing: 4
                Label { text: qsTr("GOAL COMPLETE"); color: overview.shell.faint; font.pixelSize: 11; font.letterSpacing: 1.4; font.weight: Font.Medium }
                Label { width: parent.width; text: overview.shell.celebration ? overview.shell.celebration.title : ""; textFormat: Text.PlainText; wrapMode: Text.Wrap; font.pixelSize: 17; font.weight: Font.Medium; color: overview.shell.ink }
                Label { width: parent.width; text: overview.shell.celebration ? qsTr("%1 of intention, effort, and progress. Take a moment. You did it.").arg(overview.shell.clockHours(overview.shell.celebration.seconds)) : ""; wrapMode: Text.Wrap; font.pixelSize: 13; color: overview.shell.muted }
            }
        }
        PlannerButton {
            id: viewBtn
            x: 24 + 68 - 24 + 0
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 20
            anchors.left: parent.left
            anchors.leftMargin: 92
            quiet: true
            text: qsTr("View completed goals")
            trailingIcon: "arrow-right"
            onClicked: { overview.shell.celebration = null; overview.tabChanged(true) }
        }
        PlannerButton {
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 8
            quiet: true
            iconName: "close"
            implicitWidth: 28; implicitHeight: 28; padding: 0
            Accessible.name: qsTr("Dismiss celebration")
            onClicked: overview.shell.celebration = null
        }
    }

    RowLayout {
        Layout.fillWidth: true
        Layout.topMargin: 10
        spacing: 3
        Rectangle {
            implicitWidth: tabRow.implicitWidth + 6
            implicitHeight: tabRow.implicitHeight + 6
            radius: 6
            color: Theme.dark ? "transparent" : Theme.fillHover
            border.color: Theme.borderHairline
            Row {
                id: tabRow
                anchors.centerIn: parent
                spacing: 0
                PlannerButton { text: qsTr("Active · %1").arg(overview.activeCount); selected: !overview.completed; quiet: true; onClicked: overview.tabChanged(false) }
                PlannerButton { text: qsTr("Completed · %1").arg(overview.completedCount); selected: overview.completed; quiet: true; onClicked: overview.tabChanged(true) }
            }
        }
        Item { Layout.fillWidth: true }
        Label { text: qsTr("Small steps. Meaningful outcomes."); color: overview.shell.faint; font.pixelSize: 12 }
    }

    Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: overview.shell.edge }
    Label { text: qsTr("Click a goal to edit or complete it. Drag to reorder."); color: overview.shell.faint; font.pixelSize: 12 }

    GridLayout {
        id: goalGrid
        Layout.fillWidth: true
        columns: Math.max(1, Math.floor((width + 16) / 316))
        rowSpacing: 16
        columnSpacing: 16

        Repeater {
            id: goalRepeater
            model: overview.goals.filter(goal => !!goal.archived === overview.completed)
            delegate: ItemDelegate {
                id: card
                required property var modelData
                Layout.fillWidth: true
                Layout.preferredWidth: 255
                implicitHeight: 200 + (overview.shell.namedColors ? 34 : 0)
                padding: 24
                bottomPadding: overview.shell.namedColors ? 78 : 24
                onClicked: { overview.lastId = modelData.id; overview.editGoal(modelData) }
                Accessible.name: qsTr("Edit %1").arg(modelData.title)
                Keys.onPressed: event => {
                    if (overview.completed) return
                    let from = -1
                    for (let i = 0; i < goalRepeater.count; ++i)
                        if (goalRepeater.itemAt(i) === card) from = i
                    const last = goalRepeater.count - 1
                    let to = from
                    if (event.key === Qt.Key_Left || event.key === Qt.Key_Up) to = Math.max(0, from - 1)
                    else if (event.key === Qt.Key_Right || event.key === Qt.Key_Down) to = Math.min(last, from + 1)
                    else if (event.key === Qt.Key_Home) to = 0
                    else if (event.key === Qt.Key_End) to = last
                    else return
                    event.accepted = true
                    if (to === from) return
                    const next = to > from ? goalRepeater.itemAt(to + 1) : goalRepeater.itemAt(to)
                    const keepId = card.modelData.id
                    planner.moveGoal(keepId, next ? next.modelData.id : 0)
                    Qt.callLater(() => {
                        for (let i = 0; i < goalRepeater.count; ++i) {
                            const item = goalRepeater.itemAt(i)
                            if (item && item.modelData.id === keepId) item.forceActiveFocus()
                        }
                    })
                }
                z: reorder.active ? 10 : 0
                opacity: reorder.active ? 0.9 : 1
                transform: Translate { x: reorder.active ? reorder.translation.x : 0; y: reorder.active ? reorder.translation.y : 0 }
                DragHandler {
                    id: reorder
                    enabled: !overview.completed
                    target: null
                    cursorShape: Qt.ClosedHandCursor
                    property point last
                    onTranslationChanged: if (active) last = Qt.point(translation.x, translation.y)
                    onActiveChanged: {
                        if (active) return
                        const cx = card.x + card.width / 2 + last.x
                        const cy = card.y + card.height / 2 + last.y
                        let from = -1
                        let to = -1
                        for (let i = 0; i < goalRepeater.count; ++i) {
                            const other = goalRepeater.itemAt(i)
                            if (!other) continue
                            if (other === card) from = i
                            else if (cx >= other.x && cx <= other.x + other.width
                                    && cy >= other.y && cy <= other.y + other.height) to = i
                        }
                        if (from < 0 || to < 0) return
                        const next = to > from ? goalRepeater.itemAt(to + 1) : goalRepeater.itemAt(to)
                        planner.moveGoal(card.modelData.id, next ? next.modelData.id : 0)
                    }
                }

                Item {
                    visible: overview.shell.namedColors
                    anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom
                    anchors.leftMargin: 24; anchors.rightMargin: 24; anchors.bottomMargin: 24
                    height: 24
                    Rectangle { width: parent.width; height: 1; color: overview.shell.edge; y: -10 }
                    Row {
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 8
                        Rectangle { width: 6; height: 6; radius: 3; color: card.modelData.color; anchors.verticalCenter: parent.verticalCenter }
                        Label {
                            text: planner.colorTags[String(card.modelData.color).toLowerCase()] || qsTr("Unnamed color")
                            textFormat: Text.PlainText
                            color: overview.shell.faint
                            font.pixelSize: 12
                        }
                    }
                }

                background: Rectangle {
                    color: card.hovered ? Theme.cardHover : overview.shell.panel
                    border.color: overview.shell.edge
                    radius: 12
                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        y: 1
                        width: parent.width - 18
                        height: 1
                        gradient: Gradient {
                            orientation: Gradient.Horizontal
                            GradientStop { position: 0; color: "transparent" }
                            GradientStop { position: 0.5; color: Qt.alpha(card.modelData.color, 0.6) }
                            GradientStop { position: 1; color: "transparent" }
                        }
                    }
                }

                contentItem: ColumnLayout {
                    spacing: 10
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        Rectangle {
                            Layout.alignment: Qt.AlignTop
                            Layout.preferredWidth: 40
                            Layout.preferredHeight: 40
                            width: 40
                            height: 40
                            radius: 8
                            color: Theme.dark ? Theme.surfaceSunken : card.modelData.color
                            LineIcon {
                                id: goalSymbol
                                anchors.centerIn: parent
                                visible: name !== ""
                                width: 18; height: 18
                                name: Icons.goalIconName(card.modelData.icon)
                                ink: overview.shell.dark ? card.modelData.color : Theme.swatchInk
                            }
                            Label {
                                anchors.centerIn: parent
                                visible: !goalSymbol.visible
                                text: card.modelData.icon
                                textFormat: Text.PlainText
                                color: overview.shell.dark ? card.modelData.color : Theme.swatchInk
                                font.pixelSize: 19
                            }
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.alignment: Qt.AlignTop
                            spacing: 2
                            Label {
                                Layout.fillWidth: true
                                text: card.modelData.title
                                textFormat: Text.PlainText
                                font.pixelSize: 17
                                font.weight: Font.Medium
                                wrapMode: Text.WordWrap
                                maximumLineCount: 2
                                lineHeightMode: Text.FixedHeight
                                lineHeight: 26
                                elide: Text.ElideRight
                                color: overview.shell.ink
                            }
                            Label {
                                Layout.fillWidth: true
                                visible: text.length > 0
                                text: card.modelData.noteSummary
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                font.pixelSize: 13
                                color: overview.shell.faint
                            }
                        }
                    }
                    Item { Layout.fillHeight: true }
                    RowLayout {
                        Layout.fillWidth: true
                        ColumnLayout {
                            spacing: 3
                            Label { text: overview.shell.clockHours(card.modelData.weekSeconds); color: overview.shell.ink; font.pixelSize: 36; font.weight: Font.Medium; font.letterSpacing: -0.504 }
                            Label { text: qsTr("THIS WEEK"); color: overview.shell.muted; font.pixelSize: 11; font.letterSpacing: 1 }
                        }
                        Item { Layout.fillWidth: true }
                        ColumnLayout {
                            Layout.alignment: Qt.AlignRight | Qt.AlignBottom
                            Layout.minimumWidth: 85
                            Layout.preferredWidth: 125
                            Layout.maximumWidth: 125
                            spacing: 4
                            Canvas {
                                id: sparkline
                                Layout.fillWidth: true
                                Layout.preferredHeight: 33
                                property var days: {
                                    if (!overview.visible) return []
                                    let goal = card.modelData
                                    return planner.dailyGoalTime(planner.weekStart(planner.today), goal.id)
                                        .filter(day => day.day <= planner.today)
                                }
                                onDaysChanged: requestPaint()
                                onWidthChanged: requestPaint()
                                onPaint: {
                                    const ctx = getContext("2d")
                                    ctx.reset()
                                    if (!days.length) return
                                    ctx.strokeStyle = card.modelData.color
                                    ctx.fillStyle = card.modelData.color
                                    ctx.lineWidth = 1.45
                                    const max = Math.max(1, ...days.map(day => day.seconds))
                                    ctx.beginPath()
                                    let x = 0
                                    let y = 0
                                    for (let i = 0; i < days.length; ++i) {
                                        x = 2 + i * (width - 4) / Math.max(1, days.length - 1)
                                        y = height - 4 - days[i].seconds * (height - 8) / max
                                        if (i === 0) ctx.moveTo(x, y)
                                        else ctx.lineTo(x, y)
                                    }
                                    ctx.stroke()
                                    ctx.beginPath()
                                    ctx.arc(x, y, 2, 0, Math.PI * 2)
                                    ctx.fill()
                                }
                            }
                            Label {
                                Layout.alignment: Qt.AlignRight
                                text: card.modelData.seconds ? qsTr("%1 total").arg(overview.shell.clockHours(card.modelData.seconds)) : qsTr("no time yet")
                                color: overview.shell.faint
                                font.pixelSize: 11
                            }
                        }
                    }
                }
            }
        }

        Rectangle {
            id: newTile
            Layout.fillWidth: true
            Layout.preferredWidth: 255
            Layout.preferredHeight: 200
            visible: !overview.completed
            color: "transparent"
            radius: 12
            activeFocusOnTab: true
            Canvas {
                anchors.fill: parent
                onWidthChanged: requestPaint()
                onHeightChanged: requestPaint()
                property color stroke: newTile.activeFocus ? overview.shell.accent : overview.shell.edge
                onStrokeChanged: requestPaint()
                onPaint: {
                    const ctx = getContext("2d")
                    ctx.reset()
                    ctx.strokeStyle = stroke
                    ctx.lineWidth = 1
                    ctx.setLineDash([4, 4])
                    ctx.beginPath()
                    ctx.roundedRect(0.5, 0.5, width - 1, height - 1, 12, 12)
                    ctx.stroke()
                }
            }
            Column {
                anchors.centerIn: parent
                spacing: 8
                LineIcon { anchors.horizontalCenter: parent.horizontalCenter; width: 20; height: 20; name: "plus"; ink: newArea.containsMouse ? overview.shell.ink : overview.shell.faint }
                Label { text: qsTr("New goal"); color: newArea.containsMouse ? overview.shell.ink : overview.shell.faint; font.pixelSize: 14 }
            }
            MouseArea { id: newArea; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor; onClicked: overview.editGoal({}) }
            Keys.onSpacePressed: overview.editGoal({})
            Keys.onReturnPressed: overview.editGoal({})
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("New goal")
            Accessible.onPressAction: overview.editGoal({})
        }
    }
}
