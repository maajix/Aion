import QtQuick
import QtQuick.Window
import QtTest
import "../../src"
import aion

// Issue #55 acceptance, combo-popup side (class A): GoalSelect is the dropdown behind
// TaskEditor's goal picker, PreferencesView (×4) and GoalEditor. Its rows are PlannerMenuItem
// with hover painting on, while `active` follows the ComboBox's highlightedIndex — two fill
// reasons that can sit on different rows at once. The fix makes this list QuickCapture-style:
// one paint source (`active`), with hover MOVING the shared highlightedIndex instead of
// painting its own row. This suite pins that contract with mouse scenarios through the real
// component; the arrow-key mix (hover a row, then an arrow away) is guarded by
// goalSelectPopupSingleHighlight in regressions.cpp, because synthesized keys abort
// qmltestrunner on this platform. Hover painting is forced per delegate as everywhere else
// in the #55 suites — offscreen defaults would hide the second paint source.
TestCase {
    id: testCase
    name: "GoalSelectSingleHighlight"
    when: windowShown

    Window {
        id: host
        width: 420
        height: 600
        visible: true
        Column {
            anchors.fill: parent
            Item { width: 1; height: 120 }
            GoalSelect {
                id: pick
                objectName: "goalSelect"
                width: 300
                model: ["alpha", "beta", "gamma", "delta", "epsilon"]
            }
            Item { width: 1; height: 120 }
        }
    }

    // The popup reparents to the window overlay; walk from the root like tst_SingleHighlight.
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

    // Rows whose selection background has non-zero alpha (crossfade included).
    function painted() {
        var n = 0
        rows().forEach(function (row) {
            var bg = row.background
            if (!!bg && bg.color.a > 0)
                ++n
        })
        return n
    }

    function openPopup() {
        host.requestActivate()
        pick.forceActiveFocus()
        pick.popup.open()
        var view = null
        for (var t = 0; t < 40 && !view; ++t) { wait(50); view = findView(host.contentItem) }
        verify(!!view, "popup list present")
        tryCompare(view, "count", 5)
        rows().forEach(function (row) { row.hoverEnabled = true }) // desktop hover effects on
        wait(400) // enter + crossfade settled
    }

    function init() {
        pick.currentIndex = -1
        if (pick.popup.visible) {
            mouseMove(host, 5, 5) // pointer out of the popup first
            pick.popup.close()
            wait(300)
        }
        mouseMove(host, 5, 5)
    }

    // Opened with a remembered selection: exactly one row paints.
    function test_open_one_painted() {
        pick.currentIndex = 2
        openPopup()
        compare(painted(), 1)
    }

    // Hover takes the shared highlight over — never a second fill next to the old one.
    function test_hover_moves_highlight_keeps_one_painted() {
        pick.currentIndex = 2
        openPopup()
        var r = rows()
        mouseMove(r[3], r[3].width / 2, r[3].height / 2)
        tryCompare(pick, "highlightedIndex", 3)
        wait(300)
        compare(painted(), 1)
    }

    // Hover the selected row itself: one highlight.
    function test_hover_current_row_keeps_one_painted() {
        pick.currentIndex = 2
        openPopup()
        var r = rows()
        mouseMove(r[2], r[2].width / 2, r[2].height / 2)
        wait(300)
        compare(painted(), 1)
    }

    // The popup opens while the pointer already rests on a different row (Qt delivers the
    // enter as rows appear under it): still one fill.
    function test_open_under_resting_pointer_keeps_one_painted() {
        pick.currentIndex = 0
        pick.popup.open()
        wait(60)
        var view = findView(host.contentItem)
        verify(!!view, "list present early")
        tryCompare(view, "count", 5)
        rows().forEach(function (row) { row.hoverEnabled = true })
        var row4 = rows()[4]
        mouseMove(row4, row4.width / 2, row4.height / 2)
        wait(500)
        compare(painted(), 1)
    }

    // Pointer leaves the popup after hovering: the single fill stays on the highlighted row.
    function test_pointer_leaves_keeps_one_painted() {
        pick.currentIndex = 2
        openPopup()
        var r = rows()
        mouseMove(r[4], r[4].width / 2, r[4].height / 2)
        wait(300)
        mouseMove(host, 5, 5)
        wait(300)
        compare(painted(), 1)
    }
}
