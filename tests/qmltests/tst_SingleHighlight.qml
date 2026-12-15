import QtQuick
import QtQuick.Window
import QtTest
import "../../src"
import aion

// Issue #55 acceptance, quick-capture side: at every moment exactly one row of the goal
// suggestion popup paints a selection background — after arrow navigation, while hovering a
// different row, and while hovering the cursor's own row. The class defect ("painted=2")
// slipped PR #30's review because offscreen harnesses run without desktop hover effects;
// this suite therefore forces `hoverEnabled` on every delegate (the same trick as
// captureSuggestionSingleHighlight in regressions.cpp) so the check cannot depend on
// QT_QUICK_CONTROLS_HOVER_ENABLED at launch. Synthesized keys abort qmltestrunner on this
// platform, so arrow navigation sets exactly the state Keys.onDownPressed computes; real
// keystrokes stay covered by the regressions suite.
TestCase {
    id: testCase
    name: "SingleHighlight"
    when: windowShown

    QtObject {
        id: stub
        property var goals: [
            {id: 1, title: "alpha", color: "#a855f7"},
            {id: 2, title: "alberta", color: "#3b82f6"},
            {id: 3, title: "alfred", color: "#22c55e"}
        ]
        property var saved: []
        function saveTask(id, data) { stub.saved.push(data); return true }
    }

    Window {
        id: host
        width: 520
        height: 400
        visible: true
        property bool addFirst: false
        function setTaskInsertion(first) { host.addFirst = first; return true }
        Column {
            anchors.fill: parent
            QuickCapture {
                id: capture
                width: parent.width
                store: stub
                day: ""
            }
        }
    }

    // The popup reparents its content to the window overlay, so walk from the window root.
    function findView(item) {
        for (var i = 0; i < item.children.length; ++i) {
            var c = item.children[i]
            if (c.count !== undefined && c.currentIndex !== undefined && c.model !== undefined
                && typeof c.itemAtIndex === "function")
                return c
            var deeper = findView(c)
            if (deeper) return deeper
        }
        return null
    }

    // Rows the popup currently shows, top to bottom.
    function rows() {
        var view = findView(host.contentItem)
        var out = []
        for (var i = 0; i < view.count; ++i) {
            var row = view.itemAtIndex(i)
            if (row && row.visible)
                out.push(row)
        }
        return out
    }

    // Painted selection backgrounds: the delegate's fill is a Rectangle whose color animates
    // between "transparent" and Theme.fillHover, so any non-zero alpha counts — including a
    // crossfade still in flight. Callers settle with wait() first.
    function painted() {
        var n = 0
        rows().forEach(function (row) {
            var bg = row.background
            if (!!bg && bg.color.a > 0)
                ++n
        })
        return n
    }

    // Open the goal picker over three matching goals and turn on each delegate's own hover
    // painting — the desktop situation with hover effects enabled.
    function openPicker() {
        capture.dismissed = false
        capture.keyboardDriven = false
        capture.highlighted = 0
        // Same hand-off as tst_QuickCapture: the window must be activated before an item in it
        // can hold active focus offscreen.
        host.requestActivate()
        capture.field.forceActiveFocus()
        tryCompare(capture.field, "activeFocus", true)
        capture.field.text = "#al"
        var view = null
        for (var t = 0; t < 40 && !view; ++t) { wait(50); view = findView(host.contentItem) }
        verify(!!view, "goal suggestion list opened")
        tryCompare(view, "count", 3)
        rows().forEach(function (row) { row.hoverEnabled = true })
        wait(400) // popup enter animation and any highlight crossfade must have settled
    }

    function init() {
        capture.field.clear()
        capture.dismissed = false
        capture.keyboardDriven = false
        capture.highlighted = 0
    }

    // Baseline: with the picker open and nothing hovered, exactly one row is painted.
    function test_baseline_one_painted() {
        openPicker()
        compare(painted(), 1)
    }

    // Arrow navigation (the state Keys.onDownPressed computes): still exactly one.
    function test_arrow_navigation_keeps_one_painted() {
        openPicker()
        capture.keyboardDriven = true
        capture.highlighted = 1
        wait(300)
        compare(painted(), 1)
        capture.highlighted = 2
        wait(300)
        compare(painted(), 1)
    }

    // Hovering a different row than the keyboard cursor: the pointer takes the single shared
    // highlight over — never a second fill next to the keyboard one (the issue report).
    function test_hover_other_row_keeps_one_painted() {
        openPicker()
        capture.keyboardDriven = true
        capture.highlighted = 2
        wait(300)
        compare(painted(), 1)

        var row = rows()[0]
        mouseMove(row, row.width / 2, row.height / 2)
        // A teleport into a row is one real move: pointer control resumes onto it.
        tryCompare(capture, "highlighted", 0)
        wait(300)
        compare(painted(), 1)
    }

    // Hovering the cursor's own row: one highlight, no double paint and no flicker.
    function test_hover_cursor_row_keeps_one_painted() {
        openPicker()
        capture.keyboardDriven = true
        capture.highlighted = 1
        wait(300)
        var row = rows()[capture.highlighted]
        mouseMove(row, row.width / 2 - 4, row.height / 2)
        tryCompare(capture, "highlighted", 1)
        wait(300)
        compare(painted(), 1)
    }

    // Arrow away while the pointer rests in the list: the resting hover must not keep its
    // own fill beside the keyboard row (PR #30's regression, guarded here as well).
    function test_arrow_away_from_resting_pointer_keeps_one_painted() {
        openPicker()
        var row = rows()[0]
        mouseMove(row, row.width / 2, row.height / 2)
        tryCompare(capture, "highlighted", 0)
        wait(300)

        capture.keyboardDriven = true
        capture.highlighted = 2
        wait(300)
        compare(painted(), 1)
    }
}
