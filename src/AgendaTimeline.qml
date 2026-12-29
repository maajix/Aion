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
    // Issue #71: the estimate a click-drafted task starts with; a draft at the midnight
    // edge keeps only what is left of the day. The raster's own snap stays in minuteAt.
    readonly property int draftDefaultEstimate: 30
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

    // Issue #107: the final tie-break for a generated key — plain code-unit order rather than
    // localeCompare, so the answer cannot shift with the language the app runs in. Keys here
    // are "p"+taskId and "s"+session id; uniqueness is all they need to carry.
    function keyOrder(a, b) {
        return a < b ? -1 : a > b ? 1 : 0
    }

    // Issue #107: the day's completion dots, ordered and clustered into marker rows. Minute
    // alone left every pair of tasks ticked off within the same minute equal, and QML's
    // Array.sort does not keep input order for ties — while the group renders from its front
    // (`slice(0, visibleCount)` inline, everything else behind "+N"), so a tie decided which
    // check was visible at all and which one had to be opened in a popup. Task id closes the
    // comparator; the clustering itself is unchanged from before.
    function completionGroups(timed) {
        const sorted = timed.slice().sort((a, b) => a.minute - b.minute || a.taskId - b.taskId)
        const groups = []
        for (const task of sorted) {
            const previous = groups[groups.length - 1]
            if (previous && completionY(task.minute) - completionY(previous[0].minute)
                < completionSize + completionGap)
                previous.push(task)
            else
                groups.push([task])
        }
        return groups
    }

    function timeRange(start, minutes, withDuration = false) {
        const clock = value => shell.hourLabel(Math.floor(value / 60) % 24, Math.floor(value) % 60)
        return withDuration
            ? qsTr("%1 – %2 · %3").arg(clock(start)).arg(clock(start + minutes)).arg(shell.clockHours(minutes * 60))
            : qsTr("%1 – %2").arg(clock(start)).arg(clock(start + minutes))
    }

    // Issue #48: blocks that genuinely overlap share the day column side by side in lanes,
    // so their label columns can never land on each other. Every rendered block — planned
    // or booked — is keyed "p"+taskId / "s"+session id and maps to [lane, laneCount]; a
    // block that overlaps nothing keeps [0, 1] and therefore exactly the geometry it had
    // before. Clusters are groups of transitively overlapping blocks; inside one, lanes are
    // handed out greedily by start time, which is optimal for intervals.
    function layoutLanes(planned, sessions) {
        const blocks = []
        for (const block of planned)
            blocks.push({key: "p" + block.taskId, start: block.startMinute,
                         end: Math.max(block.endMinute, block.startMinute + 1)})
        for (const entry of sessions)
            blocks.push({key: "s" + entry.id, start: entry.startMinute,
                         end: Math.max(entry.endMinute, entry.startMinute + 1)})
        // Issue #107: the key closes the comparator as a final tie-break. Two tasks planned
        // for exactly the same span are equal under start *and* end, and QML's Array.sort
        // does not keep input order for equal ranks — measured on this very line, four blocks
        // sharing 09:00–10:00 came back as lanes [2,5,3,4] and a different set again when the
        // same rows were handed over reversed. The greedy pass below hands out lanes in
        // encounter order, so that permutation moved a block's label column sideways on
        // screen. `key` is unique per block, which makes the order total and therefore decided
        // by the data; what it breaks ties *by* carries no meaning, only uniqueness does.
        blocks.sort((a, b) => a.start - b.start || b.end - a.end || keyOrder(a.key, b.key))
        const lanes = {}
        let cluster = []
        let clusterEnd = Number.NEGATIVE_INFINITY
        const flush = () => {
            if (!cluster.length)
                return
            const laneEnds = []
            for (const block of cluster) {
                let lane = laneEnds.findIndex(end => end <= block.start)
                if (lane < 0)
                    lane = laneEnds.push(block.end) - 1
                else
                    laneEnds[lane] = block.end
                block.lane = lane
            }
            for (const block of cluster)
                lanes[block.key] = [block.lane, laneEnds.length]
            cluster = []
            clusterEnd = Number.NEGATIVE_INFINITY
        }
        for (const block of blocks) {
            if (cluster.length && block.start >= clusterEnd)
                flush()
            cluster.push(block)
            clusterEnd = Math.max(clusterEnd, block.end)
        }
        flush()
        return lanes
    }
    // Lane geometry with a 2 px minimum side-by-side gap so neighbouring outlines never
    // fuse; the lone lane keeps the pre-issue x/width of every block untouched.
    function laneWidth(lanes, columnWidth) {
        return lanes <= 1 ? columnWidth - 6 : (columnWidth - 6 - 2 * (lanes - 1)) / lanes
    }
    function laneX(lane, lanes, columnWidth) {
        return 3 + lane * (timeline.laneWidth(lanes, columnWidth) + 2)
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

    // Issue #68 review (#71 Beipack): the session and plan delegates share their label
    // column, the bottom resize handle and the corner label shown while adjusting. One
    // component each — the delegates now differ only where they genuinely do: colour,
    // fill pattern, tooltip text and write target. They bind `card` to their delegate,
    // which exposes hovered/resizing/movable/moving/adjusting identically in both.
    component BlockLabels: Column {
        required property var card
        required property string title
        required property real startMinute
        required property real duration
        x: 5
        y: card.height >= 28 ? 2 : Math.max(0, (card.height - titleLabel.implicitHeight) / 2)
        width: parent.width - 10
        Label {
            id: titleLabel
            visible: card.height >= timeline.labelMinHeight
            width: parent.width
            font.pixelSize: 11
            color: timeline.shell.ink
            text: title
            textFormat: Text.PlainText
            elide: Text.ElideRight
        }
        Label {
            visible: card.height >= 28 && !card.adjusting
            width: parent.width
            font.pixelSize: 10
            color: timeline.shell.muted
            text: timeline.timeRange(startMinute, duration)
            elide: Text.ElideRight
        }
    }

    component BlockResizeHandle: Item {
        id: handle
        required property var card
        signal resized(int delta)
        signal committed(bool cancelled)
        readonly property bool resizing: handleSize.active
        readonly property bool hover: handleHover.hovered
        visible: card.movable && !card.moving
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(48, parent.width)
        height: 18
        y: parent.height - height / 2
        HoverHandler { id: handleHover; cursorShape: Qt.SizeVerCursor }
        Rectangle {
            visible: card.hovered || handle.resizing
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
            id: handleSize
            target: null
            xAxis.enabled: false
            dragThreshold: 3
            grabPermissions: PointerHandler.CanTakeOverFromAnything
            onActiveChanged: timeline.draggingEntry = active
            onActiveTranslationChanged: if (active)
                handle.resized(Math.round(activeTranslation.y / timeline.hourHeight * 12) * 5)
            onGrabChanged: transition => {
                if (transition === PointerDevice.UngrabExclusive)
                    handle.committed(false)
                else if (transition === PointerDevice.CancelGrabExclusive)
                    handle.committed(true)
            }
        }
    }

    component AdjustingLabel: Label {
        required property var card
        required property real startMinute
        required property real duration
        // The session variant bounds the label to the block; the plan one may overflow
        // left into the gutter — during a drag in a narrow week column the clamped
        // version hid the start time behind "…". z=5 keeps it on top either way.
        property bool bounded: false
        visible: card.adjusting
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        width: bounded ? Math.min(implicitWidth, card.width) : implicitWidth
        leftPadding: 4
        rightPadding: 4
        font.pixelSize: 10
        elide: Text.ElideLeft
        text: timeline.timeRange(startMinute, duration, true)
        textFormat: Text.PlainText
        color: timeline.shell.palette.highlightedText
        background: Rectangle { color: timeline.shell.accent; radius: 3 }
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
                    objectName: "agendaDayColumn"
                    required property int index
                    readonly property string day: planner.shiftDay(timeline.firstDay, index)
                    readonly property int endLimit: day === planner.today ? Math.floor(timeline.nowMinute) : 1440
                    // Issue #71: the inline draft a click on an empty slot opens. Its start
                    // has already passed through snapClockMinute, so it names a wall-clock
                    // minute that exists even on a changeover day (#68's gap-edge rule), and
                    // its span is clamped to what is left of the day before it is shown.
                    // Unlike a time entry, a plan may start after "now" — so the draft snaps
                    // against the day's end (1440), not the column's `endLimit`.
                    property bool draftOpen: false
                    property int draftMinute: -1
                    property int draftSpan: 0
                    readonly property string draftClock: draftMinute < 0 ? ""
                        : timeline.shell.hourLabel(Math.floor(draftMinute / 60), draftMinute % 60)

                    // The raster's own snap, shared by the draft and the create-drag; the
                    // drag additionally refuses to start a session past "now" on today.
                    function minuteAt(y) {
                        const snapped = Math.round(y / timeline.hourHeight * 12) * 5
                        return Math.max(0, Math.min(dayColumn.endLimit, snapped))
                    }
                    // Occupied means a rendered block: an open plan or a session. A draft
                    // never lands on one — the click then does nothing at all.
                    function isFree(minute, minutes) {
                        const end = minute + minutes
                        return !dayColumn.plannedEntries.some(block => minute < block.endMinute && end > block.startMinute)
                            && !dayColumn.entries.some(entry => minute < entry.endMinute && end > entry.startMinute)
                    }
                    function openDraft(y) {
                        // The first click beside an open draft only discards it — a tap must
                        // never silently move a half-written task to a new slot.
                        if (dayColumn.draftOpen) {
                            dayColumn.closeDraft()
                            return
                        }
                        const raw = Math.round(y / timeline.hourHeight * 12) * 5
                        if (raw >= 1440)   // the very edge — no room left for a plan
                            return
                        const start = planner.snapClockMinute(dayColumn.day, raw)
                        const span = Math.min(timeline.draftDefaultEstimate, 1440 - start)
                        if (span < 5 || !dayColumn.isFree(start, span))
                            return
                        draftField.clear()
                        dayColumn.draftMinute = start
                        dayColumn.draftSpan = span
                        dayColumn.draftOpen = true
                        Qt.callLater(() => draftField.forceActiveFocus())
                    }
                    function closeDraft() {
                        dayColumn.draftOpen = false
                        dayColumn.draftMinute = -1
                        dayColumn.draftSpan = 0
                    }
                    function saveDraft() {
                        const title = draftField.text.trim()
                        if (!title) {   // same feedback as the capture line's empty add
                            if (!Motion.reduceMotion)
                                draftShake.restart()
                            return
                        }
                        const clock = String(Math.floor(dayColumn.draftMinute / 60)).padStart(2, "0") + ":"
                            + String(dayColumn.draftMinute % 60).padStart(2, "0")
                        if (planner.saveTask(0, {title: title, day: dayColumn.day, clock: clock,
                                                 estimate: dayColumn.draftSpan, undo: true,
                                                 goal: timeline.shell.captureGoal ? timeline.shell.captureGoal() : 0}))
                            dayColumn.closeDraft()
                    }
                    readonly property var entries: {
                        if (!timeline.visible) return []
                        let tasks = planner.tasks
                        const clock = timeline.liveSecond
                        return planner.timeEntries(day).filter(entry => !entry.ended || entry.endMinute - entry.startMinute >= 1)
                    }
                    readonly property var plannedEntries: timeline.scheduled.filter(block => !block.done
                        && block.day === day)
                    // Issue #48: lane assignment over every block rendered in this column,
                    // planned and booked together — see timeline.layoutLanes.
                    readonly property var blockLanes: timeline.layoutLanes(dayColumn.plannedEntries,
                                                                           dayColumn.entries)
                    // A checked-off scheduled task shows its check on the session it booked, so
                    // the completion dot beside it would only repeat the same fact. Ordering and
                    // clustering live in timeline.completionGroups — see issue #107 there.
                    readonly property var completionMarkers: timeline.completionGroups(
                        timeline.completions.filter(task => task.day === day && task.minute !== undefined
                            && !timeline.bookedOn(day, task.taskId)))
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
                    // Issue #71: a single click on an empty slot drafts a task where the
                    // block will be. It replaces the old double-tap shortcut that created a
                    // 15-minute time entry — precise timed spans stay available by dragging
                    // the background (createDrag below), which is unchanged.
                    TapHandler {
                        enabled: timeline.editable && !createDrag.active
                        acceptedButtons: Qt.LeftButton
                        onTapped: function(eventPoint, button) { dayColumn.openDraft(eventPoint.position.y) }
                    }
                    DragHandler {
                        id: createDrag
                        enabled: timeline.editable && dayColumn.day <= planner.today
                        target: null
                        xAxis.enabled: false
                        property real pressY: 0
                        property real lastY: 0
                        readonly property int startMinute: dayColumn.minuteAt(Math.min(pressY, lastY))
                        readonly property int endMinute: dayColumn.minuteAt(Math.max(pressY, lastY))
                        readonly property int minutes: endMinute - startMinute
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
                    // Issue #71: the draft itself — a block-shaped card on the clicked slot
                    // with its title field inline. Enter writes it, Escape or losing focus
                    // (a click anywhere else) discards it without a write; an empty title
                    // shakes like the capture line's instead of saving nothing silently.
                    Rectangle {
                        id: draftBlock
                        objectName: "draftBlock"
                        visible: dayColumn.draftOpen
                        x: 3
                        width: dayColumn.width - 6
                        y: dayColumn.draftMinute / 60 * timeline.hourHeight
                        height: Math.max(timeline.labelMinHeight,
                                         dayColumn.draftSpan / 60 * timeline.hourHeight)
                        z: 6
                        radius: 3
                        color: Qt.alpha(timeline.shell.accent, Theme.dark ? 0.14 : 0.10)
                        border.color: timeline.shell.accent
                        transform: Translate { id: draftShakeShift }
                        SequentialAnimation {
                            id: draftShake
                            NumberAnimation { target: draftShakeShift; property: "x"; to: -4; duration: Motion.shake }
                            NumberAnimation { target: draftShakeShift; property: "x"; to: 4; duration: Motion.shake }
                            NumberAnimation { target: draftShakeShift; property: "x"; to: -4; duration: Motion.shake }
                            NumberAnimation { target: draftShakeShift; property: "x"; to: 4; duration: Motion.shake }
                            NumberAnimation { target: draftShakeShift; property: "x"; to: 0; duration: Motion.shake }
                        }
                        Label {
                            id: draftTime
                            x: 5
                            anchors.verticalCenter: parent.verticalCenter
                            width: implicitWidth
                            font.pixelSize: 10
                            font.features: ({ "tnum": 1 })
                            color: timeline.shell.muted
                            text: dayColumn.draftClock
                        }
                        TextField {
                            id: draftField
                            objectName: "draftField"
                            anchors.left: draftTime.right
                            anchors.right: parent.right
                            anchors.rightMargin: 4
                            anchors.verticalCenter: parent.verticalCenter
                            padding: 0
                            leftPadding: 5
                            color: timeline.shell.ink
                            font.pixelSize: 11
                            placeholderText: qsTr("Title…")
                            placeholderTextColor: timeline.shell.faint
                            selectByMouse: true
                            background: null
                            Accessible.name: qsTr("New task at %1").arg(dayColumn.draftClock)
                            onAccepted: dayColumn.saveDraft()
                            Keys.onEscapePressed: function(event) {
                                dayColumn.closeDraft()
                                event.accepted = true
                            }
                            onActiveFocusChanged: if (!activeFocus && dayColumn.draftOpen)
                                dayColumn.closeDraft()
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
                            readonly property bool resizing: plannedHandle.resizing
                            readonly property bool adjusting: moving || resizing
                            readonly property bool hovered: plannedHover.hovered || plannedHandle.hover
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
                            // Issue #48: side by side with genuinely overlapping blocks instead of
                            // under them, so no two label columns share their x.
                            readonly property var lane: dayColumn.blockLanes["p" + entry.taskId] || [0, 1]
                            x: timeline.laneX(lane[0], lane[1], dayColumn.width)
                            y: previewStart / 60 * timeline.hourHeight
                            z: adjusting ? 5 : hovered ? 2 : 0
                            width: timeline.laneWidth(lane[1], dayColumn.width)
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
                            BlockLabels {
                                card: planned
                                title: planned.entry.title
                                startMinute: planned.entry.startMinute
                                duration: planned.duration
                            }
                            HoverHandler { id: plannedHover }
                            TimelineTip {
                                visible: plannedHover.hovered && !planned.adjusting && !plannedHandle.hover
                                delay: 400
                                text: [planned.entry.title, planned.entry.goalTitle,
                                    timeline.timeRange(planned.entry.startMinute, planned.duration, true),
                                    planned.recurring ? qsTr("Change recurring times in the task")
                                        : planned.entry.endsNextDay ? qsTr("Ends after midnight") : ""]
                                    .filter(value => !!value).join("\n")
                            }
                            DragHandler {
                                id: plannedMove
                                enabled: planned.movable && (active || !plannedHandle.hover)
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
                            BlockResizeHandle {
                                id: plannedHandle
                                card: planned
                                onResized: delta => planned.resizeDelta = delta
                                onCommitted: cancelled => {
                                    const write = !cancelled && planned.resizeDelta
                                        && planned.resizedDuration !== Math.ceil(planned.duration)
                                    const taskId = planned.entry.taskId
                                    const minutes = planned.resizedDuration
                                    planned.resizeDelta = 0
                                    // Last statement: the write rebuilds this column from the updated
                                    // model, so nothing here may touch `planned` after it.
                                    if (write)
                                        timeline.changeEstimate(taskId, minutes)
                                }
                            }
                            AdjustingLabel {
                                card: planned
                                startMinute: planned.previewStart
                                duration: planned.previewDuration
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
                            readonly property bool resizing: sessionHandle.resizing
                            readonly property bool adjusting: moving || resizing
                            readonly property bool hovered: blockHover.hovered || sessionHandle.hover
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
                            // Issue #48: same lane layout as the planned delegate — see above.
                            readonly property var lane: dayColumn.blockLanes["s" + entry.id] || [0, 1]
                            x: timeline.laneX(lane[0], lane[1], dayColumn.width)
                            readonly property bool movable: timeline.editable && !!entry.ended && !entry.endsNextDay
                            y: previewStart / 60 * timeline.hourHeight
                            z: adjusting ? 5 : hovered ? 2 : 0
                            width: timeline.laneWidth(lane[1], dayColumn.width)
                            height: Math.max(adjusting ? 1 : 11, previewDuration / 60 * timeline.hourHeight)
                            radius: 3
                            transformOrigin: Item.Top
                            scale: 1
                            Component.onCompleted: if (!Motion.reduceMotion && !timeline.settled) blockIn.start()
                            NumberAnimation { id: blockIn; target: block; property: "scale"; from: 0.92; to: 1; duration: Motion.enter; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut }
                            // Issue #49: the goal-less fallbacks read as theme roles — never an
                            // inline hex, so a theme owns the block completely in both modes.
                            color: !entry.goal ? Theme.blockNeutral
                                : Theme.dark ? Theme.dangerSoft
                                : Qt.alpha(entry.goalColor || Theme.blockNeutral, 0.22)
                            border.color: entry.goalColor || Theme.blockNeutralBorder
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
                            BlockLabels {
                                card: block
                                title: block.entry.title
                                startMinute: block.entry.startMinute
                                duration: block.duration
                            }
                            HoverHandler { id: blockHover }
                            TimelineTip {
                                visible: blockHover.hovered && !block.adjusting && !sessionHandle.hover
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
                                enabled: block.movable && (active || !sessionHandle.hover)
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
                            BlockResizeHandle {
                                id: sessionHandle
                                card: block
                                onResized: delta => block.resizeDelta = delta
                                onCommitted: cancelled => {
                                    if (!cancelled && block.resizeDelta
                                        && block.resizedDuration !== Math.ceil(block.duration))
                                        timeline.changeEntry(block.entry, Math.floor(block.entry.startMinute),
                                                               block.resizedDuration)
                                    block.resizeDelta = 0
                                }
                            }
                            AdjustingLabel {
                                card: block
                                bounded: true
                                startMinute: block.previewStart
                                duration: block.previewDuration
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
