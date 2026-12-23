import QtQuick
import QtQuick.Window
import QtTest
import "../../src"
import aion

// Issue #98: the TaskEditor's action bar (Cancel / Save, Focus / Log work / Delete…, and
// the modal rail's "Delete task") sat at the END of the scrollable form content. At low
// window heights (~470 px) the whole row fell below the visible edge — reaching any action
// required scrolling first. The acceptance this suite pins: with a short window, every
// action bar is fully inside the popup without any scrolling, while the form itself keeps
// scrolling internally (the scroll area must actually be scrollable in each fixture, so
// the assertion can never pass because "everything happened to fit").
//
// The editor needs a `planner` context object; qmltestrunner provides none, so the stub is
// declared on the TestCase — the component root's properties resolve for nested components
// by unqualified name (measured: only the file root registers them; a property on an inner
// Window does not reach TaskEditor.qml). Shadows nothing here because no C++ context
// property exists in this harness.
TestCase {
    id: testCase
    name: "TaskEditorFooter"
    when: windowShown

    function stubGoals() {
        const colors = ["#e07b39", "#4a90d9", "#5cb85c", "#d9534f", "#9b59b6",
                        "#f0ad4e", "#1abc9c", "#e84393", "#3498db", "#7f8c8d"]
        const out = []
        for (let i = 0; i < colors.length; ++i)
            out.push({id: i + 1, title: "Goal " + (i + 1), color: colors[i]})
        return out
    }

    property var planner: QtObject {
        property var goals: stubGoals()
        property string error: ""
        property var tasks: []
        property string today: "2026-12-23"
        property int localeRevision: 0
        function clearError() {}
        function noteHtml(n) { return n || "" }
        function loggedSessions(id) { return [] }
        function saveTask(id, data) { return true }
        function hasPastTime(id) { return false }
        function setDone(id, done) {}
        function removeTask(id, scope) { return true }
        function stopRepeating(id, scope) { return true }
        function setRepeatPin(id, pin) {}
        property string systemTimeZone: "UTC" // read as a property (not called) in TaskEditor
        function localDayLabel(rev, text, fmt) { return text }
        function formatNote(doc, start, end, style) {}
        function toggleCheck(doc, pos) {}
    }

    Window {
        id: host
        width: 560
        height: 530
        visible: true

        Item {
            id: anchorSource // stand-in for the card a compact popup anchors beside
            x: 40; y: 60; width: 120; height: 28
        }

        TaskEditor {
            id: editor
            objectName: "taskEditor"
            shell: QtObject {
                property bool taskScopeOpen: false
                function askTaskEdit(task, commit, revert) { return commit(0) }
            }
        }
    }

    // --- helpers -------------------------------------------------------------

    function resizeWindow(h) {
        if (editor.visible) {
            editor.close()
            wait(250) // exit transition
        }
        host.height = h
        tryCompare(host, "height", h)
        wait(100) // layout settled
    }

    function openModal(task) {
        editor.showTask(task, "", undefined)
        verify(editor.visible, "editor opened (modal)")
        wait(450) // enter transition + layout settled
    }

    function openCompact(task) {
        editor.showTask(task, "", anchorSource)
        verify(editor.visible, "editor opened (compact)")
        wait(450)
    }

    function chainVisible(item) {
        for (var i = item; i && i !== host.contentItem; i = i.parent)
            if (!i.visible)
                return false
        return true
    }

    // Fully inside the window's content area — every ancestor visible, mapped rect
    // within bounds. "Visible and clickable without scrolling" in scene terms.
    function fullyVisible(item) {
        if (!item || !chainVisible(item))
            return false
        var a = item.mapToItem(host.contentItem, 0, 0)
        var b = item.mapToItem(host.contentItem, item.width, item.height)
        return a.x >= -0.5 && a.y >= -0.5
            && b.x <= host.contentItem.width + 0.5 && b.y <= host.contentItem.height + 0.5
    }

    function findButton(item, text) {
        if (item.visible && item.text !== undefined && item.text === text
            && item.checked !== undefined && chainVisible(item)) // AbstractButton surface
            return item
        // `.children`, not `.childItems`: the window's root contentItem does not expose
        // childItems here (measured), and this is how the sibling suites walk.
        for (var i = 0; i < item.children.length; ++i) {
            var found = findButton(item.children[i], text)
            if (found)
                return found
        }
        return null
    }

    // Controls-2 ScrollViews duck-type on availableWidth + a Flickable contentItem.
    function findScrollables(item, out) {
        if (item.visible && item.availableWidth !== undefined && item.contentItem !== undefined
            && item.contentItem.contentY !== undefined && chainVisible(item))
            out.push(item)
        for (var i = 0; i < item.children.length; ++i)
            findScrollables(item.children[i], out)
        return out
    }

    // The fixture must genuinely overflow: otherwise "footer visible" could pass because
    // nothing scrolls, which is not the situation issue #98 is about.
    function assertScrolledArea() {
        var areas = findScrollables(host.contentItem, [])
        verify(areas.length > 0, "a scroll area is present")
        var scrollable = areas.some(function (s) {
            return s.contentItem.contentHeight > s.height + 4
        })
        verify(scrollable, "form content overflows its viewport (scrolling is needed)")
    }

    function deleteButton() {
        return findButton(host.contentItem, "Delete task")
    }

    // --- tests ---------------------------------------------------------------

    // Modal task editor (existing task, expanded) at 560×530: the rail's "Delete task"
    // must sit inside the window without scrolling. Pre-fix it is the last item of the
    // scrollable details column and falls below the bottom edge.
    function test_modal_delete_visible_at_low_height() {
        resizeWindow(530)
        openModal({id: 7, title: "Ship issue 98", day: "2026-12-23"})
        verify(editor.modalMode, "fixture is the modal task editor")
        assertScrolledArea()
        var del = deleteButton()
        verify(!!del, "'Delete task' button present")
        verify(fullyVisible(del),
               "'Delete task' fully visible without scrolling at 560x530")
    }

    // Even lower (the owner reproduced at ~470 px): still pinned.
    function test_modal_delete_visible_at_very_low_height() {
        resizeWindow(468)
        openModal({id: 7, title: "Ship issue 98", day: "2026-12-23"})
        verify(editor.modalMode, "fixture is the modal task editor")
        assertScrolledArea()
        var del = deleteButton()
        verify(!!del, "'Delete task' button present")
        verify(fullyVisible(del),
               "'Delete task' fully visible without scrolling at 560x468")
    }

    // The action bar is OUTSIDE the scroll area: scrolling the rail to either end must
    // not move or clip it. (Pre-fix it rides the content and slides away.)
    function test_modal_delete_stays_visible_when_rail_scrolled() {
        resizeWindow(530)
        openModal({id: 7, title: "Ship issue 98", day: "2026-12-23"})
        var del = deleteButton()
        verify(!!del && fullyVisible(del), "'Delete task' visible after open")
        var yBefore = del.mapToItem(host.contentItem, 0, 0).y

        var rail = null
        findScrollables(host.contentItem, []).forEach(function (s) {
            if (s.contentItem.contentHeight > s.height + 4)
                rail = s
        })
        verify(!!rail, "details rail is scrollable")
        rail.contentItem.contentY = rail.contentItem.contentHeight - rail.contentItem.height
        wait(150)
        verify(fullyVisible(del), "'Delete task' still visible at the end of the scroll")
        rail.contentItem.contentY = 0
        wait(150)
        var yAfter = del.mapToItem(host.contentItem, 0, 0).y
        verify(Math.abs(yAfter - yBefore) < 2,
               "'Delete task' stays anchored (was " + yBefore + ", now " + yAfter + ")")
    }

    // Compact anchored popup (right-click → Edit): its action row ("Details" /
    // "Delete task") is the last form item — hidden below the fold pre-fix.
    function test_compact_delete_visible_at_low_height() {
        resizeWindow(530)
        openCompact({id: 7, title: "Ship issue 98", day: "2026-12-23"})
        verify(editor.compact, "fixture is the compact anchored popup")
        assertScrolledArea()
        var del = deleteButton()
        verify(!!del, "'Delete task' button present")
        verify(fullyVisible(del),
               "'Delete task' fully visible without scrolling at 560x530 (compact)")
    }

    // New-task form (no id): Cancel/Save are the last scroll items — below the edge at
    // ~470 px pre-fix.
    function test_new_task_footer_visible_at_low_height() {
        resizeWindow(468)
        openModal({})
        verify(!editor.modalMode && !editor.compact, "fixture is the new-task form")
        assertScrolledArea()
        var cancel = findButton(host.contentItem, "Cancel")
        var save = findButton(host.contentItem, "Save")
        verify(!!cancel && !!save, "Cancel and Save buttons present")
        verify(fullyVisible(cancel), "'Cancel' fully visible without scrolling at 560x468")
        verify(fullyVisible(save), "'Save' fully visible without scrolling at 560x468")
    }

    function cleanup() {
        if (editor.visible) {
            editor.close()
            wait(250)
        }
    }
}
