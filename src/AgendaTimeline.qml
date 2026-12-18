import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Shapes
import aion

Rectangle {
    id: timeline
    required property var shell
    required property string firstDay
    property bool weekView: false
    property bool editable: false
    property bool draggingEntry: false
    property double liveSecond: 0
    signal editEntry(var entry)
    signal addEntry(string day, string time, int minutes)
    signal changeEntry(var entry, int startMinute, int minutes)
    // Issue #68: drag write-backs for planned blocks — a vertical drag sets the plan's
    // clock, the bottom handle its estimate. Both land in one transaction on the task.
    signal changeClock(int taskId, string clock)
    signal changeEstimate(int taskId, int estimate)
    color: shell.panel
    border.color: shell.edge
    radius: 12
    clip: true

    readonly property int days: weekView ? 7 : 1
    readonly property real hourHeight: 44
    // A block shorter than one centred glyph row shows its shape only — the tooltip carries
    // the text (#27 review: an 11px floor block let its title overflow onto the block below).
    readonly property real labelMinHeight: 16
    readonly property real gutter: 52
    readonly property real columnWidth: (grid.width - gutter - (weekView ? 0 : 6)) / days
    readonly property int completionSize: 13
    readonly property int completionGap: 2
    readonly property var completions: {
        if (!visible) return []
        const tasks = shell.allTasks
        const zone = planner.displayTimeZone
        const locale = planner.localeRevision
        return planner.taskCompletions(firstDay, days)
    }
    // Issue #27: planned blocks for the shown window. The unused reads keep the binding alive
    // when tasks change or the display zone moves, exactly like `completions` above.
    readonly property var scheduled: {
        if (!visible) return []
        const tasks = shell.allTasks
        const zone = planner.displayTimeZone
        const revision = planner.localeRevision
        return planner.scheduledBlocks(firstDay, days)
    }
    function bookedOn(day, taskId) {
        return scheduled.some(block => block.done && block.taskId === taskId && block.day === day)
    }
    readonly property real nowMinute: {
        let zone = planner.displayTimeZone
        return planner.localMinute(Math.floor(shell.secondsNow))
    }
    Connections {
        target: planner
        function onTimeZoneChanged() { if (timeline.visible) initialScroll.restart() }
    }
    Connections {
        target: timeline.shell
        function onSecondsNowChanged() {
            if (timeline.visible && timeline.shell.hasFocus && !timeline.draggingEntry)
                timeline.liveSecond = Math.floor(timeline.shell.secondsNow)
        }
    }

    function completionY(minute) {
        return Math.max(0, Math.min(grid.contentHeight - completionSize,
            minute / 60 * hourHeight - completionSize / 2))
    }

    function timeRange(start, minutes, withDuration = false) {
        const clock = value => shell.hourLabel(Math.floor(value / 60) % 24, Math.floor(value) % 60)
        return withDuration
            ? qsTr("%1 – %2 · %3").arg(clock(start)).arg(clock(start + minutes)).arg(shell.clockHours(minutes * 60))
            : qsTr("%1 – %2").arg(clock(start)).arg(clock(start + minutes))
    }

    component TimelineTip: ToolTip {
        id: tip
        padding: 8
        width: Math.min(280, implicitWidth)
        background: Rectangle {
            radius: 6
            color: timeline.shell.palette.alternateBase
            border.color: timeline.shell.edge
        }
        contentItem: Label {
            text: tip.text
            textFormat: Text.PlainText
            color: timeline.shell.ink
            wrapMode: Text.Wrap
        }
    }

    component CompletionBadge: Label {
        id: badge
        required property string details
        property bool expandable: false
        signal activated()
        property color outline: timeline.shell.muted
        height: timeline.completionSize
        font.pixelSize: 9
        font.features: ({ "tnum": 1 })
        textFormat: Text.PlainText
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        color: outline
        activeFocusOnTab: visible
        background: Rectangle {
            radius: height / 2
            color: timeline.shell.panel
            border.color: badge.activeFocus ? timeline.shell.accent : badge.outline
        }
        Accessible.name: details
        Accessible.role: expandable ? Accessible.Button : Accessible.StaticText
        Accessible.onPressAction: if (expandable) activated()
        Keys.onSpacePressed: if (expandable) activated()
        Keys.onReturnPressed: if (expandable) activated()
        TapHandler { enabled: badge.expandable; onTapped: badge.activated() }
        HoverHandler { id: badgeHover }
        TimelineTip {
            visible: badgeHover.hovered || badge.activeFocus
            delay: 350
            text: badge.details
        }
    }

    PlannerDialog {
        id: completionList
        anchors.centerIn: Overlay.overlay
        width: Math.min(390, parent.width - 24)
        title: qsTr("Completed tasks")
        standardButtons: Dialog.Close
        focus: true
        property var entries: []
        contentItem: ListView {
            implicitHeight: Math.min(contentHeight, completionList.parent.height / 2)
            model: completionList.entries
            spacing: 8
            clip: true
            ScrollBar.vertical: ScrollBar {}
            delegate: Label {
                required property var modelData
                width: ListView.view.width - 12
                text: modelData.timeLabel ? timeline.completionDetails(modelData) : modelData.title
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: timeline.shell.ink
            }
        }
    }

    function completionDetails(task) {
        return qsTr("%1 at %2").arg(task.title)
            .arg(shell.hourLabel(Math.floor(task.minute / 60), Math.floor(task.minute % 60)))
    }

    function scrollToWorkingHours() {
        const hours = firstDay <= planner.today && planner.today <= planner.shiftDay(firstDay, days - 1)
            ? Math.max(0, nowMinute / 60 - 62 / hourHeight) : 8
        grid.contentY = Math.min(hours * hourHeight, Math.max(0, grid.contentHeight - grid.height))
    }

    Timer {
        id: initialScroll
        interval: 100
        onTriggered: if (timeline.visible) timeline.scrollToWorkingHours()
    }
    property bool settled: false
    Timer { id: settleTimer; interval: 700; onTriggered: timeline.settled = true }
    onVisibleChanged: {
        settled = false
        if (visible) { initialScroll.restart(); settleTimer.restart() }
        else draggingEntry = false
    }
    Component.onCompleted: if (visible) { initialScroll.restart(); settleTimer.restart() }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 1
        spacing: 0

        Row {
            visible: timeline.weekView
            Layout.fillWidth: true
            Layout.leftMargin: timeline.gutter
            Repeater {
                model: timeline.days
                delegate: Rectangle {
                    required property int index
                    readonly property string day: planner.shiftDay(timeline.firstDay, index)
                    readonly property real workSeconds: {
                        if (!timeline.visible) return 0
                        let tasks = timeline.shell.allTasks
                        let now = timeline.shell.hasFocus ? timeline.shell.secondsNow : 0
                        return planner.timeEntries(day).reduce((sum, entry) => sum + (entry.goal ? entry.seconds : 0), 0)
                    }
                    width: timeline.columnWidth
                    height: 57
                    color: day === planner.today ? (Theme.dark ? Theme.fillSelected : Theme.todayTint) : "transparent"
                    topRightRadius: index === timeline.days - 1 ? timeline.radius - 1 : 0
                    Rectangle {
                        width: 1
                        height: parent.height
                        color: timeline.shell.edge
                    }
                    Rectangle {
                        anchors.bottom: parent.bottom
                        width: parent.width
                        height: 1
                        color: timeline.shell.edge
                    }
                    Column {
                        anchors.centerIn: parent
                        spacing: 4
                        Row {
                            anchors.horizontalCenter: parent.horizontalCenter
                            spacing: 5
                            Label {
                                text: planner.localDayLabel(planner.localeRevision, parent.parent.parent.day, "ddd")
                                color: parent.parent.parent.day === planner.today ? timeline.shell.ink : timeline.shell.muted
                                font.pixelSize: 13
                                font.weight: Font.Medium
                            }
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                text: planner.localDayLabel(planner.localeRevision, parent.parent.parent.day, "d")
                                color: parent.parent.parent.day === planner.today ? timeline.shell.accent : (Theme.glyphIdle)
                                font.pixelSize: 12
                            }
                        }
                        Label {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: timeline.shell.clockHours(parent.parent.workSeconds)
                            color: parent.parent.day === planner.today ? timeline.shell.faint : (Theme.glyphIdle)
                            font.pixelSize: 11
                        }
                    }
                }
            }
        }

        Flickable {
            id: grid
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: width
            contentHeight: 24 * timeline.hourHeight
            boundsBehavior: Flickable.StopAtBounds
            flickDeceleration: Motion.reduceMotion ? 7500 : 1500
            clip: true
            ScrollBar.vertical: ScrollBar {}

            Repeater {
                model: 24
                delegate: Item {
                    required property int index
                    y: index * timeline.hourHeight
                    width: grid.width
                    height: timeline.hourHeight
                    Rectangle {
                        x: timeline.gutter
                        width: timeline.days * timeline.columnWidth
                        height: 1
                        color: Theme.borderFaint
                    }
                    Label {
                        y: -height / 2
                        width: timeline.gutter - 8
                        horizontalAlignment: Text.AlignRight
                        text: timeline.shell.hourLabel(index)
                        color: Theme.glyphIdle
                        font.pixelSize: 11
                    }
                }
            }

            Repeater {
                model: timeline.days
                delegate: Item {
                    id: dayColumn
                    required property int index
                    readonly property string day: planner.shiftDay(timeline.firstDay, index)
                    readonly property int endLimit: day === planner.today ? Math.floor(timeline.nowMinute) : 1440
                    readonly property var entries: {
                        if (!timeline.visible) return []
                        let tasks = planner.tasks
                        const clock = timeline.liveSecond
                        return planner.timeEntries(day).filter(entry => !entry.ended || entry.endMinute - entry.startMinute >= 1)
                    }
                    readonly property var plannedEntries: timeline.scheduled.filter(block => !block.done
                        && block.day === day)
                    // A checked-off scheduled task shows its check on the session it booked, so
                    // the completion dot beside it would only repeat the same fact.
                    readonly property var completionMarkers: {
                        const timed = timeline.completions.filter(task => task.day === day && task.minute !== undefined
                            && !timeline.bookedOn(day, task.taskId)).sort((a, b) => a.minute - b.minute)
                        const markers = []
                        for (const task of timed) {
                            const previous = markers[markers.length - 1]
                            if (previous && timeline.completionY(task.minute) - timeline.completionY(previous[0].minute)
                                < timeline.completionSize + timeline.completionGap)
                                previous.push(task)
                            else
                                markers.push([task])
                        }
                        return markers
                    }
                    x: timeline.gutter + index * timeline.columnWidth
                    width: timeline.columnWidth
                    height: grid.contentHeight

                    Rectangle {
                        visible: dayColumn.day === planner.today
                        anchors.fill: parent
                        color: Qt.alpha(Theme.accent, Theme.dark ? 0.10 : 0.07)
                    }
                    Rectangle {
                        height: parent.height
                        width: 1
                        color: Theme.borderFaint
                    }
                    Repeater {
                        model: 24
                        delegate: Rectangle {
                            required property int index
                            y: index * timeline.hourHeight
                            width: dayColumn.width
                            height: 1
                            color: timeline.shell.edge
                        }
                    }
                    TapHandler {
                        enabled: timeline.editable && dayColumn.day <= planner.today
                        onDoubleTapped: function(eventPoint, button) {
                            const minutes = Math.min(1425, Math.floor(eventPoint.position.y / timeline.hourHeight * 4) * 15)
                            const time = String(Math.floor(minutes / 60)).padStart(2, "0") + ":"
                                + String(minutes % 60).padStart(2, "0")
                            timeline.addEntry(dayColumn.day, time, 15)
                        }
                    }
                    DragHandler {
                        id: createDrag
                        enabled: timeline.editable && dayColumn.day <= planner.today
                        target: null
                        xAxis.enabled: false
                        property real pressY: 0
                        property real lastY: 0
                        readonly property int startMinute: minuteAt(Math.min(pressY, lastY))
                        readonly property int endMinute: minuteAt(Math.max(pressY, lastY))
                        readonly property int minutes: endMinute - startMinute
                        function minuteAt(y) {
                            const snapped = Math.round(y / timeline.hourHeight * 12) * 5
                            return Math.max(0, Math.min(dayColumn.endLimit, snapped))
                        }
                        onActiveChanged: {
                            if (!active) return
                            pressY = dayColumn.mapFromItem(null, centroid.scenePressPosition).y
                            lastY = centroid.position.y
                        }
                        onActiveTranslationChanged: if (active) lastY = centroid.position.y
                        onGrabChanged: transition => {
                            if (transition === PointerDevice.UngrabExclusive && minutes > 0) {
                                const time = String(Math.floor(startMinute / 60)).padStart(2, "0") + ":"
                                    + String(startMinute % 60).padStart(2, "0")
                                timeline.addEntry(dayColumn.day, time, minutes)
                            }
                            if (transition === PointerDevice.UngrabExclusive || transition === PointerDevice.CancelGrabExclusive)
                                lastY = pressY
                        }
                    }
                    Shape {
                        id: createPreview
                        visible: createDrag.active && createDrag.minutes > 0
                        x: 3
                        width: parent.width - 6
                        y: createDrag.startMinute / 60 * timeline.hourHeight
                        height: createDrag.minutes / 60 * timeline.hourHeight
                        z: 5
                        ShapePath {
                            fillColor: Qt.alpha(timeline.shell.accent, 0.14)
                            strokeColor: timeline.shell.accent
                            strokeWidth: 1
                            strokeStyle: ShapePath.DashLine
                            dashPattern: [3, 2]
                            capStyle: ShapePath.FlatCap
                            PathRectangle {
                                x: 0.5
                                y: 0.5
                                width: Math.max(0, createPreview.width - 1)
                                height: Math.max(0, createPreview.height - 1)
                                radius: 3
                            }
                        }
                        Label {
                            x: 4
                            y: 3
                            width: Math.min(implicitWidth, createPreview.width - 8)
                            leftPadding: 4
                            rightPadding: 4
                            font.pixelSize: 10
                            elide: Text.ElideRight
                            text: timeline.timeRange(createDrag.startMinute, createDrag.minutes, true)
                            color: timeline.shell.palette.highlightedText
                            background: Rectangle { color: timeline.shell.accent; radius: 3 }
                        }
                    }
                    // Issue #27: plans that have not been carried out yet. Outlined and dashed so
                    // they read apart from the filled blocks of measured time. Issue #68 added the
                    // session gestures to open plans: a vertical drag moves the plan's start, the
                    // bottom handle its estimate — recurring occurrences and blocks running past
                    // midnight stay put, like sessions with `movable && !endsNextDay`.
                    ListModel {
                        id: plannedModel
                        dynamicRoles: true
                        property var entries: dayColumn.plannedEntries
                        // #68: reuse blocks by task ID, as the session model does, so a release that
                        // writes can refresh the column without destroying the delegate it fires from.
                        onEntriesChanged: {
                            for (let index = 0; index < entries.length; ++index) {
                                const entry = entries[index]
                                let existing = index
                                while (existing < count && get(existing).entry.taskId !== entry.taskId)
                                    ++existing
                                if (existing === count) {
                                    insert(index, {entry})
                                } else {
                                    if (existing !== index) move(existing, index, 1)
                                    setProperty(index, "entry", entry)
                                }
                            }
                            if (count > entries.length) remove(entries.length, count - entries.length)
                        }
                    }
                    Repeater {
                        model: plannedModel
                        delegate: Rectangle {
                            id: planned
                            required property var entry
                            objectName: "scheduledBlock"
                            property var scheduledEntry: entry
                            readonly property real duration: Math.max(1, entry.endMinute - entry.startMinute)
                            readonly property color tint: entry.goalColor || timeline.shell.muted
                            readonly property bool recurring: (entry.repeat || 0) > 0
                            readonly property bool movable: timeline.editable && !recurring && !entry.endsNextDay
                            readonly property bool moving: plannedMove.active
                            readonly property bool resizing: plannedSize.active
                            readonly property bool adjusting: moving || resizing
                            readonly property bool hovered: plannedHover.hovered || plannedHandleHover.hovered
                            property int moveDelta: 0
                            property int resizeDelta: 0

                            function snap(dy) {
                                return Math.round(dy / timeline.hourHeight * 12) * 5
                            }
                            function clockOf(minute) {
                                return String(Math.floor(minute / 60)).padStart(2, "0") + ":"
                                    + String(Math.round(minute) % 60).padStart(2, "0")
                            }
                            // The column is the display zone's wall-clock axis: a snapped target that
                            // lands inside a spring-forward gap moves forward onto its edge, so both
                            // the preview and the write only ever name times that exist (#68 DST rule).
                            readonly property int movedStart: planner.snapClockMinute(dayColumn.day,
                                Math.max(0, Math.min(1440 - Math.ceil(duration),
                                    Math.floor(entry.startMinute) + moveDelta)))
                            readonly property int resizedDuration: Math.max(5,
                                Math.min(1440 - Math.floor(entry.startMinute),
                                         Math.round((duration + resizeDelta) / 5) * 5))
                            readonly property real previewStart: moving && moveDelta ? movedStart : entry.startMinute
                            readonly property real previewDuration: resizing && resizeDelta ? resizedDuration : duration
                            x: 3
                            y: previewStart / 60 * timeline.hourHeight
                            z: adjusting ? 5 : hovered ? 2 : 0
                            width: dayColumn.width - 6
                            height: Math.max(adjusting ? 1 : 11, previewDuration / 60 * timeline.hourHeight)
                            radius: 3
                            color: Qt.alpha(planned.tint, Theme.dark ? 0.16 : 0.12)
                            // Dashed with a Canvas rather than a Shape: a Shape delegate inside the
                            // scrolling columns leaves stale copies painted above the viewport.
                            Canvas {
                                anchors.fill: parent
                                readonly property color stroke: planned.tint
                                onStrokeChanged: requestPaint()
                                onWidthChanged: requestPaint()
                                onHeightChanged: requestPaint()
                                onPaint: {
                                    const ctx = getContext("2d")
                                    ctx.reset()
                                    const w = Math.max(1, width - 1)
                                    const h = Math.max(1, height - 1)
                                    const r = Math.min(3, w / 2, h / 2)
                                    ctx.strokeStyle = stroke
                                    ctx.lineWidth = 1
                                    ctx.setLineDash([4, 3])
                                    ctx.beginPath()
                                    ctx.moveTo(1, r)
                                    ctx.arcTo(1, 1, 1 + r, 1, r)
                                    ctx.lineTo(w - r, 1)
                                    ctx.arcTo(w, 1, w, 1 + r, r)
                                    ctx.lineTo(w, h - r)
                                    ctx.arcTo(w, h, w - r, h, r)
                                    ctx.lineTo(r, h)
                                    ctx.arcTo(1, h, 1, h - r, r)
                                    ctx.closePath()
                                    ctx.stroke()
                                }
                            }
                            Column {
                                x: 5
                                y: planned.height >= 28 ? 2 : Math.max(0, (planned.height - plannedTitle.implicitHeight) / 2)
                                width: parent.width - 10
                                Label {
                                    id: plannedTitle
                                    visible: planned.height >= timeline.labelMinHeight
                                    width: parent.width
                                    font.pixelSize: 11
                                    color: timeline.shell.ink
                                    text: planned.entry.title
                                    textFormat: Text.PlainText
                                    elide: Text.ElideRight
                                }
                                Label {
                                    visible: planned.height >= 28 && !planned.adjusting
                                    width: parent.width
                                    font.pixelSize: 10
                                    color: timeline.shell.muted
                                    text: timeline.timeRange(planned.entry.startMinute, planned.duration)
                                    elide: Text.ElideRight
                                }
                            }
                            HoverHandler { id: plannedHover }
                            TimelineTip {
                                visible: plannedHover.hovered && !planned.adjusting && !plannedHandleHover.hovered
                                delay: 400
                                text: [planned.entry.title, planned.entry.goalTitle,
                                    timeline.timeRange(planned.entry.startMinute, planned.duration, true),
                                    planned.recurring ? qsTr("Change recurring times in the task")
                                        : planned.entry.endsNextDay ? qsTr("Ends after midnight") : ""]
                                    .filter(value => !!value).join("\n")
                            }
                            DragHandler {
                                id: plannedMove
                                enabled: planned.movable && (active || !plannedHandleHover.hovered)
                                target: null
                                grabPermissions: PointerHandler.CanTakeOverFromAnything
                                dragThreshold: 3
                                xAxis.enabled: false
                                onActiveChanged: timeline.draggingEntry = active
                                onActiveTranslationChanged: if (active) planned.moveDelta = planned.snap(activeTranslation.y)
                                onGrabChanged: transition => {
                                    if (transition !== PointerDevice.UngrabExclusive
                                        && transition !== PointerDevice.CancelGrabExclusive)
                                        return
                                    const write = transition === PointerDevice.UngrabExclusive && planned.moveDelta
                                        && planned.movedStart !== Math.floor(planned.entry.startMinute)
                                    const taskId = planned.entry.taskId
                                    const clock = planned.clockOf(planned.movedStart)
                                    planned.moveDelta = 0
                                    timeline.draggingEntry = false
                                    // Last statement: the write rebuilds this column from the updated
                                    // model, so nothing here may touch `planned` after it.
                                    if (write)
                                        timeline.changeClock(taskId, clock)
                                }
                            }
                            Item {
                                visible: planned.movable && !planned.moving
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: Math.min(48, parent.width)
                                height: 18
                                y: parent.height - height / 2
                                HoverHandler { id: plannedHandleHover; cursorShape: Qt.SizeVerCursor }
                                Rectangle {
                                    visible: planned.hovered || planned.resizing
                                    anchors.centerIn: parent
                                    width: 26
                                    height: 13
                                    radius: height / 2
                                    color: timeline.shell.palette.button
                                    border.color: timeline.shell.edge
                                    LineIcon {
                                        anchors.centerIn: parent
                                        name: "more-horizontal"
                                        ink: timeline.shell.muted
                                        width: 16
                                        height: 16
                                        strokeWidth: 2.6
                                    }
                                }
                                DragHandler {
                                    id: plannedSize
                                    target: null
                                    xAxis.enabled: false
                                    dragThreshold: 3
                                    grabPermissions: PointerHandler.CanTakeOverFromAnything
                                    onActiveChanged: timeline.draggingEntry = active
                                    onActiveTranslationChanged: if (active) planned.resizeDelta = planned.snap(activeTranslation.y)
                                    onGrabChanged: transition => {
                                        if (transition !== PointerDevice.UngrabExclusive
                                            && transition !== PointerDevice.CancelGrabExclusive)
                                            return
                                        const write = transition === PointerDevice.UngrabExclusive && planned.resizeDelta
                                            && planned.resizedDuration !== Math.ceil(planned.duration)
                                        const taskId = planned.entry.taskId
                                        const minutes = planned.resizedDuration
                                        planned.resizeDelta = 0
                                        timeline.draggingEntry = false
                                        if (write)
                                            timeline.changeEstimate(taskId, minutes)
                                    }
                                }
                            }
                            Label {
                                visible: planned.adjusting
                                anchors.right: parent.right
                                anchors.bottom: parent.bottom
                                // No elision: the label only paints during a drag, and in a narrow
                                // week column the clamped version hid the start time behind "…".
                                // It may overflow left into the gutter; z=5 keeps it on top.
                                width: implicitWidth
                                leftPadding: 4
                                rightPadding: 4
                                font.pixelSize: 10
                                elide: Text.ElideLeft
                                text: timeline.timeRange(planned.previewStart, planned.previewDuration, true)
                                textFormat: Text.PlainText
                                color: timeline.shell.palette.highlightedText
                                background: Rectangle { color: timeline.shell.accent; radius: 3 }
                            }
                            Accessible.role: Accessible.StaticText
                            Accessible.name: qsTr("%1 at %2").arg(entry.title).arg(entry.clock)
                        }
                    }
                    ListModel {
                        id: entryModel
                        dynamicRoles: true
                        property var entries: dayColumn.entries
                        // Reuse blocks by session ID so a clock tick does not replay their entrance.
                        onEntriesChanged: {
                            for (let index = 0; index < entries.length; ++index) {
                                const entry = entries[index]
                                let existing = index
                                while (existing < count && get(existing).entry.id !== entry.id)
                                    ++existing
                                if (existing === count) {
                                    insert(index, {entry})
                                } else {
                                    if (existing !== index) move(existing, index, 1)
                                    setProperty(index, "entry", entry)
                                }
                            }
                            if (count > entries.length) remove(entries.length, count - entries.length)
                        }
                    }
                    Repeater {
                        model: entryModel
                        delegate: Rectangle {
                            id: block
                            required property var entry
                            readonly property real duration: entry.endMinute - entry.startMinute
                            readonly property int endLimit: dayColumn.endLimit
                            readonly property bool moving: moveDrag.active
                            readonly property bool resizing: sizeDrag.active
                            readonly property bool adjusting: moving || resizing
                            readonly property bool hovered: blockHover.hovered || handleHover.hovered
                            property int moveDelta: 0
                            property int resizeDelta: 0
                            readonly property int movedStart: Math.max(0,
                                Math.min(endLimit - Math.ceil(duration), Math.floor(entry.startMinute) + moveDelta))
                            readonly property int resizedDuration: Math.max(1,
                                Math.min(Math.floor(endLimit - entry.startMinute), Math.ceil(duration) + resizeDelta))
                            readonly property real previewStart: moving && moveDelta ? movedStart : entry.startMinute
                            readonly property real previewDuration: resizing && resizeDelta ? resizedDuration : duration

                            function snap(dy) {
                                return Math.round(dy / timeline.hourHeight * 12) * 5
                            }
                            x: 3
                            readonly property bool movable: timeline.editable && !!entry.ended && !entry.endsNextDay
                            y: previewStart / 60 * timeline.hourHeight
                            z: adjusting ? 5 : hovered ? 2 : 0
                            width: dayColumn.width - 6
                            height: Math.max(adjusting ? 1 : 11, previewDuration / 60 * timeline.hourHeight)
                            radius: 3
                            transformOrigin: Item.Top
                            scale: 1
                            Component.onCompleted: if (!Motion.reduceMotion && !timeline.settled) blockIn.start()
                            NumberAnimation { id: blockIn; target: block; property: "scale"; from: 0.92; to: 1; duration: Motion.enter; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut }
                            color: Theme.dark ? (entry.goal ? Theme.dangerSoft : Theme.blockNeutral) : Qt.alpha(entry.goalColor || "#948f8a", 0.22)
                            border.color: entry.goalColor || "#5a5a61"
                            Canvas {
                                anchors.fill: parent
                                readonly property color stroke: block.border.color
                                onStrokeChanged: requestPaint()
                                onWidthChanged: requestPaint()
                                onHeightChanged: requestPaint()
                                onPaint: {
                                    const ctx = getContext("2d")
                                    ctx.reset()
                                    ctx.globalAlpha = .45
                                    ctx.strokeStyle = stroke
                                    ctx.lineWidth = 1
                                    ctx.beginPath()
                                    for (let x = -height; x < width; x += 6) {
                                        ctx.moveTo(x, height)
                                        ctx.lineTo(x + height, 0)
                                    }
                                    ctx.stroke()
                                }
                            }
                            Column {
                                x: 5
                                y: block.height >= 28 ? 2 : Math.max(0, (block.height - blockTitle.implicitHeight) / 2)
                                width: block.width - 10
                                Label {
                                    id: blockTitle
                                    visible: block.height >= timeline.labelMinHeight
                                    width: parent.width
                                    font.pixelSize: 11
                                    color: timeline.shell.ink
                                    text: block.entry.title
                                    textFormat: Text.PlainText
                                    elide: Text.ElideRight
                                }
                                Label {
                                    visible: block.height >= 28 && !block.adjusting
                                    width: parent.width
                                    font.pixelSize: 10
                                    color: timeline.shell.muted
                                    text: timeline.timeRange(block.entry.startMinute, block.duration)
                                    elide: Text.ElideRight
                                }
                            }
                            HoverHandler { id: blockHover }
                            TimelineTip {
                                visible: blockHover.hovered && !block.adjusting && !handleHover.hovered
                                delay: 400
                                text: [block.entry.title, block.entry.goalTitle,
                                    timeline.timeRange(block.entry.startMinute, block.duration, true)].filter(value => !!value).join("\n")
                            }
                            TapHandler {
                                enabled: timeline.editable && !!block.entry.ended
                                onTapped: timeline.editEntry(block.entry)
                            }
                            DragHandler {
                                id: moveDrag
                                enabled: block.movable && (active || !handleHover.hovered)
                                target: null
                                grabPermissions: PointerHandler.CanTakeOverFromAnything
                                dragThreshold: 3
                                xAxis.enabled: false
                                onActiveChanged: timeline.draggingEntry = active
                                onActiveTranslationChanged: if (active) block.moveDelta = block.snap(activeTranslation.y)
                                onGrabChanged: transition => {
                                    if (transition === PointerDevice.UngrabExclusive && block.moveDelta
                                        && block.movedStart !== Math.floor(block.entry.startMinute))
                                        timeline.changeEntry(block.entry, block.movedStart, Math.ceil(block.duration))
                                    if (transition === PointerDevice.UngrabExclusive || transition === PointerDevice.CancelGrabExclusive)
                                        block.moveDelta = 0
                                }
                            }
                            Item {
                                visible: block.movable && !block.moving
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: Math.min(48, parent.width)
                                height: 18
                                y: parent.height - height / 2
                                HoverHandler { id: handleHover; cursorShape: Qt.SizeVerCursor }
                                Rectangle {
                                    visible: block.hovered || block.resizing
                                    anchors.centerIn: parent
                                    width: 26
                                    height: 13
                                    radius: height / 2
                                    color: timeline.shell.palette.button
                                    border.color: timeline.shell.edge
                                    LineIcon {
                                        anchors.centerIn: parent
                                        name: "more-horizontal"
                                        ink: timeline.shell.muted
                                        width: 16
                                        height: 16
                                        strokeWidth: 2.6
                                    }
                                }
                                DragHandler {
                                    id: sizeDrag
                                    target: null
                                    xAxis.enabled: false
                                    dragThreshold: 3
                                    grabPermissions: PointerHandler.CanTakeOverFromAnything
                                    onActiveChanged: timeline.draggingEntry = active
                                    onActiveTranslationChanged: if (active) block.resizeDelta = block.snap(activeTranslation.y)
                                    onGrabChanged: transition => {
                                        if (transition === PointerDevice.UngrabExclusive && block.resizeDelta
                                            && block.resizedDuration !== Math.ceil(block.duration))
                                            timeline.changeEntry(block.entry, Math.floor(block.entry.startMinute), block.resizedDuration)
                                        if (transition === PointerDevice.UngrabExclusive || transition === PointerDevice.CancelGrabExclusive)
                                            block.resizeDelta = 0
                                    }
                                }
                            }
                            Label {
                                visible: block.adjusting
                                anchors.right: parent.right
                                anchors.bottom: parent.bottom
                                width: Math.min(implicitWidth, block.width)
                                leftPadding: 4
                                rightPadding: 4
                                font.pixelSize: 10
                                elide: Text.ElideLeft
                                text: timeline.timeRange(block.previewStart, block.previewDuration, true)
                                textFormat: Text.PlainText
                                color: timeline.shell.palette.highlightedText
                                background: Rectangle { color: timeline.shell.accent; radius: 3 }
                            }
                            // Issue #27: a checked-off scheduled task keeps no outline of its own —
                            // the session it booked carries the tick instead.
                            Label {
                                objectName: "scheduleCheck"
                                visible: timeline.bookedOn(dayColumn.day, block.entry.task)
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.margins: 3
                                width: 15
                                height: 15
                                font.pixelSize: 10
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                                text: "✓"
                                textFormat: Text.PlainText
                                color: timeline.shell.ink
                                background: Rectangle {
                                    radius: height / 2
                                    color: timeline.shell.panel
                                    border.color: block.border.color
                                }
                                Accessible.ignored: true
                            }
                            Accessible.role: Accessible.Button
                            Accessible.name: qsTr("%1 at %2").arg(entry.title).arg(entry.startLabel)
                            Accessible.onPressAction: if (timeline.editable && entry.ended)
                                timeline.editEntry(entry)
                        }
                    }
                    Repeater {
                        model: dayColumn.completionMarkers
                        delegate: Row {
                            id: marks
                            required property var modelData
                            readonly property real availableWidth: Math.max(0, dayColumn.width - 8)
                            readonly property int countWidth: Math.ceil(countMetrics.advanceWidth) + 8
                            readonly property int visibleCount: {
                                const step = timeline.completionSize + spacing
                                if (modelData.length <= 4 && modelData.length * step - spacing <= availableWidth)
                                    return modelData.length
                                return Math.max(0, Math.min(4, Math.floor((availableWidth - countWidth) / step)))
                            }
                            readonly property int hiddenCount: modelData.length - visibleCount
                            anchors.right: parent.right
                            anchors.rightMargin: 4
                            y: timeline.completionY(modelData[0].minute)
                            spacing: timeline.completionGap
                            z: 1

                            TextMetrics {
                                id: countMetrics
                                font: count.font
                                text: "+" + marks.modelData.length
                            }
                            CompletionBadge {
                                id: count
                                visible: marks.hiddenCount > 0
                                width: Math.min(marks.availableWidth, marks.countWidth)
                                text: "+" + marks.hiddenCount
                                expandable: true
                                details: qsTr("Show %1 more completed tasks").arg(marks.hiddenCount)
                                onActivated: {
                                    completionList.entries = marks.modelData.slice(marks.visibleCount)
                                    completionList.open()
                                }
                            }
                            Repeater {
                                model: marks.modelData.slice(0, marks.visibleCount)
                                delegate: CompletionBadge {
                                    required property var modelData
                                    width: timeline.completionSize
                                    text: "✓"
                                    outline: modelData.goalColor || timeline.shell.muted
                                    details: timeline.completionDetails(modelData)
                                }
                            }
                        }
                    }
                }
            }

            Rectangle {
                visible: timeline.firstDay <= planner.today
                    && planner.today <= planner.shiftDay(timeline.firstDay, timeline.days - 1)
                x: timeline.gutter
                y: timeline.nowMinute / 60 * timeline.hourHeight
                width: timeline.columnWidth * timeline.days
                height: 1.5
                radius: 1
                color: timeline.shell.accent
                SequentialAnimation on opacity {
                    running: !Motion.reduceMotion && timeline.visible
                    loops: Animation.Infinite
                    NumberAnimation { to: 0.7; duration: Motion.nowBreath; easing.type: Easing.InOutSine }
                    NumberAnimation { to: 1; duration: Motion.nowBreath; easing.type: Easing.InOutSine }
                }
                Rectangle {
                    width: 7
                    height: 7
                    radius: 4
                    x: -4
                    y: -3
                    color: timeline.shell.accent
                }
            }
        }
    }
}
