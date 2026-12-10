import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id: review
    required property var shell
    required property string week
    readonly property bool compact: width < 720
    // Fills that were dark-mode-only hexes and turned invisible / near-black in light mode.
    readonly property color barIdle: shell.dark ? "#404046" : "#d9d3cb"
    readonly property color trackFill: shell.dark ? "#1d1d20" : "#e8e4de"
    readonly property color valueInk: shell.dark ? "#c8c8cd" : shell.ink
    readonly property var totals: {
        if (!visible) return []
        let tasks = shell.allTasks
        let clock = shell.hasFocus ? Math.floor(shell.secondsNow) : 0
        return planner.review(week)
    }
    readonly property var days: {
        if (!visible) return []
        let tasks = shell.allTasks
        let clock = shell.hasFocus ? Math.floor(shell.secondsNow) : 0
        return planner.dailyGoalTime(week)
    }
    readonly property real totalSeconds: totals.reduce((sum, item) => sum + item.seconds, 0)
    readonly property real goalSeconds: totals.reduce((sum, item) => sum + (item.goal ? item.seconds : 0), 0)
    readonly property real share: totalSeconds ? goalSeconds / totalSeconds : 0
    readonly property int elapsedDays: days.filter(day => day.day <= planner.today).length
    readonly property real peak: Math.max(1, ...days.map(day => day.seconds))
    readonly property var recentWeeks: {
        if (!visible) return []
        const currentWeek = planner.weekStart(planner.today)
        const raw = Array.from({length: 11}, (_, index) => {
            const date = planner.shiftDay(week, (index - 10) * 7)
            return { date, seconds: planner.review(date).reduce((sum, item) => sum + (item.goal ? item.seconds : 0), 0) }
        })
        const firstData = shell.allTasks.reduce((least, task) => task.day && (!least || task.day < least) ? task.day : least, "")
        const firstWeek = firstData ? planner.weekStart(firstData) : currentWeek
        const logged = raw.find(item => item.seconds > 0)
        const historyStart = logged && logged.date < firstWeek ? logged.date : firstWeek
        const history = raw.filter(item => item.date >= historyStart && item.date <= currentWeek)
        const visibleStart = planner.shiftDay(week, -49)
        return history.map((item, index) => {
            const window = history.slice(Math.max(0, index - 3), index + 1)
            const end = planner.shiftDay(item.date, 6)
            const sameMonth = planner.localDayLabel(planner.localeRevision, item.date, "MMM") === planner.localDayLabel(planner.localeRevision, end, "MMM")
            const label = planner.localDayLabel(planner.localeRevision, item.date, "MMM d") + " – " + planner.localDayLabel(planner.localeRevision, end, sameMonth ? "d" : "MMM d")
            return { date: item.date, seconds: item.seconds, label, current: item.date === week, partial: item.date === currentWeek,
                average: window.reduce((sum, entry) => sum + entry.seconds, 0) / window.length, averageWeeks: window.length }
        }).filter(item => item.date >= visibleStart)
    }
    readonly property real recentPeak: Math.max(1, ...recentWeeks.map(item => item.seconds))
    spacing: 26

    function compactTime(seconds) {
        if (seconds === 0) return qsTr("0m")
        if (seconds < 60) return qsTr("<1m")
        if (seconds < 3600) return qsTr("%1m").arg(Math.floor(seconds / 60))
        return shell.clockHours(seconds)
    }

    component ReviewPanel: Rectangle {
        color: review.shell.panel
        border.color: review.shell.edge
        radius: 12
    }
    component SectionLabel: Label {
        color: review.shell.faint
        font.pixelSize: 11
        font.letterSpacing: 1.2
        font.weight: Font.Medium
    }

    RowLayout {
        Layout.fillWidth: true
        Layout.topMargin: 13
        spacing: 16
        Repeater {
            model: [
                {label: qsTr("GOAL HOURS"), value: review.compactTime(review.goalSeconds),
                    suffix: qsTr("/ %1h").arg(review.shell.weeklyTarget),
                    note: qsTr("%1% of target").arg(Math.round(review.goalSeconds / (review.shell.weeklyTarget * 36)))},
                {label: qsTr("DAILY AVERAGE"), value: review.elapsedDays > 0 ? review.compactTime(review.goalSeconds / review.elapsedDays) : "—"},
                {label: qsTr("GOAL WORK VS OTHER"), value: review.totalSeconds > 0 ? Math.round(review.share * 100) : "—", suffix: review.totalSeconds > 0 ? "%" : ""}
            ]
            delegate: ReviewPanel {
                required property var modelData
                required property int index
                Layout.fillWidth: true
                Layout.preferredWidth: 140
                implicitHeight: 141
                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: review.compact ? 14 : 23
                    spacing: 8
                    SectionLabel { Layout.fillWidth: true; text: modelData.label; wrapMode: Text.WordWrap }
                    RowLayout {
                        Label {
                            text: modelData.value
                            color: index === 0 ? review.shell.accent : review.shell.ink
                            font.pixelSize: 31
                        }
                        Label {
                            visible: !!modelData.suffix
                            Layout.alignment: Qt.AlignBaseline
                            text: modelData.suffix || ""
                            color: review.shell.faint
                            font.pixelSize: 13
                        }
                    }
                    Label { visible: !!modelData.note; text: modelData.note || ""; color: review.shell.faint; font.pixelSize: 12 }
                    Item { Layout.fillHeight: true }
                }
            }
        }
    }

    GridLayout {
        Layout.fillWidth: true
        columns: review.compact ? 1 : 2
        columnSpacing: 16
        rowSpacing: 16
        ReviewPanel {
            Layout.preferredWidth: 558
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 303

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 23
                spacing: 15
                SectionLabel { text: qsTr("GOAL HOURS · PER DAY") }
                RowLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    spacing: 6
                    Repeater {
                        model: review.days
                        delegate: ColumnLayout {
                            required property var modelData
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            spacing: 8
                            Label {
                                Layout.alignment: Qt.AlignHCenter
                                text: review.compactTime(modelData.seconds)
                                color: modelData.day === planner.today ? review.shell.accent : review.shell.faint
                                font.pixelSize: 11
                            }
                            Item {
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                Rectangle {
                                    anchors.bottom: parent.bottom
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    width: Math.min(parent.width, 30)
                                    height: Math.max(2, parent.height * modelData.seconds / review.peak)
                                    color: modelData.day === planner.today ? review.shell.accent : review.barIdle
                                    radius: 3
                                }
                            }
                            Row {
                                Layout.alignment: Qt.AlignHCenter
                                spacing: 4
                                Label {
                                    text: planner.localDayLabel(planner.localeRevision, modelData.day, "ddd")
                                    color: modelData.day === planner.today ? review.shell.accent : review.shell.faint
                                    font.pixelSize: 11
                                }
                                Rectangle {
                                    visible: !!modelData.overlap
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 5; height: 5; radius: 3
                                    color: "#e5676a"
                                    HoverHandler { id: overlapHover }
                                    ToolTip.visible: overlapHover.hovered
                                    ToolTip.text: qsTr("Overlapping timer entries")
                                }
                            }
                        }
                    }
                }
            }
        }

        ColumnLayout {
            Layout.preferredWidth: 404
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 16

            ReviewPanel {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.max(117, breakdown.implicitHeight + 46)
                implicitHeight: Math.max(117, breakdown.implicitHeight + 46)
                ColumnLayout {
                    id: breakdown
                    anchors.fill: parent
                    anchors.margins: 23
                    spacing: 10
                    SectionLabel { text: qsTr("HOURS BY GOAL") }
                    Label {
                        visible: review.goalSeconds <= 0
                        Layout.fillWidth: true
                        text: qsTr("No goal work logged this week.")
                        wrapMode: Text.WordWrap
                        color: review.shell.faint
                        font.pixelSize: 12
                    }
                    Repeater {
                        model: review.totals.filter(row => !!row.goal)
                        delegate: RowLayout {
                            required property var modelData
                            Layout.fillWidth: true
                            Rectangle { width: 8; height: 8; radius: 4; color: modelData.color || review.shell.accent }
                            Label {
                                Layout.preferredWidth: 120
                                Layout.fillWidth: true
                                text: modelData.title
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                color: review.shell.muted
                                font.pixelSize: 12
                            }
                            Rectangle {
                                Layout.preferredWidth: 100
                                Layout.minimumWidth: 15
                                height: 7
                                radius: 4
                                color: review.trackFill
                                Rectangle {
                                    width: parent.width * modelData.seconds / Math.max(1, review.goalSeconds)
                                    height: parent.height
                                    radius: 4
                                    color: modelData.color || review.shell.accent
                                }
                            }
                            Label {
                                Layout.preferredWidth: 46
                                horizontalAlignment: Text.AlignRight
                                text: review.compactTime(modelData.seconds)
                                color: review.shell.muted
                                font.pixelSize: 12
                            }
                        }
                    }
                    Item { Layout.fillHeight: true }
                }
            }

            ReviewPanel {
                Layout.fillWidth: true
                Layout.fillHeight: true
                implicitHeight: 134
                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 23
                    spacing: 12
                    SectionLabel { text: qsTr("GOAL WORK VS OTHER") }
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 26
                        radius: 5
                        color: review.trackFill
                        Rectangle {
                            width: parent.width * review.share
                            height: parent.height
                            radius: 5
                            color: review.shell.accent
                        }
                    }
                    Row {
                        spacing: 18
                        Row {
                            spacing: 7
                            Rectangle { width: 8; height: 8; radius: 4; color: review.shell.accent; anchors.verticalCenter: parent.verticalCenter }
                            Label { text: qsTr("Goal work · %1").arg(review.compactTime(review.goalSeconds)); color: review.shell.muted; font.pixelSize: 12 }
                        }
                        Row {
                            spacing: 7
                            Rectangle { width: 8; height: 8; radius: 4; color: review.shell.dark ? "#2a2a2e" : "#e4e1db"; anchors.verticalCenter: parent.verticalCenter }
                            Label { text: qsTr("Other · %1").arg(review.compactTime(review.totalSeconds - review.goalSeconds)); color: review.shell.muted; font.pixelSize: 12 }
                        }
                    }
                }
            }
        }
    }

    ReviewPanel {
        id: recentPanel
        Layout.fillWidth: true
        implicitHeight: 375
        readonly property var shown: review.recentWeeks
        readonly property var latest: shown.length ? shown[shown.length - 1] : ({average: 0, averageWeeks: 0})
        readonly property bool hasData: shown.some(item => item.seconds > 0 || item.average > 0)
        readonly property real peak: shown.reduce((most, item) => Math.max(most, item.seconds, item.average), 1)
        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 24
            spacing: 0
            SectionLabel { text: qsTr("GOAL HOURS · RECENT WEEKS") }
            Item {
                visible: !recentPanel.hasData
                Layout.fillWidth: true
                Layout.fillHeight: true
                Column {
                    anchors.centerIn: parent
                    spacing: 4
                    Label { anchors.horizontalCenter: parent.horizontalCenter; text: qsTr("No goal hours logged in these weeks yet."); color: review.shell.faint; font.pixelSize: 13 }
                    Label { anchors.horizontalCenter: parent.horizontalCenter; text: qsTr("Log time on a goal to start your weekly trend."); color: review.shell.faint; font.pixelSize: 13 }
                }
            }
            Item {
                visible: recentPanel.hasData
                Layout.fillWidth: true
                Layout.preferredHeight: 62
                Column {
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    spacing: 2
                    Row {
                        anchors.right: parent.right
                        spacing: 6
                        Rectangle { width: 16; height: 2; radius: 1; color: review.shell.ink; anchors.verticalCenter: parent.verticalCenter }
                        Label { text: qsTr("%1-week average").arg(recentPanel.latest.averageWeeks); color: review.shell.faint; font.pixelSize: 11 }
                    }
                    Row {
                        anchors.right: parent.right
                        spacing: 4
                        Label { text: review.compactTime(recentPanel.latest.average); color: review.shell.accent; font.pixelSize: 28; font.weight: Font.Medium; font.letterSpacing: -0.5 }
                        Label { anchors.baseline: parent.children[0].baseline; text: qsTr("/week"); color: review.shell.faint; font.pixelSize: 13 }
                    }
                }
            }
            Item {
                id: chart
                visible: recentPanel.hasData
                Layout.fillWidth: true
                Layout.fillHeight: true
                readonly property real plotHeight: height - 68
                Repeater {
                    model: 3
                    delegate: Rectangle {
                        required property int index
                        width: chart.width
                        height: 1
                        y: chart.plotHeight - index * chart.plotHeight / 2
                        color: review.shell.dark ? "#0affffff" : "#12000000"
                    }
                }
                Canvas {
                    anchors.fill: parent
                    z: 1
                    property var points: recentPanel.shown
                    onPointsChanged: requestPaint()
                    onWidthChanged: requestPaint()
                    onHeightChanged: requestPaint()
                    onPaint: {
                        const ctx = getContext("2d")
                        ctx.reset()
                        if (points.length < 2) return
                        ctx.strokeStyle = review.shell.ink
                        ctx.globalAlpha = .55
                        ctx.lineWidth = 2
                        ctx.beginPath()
                        points.forEach((item, i) => {
                            const px = (i + .5) / points.length * width
                            const py = chart.plotHeight - chart.plotHeight * item.average / recentPanel.peak
                            if (i === 0) ctx.moveTo(px, py); else ctx.lineTo(px, py)
                        })
                        ctx.stroke()
                    }
                }
                Row {
                    anchors.fill: parent
                    Repeater {
                        model: recentPanel.shown
                        delegate: Item {
                            id: weekCol
                            required property var modelData
                            width: chart.width / Math.max(1, recentPanel.shown.length)
                            height: chart.height
                            Rectangle {
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: 48
                                height: Math.max(2, chart.plotHeight * weekCol.modelData.seconds / recentPanel.peak)
                                y: chart.plotHeight - height
                                color: weekCol.modelData.current ? review.shell.accent : review.barIdle
                                radius: 3
                            }
                            Rectangle {
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: 7; height: 7; radius: 4
                                y: chart.plotHeight - chart.plotHeight * weekCol.modelData.average / recentPanel.peak - 3
                                color: review.shell.panel
                                border.color: review.shell.ink
                                border.width: 1.5
                            }
                            Column {
                                anchors.horizontalCenter: parent.horizontalCenter
                                y: chart.plotHeight + 12
                                spacing: 6
                                Label { anchors.horizontalCenter: parent.horizontalCenter; text: review.compactTime(weekCol.modelData.seconds); color: review.valueInk; font.pixelSize: 11; font.weight: Font.Medium }
                                Label { anchors.horizontalCenter: parent.horizontalCenter; text: weekCol.modelData.label; color: review.shell.muted; font.pixelSize: 11 }
                                Label { anchors.horizontalCenter: parent.horizontalCenter; visible: weekCol.modelData.partial; text: qsTr("So far"); color: review.shell.accent; font.pixelSize: 10 }
                            }
                        }
                    }
                }
            }
        }
    }
}
