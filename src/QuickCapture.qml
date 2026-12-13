import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Shapes
import "GoalToken.mjs" as Token
import "DateToken.mjs" as Dates
import aion

Item {
    id: capture
    // Marks this row for Main's Tab shortcut (#31 B1): focus inside a capture keeps
    // Tab for chip-to-chip movement instead of switching pages.
    readonly property bool captureKeepsTabFocus: true
    required property string day
    // The planner is injected rather than read from the global context property, so tests
    // can stub it. It is deliberately *not* called `planner`: a binding written on an
    // instance (`QuickCapture { day: planner.today }`) resolves names in that instance's
    // own scope first, so a same-named property would shadow the context property there.
    required property var store
    property int goal: 0
    property bool compact: false
    // The Inbox capture always puts new entries on top and asks for the undo toast,
    // whatever the shared Top/Bottom device setting says (issue #21).
    property bool pinNewToTop: false
    property bool undoFeedback: false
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
        NumberAnimation { target: shakeShift; property: "x"; to: -4; duration: Motion.shake }
        NumberAnimation { target: shakeShift; property: "x"; to: 4; duration: Motion.shake }
        NumberAnimation { target: shakeShift; property: "x"; to: -4; duration: Motion.shake }
        NumberAnimation { target: shakeShift; property: "x"; to: 4; duration: Motion.shake }
        NumberAnimation { target: shakeShift; property: "x"; to: 0; duration: Motion.shake }
    }

    // --- Natural date/time detection (issue #26) ---------------------------------
    // Reference day for relative words ("morgen", "next friday"); empty disables
    // recognition entirely, which keeps token-free captures bit-identical to before.
    property string today: ""
    // Spans ("start:end" into the raw text) the user pulled back into the title
    // with Backspace or a chip's ×; reset on the next edit, like `dismissed`.
    property var dateExcluded: []
    readonly property var dateParse: Dates.parse(input.text, capture.today, capture.dateExcluded)
    // What the chips show: a parsed day, or today when only a clock was found —
    // exactly what save() will resolve (criterion 5 keeps preview and result equal).
    readonly property string previewDay: capture.dateParse.day !== "" ? capture.dateParse.day
        : (capture.dateParse.clock !== "" && capture.today !== "" ? capture.today : "")
    readonly property bool dayTokenExplicit: capture.dateParse.tokens.some(t => t.kind === "day")
    function excludeDateToken(kind) {
        const spans = capture.dateParse.tokens.filter(t => t.kind === kind)
            .map(t => t.start + ":" + t.end)
        if (!spans.length) return
        capture.dateExcluded = capture.dateExcluded.concat(spans)
        input.forceActiveFocus()
    }
    // Backspace at the end of a date word pulls that token back into the title
    // instead of deleting characters — one press per token. Returns whether the
    // key was consumed; the keystroke itself is covered by the regressions suite.
    function pullBackLastDateToken() {
        const tokens = capture.dateParse.tokens
        const last = tokens[tokens.length - 1]
        if (!last || capture.suggestions.length || input.selectedText
            || input.cursorPosition !== last.end) return false
        capture.dateExcluded = capture.dateExcluded.concat([last.start + ":" + last.end])
        return true
    }
    // Esc drops the detection (chips and marks) but keeps every character typed.
    function dropDateDetection() {
        const tokens = capture.dateParse.tokens
        if (!tokens.length) return false
        capture.dateExcluded = tokens.map(t => t.start + ":" + t.end)
        return true
    }
    // Chip label: a relative word when the day is near, the local weekday and
    // date otherwise. The stub planner in tests has no formatter; the raw ISO
    // day is a legible fallback there and never shows up with the real one.
    function dayChipLabel() {
        const key = Dates.relativeKey(capture.previewDay, capture.today)
        if (key === "today") return qsTr("Today")
        if (key === "tomorrow") return qsTr("Tomorrow")
        if (key === "overmorrow") return qsTr("Day after tomorrow")
        if (typeof store.localDayLabel === "function" && store.localeRevision !== undefined)
            return store.localDayLabel(store.localeRevision, capture.previewDay, "ddd d.M.")
        return capture.previewDay
    }

    property bool dismissed: false
    property int highlighted: 0
    // True while the arrow keys own the suggestion highlight. A pointer that merely rests
    // in the list — including one a scroll slides new rows under — must not paint a second
    // highlight or steal it back; real pointer motion hands control back (see
    // resumePointerControl).
    property bool keyboardDriven: false
    // Where the pointer last really moved, in scene coordinates. Qt re-delivers hover
    // events whenever a scroll slides new rows under a *resting* cursor — entered and
    // positionChanged both fire then, always at the pointer's own unchanged position
    // (measured on 6.8.2: 7 enters + 19 moves in one wheel gesture). So "the pointer
    // signalled" is no evidence of motion; only its scene position changing is. Rows
    // anchor it with mapToItem(null, mouseX, mouseY) — this Qt exposes neither
    // Item.mapToScene to QML nor a usable position on the event object — and the -1,-1
    // start matches no real in-window point. Coordinates are stored as plain reals.
    property real pointerSceneX: -1
    property real pointerSceneY: -1
    // Rows call this from entered *and* positionChanged with the event's scene position:
    // only a moved pointer resumes pointer control and lights its row at once; a pure
    // layout shift under a resting cursor takes nothing over. The comparison is not
    // exact: mapping local coordinates back to the scene through a fractional contentY
    // jitters by ~0.1px per event (measured), so a resting cursor would fail `===`.
    // Within half a pixel of the last real position is no motion; slower real motion
    // accumulates and crosses the threshold on a later event.
    function resumePointerControl(scenePos, row) {
        if (Math.abs(scenePos.x - pointerSceneX) < 0.5 &&
            Math.abs(scenePos.y - pointerSceneY) < 0.5)
            return
        pointerSceneX = scenePos.x
        pointerSceneY = scenePos.y
        keyboardDriven = false
        highlighted = row
    }
    property bool choosingGoal: false
    readonly property var tokenQuery: Token.query(input.text)
    readonly property var suggestions: tokenQuery === null || dismissed ? [] : Token.suggestions(store.goals, tokenQuery)
    function pick(goal) {
        if (choosingGoal) {
            const raw = input.text.slice(0, input.text.lastIndexOf("#")).trim()
            const when = Dates.parse(raw, capture.today, capture.dateExcluded)
            capture.save(when.title, goal.id, when)
            return
        }
        input.text = Token.complete(input.text, goal)
        dismissed = true
        highlighted = 0
        input.forceActiveFocus()
    }
    // `when` is the date parse of the text the title came from; save never
    // re-reads the field so pulled-back spans stay honoured. A clock only ever
    // travels with a day: a parsed one, the capture's own, or — for inbox-style
    // captures without a fixed day — today (issue #26 criterion 5).
    function save(title, goalId, when) {
        let day = when.day || capture.day
        if (!day && when.clock)
            day = capture.today
        const data = {title: title, day: day, goal: goalId,
                      first: capture.pinNewToTop || addFirst, undo: capture.undoFeedback}
        if (when.clock && day)
            data.clock = when.clock
        if (title && store.saveTask(0, data)) {
            choosingGoal = false
            dateExcluded = []
            input.clear()
        }
        input.forceActiveFocus()
    }
    function add(first) {
        // A pinned capture must not flip the shared Top/Bottom preference on its way in.
        if (!pinNewToTop && !shell.setTaskInsertion(first)) return
        if (!input.text.trim()) {
            if (!Motion.reduceMotion) shake.restart()
            input.forceActiveFocus()
            return
        }
        // Date words leave the title before the goal tag is resolved, so
        // "review next friday #team" still finds the goal (#26).
        const when = Dates.parse(input.text, capture.today, capture.dateExcluded)
        if (!when.title.trim()) {
            // Nothing but a date word — same feedback as an empty line.
            if (!Motion.reduceMotion) shake.restart()
            input.forceActiveFocus()
            return
        }
        const resolved = Token.resolve(when.title, store.goals, capture.goal)
        const title = resolved.title
        const taggedGoal = resolved.goal
        if (title && goalWork && !taggedGoal) {
            // Append to the raw text so date words and their chips survive the prompt.
            if (tokenQuery === null) input.text = input.text + " #"
            input.cursorPosition = input.length
            choosingGoal = true
            dismissed = false
            highlighted = 0
            input.forceActiveFocus()
            return
        }
        save(title, taggedGoal, when)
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
            strokeColor: Theme.borderInput
            fillColor: Theme.surface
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
            placeholderTextColor: Theme.placeholderText
            font.pixelSize: 13
            placeholderText: capture.hint
            Accessible.name: placeholderText
            // #31 B1: route Tab to the first visible chip button — with a clock-only line
            // the day × is hidden, so "first" must mean first *visible* (null keeps the
            // implicit chain while no chips are up).
            KeyNavigation.tab: dayChipRemove.visible ? dayChipRemove
                             : clockChipRemove.visible ? clockChipRemove : null
            onTextEdited: {
                if (capture.tokenQuery === null) capture.choosingGoal = false
                capture.dismissed = false
                capture.highlighted = 0
                capture.keyboardDriven = false
                capture.dateExcluded = []
            }
            onAccepted: {
                if (capture.suggestions.length) capture.pick(capture.suggestions[Math.min(capture.highlighted, capture.suggestions.length - 1)])
                else capture.add(capture.addFirst)
            }
            Keys.onPressed: event => {
                if (event.key === Qt.Key_Escape) {
                    // Esc steps back one layer at a time: menu, then date chips,
                    // then the field itself (#26 — dropping detection keeps the text).
                    if (suggestMenu.visible) capture.dismissed = true
                    else if (!capture.dropDateDetection()) focus = false
                    event.accepted = true
                    return
                }
                if (event.key === Qt.Key_Backspace) {
                    if (capture.pullBackLastDateToken()) event.accepted = true
                    return
                }
                if (!capture.suggestions.length) return
                if (event.key === Qt.Key_Down) { capture.keyboardDriven = true; capture.highlighted = Math.min(capture.suggestions.length - 1, capture.highlighted + 1); event.accepted = true }
                else if (event.key === Qt.Key_Up) { capture.keyboardDriven = true; capture.highlighted = Math.max(0, capture.highlighted - 1); event.accepted = true }
                else if (event.key === Qt.Key_Tab) { capture.pick(capture.suggestions[Math.min(capture.highlighted, capture.suggestions.length - 1)]); event.accepted = true }
            }

            // Soft marks behind date words showing what Enter will resolve; the
            // field itself keeps the raw text until then (#26).
            Repeater {
                model: capture.dateParse.tokens
                delegate: Item {
                    required property var modelData
                    objectName: "dateMark"
                    z: -1
                    // TextField exposes neither availableHeight nor contentX — reading them
                    // yields undefined and silently collapses the mark to (0,0). Short captures
                    // never scroll; when they do, hide the marks instead of misplacing them.
                    readonly property real innerWidth: input.width - input.leftPadding - input.rightPadding
                    visible: input.contentWidth <= innerWidth
                    x: input.leftPadding + preMark.width
                    y: input.topPadding + (input.height - input.topPadding - input.bottomPadding - preMark.height) / 2
                    width: fullMark.width - preMark.width
                    height: preMark.height
                    TextMetrics { id: preMark; font: input.font; text: input.text.slice(0, modelData.start) }
                    TextMetrics { id: fullMark; font: input.font; text: input.text.slice(0, modelData.end) }
                    Rectangle { anchors.fill: parent; radius: 3; color: Theme.accentSoft }
                }
            }
        }

        // Live preview chips: what Enter will schedule. A chip's × pulls the words
        // back into the title, exactly like Backspace at the word's end (#26).
        Row {
            objectName: "dateChips"
            visible: capture.previewDay !== "" || capture.dateParse.clock !== ""
            Layout.alignment: Qt.AlignVCenter
            spacing: 4

            Rectangle {
                objectName: "dayChip"
                visible: capture.previewDay !== ""
                height: 22
                radius: 5
                color: Theme.accentSoft
                Accessible.name: capture.dayChipLabel()
                width: dayChipRow.width + 12
                Row {
                    id: dayChipRow
                    anchors.centerIn: parent
                    spacing: 4
                    LineIcon { name: "calendar"; width: 10; height: 10; anchors.verticalCenter: parent.verticalCenter; ink: Theme.accent }
                    Text {
                        text: capture.dayChipLabel()
                        font.pixelSize: 11
                        color: Theme.accent
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Rectangle {
                        id: dayChipRemove
                        objectName: "dayChipRemove"
                        // The implicit today of a clock-only line has no words to pull back.
                        visible: capture.dayTokenExplicit
                        width: 14; height: 14
                        radius: 3
                        anchors.verticalCenter: parent.verticalCenter
                        color: dayChipRemoveArea.containsMouse || activeFocus ? Theme.controlHover : "transparent"
                        border.width: activeFocus ? 1 : 0
                        border.color: Theme.accent
                        activeFocusOnTab: true
                        // The hop is wired by hand so the order stays input → day × → clock ×
                        // regardless of tree layout churn (#31 B1); without a clock chip,
                        // null keeps the implicit chain.
                        KeyNavigation.tab: clockChipRemove.visible ? clockChipRemove : null
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("Keep as title text")
                        Keys.onSpacePressed: capture.excludeDateToken("day")
                        Keys.onReturnPressed: capture.excludeDateToken("day")
                        LineIcon { name: "close"; width: 8; height: 8; anchors.centerIn: parent; ink: Theme.accent }
                        MouseArea {
                            id: dayChipRemoveArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: capture.excludeDateToken("day")
                        }
                    }
                }
            }

            Rectangle {
                objectName: "clockChip"
                visible: capture.dateParse.clock !== ""
                height: 22
                radius: 5
                color: Theme.accentSoft
                Accessible.name: capture.dateParse.clock
                width: clockChipRow.width + 12
                Row {
                    id: clockChipRow
                    anchors.centerIn: parent
                    spacing: 4
                    LineIcon { name: "clock"; width: 10; height: 10; anchors.verticalCenter: parent.verticalCenter; ink: Theme.accent }
                    Text {
                        text: capture.dateParse.clock
                        font.pixelSize: 11
                        color: Theme.accent
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Rectangle {
                        id: clockChipRemove
                        objectName: "clockChipRemove"
                        width: 14; height: 14
                        radius: 3
                        anchors.verticalCenter: parent.verticalCenter
                        color: clockChipRemoveArea.containsMouse || activeFocus ? Theme.controlHover : "transparent"
                        border.width: activeFocus ? 1 : 0
                        border.color: Theme.accent
                        activeFocusOnTab: true
                        // Symmetric counterpart of dayChipRemove's KeyNavigation.tab (#31 B1);
                        // with the day button hidden, fall back to the implicit chain.
                        KeyNavigation.backtab: dayChipRemove.visible ? dayChipRemove : null
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("Keep as title text")
                        Keys.onSpacePressed: capture.excludeDateToken("clock")
                        Keys.onReturnPressed: capture.excludeDateToken("clock")
                        LineIcon { name: "close"; width: 8; height: 8; anchors.centerIn: parent; ink: Theme.accent }
                        MouseArea {
                            id: clockChipRemoveArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: capture.excludeDateToken("clock")
                        }
                    }
                }
            }
        }
        Rectangle {
            objectName: "insertionToggle"
            visible: !capture.pinNewToTop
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

    PlannerPopup {
        id: suggestMenu
        readonly property bool noActiveGoals: capture.choosingGoal && capture.tokenQuery === "" && !capture.suggestions.length
        parent: capture
        gap: 4
        matchWidth: true
        padding: 5
        visible: input.activeFocus && !capture.dismissed && (capture.suggestions.length > 0 || noActiveGoals)
        closePolicy: Popup.NoAutoClose
        focus: false
        contentItem: ColumnLayout {
            spacing: 0
            Label {
                visible: suggestMenu.noActiveGoals
                Layout.fillWidth: true
                padding: 8
                text: qsTr("No active goals — create one on the Goals screen.")
                color: Theme.textTertiary
                wrapMode: Text.WordWrap
            }
            ListView {
                id: suggestionList
                visible: count > 0
                Layout.fillWidth: true
                implicitHeight: Math.min(count, 8) * 32 + Math.max(0, Math.min(count, 8) - 1)
                clip: true
                spacing: 1
                model: capture.suggestions
                currentIndex: capture.highlighted
                onCurrentIndexChanged: if (currentIndex >= 0) positionViewAtIndex(currentIndex, ListView.Contain)
                ScrollBar.vertical: ScrollBar {}
                delegate: PlannerMenuItem {
                    required property var modelData
                    required property int index
                    label: modelData.title
                    dotColor: String(modelData.color || "#606067")
                    reserveCheckSlot: false
                    active: capture.highlighted === index
                    // One paint source. Hover only *moves* the shared highlight; the fill follows
                    // `active` alone — otherwise a row under a resting pointer keeps its hover fill
                    // while the arrow keys light another row, and two rows look selected at once.
                    // The gate covers ItemDelegate's own hover too: with desktop hover effects on
                    // it would paint that fill by itself, so the picker owns highlighting entirely.
                    // Both handlers funnel through capture.resumePointerControl: scrolling fires
                    // entered/positionChanged on the rows sliding under a resting cursor too, so
                    // only an actually moved pointer may take the highlight over from the keyboard.
                    delegateHoverEnabled: false
                    MouseArea {
                        anchors.fill: parent
                        acceptedButtons: Qt.NoButton
                        hoverEnabled: true
                        onEntered: capture.resumePointerControl(mapToItem(null, mouseX, mouseY), index)
                        onPositionChanged: capture.resumePointerControl(mapToItem(null, mouseX, mouseY), index)
                    }
                    Accessible.role: Accessible.ListItem
                    onClicked: capture.pick(modelData)
                }
            }
        }
    }
}
