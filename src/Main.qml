import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import aion

ApplicationWindow {
    id: window
    visible: true
    width: 1150
    height: 780
    minimumWidth: 560
    minimumHeight: 530
    title: "Aion"
    // Theme owns the dark/light decision. devicePreferences exposes no notify
    // signals, so push the stored appearance into it here.
    Binding { target: Theme; property: "appearance"; value: preferences.appearance }
    // Motion owns durations and reduced-motion fallbacks; fed the same way.
    Binding { target: Motion; property: "reduceMotion"; value: preferences.reduceMotion }
    readonly property bool dark: Theme.dark
    color: page === "focus" ? Theme.bgDeep : Theme.bg
    // Legacy aliases for screens still reading shell.<role>; remove next release.
    readonly property color ink: Theme.textPrimary
    readonly property color muted: Theme.textSecondary
    readonly property color edge: Theme.border
    readonly property color panel: Theme.surface
    readonly property color accent: Theme.accent
    readonly property color faint: Theme.textTertiary
    readonly property color danger: Theme.danger
    FontLoader { id: inter; source: "qrc:/fonts/InterVariable.ttf" }
    font.family: inter.status === FontLoader.Ready ? inter.name : "sans-serif"
    font.pixelSize: Math.round(14 * preferences.interfaceSize / 100)
    palette.window: Theme.bg
    palette.windowText: ink
    palette.text: ink
    palette.base: panel
    palette.alternateBase: Theme.surfaceRaised
    palette.button: Theme.controlFill
    palette.buttonText: ink
    palette.mid: edge
    palette.midlight: muted
    palette.highlight: accent
    palette.highlightedText: Theme.accentInk
    property string page: devicePreferences.value("startPage", "home")
    property var releaseUpdates: null
    // Issue #88: main.cpp hands over the desktop notification channel and the
    // autostart entry. Both are optional — a QML-only load (tests) leaves them
    // null, and the settings section then says nothing rather than failing.
    property var notificationChannel: null
    property var autostartEntry: null
    // Issue #92: the bundled release notes (src/changelog.json through src/changelog.h).
    // Optional like the others — a QML-only load without it stays silent.
    property var changelog: null
    function openUpdate() {
        if (!releaseUpdates.canInstall || !releaseUpdates.installUpdate())
            navigate("settings")
    }
    property bool restartingForUpdate: false
    readonly property bool restartReady: releaseUpdates?.status === "installed" && !hasFocus && keysFree
    onRestartReadyChanged: if (restartReady) Qt.callLater(window.restartAfterUpdate)
    function restartAfterUpdate() {
        if (!restartReady || restartingForUpdate) return
        restartingForUpdate = true
        if (focusTimer.visible) restoreMainWindow()
        window.close()
    }
    // Backup restore reuses the update restart path: closing with this flag
    // set makes main.cpp relaunch after releasing the lock.
    Connections {
        target: planner
        function onRestartRequested() {
            if (window.restartingForUpdate) return
            window.restartingForUpdate = true
            if (focusTimer.visible) restoreMainWindow()
            window.close()
        }
    }
    property var restoreNotice: planner.takeRestoreNotice()
    readonly property string restoreNoticeText: restoreNotice && restoreNotice.label
        ? qsTr("Restored from %1 — the previous state is kept as a backup.").arg(restoreNotice.label) : ""
    function dismissRestoreNotice() { restoreNotice = ({}) }
    Rectangle {
        visible: window.restoreNoticeText.length > 0
        anchors.top: parent.top
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.topMargin: 14
        z: 8
        radius: 10
        color: window.panel
        border.color: window.edge
        width: restoreNoticeRow.implicitWidth + 26
        height: restoreNoticeRow.implicitHeight + 14
        RowLayout {
            id: restoreNoticeRow
            anchors.centerIn: parent
            spacing: 10
            Label {
                text: window.restoreNoticeText
                color: window.ink
                font.pixelSize: 13
            }
            PlannerButton {
                text: qsTr("Dismiss")
                quiet: true
                onClicked: window.dismissRestoreNotice()
            }
        }
    }
    property var celebration: null
    function celebrate(goalId) {
        const goal = planner.goals.find(item => item.id === goalId)
        if (!goal) return
        celebration = { title: goal.title, color: String(goal.color), seconds: goal.seconds }
        completedGoals = false
        navigate("goals")
    }
    readonly property bool headerScrolls: !["plan", "calendar", "focus"].includes(page)
    readonly property bool updateAvailable: !!releaseUpdates?.availableTag && (releaseUpdates.securityUpdate
        || releaseUpdates.availableTag !== preferences.skippedUpdate)
    readonly property bool compactNavigation: width < (updateAvailable ? 900 : 768)
    readonly property bool compactSearch: width < (updateAvailable ? 1120 : 1024)
    readonly property bool stackedHome: width < 1024
    // Legacy alias; Motion.reduceMotion is the source of truth. Remove next release.
    readonly property bool reduceMotion: Motion.reduceMotion
    readonly property bool namedColors: preferences.namedColors
    readonly property bool addFirst: preferences.addFirst
    readonly property int planColumnWidth: preferences.columnWidth >= 160 && preferences.columnWidth <= 360 ? preferences.columnWidth : 210
    readonly property int weeklyTarget: preferences.weeklyHours
    property bool showOther: true
    property var goalCaptureField
    property string calendarDay: planner.weekStart(planner.today)
    property string reviewWeek: planner.weekStart(planner.today)
    property int goalFilter: 0
    property bool completedGoals: false
    property bool closingConfirmed: false
    property var visibleGoals: []
    readonly property bool taskScopeOpen: taskScopeDialog.visible
    readonly property Item popupOverlay: Overlay.overlay
    property double secondsNow: Date.now() / 1000
    readonly property var active: planner.active
    readonly property bool hasFocus: !!active.task
    // Focus intervals (issue #74): {} when no run is active, otherwise the
    // engine's state — phase, remaining seconds, cycle dots and booked time.
    readonly property var intervalRun: planner.focusIntervals
    readonly property bool inIntervals: !!intervalRun.active
    readonly property bool workingInterval: inIntervals && intervalRun.phase === "work" && !intervalRun.pendingNext
    // Last phase the interface has already reacted to, so attention is raised
    // once per turn rather than on every state write.
    property string intervalStamp: ""
    readonly property var focusCandidate: {
        const open = planner.tasks.filter(task => !task.done && task.day === planner.today)
        return open.find(task => task.goal > 0) || open[0] || ({})
    }
    readonly property bool tasksToday: planner.tasks.some(task => task.day === planner.today)
    readonly property var timerTask: allTasks.find(task => task.id === (active.task || planner.focusTask)) || ({})
    readonly property var focusedTask: timerTask.id ? timerTask : focusCandidate
    property string previousPage: "home"
    readonly property var menu: [
        {page: "home", label: qsTr("Home")},
        {page: "backlog", label: qsTr("Inbox")},
        {page: "plan", label: qsTr("Plan")},
        {page: "calendar", label: qsTr("Calendar")},
        {page: "goals", label: qsTr("Goals")},
        {page: "focus", label: qsTr("Focus")},
        {page: "review", label: qsTr("Weekly review")},
        {page: "settings", label: qsTr("Settings")}
    ]
    readonly property var allTasks: planner.tasks
    // Everything without a day is waiting in the Inbox; the nav badge counts exactly
    // those. Issue #90: step rows are plan-less children that render inside their
    // parent's card — they never appear as their own row or badge entry on any page.
    readonly property int inboxCount: allTasks.filter(task => !task.day && !task.parent).length
    readonly property string inboxBadgeText: inboxCount === 0 ? "" : (inboxCount > 99 ? qsTr("99+") : String(inboxCount))
    readonly property real todaySeconds: {
        if (page !== "home") return 0
        const tasks = allTasks
        const now = hasFocus ? secondsNow : 0
        const zone = planner.displayTimeZone
        return planner.timeEntries(planner.today).reduce((sum, entry) => sum + entry.seconds, 0)
    }
    readonly property real weekGoalSeconds: {
        if (page !== "home" && page !== "calendar") return 0
        let tasks = allTasks
        let now = hasFocus ? secondsNow : 0
        const date = page === "calendar" ? calendarDay : planner.weekStart(planner.today)
        return planner.review(date).reduce((sum, item) => sum + (item.goal ? item.seconds : 0), 0)
    }
    readonly property var shownTasks: allTasks.filter(task => {
        if (task.parent) return false   // issue #90: step rows live inside the parent card
        if (page === "backlog") return !task.day
        if (page === "goals") return task.goal === goalFilter
        return includesTask(task) &&
            (task.day === planner.today || (!!task.day && task.day < planner.today && !task.done && !task.repeat))
    })

    // Issue #82: overdue recognition. planner.isOverdue is the single predicate —
    // open, dated before today, not a live series occurrence (a detached one has
    // repeat 0 and counts). The Home line names the count and the oldest day as
    // text; clicking it scrolls to that card. Sorting pushes overdue cards to the
    // front of their section, keeping the stored order within both groups.
    readonly property var overdueTasks: allTasks.filter(task => planner.isOverdue(task))
    readonly property int overdueCount: overdueTasks.length
    // Issue #107: one deterministic pick behind both the day named in the line's text and the
    // card it jumps to, so the two can no longer disagree. Sorting by day alone left every task
    // of the oldest day equal, and QML's Array.sort does not keep input order for ties — the
    // jump landed on an arbitrary one of them, possibly another one after a restart. Task id
    // closes the comparator, the pattern TaskCard.qml already uses for its steps; the list comes
    // in as an argument so a permuted array can be tested against a fixed answer.
    function oldestOverdueTask(tasks) {
        return tasks.slice().sort((a, b) => a.day.localeCompare(b.day) || a.id - b.id)[0] || null
    }
    readonly property string overdueSinceDay: {
        const oldest = oldestOverdueTask(overdueTasks)
        return oldest ? oldest.day : ""
    }
    // Cards register themselves so the jump line can find the real delegate item.
    property var cardItems: ({})
    function registerCard(id, item) { cardItems[id] = item }
    function unregisterCard(id, item) { if (cardItems[id] === item) delete cardItems[id] }
    function overdueRank(task) { return planner.isOverdue(task) ? 0 : 1 }
    function scrollToOverdue() {
        const oldest = oldestOverdueTask(overdueTasks)
        if (!oldest) return
        const item = cardItems[oldest.id]
        if (!item || !item.visible) return
        scroll.contentItem.contentY = Math.max(0, item.mapToItem(scroll.contentItem, 0, 0).y - 12)
    }

    // The week-carry question: open tasks dated before this Monday. Reading the
    // list depends on planner.tasks so a move or undo retires the hint at once.
    readonly property string currentWeekStart: planner.weekStart(planner.today)
    // The list itself is refreshed from planner.changed — an invokable alone has
    // no binding dependencies, so a plain expression would go stale after a move.
    property var weekCarryIds: []
    function refreshWeekCarry() { weekCarryIds = planner.openTaskIdsBefore(currentWeekStart) }
    onCurrentWeekStartChanged: refreshWeekCarry()
    Connections {
        target: planner
        function onChanged() { window.refreshWeekCarry() }
    }
    // "Nicht mehr fragen" is a device preference, not schema — no table for it.
    property bool askWeekCarry: devicePreferences.value("askWeekCarry", true)
    // The question is asked on the first start of a new week and stays answered
    // for the rest of it. Visibility therefore reads the value as it stood at
    // launch — stamping while shown must not hide the banner mid-session.
    readonly property string seenWeekAtLaunch: devicePreferences.value("seenWeek", "")
    readonly property bool weekHintVisible: page === "home" && askWeekCarry
        && currentWeekStart !== seenWeekAtLaunch && weekCarryIds.length > 0
    // Showing the hint marks this week as asked — device preference only, the
    // schema stays at version 8.
    onWeekHintVisibleChanged: if (weekHintVisible) {
        devicePreferences.save("seenWeek", currentWeekStart)
    }

    // Issue #92: the one-shot update notes. Read as it stood at launch, same rule
    // as seenWeek above — stamping while the modal is shown must not dismiss it.
    readonly property string changelogSeenAtLaunch: window.changelog
        ? devicePreferences.value("lastSeenChangelog", "") : ""

    // Notes show only for a real update: a recorded version that differs from this
    // one, and an entry that exists for it. A first install stays silent but stamps
    // the marker, so the change out of it is recognised as an update.
    function checkUpdateNotes() {
        if (!window.changelog) return
        const version = Qt.application.version
        if (!version) return
        const seen = window.changelogSeenAtLaunch
        if (seen === version) return
        if (!seen) { devicePreferences.save("lastSeenChangelog", version); return }
        const entry = window.changelog.entryFor(version, preferences.language)
        devicePreferences.save("lastSeenChangelog", version)
        if (entry) updateNotes.show(entry)
    }

    QtObject {
        id: preferences
        property int weeklyHours: devicePreferences.value("weeklyHours", 20)
        property int timerCloseAction: devicePreferences.value("timerCloseAction", 0)
        property bool decimalDuration: devicePreferences.value("decimalDuration", true)
        property int appearance: devicePreferences.value("appearance", 0)
        property bool time24: devicePreferences.value("time24", true)
        property string displayZone: devicePreferences.value("displayZone", "")
        property bool reduceMotion: devicePreferences.value("reduceMotion", false)
        property bool namedColors: devicePreferences.value("namedColors", false)
        property string language: devicePreferences.value("language", "en")
        property bool addFirst: devicePreferences.value("addFirst", false)
        // Issue #88: the three notification switches. All default to on, so the
        // reminders work before anyone looks for them in Settings.
        property bool notifications: devicePreferences.value("notifications", true)
        property bool startReminder: devicePreferences.value("startReminder", true)
        property bool focusWarning: devicePreferences.value("focusWarning", true)
        // Which screen greets you on start: "home" or the Inbox ("backlog").
        property string startPage: devicePreferences.value("startPage", "home")
        property bool experimentalUpdates: devicePreferences.value("experimentalUpdates", false)
        property string skippedUpdate: devicePreferences.value("skippedUpdate", "")
        onLanguageChanged: { localizer.setLanguage(language); planner.refresh() }
        property int interfaceSize: devicePreferences.value("interfaceSize", 100)
        onDisplayZoneChanged: planner.setDisplayTimeZone(displayZone)
        property int columnWidth: devicePreferences.value("columnWidth", 210)
        property string error: ""
        onAppearanceChanged: applyAppearance()
        function applyAppearance() {
            Qt.styleHints.colorScheme = appearance === 2 ? Qt.ColorScheme.Unknown
                : appearance === 0 ? Qt.ColorScheme.Dark : Qt.ColorScheme.Light
        }
        function save(key, value) {
            error = ""
            if (key !== "language" && preferences[key] === value) return true
            if (!devicePreferences.save(key, value)) {
                error = qsTr("Could not save the preference. Your previous choice is still active.")
                return false
            }
            preferences[key] = value
            return true
        }
    }

    onClosing: close => {
        if (!hasFocus || closingConfirmed || preferences.timerCloseAction === 1) return
        close.accepted = preferences.timerCloseAction === 2 && planner.stopCurrentFocus(active.sessionId)
        if (!close.accepted && !runningOnClose.visible)
            runningOnClose.open()
    }

    Component.onCompleted: {
        preferences.applyAppearance()
        localizer.setLanguage(preferences.language)
        planner.refresh()
        planner.setDisplayTimeZone(preferences.displayZone)
        planner.scheduleRepeats(planner.shiftDay(planner.today, 14))
        refreshWeekCarry()
        window.releaseUpdates?.check(preferences.experimentalUpdates)
        checkUpdateNotes()
    }
    Timer {
        interval: 24 * 60 * 60 * 1000
        repeat: true
        running: !!window.releaseUpdates
        onTriggered: window.releaseUpdates.check(preferences.experimentalUpdates)
    }
    Connections {
        target: planner
        function onDayChanged() {
            planner.scheduleRepeats(planner.shiftDay(planner.today, 14))
        }
    }

    function includesTask(task) {
        if (visibleGoals.length) return visibleGoals.includes(task.goal)
        return !!task.goal || showOther
    }

    function toggleGoalFilter(ids) {
        visibleGoals = ids.every(id => visibleGoals.includes(id))
            ? visibleGoals.filter(id => !ids.includes(id))
            : [...new Set(visibleGoals.concat(ids))]
    }

    function askTaskEdit(task, apply, cancel) {
        if (!task.repeat && !task.previous) return apply(0)
        planner.clearError()
        taskScopeDialog.availability = planner.taskEditScopes(task.id)
        taskScopeDialog.apply = apply
        taskScopeDialog.cancel = cancel || null
        taskScopeDialog.open()
        return false
    }

    function assignTaskGoal(task, goal, afterSave) {
        if ((task.goal || 0) === goal) return
        askTaskEdit(task, scope => {
            if (!planner.updateTaskDetails(task.id, {goal}, scope)) return false
            if (afterSave) afterSave()
            return true
        })
    }

    function renameTask(task, title) {
        askTaskEdit(task, scope => planner.updateTaskDetails(task.id, {title}, scope))
    }

    function captureGoal() {
        if (page === "goals") return goalFilter
        return (page === "home" || page === "plan") && visibleGoals.length === 1 ? visibleGoals[0] : 0
    }

    function navigate(destination) {
        if (destination === "plan" && page !== "plan" && !openedPlan) {
            openedPlan = true
            jumpToToday.restart()
        }
        if (destination === "focus" && page !== "focus") previousPage = page
        if (destination !== page) clearSelection() // issue #77: selections belong to one page
        page = destination
        content.forceActiveFocus()
    }

    // Channel command `show task <id>` (issue #79): open the editor for one
    // known task. False lets the channel answer with an error instead of a
    // silent no-op.
    function revealTask(id) {
        const tasks = planner.tasks
        for (let i = 0; i < tasks.length; ++i) {
            if (tasks[i].id === id) {
                taskEditor.showTask(tasks[i], "")
                return true
            }
        }
        return false
    }
    property bool openedPlan: false

    function newTask() {
        taskEditor.showTask({goal: captureGoal(), first: addFirst},
                            page === "plan" ? weekBoard.centerDay : page === "home" ? planner.today : "")
    }

    function setTaskInsertion(first) { return preferences.save("addFirst", first) }

    // Triage from the Inbox: "Today" or "Tomorrow" puts a date on an undated task. The day
    // comes from planner.today at click time, so a click just after midnight moves it to the
    // new day; moveTask already offers "Moved to …" in the undo toast.
    function triageTask(id, daysAhead) {
        return planner.moveTask(id, planner.shiftDay(planner.today, daysAhead))
    }

    function completeFocused() {
        // In an interval run the task is completed through Stop: the part of the
        // interval already worked gets booked and nothing stays waiting (issue #74).
        if (inIntervals) planner.stopFocus(true)
        else if (focusedTask.id) planner.setDone(focusedTask.id, true)
    }

    function startTask(id) {
        const run = planner.focusIntervals
        if (run.active && run.taskId === id) {
            // A run owns this task: play resumes a paused interval or ends a break.
            if (planner.startFocus(id))
                navigate("focus")
            return
        }
        // Only an open task gets the mode dialog; anything else falls through to
        // startFocus so it reports the usual "choose an open task" refusal.
        if (!planner.canFocusTask(id)) {
            planner.startFocus(id)
            return
        }
        focusModeDialog.taskId = id
        focusModeDialog.open()
    }

    // Pausing inside an interval keeps the rest of that phase; the free timer
    // still stops outright, exactly as it did before intervals existed.
    function pauseFocused() {
        if (inIntervals && intervalRun.sessionId)
            planner.stopCurrentFocus(intervalRun.sessionId)
        else
            planner.stopFocus(false)
    }

    function intervalClock(seconds) {
        const left = Math.max(0, Math.round(seconds))
        const minutes = Math.floor(left / 60)
        const rest = left % 60
        return minutes + ":" + (rest < 10 ? "0" + rest : "" + rest)
    }

    function intervalPhaseLabel() {
        if (!inIntervals)
            return ""
        // While a phase is waiting to be answered, name what would come next.
        switch (intervalRun.pendingNext || intervalRun.phase) {
        case "shortBreak": return qsTr("SHORT BREAK")
        case "longBreak": return qsTr("LONG BREAK")
        default: return qsTr("INTERVAL")
        }
    }

    // Attention for a phase change without desktop notifications (Idee 002):
    // bring the window forward, the same way the tray icon already does.
    function raiseForInterval() {
        if (focusTimer.visible) {
            focusTimer.raise()
            focusTimer.requestActivate()
            return
        }
        if (!visible || visibility === Window.Minimized)
            restoreMainWindow()
        else
            requestActivate()
    }

    function showFocusTimer() {
        navigate("focus")
        focusTimer.show()
        window.hide()
    }

    function restoreMainWindow() {
        if (visibility === Window.Minimized)
            showNormal()
        else
            show()
        raise()
        requestActivate()
        focusTimer.hide()
    }

    FocusTimer {
        id: focusTimer
        transientParent: null
        palette: window.palette
        font: window.font
        task: window.timerTask
        sessionId: window.active.sessionId || 0
        elapsed: visible && task.id ? window.taskElapsed(task) : ""
        intervalText: visible && task.id && window.inIntervals ? window.intervalClock(window.intervalRun.remaining) : ""
        phaseLabel: visible && task.id && window.inIntervals ? window.intervalPhaseLabel() : ""
        onRestoreRequested: window.restoreMainWindow()
    }

    function timeLabel(seconds) {
        const minutes = Math.floor(seconds / 60)
        if (minutes === 0 && seconds > 0) return qsTr("<1 min")
        if (minutes < 60) return qsTr("%1 min").arg(minutes)
        if (preferences.decimalDuration)
            return qsTr("%1 h").arg((Math.round(seconds / 360) / 10).toLocaleString(Qt.locale(), "f", 1))
        return qsTr("%1 h %2 min").arg(Math.floor(minutes / 60)).arg(minutes % 60)
    }

    function hourLabel(hour, minute) {
        const minutes = ":" + String(minute ?? 0).padStart(2, "0")
        if (preferences.time24) return hour + minutes
        const clock = (hour % 12 || 12) + (minute === undefined ? "" : minutes)
        return qsTr("%1 %2").arg(clock).arg(hour < 12 ? qsTr("AM") : qsTr("PM"))
    }

    function toggleTheme() {
        preferences.save("appearance", dark ? 1 : 0)
    }

    function clockHours(seconds) {
        const hours = Math.round(seconds / 360) / 10
        return qsTr("%1h").arg(hours.toLocaleString(Qt.locale(), "f", hours % 1 ? 1 : 0))
    }

    function taskElapsed(task) {
        const runningSeconds = hasFocus && active.task === task.id
            ? Math.max(0, Math.floor(secondsNow - active.started)) : 0
        const seconds = (task.seconds || 0) + runningSeconds
        const minutes = Math.floor(seconds / 60)
        const tail = String(seconds % 60).padStart(2, "0")
        return minutes < 60 ? minutes + ":" + tail
            : Math.floor(minutes / 60) + ":" + String(minutes % 60).padStart(2, "0") + ":" + tail
    }

    Timer {
        interval: window.hasFocus ? 500 : 15000
        repeat: true
        running: true
        triggeredOnStart: true
        onTriggered: window.secondsNow = Date.now() / 1000
    }
    Timer {
        id: jumpToToday
        interval: 60
        onTriggered: if (window.page === "plan") weekBoard.reveal(planner.today)
    }

    PlannerPopup {
        id: goalFilters
        // Test hooks (#55): a focused menu's painting is guarded against the real call site.
        objectName: "goalFiltersPopup"
        alignRight: true
        gap: 6
        width: 224
        returnFocusOnClose: true
        onOpened: goalFilterList.forceActiveFocus()
        contentItem: ListView {
            id: goalFilterList
            clip: true
            spacing: 0
            implicitHeight: contentHeight
            ScrollBar.vertical: ScrollBar {}
            model: {
                const rows = [{ text: qsTr("All goals"), iconName: "filter", ids: [], clear: true,
                                checked: window.visibleGoals.length === 0 },
                              { sep: true }]
                const goals = planner.goals.filter(goal => !goal.archived)
                if (!window.namedColors) {
                    for (const goal of goals)
                        rows.push({ text: goal.title, dot: String(goal.color), ids: [goal.id],
                                    checked: window.visibleGoals.includes(goal.id) })
                    return rows
                }
                const groups = new Map()
                for (const goal of goals) {
                    const key = String(goal.color).toLowerCase()
                    if (!groups.has(key)) groups.set(key, [])
                    groups.get(key).push(goal)
                }
                for (const [key, list] of groups) {
                    const ids = list.map(goal => goal.id)
                    rows.push({ text: planner.colorTags[key] || qsTr("Unnamed color"), dot: key, ids: ids,
                                checked: ids.every(id => window.visibleGoals.includes(id)) })
                    for (const goal of list)
                        rows.push({ text: goal.title, dot: String(goal.color), ids: [goal.id],
                                    checked: window.visibleGoals.includes(goal.id) })
                }
                return rows
            }
            Keys.onReturnPressed: if (currentItem) currentItem.clicked()
            Keys.onSpacePressed: if (currentItem) currentItem.clicked()
            delegate: Loader {
                id: filterDelegate
                required property var modelData
                width: goalFilterList.width
                height: item ? item.implicitHeight : 0
                sourceComponent: modelData.sep ? separatorComp : filterRowComp
                Component {
                    id: filterRowComp
                    PlannerMenuItem {
                        // Inside a Loader the attached ListView.view is unreliable; size to the delegate.
                        width: filterDelegate.width
                        label: filterDelegate.modelData.text
                        iconName: filterDelegate.modelData.iconName ?? ""
                        dotColor: filterDelegate.modelData.dot ?? "transparent"
                        selected: filterDelegate.modelData.checked
                        onClicked: {
                            if (filterDelegate.modelData.clear) window.visibleGoals = []
                            else window.toggleGoalFilter(filterDelegate.modelData.ids)
                        }
                    }
                }
                Component {
                    id: separatorComp
                    Rectangle {
                        implicitWidth: goalFilterList.width
                        implicitHeight: 9
                        color: "transparent"
                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            height: 1
                            color: Theme.menuDivider
                        }
                    }
                }
            }
        }
    }

    Shortcut {
        sequences: [StandardKey.Undo]
        enabled: planner.canUndo && !taskEditor.visible && !timeEditor.visible
            && !goalEditor.visible && !commands.visible && !(window.activeFocusItem instanceof TextInput)
        onActivated: if (planner.undo()) undoToast.visible = false
    }
    Shortcut { sequence: "Ctrl+K"; onActivated: commands.open() }
    Shortcut { sequence: "Ctrl+,"; onActivated: window.navigate("settings") }
    Shortcut { sequence: "?"; enabled: window.keysFree; onActivated: shortcuts.open() }
    Shortcut { sequence: "V"; enabled: ["home", "plan"].includes(window.page) && window.keysFree; onActivated: window.showOther = !window.showOther }
    Shortcut { sequence: "Ctrl+N"; onActivated: window.newTask() }
    Shortcut {
        sequence: "N"
        enabled: window.keysFree
        onActivated: {
            if (window.page === "home" && window.goalCaptureField)
                window.goalCaptureField.forceActiveFocus()
            else window.newTask()
        }
    }
    Shortcut { sequence: "H"; enabled: window.keysFree; onActivated: window.navigate("home") }
    Shortcut { sequence: "I"; enabled: window.keysFree; onActivated: window.navigate("backlog") }
    Shortcut { sequence: "P"; enabled: window.keysFree; onActivated: window.navigate("plan") }
    Shortcut { sequence: "C"; enabled: window.keysFree; onActivated: window.navigate("calendar") }
    Shortcut { sequence: "G"; enabled: window.keysFree; onActivated: window.navigate("goals") }
    Shortcut { sequence: "R"; enabled: window.keysFree; onActivated: window.navigate("review") }
    Shortcut { sequence: "F"; enabled: window.hoverKeys; onActivated: window.startTask(window.hoveredItem.id) }
    Shortcut {
        sequence: "F"
        enabled: !window.hoverKeys && window.keysFree
        onActivated: window.navigate("focus")
    }
    property int hoveredTask: 0
    readonly property var hoveredItem: hoveredTask ? planner.tasks.find(task => task.id === hoveredTask) : undefined
    readonly property bool hoverKeys: keysFree && !!hoveredItem && page !== "focus"
    readonly property bool keysFree: !taskEditor.visible && !taskEditor.deleting && !timeEditor.visible
        && !goalEditor.visible && !taskScopeDialog.visible && !commands.visible
        && !runningOnClose.visible && !homeMove.visible && !assignGoal.visible && !recurringOrder.visible
        && !focusModeDialog.visible && !focusAskDialog.visible && !bulkMove.visible
        && !(window.activeFocusItem instanceof TextInput)
        && !(window.activeFocusItem instanceof TextEdit)

    // Issue #77: TapHandler signal arguments carry no keyboard modifiers in this Qt build,
    // so a Shift+click is recognised by which handler fires first: selectTap on the card
    // runs before its edit tap within the same release and sets this flag for that one
    // click (Qt.callLater clears it again once the event has been fully delivered).
    property bool shiftTapPending: false
    function handleShiftSelect(id) {
        shiftTapPending = true
        toggleSelect(id)
        Qt.callLater(() => shiftTapPending = false)
    }

    // ---- Multi-select and bulk actions (issue #77) ---------------------------------
    // A selection exists only on the two card pages; every bulk call bundles its
    // single operations into one undo entry in the planner. With an empty selection
    // all hover keys behave exactly as before — these additions never change that path.
    property var selectedIds: []
    readonly property int selectionCount: selectedIds.length
    property int selectionAnchor: 0
    property int selectionCursor: 0
    function isSelected(id) { return selectedIds.indexOf(id) >= 0 }
    function toggleSelect(id) {
        const next = selectedIds.slice()
        const at = next.indexOf(id)
        if (at >= 0) next.splice(at, 1)
        else next.push(id)
        selectionAnchor = id
        selectionCursor = id
        selectedIds = next
        // Keys must reach the selection, not a capture field that still holds focus.
        content.forceActiveFocus()
    }
    function setSelection(ids) {
        selectedIds = ids.slice()
        if (ids.length) selectionCursor = ids[ids.length - 1]
    }
    function clearSelection() {
        if (!selectedIds.length) return
        selectedIds = []
        selectionAnchor = 0
        selectionCursor = 0
    }
    // The ordered ids a Shift+arrow can walk: the Inbox list, or the hovered card's
    // day column on the plan board — goal group first, exactly as the board shows it.
    readonly property var selectionContext: {
        if (page === "backlog") return shownTasks.map(task => task.id)
        if (page === "plan" && !!hoveredItem && !!hoveredItem.day) {
            const day = hoveredItem.day
            const dayTasks = allTasks.filter(task => task.day === day
                && (day >= planner.today || task.done || !task.repeat) && includesTask(task))
            return dayTasks.filter(task => !!task.goal).concat(dayTasks.filter(task => !task.goal))
                .map(task => task.id)
        }
        return []
    }
    // Extend or shrink the selection one item at a time, anchored on its far end. With no
    // selection yet it starts from the hovered card.
    function extendSelection(delta) {
        const ctx = selectionContext
        if (!ctx.length) return
        let ids = selectedIds.slice()
        let anchor = -1
        let cursor = -1
        if (ids.length) {
            anchor = selectedIds.indexOf(selectionAnchor) >= 0 && ctx.indexOf(selectionAnchor) >= 0
                ? selectionAnchor : -1
            if (anchor < 0)
                for (let i = selectedIds.length - 1; i >= 0; --i)
                    if (ctx.indexOf(selectedIds[i]) >= 0) { anchor = selectedIds[i]; break }
            cursor = ctx.indexOf(selectionCursor) >= 0 && selectedIds.indexOf(selectionCursor) >= 0
                ? selectionCursor : anchor
        } else {
            if (ctx.indexOf(hoveredTask) < 0) return
            anchor = hoveredTask
            ids = [anchor]
            cursor = anchor
        }
        if (anchor < 0 || cursor < 0) return
        const nextIndex = Math.max(0, Math.min(ctx.length - 1, ctx.indexOf(cursor) + delta))
        const a = ctx.indexOf(anchor), b = nextIndex
        setSelection(ctx.slice(Math.min(a, b), Math.max(a, b) + 1))
        selectionAnchor = anchor
    }
    // A selected task that stopped existing (undo of an add, or any delete) drops the
    // whole selection — acting on half-lost ids would be worse than starting over.
    function pruneSelection() {
        if (!selectedIds.length) return
        const alive = new Set(allTasks.map(task => task.id))
        if (selectedIds.some(id => !alive.has(id))) clearSelection()
    }
    Connections {
        target: planner
        function onChanged() { window.pruneSelection() }
    }
    // True while the focused item lives inside a QuickCapture row (its field or the
    // insertion toggle); those keep Tab for moving focus, even though the toggle is
    // not a text edit (#31 B1; the date chips it also covered are gone, #42).
    readonly property bool focusInsideCapture: {
        // In QML an Item's `parent` is its visual parent, which is the chain that
        // actually reaches the QuickCapture root (`parentItem` is not exposed here).
        for (var it = window.activeFocusItem; it; it = it.parent)
            if (it.captureKeepsTabFocus) return true
        return false
    }
    Shortcut { sequence: "X"; enabled: window.hoverKeys && window.selectionCount === 0; onActivated: planner.setDone(window.hoveredItem.id, !window.hoveredItem.done) }
    // Issue #77: with an active selection these act on every selected task at once.
    Shortcut { sequence: "X"; enabled: window.keysFree && window.selectionCount > 0; onActivated: planner.bulkSetDone(window.selectedIds, true) }
    Shortcut { sequence: "Delete"; enabled: window.keysFree && window.selectionCount > 0; onActivated: planner.bulkRemove(window.selectedIds) }
    Shortcut { sequence: "M"; enabled: window.keysFree && window.selectionCount > 0; onActivated: bulkMove.open() }
    Shortcut { sequence: "Escape"; enabled: window.keysFree && window.selectionCount > 0; onActivated: window.clearSelection() }
    Shortcut { sequence: "Shift+Down"; enabled: window.keysFree && ["backlog", "plan"].includes(window.page); onActivated: window.extendSelection(1) }
    Shortcut { sequence: "Shift+Right"; enabled: window.keysFree && ["backlog", "plan"].includes(window.page); onActivated: window.extendSelection(1) }
    Shortcut { sequence: "Shift+Up"; enabled: window.keysFree && ["backlog", "plan"].includes(window.page); onActivated: window.extendSelection(-1) }
    Shortcut { sequence: "Shift+Left"; enabled: window.keysFree && ["backlog", "plan"].includes(window.page); onActivated: window.extendSelection(-1) }
    Shortcut { sequence: "T"; enabled: window.hoverKeys; onActivated: planner.moveTask(window.hoveredItem.id, planner.today) }
    Shortcut { sequence: "D"; enabled: window.hoverKeys; onActivated: planner.moveTask(window.hoveredItem.id, planner.shiftDay(window.hoveredItem.day || planner.today, 1)) }
    Shortcut {
        sequence: "W"
        enabled: window.hoverKeys
        onActivated: {
            const target = planner.shiftDay(window.hoveredItem.day || planner.today, 7)
            planner.moveTask(window.hoveredItem.id, target < planner.today ? planner.today : target)
        }
    }
    Shortcut { sequence: "Ctrl+Backspace"; enabled: window.hoverKeys; onActivated: taskEditor.requestDelete(window.hoveredItem) }
    Shortcut {
        sequence: "Space"
        enabled: window.hoverKeys && window.selectionCount === 0
        onActivated: {
            if (window.active.task === window.hoveredItem.id) window.pauseFocused()
            else window.startTask(window.hoveredItem.id)
        }
    }
    // Issue #77: while a selection is active, Space toggles the hovered card into it.
    Shortcut {
        sequence: "Space"
        enabled: window.hoverKeys && window.selectionCount > 0
        onActivated: window.toggleSelect(window.hoveredTask)
    }
    Shortcut {
        sequence: "Space"
        enabled: window.page === "focus" && !!window.focusedTask.id && window.keysFree
        onActivated: {
            if (window.hasFocus) window.pauseFocused()
            else window.startTask(window.focusedTask.id)
        }
    }
    Shortcut { sequence: "Escape"; enabled: window.page === "focus" && window.keysFree; onActivated: window.navigate("home") }
    // A Dialog only sees Escape while focus is inside it, and neither of these two
    // moves focus on open, so the key is handled where the shortcuts live.
    Shortcut { sequence: "Escape"; enabled: focusModeDialog.visible; onActivated: focusModeDialog.close() }
    Shortcut { sequence: "Escape"; enabled: focusAskDialog.visible; onActivated: focusAskDialog.close() }
    // The bulk-move menu (issue #77) keeps Escape for itself, like the dialogs above.
    Shortcut { sequence: "Escape"; enabled: bulkMove.visible; onActivated: bulkMove.close() }
    Shortcut { sequence: ","; enabled: window.keysFree; onActivated: window.navigate("settings") }
    Shortcut {
        sequence: "Tab"
        // #31 B1: while focus sits in a capture row's chip button, Tab must move focus
        // through the chips; keysFree is blind to them (they are not text edits), so
        // guard the page-switch shortcut explicitly.
        enabled: window.keysFree && !window.focusInsideCapture
        onActivated: {
            const order = ["home", "backlog", "plan", "calendar", "focus", "goals", "review"]
            const i = order.indexOf(window.page)
            window.navigate(order[(i + 1) % order.length])
        }
    }
    Shortcut {
        sequence: "Shift+Tab"
        enabled: window.keysFree && !window.focusInsideCapture
        onActivated: {
            const order = ["home", "backlog", "plan", "calendar", "focus", "goals", "review"]
            const i = order.indexOf(window.page)
            window.navigate(order[(i + order.length - 1) % order.length])
        }
    }
    Shortcut {
        sequence: "Ctrl+Return"
        enabled: window.page === "focus" && !!window.focusedTask.id && !taskEditor.visible
        onActivated: window.completeFocused()
    }

    component NavigationTabs: RowLayout {
        spacing: 2
        Repeater {
            model: ["home", "backlog", "plan", "calendar", "focus", "goals", "review"]
            delegate: PlannerButton {
                required property string modelData
                readonly property bool showsBadge: modelData === "backlog" && window.inboxBadgeText !== ""
                text: modelData === "review" ? qsTr("Review") : window.menu.find(item => item.page === modelData).label
                selected: window.page === modelData
                quiet: true
                implicitHeight: 34
                leftPadding: 11
                // Reserved room for the count pill: inset from the tab edge plus a clear gap
                // after the label, so neither ever crowds the other (docs/ui-guidelines.md).
                rightPadding: showsBadge ? 12 + inboxBadge.implicitWidth : 11
                Accessible.name: modelData === "backlog" && window.inboxBadgeText
                    ? qsTr("Inbox, %1 waiting").arg(window.inboxBadgeText) : text
                onClicked: window.navigate(modelData)

                // The Inbox count travels with the nav item, so a full inbox is visible
                // from every page (issue #21).
                Rectangle {
                    id: inboxBadge
                    objectName: "inboxBadge"
                    anchors.right: parent.right
                    anchors.rightMargin: 6
                    anchors.verticalCenter: parent.verticalCenter
                    // Single digits get a true circle; longer counts grow into a pill.
                    implicitWidth: Math.max(implicitHeight, badgeCount.implicitWidth + 9)
                    implicitHeight: 16
                    radius: 8
                    color: Theme.surfaceRaised
                    border.width: 1
                    border.color: Theme.pillBorder
                    visible: parent.showsBadge || opacity > 0
                    opacity: parent.showsBadge ? 1 : 0
                    Behavior on opacity { NumberAnimation { duration: Motion.fast; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut } }
                    Text {
                        id: badgeCount
                        anchors.centerIn: parent
                        // Optical centring: digits have no descender, so pure line-box
                        // centring leaves them ~1px high inside the circle.
                        anchors.verticalCenterOffset: 1
                        text: window.inboxBadgeText
                        font.pixelSize: 10
                        color: Theme.textSecondary
                    }
                }
            }
        }
    }

    header: Rectangle {
        id: navBar
        visible: window.page !== "focus"
        height: !visible ? 0 : window.compactNavigation ? 89 : 56
        color: Theme.chromeBar
        Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.dark ? Theme.subtleFill : Theme.border }

        RowLayout {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: window.compactNavigation ? 43 : parent.height
            anchors.leftMargin: window.compactNavigation ? 12 : 24
            anchors.rightMargin: window.compactNavigation ? 12 : 24
            spacing: 2

            Item {
                Layout.preferredWidth: 46
                Layout.fillHeight: true
                Image {
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    width: 28
                    height: 28
                    source: "qrc:/aion-mark.png"
                    fillMode: Image.PreserveAspectFit
                    Accessible.ignored: true
                }
            }

            NavigationTabs { visible: !window.compactNavigation }

            Item { Layout.fillWidth: true }

            PlannerButton {
                id: updateNotice
                visible: window.updateAvailable
                enabled: window.releaseUpdates?.status !== "installing"
                text: !enabled ? qsTr("Installing update…")
                    : window.releaseUpdates?.status === "install-incomplete" ? qsTr("Retry update")
                    : window.releaseUpdates?.securityUpdate ? qsTr("Security update")
                    : qsTr("Update available")
                iconName: "arrow-down-to-line"
                primary: true
                ink: window.palette.highlightedText
                padding: 10
                font.pixelSize: 13
                font.weight: Font.DemiBold
                Layout.rightMargin: 8
                Layout.minimumWidth: implicitWidth
                Layout.preferredHeight: 34
                Accessible.name: text
                ToolTip.visible: hovered
                ToolTip.delay: 350
                ToolTip.text: qsTr("%1 is available.").arg(window.releaseUpdates?.availableTag || "")
                onClicked: window.openUpdate()
            }

            Rectangle {
                id: headerSearch
                Layout.preferredWidth: window.compactSearch ? 34 : Math.min(218, Math.max(128, window.width - 610))
                Layout.preferredHeight: 34
                color: Theme.surfaceInset
                border.color: window.edge
                radius: 5
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: window.compactSearch ? 9 : 10
                    anchors.rightMargin: window.compactSearch ? 9 : 7
                    LineIcon { name: "search"; Layout.preferredWidth: 15; Layout.preferredHeight: 15 }
                    Label {
                        visible: !window.compactSearch
                        Layout.fillWidth: true
                        text: qsTr("Search or jump…")
                        color: window.faint
                        elide: Text.ElideRight
                        font.pixelSize: 13
                    }
                    Rectangle {
                        visible: !window.compactSearch
                        width: shortcutLabel.implicitWidth + 12
                        height: 21
                        radius: 4
                        color: "transparent"
                        border.color: window.edge
                        Label {
                            id: shortcutLabel
                            anchors.centerIn: parent
                            text: "Ctrl+K"
                            font.family: "monospace"
                            font.pixelSize: 10
                            color: window.muted
                        }
                    }
                }
                TapHandler { onTapped: commands.open() }
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Search or jump")
                Accessible.onPressAction: commands.open()
            }

            PlannerButton {
                id: appMenuButton
                Layout.leftMargin: 10
                Layout.preferredWidth: 32
                Layout.preferredHeight: 32
                iconName: "menu"
                ink: window.ink
                Accessible.name: qsTr("App menu")
                background: Rectangle {
                    radius: 6
                    color: appMenuButton.hovered || appMenuButton.down ? window.palette.button : "transparent"
                    border.color: appMenuButton.visualFocus ? window.accent : window.edge
                }
                onClicked: appMenu.open()
            }
        }

        NavigationTabs {
            visible: window.compactNavigation
            anchors.left: parent.left
            anchors.leftMargin: 12
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 8
            height: 34
        }
    }

    // The app menu has to fit its longest row — icon, label, a 24px gap and the shortcut — so the
    // shortcut is never crowded by a long or translated label. A Text's implicitWidth is its widest
    // line, so joining the strings measures the longest one without laying anything out; the fonts
    // match PlannerMenuItem's (13px label, 10px monospace shortcut).
    Text {
        id: appMenuLabelMetrics
        visible: false
        font.pixelSize: 13
        textFormat: Text.PlainText
        text: (appMenu.entries ?? []).map(entry => entry.label).join("\n")
    }
    Text {
        id: appMenuKeyMetrics
        visible: false
        font.family: "monospace"
        font.pixelSize: 10
        textFormat: Text.PlainText
        text: (appMenu.entries ?? []).map(entry => entry.key).join("\n")
    }

    PlannerPopup {
        id: appMenu
        // Test hook (#55): second focused-menu call site with a plain (non-Loader) delegate.
        objectName: "appMenuPopup"
        parent: appMenuButton
        trigger: appMenuButton
        alignRight: true
        gap: 7
        readonly property var entries: [
            {icon: window.releaseUpdates?.availableTag ? "arrow-up" : "gear",
                label: window.releaseUpdates?.availableTag ? qsTr("Update available") : qsTr("Settings"), key: "Ctrl+,", act: "settings"},
            {icon: window.dark ? "sun" : "moon", label: window.dark ? qsTr("Light theme") : qsTr("Dark theme"), key: "", act: "theme"},
            {icon: "keyboard", label: qsTr("Keyboard shortcuts"), key: "?", act: "shortcuts"}
        ].concat(window.changelog
            ? [{icon: "sparkles", label: qsTr("What's New & History"), key: "", act: "changelog"}] : [])
         .concat([
            {icon: "list", label: qsTr("Inbox"), key: "", act: "backlog"}
        ])
         .concat(window.releaseUpdates
            ? [{icon: "arrow-down-to-line", label: qsTr("Check for updates"), key: "", act: "updates"}] : [])
        // row paddings 8 + 8, icon slot 16, two 8px layout gaps, popup padding 4 + 4, plus the
        // rows' minimum 24px label-to-shortcut gap; never narrower than it was on main.
        width: Math.max(236, 8 + 8 + 16 + 8 + 8 + 24 + 4 + 4
            + appMenuLabelMetrics.implicitWidth + appMenuKeyMetrics.implicitWidth)
        returnFocusOnClose: true
        onOpened: appMenuList.forceActiveFocus()
        contentItem: ColumnLayout {
            spacing: 0
            ListView {
                id: appMenuList
                clip: true
                spacing: 0
                Layout.fillWidth: true
                implicitHeight: contentHeight
                model: appMenu.entries
                Keys.onReturnPressed: if (currentItem) currentItem.clicked()
                Keys.onSpacePressed: if (currentItem) currentItem.clicked()
                delegate: PlannerMenuItem {
                    required property var modelData
                    label: modelData.label
                    iconName: modelData.icon
                    shortcutText: modelData.key
                    reserveCheckSlot: false
                    onClicked: {
                        appMenu.close()
                        if (modelData.act === "theme") window.toggleTheme()
                        else if (modelData.act === "shortcuts") shortcuts.open()
                        else if (modelData.act === "changelog") changelogTimeline.open()
                        else if (modelData.act === "updates") {
                            window.releaseUpdates.check(preferences.experimentalUpdates)
                            window.navigate("settings")
                        }
                        else window.navigate(modelData.act)
                    }
                }
            }
            Rectangle {
                Layout.fillWidth: true
                Layout.topMargin: 5
                Layout.preferredHeight: 1
                color: window.edge
                visible: versionLabel.visible
            }
            Label {
                id: versionLabel
                visible: Qt.application.version.length > 0
                Layout.fillWidth: true
                Layout.margins: 12
                text: qsTr("Aion %1").arg(Qt.application.version)
                textFormat: Text.PlainText
                font.pixelSize: 11
                color: window.muted
            }
        }
    }

    Item {
        anchors.fill: parent
        TapHandler {
            acceptedButtons: Qt.LeftButton
            gesturePolicy: TapHandler.DragThreshold
            onTapped: point => {
                const focused = window.activeFocusItem
                if (focused && focused !== window.contentItem) {
                    const local = focused.mapFromItem(null, point.scenePosition.x, point.scenePosition.y)
                    if (local.x >= 0 && local.y >= 0 && local.x <= focused.width && local.y <= focused.height) return
                }
                window.contentItem.forceActiveFocus()
            }
        }

        Item {
            id: content
            anchors.fill: parent
            ColumnLayout {
                id: outerColumn
                anchors.fill: parent
                anchors.leftMargin: window.page === "plan" ? 0 : window.width < 620 ? 20 : 32
                anchors.rightMargin: window.page === "plan" ? 0 : window.width < 620 ? 20 : 32
                anchors.topMargin: ["plan", "calendar"].includes(window.page) ? 41 : 0
                anchors.bottomMargin: ["plan", "focus"].includes(window.page) ? 0 : 24
                spacing: 17
                Component {
                    id: headerComp
                    GridLayout {
                        id: headerGrid
                        width: parent ? parent.width : 0
                        readonly property bool compactCalendar: window.page === "calendar" && width < 740
                        // Issue #50: below this width the German week-navigation row (title +
                        // chevrons + range + jump-to-today + "Arbeit erfassen", ~554 px incl.
                        // title) no longer fits beside the title in the two-column grid and ran
                        // past the window edge at the minimum 560 px. The jump-to-today pill
                        // then drops to its icon (tooltip + full accessible name), freeing
                        // ~114 px so every control stays fully visible and hittable.
                        readonly property bool narrowCalendar: window.page === "calendar" && width < 600
                        columns: compactCalendar ? 2 : 16
                        columnSpacing: 12
                        rowSpacing: 6

                        ColumnLayout {
                            Layout.fillWidth: window.page !== "plan" && window.page !== "calendar"
                            spacing: 8
                            Label {
                                Layout.fillWidth: true
                                text: window.page === "home" ? planner.localDayLabel(planner.localeRevision, planner.today, "dddd, MMMM d")
                                    : window.page === "plan" ? qsTr("Plan the week")
                                    : window.menu.find(item => item.page === window.page).label
                                color: window.ink
                                font.pixelSize: window.page === "plan" || window.page === "calendar" ? 23 : 31
                                font.weight: ["plan", "calendar", "settings"].includes(window.page) ? Font.Medium : Font.Normal
                                font.letterSpacing: window.page === "plan" || window.page === "calendar" ? -0.322 : -0.434
                                wrapMode: window.page === "home" ? Text.WordWrap : Text.NoWrap
                            }
                            Label {
                                // Issue #77: the status line for an active multi-selection.
                                objectName: "selectionStatus"
                                visible: window.selectionCount > 0 && ["backlog", "plan"].includes(window.page)
                                text: qsTr("%1 selected").arg(window.selectionCount)
                                color: window.accent
                                font.pixelSize: 13
                                font.weight: Font.Medium
                            }
                            Label {
                                visible: window.page === "review" || window.page === "goals"
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                                text: window.page === "review" ? qsTr("How much of the week moved your goals forward.")
                                    : qsTr("Give your time a purpose. Make room for what comes next.")
                                color: window.faint
                                font.pixelSize: 13
                            }
                        }

                        Item { visible: ["home", "review", "goals"].includes(window.page); Layout.fillWidth: true }

                        PlannerButton {
                            id: filterButton
                            objectName: "planFilterButton" // test hook (#55)
                            visible: window.page === "plan"
                            iconName: "filter"
                            padding: 7
                            Accessible.name: qsTr("Filter by goal")
                            onClicked: { goalFilters.parent = filterButton; goalFilters.open() }
                        }
                        Item { visible: window.page === "plan"; Layout.fillWidth: true }
                        Label {
                            visible: window.page === "plan"
                            text: planner.localDayLabel(planner.localeRevision, weekBoard.centerDay, "MMMM yyyy")
                            color: window.muted
                            font.pixelSize: 15
                            font.weight: Font.Medium
                        }
                        PlannerButton {
                            visible: window.page === "plan"
                            text: qsTr("Today")
                            font.pixelSize: 13
                            font.weight: Font.Medium
                            onClicked: jumpToToday.restart()
                        }
                        PlannerButton {
                            id: repeatButton
                            visible: window.page === "plan"
                            quiet: true
                            iconName: "repeat"
                            text: window.compactNavigation ? "" : qsTr("Recurring tasks")
                            Accessible.name: qsTr("Recurring tasks")
                            ToolTip.visible: !text && hovered
                            ToolTip.delay: 350
                            ToolTip.text: repeatButton.Accessible.name
                            font.pixelSize: 13
                            font.weight: Font.Medium
                            onClicked: recurring.open()
                        }
                        PlannerButton {
                            visible: window.page === "plan"
                            iconName: window.showOther ? "eye" : "eye-off"
                            padding: 7
                            Accessible.name: window.showOther ? qsTr("Hide other work") : qsTr("Show other work")
                            onClicked: window.showOther = !window.showOther
                        }

                        RowLayout {
                            visible: window.page === "calendar" || window.page === "review"
                            Layout.alignment: parent.compactCalendar ? Qt.AlignRight | Qt.AlignVCenter : Qt.AlignBottom
                            spacing: 8
                            readonly property string week: window.page === "calendar" ? window.calendarDay : window.reviewWeek
                            function shift(days) {
                                if (window.page === "calendar") window.calendarDay = planner.shiftDay(week, days)
                                else window.reviewWeek = planner.shiftDay(week, days)
                            }
                            PlannerButton {
                                quiet: true
                                iconName: "chevron-left"
                                Accessible.name: qsTr("Previous week")
                                onClicked: parent.shift(-7)
                            }
                            Label {
                                Layout.preferredWidth: 83
                                horizontalAlignment: Text.AlignHCenter
                                color: window.muted
                                font.pixelSize: 13
                                text: qsTr("%1 – %2").arg(planner.localDayLabel(planner.localeRevision, parent.week, "MMM d"))
                                    .arg(planner.localDayLabel(planner.localeRevision, planner.shiftDay(parent.week, 6), "d"))
                            }
                            PlannerButton {
                                quiet: true
                                iconName: "chevron-right"
                                Accessible.name: qsTr("Next week")
                                onClicked: parent.shift(7)
                            }
                            PlannerButton {
                                id: thisWeekButton
                                // Issue #50: icon-only compact variant at narrow calendar widths —
                                // same pattern as repeatButton's compactNavigation handling above.
                                readonly property bool compact: headerGrid.narrowCalendar
                                pill: true
                                iconName: "calendar"
                                leftPadding: compact ? 8 : 12
                                rightPadding: compact ? 8 : 12
                                font.pixelSize: 13
                                font.weight: Font.Medium
                                text: compact ? "" : qsTr("This week")
                                Accessible.name: qsTr("This week")
                                ToolTip.visible: compact && hovered
                                ToolTip.delay: 350
                                ToolTip.text: thisWeekButton.Accessible.name
                                enabled: parent.week !== planner.weekStart(planner.today)
                                onClicked: {
                                    if (window.page === "calendar") window.calendarDay = planner.weekStart(planner.today)
                                    else window.reviewWeek = planner.weekStart(planner.today)
                                }
                            }
                            PlannerButton {
                                visible: window.page === "calendar"
                                font.pixelSize: 13
                                font.weight: Font.Medium
                                text: qsTr("Log work")
                                enabled: window.calendarDay <= planner.today
                                onClicked: timeEditor.edit({}, window.calendarDay === planner.weekStart(planner.today) ? planner.today : window.calendarDay)
                            }
                        }
                        Item { visible: window.page === "calendar"; Layout.fillWidth: true }

                        RowLayout {
                            visible: window.page === "home" || window.page === "calendar"
                            Layout.alignment: parent.compactCalendar ? Qt.AlignRight : Qt.AlignVCenter
                            spacing: 10
                            Label {
                                text: window.page === "home" ? window.clockHours(window.todaySeconds).replace(/h$/, "") : window.clockHours(window.weekGoalSeconds)
                                color: window.ink
                                font.pixelSize: window.page === "calendar" ? 24 : 22
                                font.weight: Font.Medium
                                font.letterSpacing: -0.336
                                Layout.alignment: Qt.AlignBaseline
                                Layout.rightMargin: window.page === "home" ? -8 : 0
                            }
                            Label {
                                text: window.page === "home" ? qsTr("h today") : qsTr("/ %1h goal").arg(window.weeklyTarget)
                                color: window.faint
                                font.pixelSize: 12
                            }
                            Column {
                                spacing: 4
                                Rectangle {
                                    width: 112
                                    height: 5
                                    radius: 3
                                    color: Theme.subtleFill
                                    Rectangle {
                                        width: parent.width * Math.min(1, window.weekGoalSeconds / (window.weeklyTarget * 3600))
                                        height: parent.height
                                        radius: 3
                                        color: window.accent
                                    }
                                }
                                Label {
                                    visible: window.page === "home"
                                    text: qsTr("%1 this week").arg(window.clockHours(window.weekGoalSeconds))
                                    color: window.faint
                                    font.pixelSize: 10
                                }
                            }
                        }

                        PlannerButton {
                            visible: window.page === "goals" && (goalOverview.completed || goalOverview.activeCount > 0)
                            iconName: "plus"
                            ink: window.palette.highlightedText
                            font.pixelSize: 14
                            font.weight: Font.Medium
                            text: qsTr("New goal")
                            primary: true
                            implicitHeight: 36
                            onClicked: goalEditor.edit({})
                        }
                    }
                }
                Loader {
                    active: !window.headerScrolls && window.page !== "focus"
                    visible: active
                    Layout.fillWidth: true
                    Layout.leftMargin: window.page === "plan" ? 32 : 0
                    Layout.rightMargin: window.page === "plan" ? 32 : 0
                    Layout.bottomMargin: 9
                    Layout.preferredHeight: item ? item.implicitHeight : 0
                    sourceComponent: headerComp
                }

                Label {
                    Layout.fillWidth: true
                    visible: text.length > 0 && !taskEditor.visible && !goalEditor.visible
                    text: preferences.error || planner.error
                    color: window.danger
                    wrapMode: Text.WordWrap
                }

                WeekBoard {
                    id: weekBoard
                    visible: window.page === "plan"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    shell: window
                    onEditTask: (task, source) => taskEditor.showTask(task, "", source)
                }

                AgendaTimeline {
                    visible: window.page === "calendar"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    shell: window
                    weekView: true
                    editable: true
                    firstDay: window.calendarDay
                    onEditEntry: entry => timeEditor.edit(entry, calendarDay)
                    onAddEntry: (day, time, minutes) => timeEditor.edit({}, day, time, minutes)
                    onChangeEntry: (entry, start, minutes) => timeEditor.reschedule(entry, start, minutes)
                    onChangeClock: (taskId, clock) => planner.setTaskClock(taskId, clock)
                    onChangeEstimate: (taskId, minutes) => planner.setTaskEstimate(taskId, minutes)
                }

                ScrollView {
                    id: scroll
                    visible: window.page !== "plan" && window.page !== "calendar"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    contentWidth: availableWidth
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    clip: true
                    Connections {
                        target: window
                        function onPageChanged() {
                            scroll.contentItem.contentY = 0
                            Qt.callLater(() => { scroll.contentItem.contentY = 0 })
                        }
                    }
                    // Issue #51: while scrolling, the renderer's partial-update pass can paint
                    // scrolled content into the nav band above the viewport — and nothing marks
                    // that band dirty again, so the ghost of it sits under the bar until some
                    // unrelated repaint clears it. The bar is opaque and stacked above the page,
                    // so dirtying it on every scroll change makes each pass redraw it clean.
                    Connections {
                        target: scroll.contentItem
                        function onContentYChanged() { navBar.update() }
                    }

                    ColumnLayout {
                        id: scrollColumn
                        width: scroll.availableWidth
                        spacing: 8
                        Loader {
                            active: window.headerScrolls
                            visible: active
                            Layout.fillWidth: true
                            Layout.topMargin: 45
                            Layout.bottomMargin: window.page === "home" ? 12 : 9
                            Layout.preferredHeight: item ? item.implicitHeight : 0
                            sourceComponent: headerComp
                        }

                        QuickCapture {
                            id: inboxCapture
                            objectName: "inboxCapture"
                            visible: window.page === "backlog"
                            Layout.fillWidth: true
                            // Below the "Inbox" heading like every other page's first block,
                            // inside the page's side insets and vertical rhythm — not flush
                            // against the nav edge (issue #21 review).
                            store: planner
                            day: ""
                            today: planner.today
                            pinNewToTop: true
                            undoFeedback: true
                            hint: qsTr("What's next?")
                            // Opening the Inbox puts the cursor straight in the field (issue #21).
                            onVisibleChanged: if (visible) Qt.callLater(() => field.forceActiveFocus())
                            Component.onCompleted: if (visible) Qt.callLater(() => field.forceActiveFocus())
                        }

                        GoalOverview {
                            id: goalOverview
                            visible: window.page === "goals"
                            Layout.fillWidth: true
                            shell: window
                            completed: window.completedGoals
                            onTabChanged: completed => { window.completedGoals = completed; window.goalFilter = 0 }
                            onEditGoal: goal => goalEditor.edit(goal)
                        }

                        GridLayout {
                            Layout.fillWidth: true
                            columns: window.page === "home" && !window.stackedHome ? 2 : 1
                            columnSpacing: 36
                            rowSpacing: 32
                            visible: ["home", "backlog", "goals"].includes(window.page)

                            ColumnLayout {
                                Layout.fillWidth: true
                                Layout.alignment: Qt.AlignTop
                                Layout.preferredWidth: 550
                                spacing: 8

                                // Issue #82: the week-carry question. Open tasks dated before this
                                // Monday get one banner on Home offering to sweep them forward —
                                // both sweeps are the existing bulkMoveToDay, one undo each.
                                Rectangle {
                                    id: weekCarryHintBanner
                                    objectName: "weekCarryHint"
                                    visible: window.weekHintVisible
                                    Layout.fillWidth: true
                                    radius: 8
                                    color: Theme.dangerSoft
                                    border.width: 1
                                    border.color: Theme.border
                                    implicitHeight: weekCarryRow.implicitHeight + 20
                                    RowLayout {
                                        id: weekCarryRow
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.verticalCenter: parent.verticalCenter
                                        anchors.leftMargin: 14
                                        anchors.rightMargin: 10
                                        spacing: 10
                                        Label {
                                            Layout.fillWidth: true
                                            text: window.weekCarryIds.length === 1
                                                ? qsTr("1 task from last week is still open")
                                                : qsTr("%1 tasks from last week are still open").arg(window.weekCarryIds.length)
                                            color: Theme.textPrimary
                                            font.pixelSize: 13
                                            wrapMode: Text.Wrap
                                        }
                                        PlannerButton {
                                            objectName: "weekCarryAllToday"
                                            text: qsTr("All to today")
                                            primary: true
                                            implicitHeight: 28
                                            onClicked: planner.bulkMoveToDay(window.weekCarryIds.slice(), planner.today)
                                        }
                                        PlannerButton {
                                            objectName: "weekCarryToInbox"
                                            text: qsTr("To inbox")
                                            implicitHeight: 28
                                            Accessible.name: qsTr("Move the carried tasks to the Inbox")
                                            onClicked: planner.bulkMoveToDay(window.weekCarryIds.slice(), "")
                                        }
                                        PlannerButton {
                                            objectName: "weekCarryNever"
                                            text: qsTr("Don't ask again")
                                            quiet: true
                                            implicitHeight: 28
                                            onClicked: {
                                                window.askWeekCarry = false
                                                devicePreferences.save("askWeekCarry", false)
                                            }
                                        }
                                    }
                                }

                                // Issue #82: the overdue jump marker — count and oldest weekday as
                                // text, clicking scrolls to the first overdue card.
                                Rectangle {
                                    id: overdueJumpLine
                                    objectName: "overdueLine"
                                    visible: window.page === "home" && window.overdueCount > 0
                                    Layout.fillWidth: true
                                    radius: 6
                                    color: overdueTap.hovered ? Theme.fillHover : "transparent"
                                    implicitHeight: overdueRow.implicitHeight + 12
                                    RowLayout {
                                        id: overdueRow
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.verticalCenter: parent.verticalCenter
                                        anchors.leftMargin: 4
                                        anchors.rightMargin: 4
                                        spacing: 7
                                        LineIcon {
                                            name: "clock"
                                            width: 13
                                            height: 13
                                            ink: Theme.danger
                                        }
                                        Label {
                                            Layout.fillWidth: true
                                            text: qsTr("%1 overdue (since %2)").arg(window.overdueCount)
                                                 .arg(planner.dayLabel(window.overdueSinceDay, "ddd"))
                                            color: Theme.danger
                                            font.pixelSize: 12
                                        }
                                    }
                                    TapHandler {
                                        id: overdueTap
                                        onTapped: window.scrollToOverdue()
                                    }
                                    Accessible.role: Accessible.Button
                                    Accessible.name: qsTr("Scroll to the first overdue task")
                                }

                                Repeater {
                                    model: window.page === "home" ? ["goal", "other"] : ["all"]
                                    delegate: ColumnLayout {
                                        id: taskSection
                                        visible: modelData !== "other" || !window.visibleGoals.length
                                        required property string modelData
                                        Layout.fillWidth: true
                                        spacing: 9
                                        readonly property var tasks: {
                                            const list = window.shownTasks.filter(task =>
                                                modelData === "all" || (modelData === "goal" ? !!task.goal : !task.goal))
                                            // Issue #82: overdue first, stored order kept within each group.
                                            // Issue #87: not via Array.sort — QML's sort is not stable in Qt 6.8,
                                            // so equal ranks (every card open, the common case) came out of it in
                                            // arbitrary order and Home stacked what it was handed. A filter
                                            // partition is ordered by construction, no engine guarantees needed.
                                            const overdue = [], rest = []
                                            for (const task of list)
                                                (window.overdueRank(task) === 0 ? overdue : rest).push(task)
                                            return overdue.length ? overdue.concat(rest) : list
                                        }
                                        readonly property var completed: modelData === "all" ? [] : tasks.filter(task => task.done)
                                        property bool completedExpanded: false

                                        RowLayout {
                                            Layout.fillWidth: true
                                            Layout.topMargin: modelData === "other" ? 16 : 0
                                            visible: modelData !== "all"
                                            Label {
                                                Layout.fillWidth: modelData === "goal"
                                                text: modelData === "goal" ? qsTr("GOAL WORK") : qsTr("OTHER")
                                                color: window.faint
                                                font.pixelSize: 11
                                                font.letterSpacing: 1.1
                                                font.weight: Font.Medium
                                            }
                                            Rectangle {
                                                visible: modelData === "other"
                                                Layout.fillWidth: true
                                                Layout.preferredHeight: 1
                                                color: window.edge
                                            }
                                            PlannerButton {
                                                id: sectionAction
                                                // Test hook (#55): open the real goalFilters popup by clicking.
                                                objectName: "goalFilterButton"
                                                iconName: modelData === "goal" ? "filter" : window.showOther ? "eye-off" : "eye"
                                                padding: 7
                                                implicitHeight: 32
                                                Accessible.name: modelData === "goal" ? qsTr("Filter by goal") : qsTr("Show or hide other work")
                                                onClicked: {
                                                    if (modelData === "goal") {
                                                        goalFilters.parent = sectionAction
                                                        goalFilters.open()
                                                    } else window.showOther = !window.showOther
                                                }
                                            }
                                        }
                                        QuickCapture {
                                            Component.onCompleted: if (modelData === "goal") window.goalCaptureField = field
                                            visible: modelData === "goal" || (modelData === "other" && window.showOther)
                                            Layout.fillWidth: true
                                            store: planner
                                            day: planner.today
                                            today: planner.today
                                                                    goalWork: modelData === "goal"
                                            goal: goalWork ? window.captureGoal() : 0
                                            hint: goalWork ? qsTr("Add goal work…") : qsTr("Add a task…")
                                            dropTarget: window.page === "home"
                                            onTaskDropped: moved => window.homeDrop(moved, null, modelData)
                                        }
                                        Repeater {
                                            model: window.page === "goals" && !window.goalFilter ? [] : tasks
                                            delegate: TaskCard {
                                                required property var modelData
                                                Layout.fillWidth: true
                                                Layout.bottomMargin: stackDepth * 6
                                                task: modelData
                                                shell: window
                                                triage: window.page === "backlog"
                                                homeDrag: window.page === "home"
                                                reorderEnabled: homeDrag
                                                completedStackCount: taskSection.completed[0]?.id === task.id ? taskSection.completed.length : 0
                                                completedStackExpanded: taskSection.completedExpanded
                                                visible: !homeDrag || !task.done || completedStackCount > 0 || completedStackExpanded
                                                onToggleCompleted: taskSection.completedExpanded = !taskSection.completedExpanded
                                                onEditRequested: taskEditor.showTask(task, "")
                                            }
                                        }
                                        Label {
                                            visible: !tasks.length && window.page === "backlog"
                                            text: qsTr("Inbox zero — nothing is waiting to be planned.")
                                            color: window.muted
                                        }
                                        Label {
                                            visible: !tasks.length && window.page === "backlog"
                                            text: qsTr("Type above to capture the next thought, or drag a task back here.")
                                            color: window.faint
                                            font.pixelSize: 12
                                            wrapMode: Text.WordWrap
                                            Layout.fillWidth: true
                                            Layout.maximumWidth: 420
                                        }
                                        Label {
                                            visible: !tasks.length && window.page !== "backlog"
                                            text: qsTr("No tasks in this section.")
                                            color: window.muted
                                        }
                                    }
                                }
                            }

                            AgendaTimeline {
                                visible: window.page === "home"
                                Layout.alignment: Qt.AlignTop
                                Layout.fillWidth: true
                                Layout.preferredWidth: 384
                                Layout.preferredHeight: Math.max(window.stackedHome ? 560 : 300, scroll.height)
                                shell: window
                                firstDay: planner.today
                                editable: true
                                onEditEntry: entry => timeEditor.edit(entry, planner.today)
                                onAddEntry: (day, time, minutes) => timeEditor.edit({}, day, time, minutes)
                    onChangeEntry: (entry, start, minutes) => timeEditor.reschedule(entry, start, minutes)
                    onChangeClock: (taskId, clock) => planner.setTaskClock(taskId, clock)
                    onChangeEstimate: (taskId, minutes) => planner.setTaskEstimate(taskId, minutes)
                            }
                        }

                        Rectangle {
                            visible: window.page === "focus"
                            Layout.fillWidth: true
                            implicitHeight: Math.max(scroll.height, focusCard.implicitHeight + 50)
                            color: "transparent"

                            ColumnLayout {
                                id: focusCard
                                anchors.centerIn: parent
                                width: Math.min(475, parent.width - 36)
                                spacing: 0

                                Rectangle {
                                    id: focusGoalPill
                                    Layout.alignment: Qt.AlignHCenter
                                    readonly property int pillPadding: 14
                                    Layout.preferredWidth: goalPillChip.implicitWidth + 2 * pillPadding
                                    Layout.preferredHeight: 32
                                    visible: !!window.focusedTask.goalTitle
                                    radius: 16
                                    color: "transparent"
                                    border.color: Qt.alpha(window.focusedTask.goalColor || "#9b9ba3", 0.4)
                                    GoalChip {
                                        id: goalPillChip
                                        anchors.centerIn: parent
                                        goalName: window.focusedTask.goalTitle || ""
                                        dotColor: window.focusedTask.goalColor || window.accent
                                        textSize: 12
                                        textWeight: Font.Medium
                                        textColor: window.muted
                                        dotSize: 8
                                        spacing: 8
                                        // The ladder keeps the pill inside the focus column.
                                        maxWidth: focusCard.width - 2 * focusGoalPill.pillPadding
                                        hovered: goalPillHover.hovered
                                    }
                                    HoverHandler { id: goalPillHover }
                                }
                                Label {
                                    Layout.fillWidth: true
                                    Layout.topMargin: 26
                                    visible: !!window.focusedTask.id
                                    horizontalAlignment: Text.AlignHCenter
                                    text: window.focusedTask.title || ""
                                    textFormat: Text.PlainText
                                    wrapMode: Text.Wrap
                                    maximumLineCount: 4
                                    elide: Text.ElideRight
                                    font.pixelSize: 23
                                    color: window.ink
                                    TapHandler { onTapped: if (window.focusedTask.id) taskEditor.showTask(window.focusedTask, "") }
                                }
                                Label {
                                    Layout.alignment: Qt.AlignHCenter
                                    visible: !!window.focusedTask.id && !window.inIntervals
                                    text: window.taskElapsed(window.focusedTask)
                                    Layout.topMargin: 28
                                    font.pixelSize: 140
                                    font.letterSpacing: -3.5
                                    font.weight: Font.Medium
                                    font.features: { "tnum": 1, "cv01": 1 }
                                    color: window.ink
                                }
                                Label {
                                    Layout.alignment: Qt.AlignHCenter
                                    visible: !!window.focusedTask.id && !window.inIntervals
                                    text: window.hasFocus ? qsTr("RUNNING") : qsTr("PAUSED")
                                    Layout.topMargin: 0
                                    font.pixelSize: 12
                                    font.letterSpacing: 1.2
                                    color: window.muted
                                }

                                // Focus intervals (issue #74): the countdown of the running phase,
                                // the cycle dots and the focus time booked so far.
                                ColumnLayout {
                                    Layout.alignment: Qt.AlignHCenter
                                    Layout.topMargin: 28
                                    visible: !!window.focusedTask.id && window.inIntervals
                                    spacing: 0

                                    Label {
                                        objectName: "intervalCountdown"
                                        // Filling the card keeps the huge digits centred on the card's
                                        // middle line; aligned to their own measured box they spill to
                                        // the right and get cut off at narrow window widths.
                                        Layout.fillWidth: true
                                        horizontalAlignment: Text.AlignHCenter
                                        text: window.intervalClock(window.intervalRun.remaining)
                                        font.pixelSize: 140
                                        font.letterSpacing: -3.5
                                        font.weight: Font.Medium
                                        font.features: { "tnum": 1, "cv01": 1 }
                                        color: window.workingInterval ? window.ink : window.accent
                                    }
                                    Label {
                                        objectName: "intervalPhaseLabel"
                                        Layout.fillWidth: true
                                        horizontalAlignment: Text.AlignHCenter
                                        text: window.intervalPhaseLabel()
                                        font.pixelSize: 12
                                        font.letterSpacing: 1.2
                                        color: window.muted
                                    }
                                    Row {
                                        id: intervalCycle
                                        objectName: "intervalCycle"
                                        Layout.alignment: Qt.AlignHCenter
                                        Layout.topMargin: 18
                                        spacing: 8
                                        property int done: window.intervalRun.cycleDone || 0
                                        property int total: window.intervalRun.cycleTotal || 0
                                        Accessible.role: Accessible.Indicator
                                        Accessible.name: qsTr("%1 of %2 intervals in this cycle")
                                                           .arg(intervalCycle.done).arg(intervalCycle.total)
                                        Repeater {
                                            model: intervalCycle.total
                                            Rectangle {
                                                required property int index
                                                width: 9
                                                height: 9
                                                radius: 4.5
                                                color: index < intervalCycle.done ? window.accent : (Theme.glyphIdle)
                                            }
                                        }
                                    }
                                    Label {
                                        objectName: "intervalAccumulated"
                                        Layout.fillWidth: true
                                        horizontalAlignment: Text.AlignHCenter
                                        Layout.topMargin: 16
                                        text: qsTr("%1 min focused in this run")
                                                 .arg(Math.round((window.intervalRun.accumulated || 0) / 60))
                                        font.pixelSize: 14
                                        color: window.muted
                                    }
                                }
                                RowLayout {
                                    Layout.alignment: Qt.AlignHCenter
                                    Layout.topMargin: 30
                                    spacing: 12
                                    visible: !!window.focusedTask.id
                                    PlannerButton {
                                        // A break gets one primary action instead of two nearly
                                        // identical ones: carrying on *is* skipping the break.
                                        visible: !(window.inIntervals && !window.workingInterval)
                                        primary: !window.hasFocus
                                        ink: primary ? window.palette.highlightedText : window.ink
                                        iconName: window.hasFocus ? "pause" : "play"
                                        leftPadding: 18
                                        rightPadding: 18
                                        font.pixelSize: 15
                                        font.weight: Font.Medium
                                        implicitHeight: 44
                                        text: window.hasFocus ? qsTr("Pause") : qsTr("Resume")
                                        onClicked: {
                                            if (window.hasFocus) window.pauseFocused()
                                            else window.startTask(window.focusedTask.id)
                                        }
                                    }
                                    PlannerButton {
                                        objectName: "intervalSkipBreak"
                                        visible: window.inIntervals && !window.workingInterval && !window.intervalRun.paused
                                        primary: true
                                        iconName: "play"
                                        leftPadding: 18
                                        rightPadding: 18
                                        font.pixelSize: 15
                                        font.weight: Font.Medium
                                        implicitHeight: 44
                                        text: qsTr("Skip break")
                                        onClicked: planner.skipFocusIntervalBreak()
                                    }
                                    PlannerButton {
                                        iconName: "check"
                                        text: qsTr("Complete")
                                        leftPadding: 18
                                        rightPadding: 18
                                        font.pixelSize: 15
                                        font.weight: Font.Medium
                                        implicitHeight: 44
                                        quiet: true
                                        onClicked: window.completeFocused()
                                    }
                                }
                                ColumnLayout {
                                    Layout.alignment: Qt.AlignHCenter
                                    visible: !window.focusedTask.id
                                    spacing: 8
                                    Label {
                                        Layout.alignment: Qt.AlignHCenter
                                        text: window.tasksToday ? qsTr("All caught up") : qsTr("Nothing to focus on")
                                        font.pixelSize: 26
                                        color: window.ink
                                    }
                                    Label {
                                        Layout.alignment: Qt.AlignHCenter
                                        text: window.tasksToday ? qsTr("Everything planned for today is done.") : qsTr("Add a task for today to start a timer.")
                                        color: window.muted
                                    }
                                    PlannerButton {
                                        Layout.alignment: Qt.AlignHCenter
                                        Layout.topMargin: 10
                                        text: qsTr("Back home")
                                        primary: true
                                        onClicked: window.navigate("home")
                                    }
                                }
                            }
                        }

                        PreferencesView {
                            visible: window.page === "settings"
                            Layout.fillWidth: true
                            settings: preferences
                            shell: window
                        }

                        WeeklyReview {
                            visible: window.page === "review"
                            Layout.fillWidth: true
                            shell: window
                            week: window.reviewWeek
                        }

                    }
                }
            }
        }
    }

    Item {
        visible: window.page === "focus"
        anchors.fill: parent
        z: 5
        PlannerButton {
            x: 24
            y: 20
            quiet: true
            iconName: "arrow-left"
            Accessible.name: qsTr("Back to home")
            onClicked: window.navigate(window.previousPage === "focus" ? "home" : window.previousPage)
        }
        PlannerButton {
            id: compactFocus
            objectName: "compactFocus"
            anchors.right: parent.right
            anchors.rightMargin: 20
            y: 20
            quiet: true
            iconName: "picture-in-picture"
            Accessible.name: qsTr("Show Focus Timer")
            ToolTip.visible: hovered
            ToolTip.delay: 350
            ToolTip.text: Accessible.name
            onClicked: window.showFocusTimer()
        }
        Row {
            anchors.right: compactFocus.left
            anchors.rightMargin: 10
            y: 28
            spacing: 9
            visible: !!window.focusedTask.id
            Rectangle {
                id: eyebrowDot
                readonly property bool live: window.active.task === window.focusedTask.id
                width: 7; height: 7; radius: 4
                color: live ? window.accent : (Theme.glyphIdle)
                anchors.verticalCenter: parent.verticalCenter
                SequentialAnimation on opacity {
                    running: eyebrowDot.live && !Motion.reduceMotion
                    loops: Animation.Infinite
                    NumberAnimation { to: 0.35; duration: Motion.pulse; easing.type: Easing.InOutSine }
                    NumberAnimation { to: 1; duration: Motion.pulse; easing.type: Easing.InOutSine }
                }
            }
            Label {
                text: qsTr("FOCUS · %1").arg((window.focusedTask.goalTitle || qsTr("No goal")).toUpperCase())
                textFormat: Text.PlainText
                color: window.faint
                font.pixelSize: 11
                font.letterSpacing: 1.4
                font.weight: Font.Medium
            }
        }
    }

    Rectangle {
        id: undoToast
        objectName: "undoToast"
        visible: false
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 26
        width: undoContent.implicitWidth + 22
        height: 45
        radius: 23
        color: window.palette.alternateBase
        border.color: Theme.borderStrong
        z: 3
        transform: Translate { id: toastRise }
        // Enters with a short fade and rise; hiding stays instant so the toast never
        // lags behind the next capture.
        ParallelAnimation {
            id: toastEnter
            NumberAnimation {
                target: undoToast; property: "opacity"
                from: 0; to: 1
                duration: Motion.enter; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut
            }
            NumberAnimation {
                target: toastRise; property: "y"
                from: Motion.riseOffset; to: 0
                duration: Motion.enter; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut
            }
        }
        onVisibleChanged: if (visible) { opacity = 0; toastRise.y = Motion.riseOffset; toastEnter.restart() }
        RowLayout {
            id: undoContent
            anchors.centerIn: parent
            spacing: 13
            Label { text: planner.undoLabel; color: window.ink; font.pixelSize: 13 }
            Button {
                objectName: "undoToastButton"
                text: qsTr("Undo   Ctrl+Z")
                font.pixelSize: 12
                padding: 5
                contentItem: Label { text: parent.text; color: window.ink; font: parent.font }
                background: Rectangle { color: parent.hovered ? (Theme.controlHover) : "transparent"; border.color: Theme.controlBorder; radius: 13 }
                onClicked: if (planner.undo()) undoToast.visible = false
            }
        }
        Timer { id: hideToast; interval: 8000; onTriggered: undoToast.visible = false }
        Connections {
            target: planner
            function onUndoPushed() {
                undoToast.visible = true
                hideToast.restart()
            }
        }
    }

    PlannerDialog {
        id: taskScopeDialog
        anchors.centerIn: parent
        width: Math.min(390, parent.width - 24)
        title: qsTr("Choose which occurrences to update.")
        property var availability: ({})
        property var apply: null
        property var cancel: null
        property bool cancelled: false
        standardButtons: Dialog.Cancel
        onRejected: cancelled = true
        onClosed: {
            const dismissed = cancelled ? cancel : null
            apply = null
            cancel = null
            cancelled = false
            if (dismissed) dismissed()
        }
        contentItem: ColumnLayout {
            Repeater {
                model: [qsTr("This occurrence"), qsTr("This and future occurrences"), qsTr("All occurrences")]
                delegate: PlannerButton {
                    required property string modelData
                    required property int index
                    Layout.fillWidth: true
                    text: modelData
                    enabled: index === 0 || (index === 1 ? !!taskScopeDialog.availability.future : !!taskScopeDialog.availability.all)
                    onClicked: if (taskScopeDialog.apply(index)) taskScopeDialog.close()
                }
            }
            Label {
                Layout.fillWidth: true
                visible: !!text
                wrapMode: Text.Wrap
                text: planner.error
                color: window.ink
            }
        }
    }

    // Focus start asks which mode to use (issue #74): the plain timer, or Pomodoro
    // intervals whose lengths come from Settings — never a hard-coded minute value.
    PlannerDialog {
        id: focusModeDialog
        objectName: "focusModeDialog"
        anchors.centerIn: parent
        width: Math.min(420, parent.width - 24)
        // Escape or a click beside it means "not now": nothing is started and the
        // task stays exactly as it was.
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        title: qsTr("Start focus")
        standardButtons: Dialog.Cancel
        property int taskId: 0

        function begin(intervals) {
            const id = taskId
            taskId = 0
            close()
            if (intervals ? planner.startFocusIntervals(id) : planner.startFocus(id))
                window.navigate("focus")
        }

        contentItem: ColumnLayout {
            width: parent.width
            spacing: 12
            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: window.muted
                text: qsTr("Freely runs until you stop it. Intervals work in blocks with breaks in between.")
            }
            PlannerButton {
                objectName: "focusModeFree"
                Layout.fillWidth: true
                primary: true
                implicitHeight: 44
                font.pixelSize: 15
                font.weight: Font.Medium
                text: qsTr("Freely")
                onClicked: focusModeDialog.begin(false)
            }
            PlannerButton {
                objectName: "focusModeIntervals"
                Layout.fillWidth: true
                quiet: true
                implicitHeight: 44
                font.pixelSize: 15
                font.weight: Font.Medium
                text: qsTr("In intervals")
                onClicked: focusModeDialog.begin(true)
            }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: window.faint
                font.pixelSize: 12
                text: qsTr("%1 min work · %2 min short break · long break after %3 intervals")
                          .arg(planner.focusIntervalSettings.workMinutes)
                          .arg(planner.focusIntervalSettings.shortBreakMinutes)
                          .arg(planner.focusIntervalSettings.longBreakEvery)
            }
        }
    }

    // Ask-between-intervals: the engine parks the run with a pending phase and
    // this dialog is how the user answers it.
    PlannerDialog {
        id: focusAskDialog
        objectName: "focusAskDialog"
        anchors.centerIn: parent
        width: Math.min(420, parent.width - 24)
        // Dismissing it decides nothing: the run stays parked and Play picks it up.
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        readonly property bool nextIsWork: window.intervalRun.pendingNext === "work"
        title: nextIsWork ? qsTr("Break over") : qsTr("Interval finished")

        contentItem: ColumnLayout {
            width: parent.width
            spacing: 12
            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: window.muted
                text: focusAskDialog.nextIsWork ? qsTr("The break is over. Ready for the next interval?")
                                                : qsTr("That interval is done. Take the break, or carry straight on.")
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                PlannerButton {
                    objectName: "focusAskContinue"
                    Layout.fillWidth: true
                    primary: true
                    implicitHeight: 44
                    font.pixelSize: 15
                    font.weight: Font.Medium
                    text: focusAskDialog.nextIsWork ? qsTr("Start interval") : qsTr("Take the break")
                    onClicked: {
                        focusAskDialog.close()
                        planner.continueFocusInterval()
                    }
                }
                PlannerButton {
                    objectName: "focusAskAlternative"
                    Layout.fillWidth: true
                    quiet: true
                    implicitHeight: 44
                    font.pixelSize: 15
                    font.weight: Font.Medium
                    text: focusAskDialog.nextIsWork ? qsTr("Stop here") : qsTr("Keep working")
                    onClicked: {
                        focusAskDialog.close()
                        if (focusAskDialog.nextIsWork)
                            planner.stopFocus(false)
                        else
                            planner.skipFocusIntervalBreak()
                    }
                }
            }
        }
    }

    Connections {
        target: planner
        function onFocusIntervalChanged() {
            const run = planner.focusIntervals
            const stamp = "%1/%2".arg(run.phase || "").arg(run.completedWork || 0)
            const phaseTurn = run.active && stamp !== window.intervalStamp
            if (run.active)
                window.intervalStamp = stamp
            if (run.active && !!run.pendingNext) {
                focusAskDialog.open()
                window.raiseForInterval()
            } else if (focusAskDialog.visible) {
                focusAskDialog.close()
            } else if (phaseTurn) {
                window.raiseForInterval()
            }
        }
    }

    PlannerDialog {
        id: runningOnClose
        anchors.centerIn: parent
        width: Math.min(440, parent.width - 24)
        title: qsTr("Your timer is still running")
        property bool failed: false
        property int sessionId: 0
        onAboutToShow: {
            failed = false
            sessionId = window.active.sessionId || 0
            remember.checked = false
            preferences.error = ""
        }
        function choose(stop) {
            if (sessionId !== (window.active.sessionId || 0) || (stop && sessionId && !planner.stopCurrentFocus(sessionId))) {
                failed = true
                return
            }
            if (stop) sessionId = 0
            if (remember.checked && !preferences.save("timerCloseAction", stop ? 2 : 1)) return
            window.closingConfirmed = true
            window.close()
        }
        ColumnLayout {
            width: parent.width
            spacing: 10
            Label { text: qsTr("Choose what happens to your timer when this window closes."); color: window.muted; wrapMode: Text.WordWrap; Layout.fillWidth: true }
            Repeater {
                model: [{stop: false, title: qsTr("Keep timer running"), detail: qsTr("Close the window and keep tracking in the background.")},
                        {stop: true, title: qsTr("Stop timer"), detail: qsTr("Save your tracked time, then close the window.")}]
                delegate: ItemDelegate {
                    required property var modelData
                    Layout.fillWidth: true
                    implicitHeight: 58
                    onClicked: runningOnClose.choose(modelData.stop)
                    contentItem: Column {
                        spacing: 3
                        anchors.verticalCenter: parent.verticalCenter
                        Label { text: modelData.title; font.pixelSize: 14; font.weight: Font.Medium; color: runningOnClose.palette.windowText }
                        Label { text: modelData.detail; font.pixelSize: 12; color: window.muted }
                    }
                }
            }
            CheckBox { id: remember; text: qsTr("Remember my choice") }
            Label { Layout.leftMargin: 28; text: qsTr("You can change this later in Settings."); color: window.muted; font.pixelSize: 12 }
            Label { Layout.fillWidth: true; visible: !!text; text: preferences.error; color: window.ink; wrapMode: Text.Wrap }
            Label {
                visible: runningOnClose.failed
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: window.danger
                text: qsTr("The window stayed open. Please check your timer and try again.")
            }
        }
    }

    function homeDrop(moved, target, section, after = false) {
        const to = target ? (target.goal ? "goal" : "other") : section
        const from = moved.goal ? "goal" : "other"
        const anchor = target ? target.id : 0
        if (from === to) {
            if (moved.id !== anchor) planner.moveTask(moved.id, planner.today, anchor, after)
        } else if (to === "other") {
            homeMove.task = moved
            homeMove.anchor = anchor
            homeMove.after = after
            homeMove.open()
        } else {
            assignGoal.task = moved
            assignGoal.anchor = anchor
            assignGoal.after = after
            assignGoal.open()
        }
    }

    PlannerDialog {
        id: homeMove
        anchors.centerIn: parent
        width: Math.min(420, parent.width - 24)
        property var task: ({})
        property int anchor: 0
        property bool after: false
        title: qsTr("Move to Other?")
        standardButtons: Dialog.Ok | Dialog.Cancel
        onAboutToShow: standardButton(Dialog.Ok).text = qsTr("Remove goal")
        contentItem: ColumnLayout {
            Label {
                Layout.fillWidth: true
                text: qsTr("%1 will move out of Goal work and lose its goal. Time already logged to it stays, but stops counting toward that goal.").arg(homeMove.task.title || "")
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: homeMove.palette.midlight
            }
        }
        onAccepted: window.assignTaskGoal(task, 0, () => planner.moveTask(task.id, planner.today, anchor, after))
    }

    PlannerDialog {
        id: assignGoal
        anchors.centerIn: parent
        width: Math.min(420, parent.width - 24)
        property var task: ({})
        property int anchor: 0
        property bool after: false
        readonly property var choices: planner.goals.filter(goal => !goal.archived)
        title: qsTr("Assign a goal")
        standardButtons: Dialog.Cancel
        ColumnLayout {
            width: parent.width
            spacing: 4
            Label { text: qsTr("Choose a goal for %1.").arg(assignGoal.task.title || ""); color: window.muted; wrapMode: Text.WordWrap; Layout.fillWidth: true }
            Label { visible: !assignGoal.choices.length; text: qsTr("No active goals — create one on the Goals screen."); color: window.muted; wrapMode: Text.WordWrap; Layout.fillWidth: true }
            Repeater {
                model: assignGoal.choices
                delegate: ItemDelegate {
                    required property var modelData
                    Layout.fillWidth: true
                    text: modelData.title
                    onClicked: {
                        const task = assignGoal.task
                        const anchor = assignGoal.anchor
                        const after = assignGoal.after
                        assignGoal.close()
                        window.assignTaskGoal(task, modelData.id, () => planner.moveTask(task.id, planner.today, anchor, after))
                    }
                }
            }
        }
    }

    function askRecurringOrder(task, anchor, after) {
        recurringOrder.task = task
        recurringOrder.anchor = anchor
        recurringOrder.after = after
        recurringOrder.phase = task.repeat_pin ? "unpin" : "scope"
        recurringOrder.open()
    }

    PlannerDialog {
        id: recurringOrder
        anchors.centerIn: parent
        width: Math.min(390, parent.width - 24)
        property var task: ({})
        property int anchor: 0
        property bool after: false
        property string phase: "scope"
        title: phase === "unpin" ? qsTr("Do you want to unpin this task?") : qsTr("Update recurring order")
        function apply(scope) {
            const unpin = !!task.repeat_pin
            if (planner.moveTask(task.id, task.day, anchor, after)) planner.applyOrderScope(task.id, scope, unpin)
            close()
        }
        ColumnLayout {
            width: parent.width
            spacing: 8
            Label { text: recurringOrder.task.title || ""; color: window.muted; elide: Text.ElideRight; Layout.fillWidth: true }
            Label { visible: recurringOrder.phase === "scope"; text: qsTr("Apply this change to:"); color: window.muted }
            Repeater {
                model: recurringOrder.phase === "scope" ? [qsTr("This occurrence"), qsTr("This and future occurrences"), qsTr("All occurrences")] : []
                delegate: ItemDelegate {
                    required property string modelData
                    required property int index
                    Layout.fillWidth: true
                    text: modelData
                    onClicked: recurringOrder.apply(index)
                }
            }
            RowLayout {
                visible: recurringOrder.phase === "unpin"
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                PlannerButton { text: qsTr("Cancel"); quiet: true; onClicked: recurringOrder.close() }
                PlannerButton { text: qsTr("Yes"); primary: true; onClicked: recurringOrder.phase = "scope" }
            }
        }
    }

    // Issue #77: "M" moves every selected task to one day. An empty day means the
    // Inbox — a scheduled selection can always be pulled back to unplanned.
    PlannerPopup {
        id: bulkMove
        objectName: "bulkMovePopup"
        width: 216
        autoPlace: false   // no single trigger card — the menu comes centered
        onAboutToShow: {
            const frame = parent
            x = Math.max(8, (frame.width - width) / 2)
            y = Math.max(8, (frame.height - height) / 2)
        }
        function pick(day) {
            const ids = window.selectedIds.slice()
            close()
            planner.bulkMoveToDay(ids, day)
        }
        contentItem: ColumnLayout {
            spacing: 0
            PlannerMenuItem {
                label: qsTr("Today")
                onClicked: bulkMove.pick(planner.today)
            }
            PlannerMenuItem {
                label: qsTr("Tomorrow")
                onClicked: bulkMove.pick(planner.shiftDay(planner.today, 1))
            }
            PlannerMenuItem {
                label: qsTr("Next week")
                onClicked: bulkMove.pick(planner.shiftDay(planner.today, 7))
            }
            PlannerMenuItem {
                label: qsTr("Inbox")
                iconName: "inbox"
                onClicked: bulkMove.pick("")
            }
        }
    }

    // Issue #82: the card's right-click menu. The two moves are triageTask —
    // the same moveTask call behind "T", hover and the bulk menu.
    // The menu acts on the id alone — a map handed across the C++/QML boundary
    // can arrive undefined, and an id never does.
    property int taskMenuId: 0
    property point taskMenuPoint: Qt.point(0, 0)
    function openTaskMoveMenu(id, scenePoint) {
        if (!id) return
        // The menu is for overdue cards only — the same gate as the hover
        // buttons and the right-click handler, so no route can bypass it.
        const task = allTasks.find(t => t.id === id)
        if (!task || !planner.isOverdue(task)) return
        taskMenuId = id
        taskMenuPoint = scenePoint
        taskMoveMenu.open()
    }
    PlannerPopup {
        id: taskMoveMenu
        objectName: "taskMoveMenu"
        width: 216
        autoPlace: false
        onAboutToShow: {
            const frame = parent
            x = Math.max(8, Math.min(taskMenuPoint.x, frame.width - width - 8))
            y = Math.max(8, Math.min(taskMenuPoint.y, frame.height - height - 8))
        }
        function pick(daysAhead) {
            const id = taskMenuId
            close()
            window.triageTask(id, daysAhead)
        }
        contentItem: ColumnLayout {
            spacing: 0
            PlannerMenuItem {
                label: qsTr("Move to today")
                onClicked: taskMoveMenu.pick(0)
            }
            PlannerMenuItem {
                label: qsTr("Move to tomorrow")
                onClicked: taskMoveMenu.pick(1)
            }
        }
    }

    PlannerDialog {
        id: shortcuts
        objectName: "shortcutsDialog"
        anchors.centerIn: parent
        width: Math.min(420, parent.width - 24)
        title: qsTr("Keyboard shortcuts")
        standardButtons: Dialog.Close
        ColumnLayout {
            Label { text: qsTr("N   New task") }
            Label { text: qsTr("F   Focus") }
            Label { text: qsTr("V   Show or hide other work") }
            Label { text: qsTr("Ctrl+Enter   Complete focused task") }
            Label { text: qsTr("Ctrl+K   Search commands or tasks") }
            Label { text: qsTr("Ctrl+,   Settings") }
            Label { text: qsTr("Shift+Click   Select several tasks") }
            Label { text: qsTr("M   Move the selection to a day") }
        }
    }

    // Issue #92: the two release-notes views. The timeline is the complete record —
    // declarative so it follows the language setting live; the modal trims itself to
    // fit and hands anything extra over to the timeline.
    ChangelogTimeline {
        id: changelogTimeline
        anchors.centerIn: parent
        maxHeight: window.height - 32
        maxWidth: window.width - 48
        entries: window.changelog ? window.changelog.releases(preferences.language) : []
    }

    UpdateNotesDialog {
        id: updateNotes
        anchors.centerIn: parent
        maxHeight: window.height - 32
        maxWidth: window.width - 48
        onHistoryRequested: changelogTimeline.open()
    }

    // These dialogs do not move focus on open, so Escape needs the window-level
    // route (ui-guidelines). The timeline does take focus, but keeps the same route.
    Shortcut { sequence: "Escape"; enabled: updateNotes.visible; onActivated: updateNotes.close() }
    Shortcut { sequence: "Escape"; enabled: changelogTimeline.visible; onActivated: changelogTimeline.close() }

    PlannerDialog {
        id: recurring
        anchors.centerIn: parent
        width: Math.min(500, parent.width - 24)
        title: qsTr("Recurring tasks")
        standardButtons: Dialog.Close
        readonly property var scheduled: {
            const series = new Set()
            return window.allTasks.filter(task => {
                if (!task.repeat || task.done || task.day < planner.today || series.has(task.seriesId))
                    return false
                series.add(task.seriesId)
                return true
            })
        }
        ColumnLayout {
            Label { visible: !recurring.scheduled.length; text: qsTr("No recurring tasks"); color: window.muted }
            Repeater {
                model: recurring.scheduled
                delegate: ItemDelegate {
                    required property var modelData
                    Layout.fillWidth: true
                    text: qsTr("%1 · %2").arg(modelData.title).arg(qsTr("Every %1 %2").arg(modelData.repeat).arg(modelData.repeat_unit))
                    onClicked: {
                        recurring.close()
                        taskEditor.showTask(modelData, "")
                    }
                }
            }
        }
    }

    TimeEditor {
        id: timeEditor
        shell: window
        onOpenTaskRequested: task => taskEditor.showTask(task, "")
    }

    TaskEditor {
        id: taskEditor
        objectName: "taskEditor" // test hook (#79)
        shell: window
        onFocusRequested: taskId => window.startTask(taskId)
        onLogRequested: task => timeEditor.edit({task: task.id, goal: task.goal}, planner.today)
    }

    GoalEditor {
        id: goalEditor
        onShowTasks: goalId => window.goalFilter = goalId
        onClosed: Qt.callLater(() => goalOverview.restoreFocus())
    }

    PlannerDialog {
        id: commands
        objectName: "commandPalette"
        parent: Overlay.overlay
        x: (parent.width - width) / 2
        y: Math.max(12, Math.min(92, parent.height - height - 12))
        modal: true
        padding: 0
        width: Math.min(600, parent.width - 28)
        header: null
        property bool planLayoutMode: false
        // Where the pointer last really moved, in scene coordinates. Hover signals alone are no
        // evidence of motion — scrolling fires entered/positionChanged on rows sliding under a
        // resting cursor too — so only a changed scene position counts (see QuickCapture.qml's
        // resumePointerControl; measured jitter ~0.1px per event through fractional contentY).
        property real pointerSceneX: -1
        property real pointerSceneY: -1
        // Real pointer motion moves the selection itself, Spotlight-style, so exactly one row —
        // `commandList.currentIndex` — can ever paint a fill (issue #55).
        function trackPointer(scenePos, row) {
            if (Math.abs(scenePos.x - commands.pointerSceneX) < 0.5 &&
                Math.abs(scenePos.y - commands.pointerSceneY) < 0.5)
                return
            commands.pointerSceneX = scenePos.x
            commands.pointerSceneY = scenePos.y
            commandList.currentIndex = row
        }
        readonly property var actions: [
            {group: qsTr("ACTIONS"), label: qsTr("New task"), icon: "plus", key: "N", run: () => {
                window.navigate("home")
                Qt.callLater(() => { if (window.goalCaptureField) window.goalCaptureField.forceActiveFocus() })
            }},
            {group: qsTr("ACTIONS"), label: qsTr("Recurring tasks"), icon: "repeat", run: () => recurring.open()},
            {group: qsTr("ACTIONS"), label: qsTr("Show Focus Timer"), icon: "picture-in-picture", run: () => window.showFocusTimer()},
            {group: qsTr("ACTIONS"), label: qsTr("Show / hide non-goal tasks"), icon: "filter", key: "V", run: () => window.showOther = !window.showOther},
            {group: qsTr("ACTIONS"), label: qsTr("New goal"), icon: "target", run: () => goalEditor.edit({})},
            {group: qsTr("ACTIONS"), label: qsTr("Keyboard shortcuts"), icon: "keyboard", key: "?", run: () => shortcuts.open()},
            {group: qsTr("ACTIONS"), label: qsTr("Toggle theme"), icon: window.dark ? "sun" : "moon", run: () => window.toggleTheme()},
            {group: qsTr("ACTIONS"), label: qsTr("Change Plan layout"), icon: "columns", chevron: true, run: () => {}}
        ]
        readonly property var destinations: [
            {page: "home", label: qsTr("Home"), key: "H"},
            {page: "backlog", label: qsTr("Inbox"), key: "I"},
            {page: "plan", label: qsTr("Plan"), key: "P"},
            {page: "calendar", label: qsTr("Calendar"), key: "C"},
            {page: "focus", label: qsTr("Focus"), key: "F"},
            {page: "goals", label: qsTr("Goals"), key: "G"},
            {page: "review", label: qsTr("Weekly review"), key: "R"},
            {page: "settings", label: qsTr("Settings"), key: "Ctrl+,"}
        ]
        readonly property var results: {
            const query = commandQuery.text.trim().toLocaleLowerCase()
            const layouts = [160, 210, 260, 310, 360].map((width, index) => ({
                label: [qsTr("Compact"), qsTr("Standard"), qsTr("Comfortable"), qsTr("Wide"), qsTr("Extra wide")][index],
                group: qsTr("PLAN LAYOUT"), icon: "columns", key: preferences.columnWidth === width ? "✓" : "", plain: true,
                run: () => { if (preferences.save("columnWidth", width)) { window.navigate("plan"); jumpToToday.restart() } }
            }))
            if (planLayoutMode) return layouts
            return actions
                .concat(destinations.map(item => ({group: qsTr("GO TO"), label: item.label, icon: "arrow-up-right", key: item.key, run: () => window.navigate(item.page)})))
                .concat(query ? window.allTasks.filter(task => task.title.toLocaleLowerCase().includes(query)
                        || (task.notes || "").toLocaleLowerCase().includes(query)).slice(0, 6)
                    .map(task => ({group: qsTr("TASKS"), label: task.title, icon: "check",
                    key: task.day || qsTr("Inbox"), plain: true,
                    notes: task.notes, run: () => taskEditor.showTask(task, "")})) : [])
                .concat(planner.goals.filter(goal => !goal.archived).map(goal => ({group: qsTr("GOALS"), label: goal.title, icon: "target",
                    notes: goal.noteSummary, run: () => window.navigate("goals")})))
                .filter(item => !query || item.label.toLocaleLowerCase().includes(query)
                    || (item.notes || "").toLocaleLowerCase().includes(query))
        }

        function run(index) {
            const result = results[index]
            if (!result) return
            if (result === actions[actions.length - 1]) {
                planLayoutMode = true
                commandQuery.clear()
                commandList.currentIndex = 0
                return
            }
            close()
            result.run()
        }

        onOpened: {
            planLayoutMode = false
            commandQuery.clear()
            commandList.currentIndex = 0
            commandQuery.forceActiveFocus()
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 0
            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 15
                Layout.rightMargin: 15
                Layout.preferredHeight: 55
                LineIcon { name: "search"; Layout.preferredWidth: 16; Layout.preferredHeight: 16 }
                GoalField {
                    id: commandQuery
                    Layout.fillWidth: true
                    bordered: false
                    background: null
                    placeholderText: commands.planLayoutMode ? qsTr("Change Plan layout") : qsTr("Type a command or search…")
                    Accessible.name: placeholderText
                    onTextChanged: commandList.currentIndex = 0
                    onAccepted: commands.run(commandList.currentIndex)
                    Keys.onEscapePressed: event => {
                        if (commands.planLayoutMode) { commands.planLayoutMode = false; commandQuery.clear(); event.accepted = true }
                        else event.accepted = false
                    }
                    Keys.onPressed: event => {
                        if (event.key === Qt.Key_Backspace && commands.planLayoutMode && !text.length) {
                            commands.planLayoutMode = false
                            event.accepted = true
                        }
                    }
                    Keys.onDownPressed: commandList.incrementCurrentIndex()
                    Keys.onUpPressed: commandList.decrementCurrentIndex()
                }
                PlannerButton {
                    text: "esc"; quiet: true
                    font.family: "monospace"; font.pixelSize: 10
                    implicitHeight: 24
                    onClicked: commands.close()
                }
            }
            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.menuDivider }
            ListView {
                id: commandList
                objectName: "commandList"
                Label {
                    anchors.centerIn: parent
                    visible: commands.results.length === 0
                    text: qsTr("No results.")
                    color: window.muted
                    font.pixelSize: 13
                }
                Layout.fillWidth: true
                Layout.preferredHeight: 405
                Layout.leftMargin: 7
                Layout.rightMargin: 7
                Layout.bottomMargin: 7
                model: commands.results
                clip: true
                ScrollBar.vertical: ScrollBar {}
                section.property: "group"
                section.delegate: Label {
                    required property string section
                    leftPadding: 9
                    topPadding: 12
                    bottomPadding: 5
                    text: section
                    color: Theme.glyphIdle
                    font.pixelSize: 11
                    font.letterSpacing: 1.2
                    font.weight: Font.Medium
                }
                delegate: ItemDelegate {
                    id: command
                    objectName: "commandRow"
                    required property var modelData
                    required property int index
                    width: ListView.view.width
                    height: 36
                    horizontalPadding: 12
                    verticalPadding: 0
                    text: modelData.label
                    // One paint source: the fill follows the shared selection only; hovering a
                    // row *moves* that selection (commands.trackPointer) instead of painting a
                    // second highlight next to the keyboard cursor (issue #55).
                    readonly property bool current: commandList.currentIndex === command.index
                    background: Rectangle {
                        radius: 6
                        color: command.current ? (Theme.fillSelected) : "transparent"
                    }
                    contentItem: RowLayout {
                        spacing: 12
                        LineIcon { Layout.preferredWidth: 16; Layout.preferredHeight: 16; name: command.modelData.icon || ""; ink: command.current ? window.ink : window.faint }
                        Label { Layout.fillWidth: true; text: command.text; textFormat: Text.PlainText; elide: Text.ElideRight; color: command.current ? window.ink : window.muted; font.pixelSize: 13 }
                        LineIcon { visible: !!command.modelData.chevron; name: "chevron-right"; Layout.preferredWidth: 14; Layout.preferredHeight: 14; ink: window.faint }
                        Label { visible: !!command.modelData.key && !!command.modelData.plain; text: command.modelData.key || ""; color: Theme.glyphIdle; font.pixelSize: 11 }
                        Rectangle {
                            visible: !!command.modelData.key && !command.modelData.plain
                            Layout.preferredWidth: Math.max(20, chipText.implicitWidth + 10)
                            Layout.preferredHeight: 20
                            radius: 4
                            color: Theme.surface
                            border.color: window.edge
                            Label { id: chipText; anchors.centerIn: parent; text: command.modelData.key || ""; color: window.muted; font.pixelSize: 10; font.family: "monospace" }
                        }
                    }
                    MouseArea {
                        anchors.fill: parent
                        acceptedButtons: Qt.NoButton
                        hoverEnabled: true
                        onEntered: commands.trackPointer(mapToItem(null, mouseX, mouseY), index)
                        onPositionChanged: commands.trackPointer(mapToItem(null, mouseX, mouseY), index)
                    }
                    onClicked: commands.run(index)
                }
            }
        }
    }
}
