import QtQuick
import QtQuick.Window
import QtTest
import "../../src"
import aion

// Issue #55 acceptance, menu-popup side (class B): every menu that grabs active focus on
// open — goalFilters on Home, the appMenu in the top bar, TimeEditor's goal menu — is a
// PlannerPopup whose ListView holds PlannerMenuItem rows. The row at currentIndex paints via
// `isCurrentItem && view.activeFocus`, and ItemDelegate lights the hovered row: when those
// two reasons land on different rows, the menu shows two selected-looking rows at once.
// This suite replicates that pattern with the real shared components and demands exactly one
// painted fill in every state. Offscreen runs default ItemDelegate to hover-off, so each
// delegate's own hover painting is forced on here (same trick as tst_SingleHighlight) — the
// check must not depend on QT_QUICK_CONTROLS_HOVER_ENABLED at launch. Synthesized keys abort
// qmltestrunner on this platform; real keystrokes stay covered by focusedMenuHoverSingleHighlight
// in regressions.cpp, which drives the actual app menus.
TestCase {
    id: testCase
    name: "MenuSingleHighlight"
    when: windowShown

    Window {
        id: host
        width: 360
        height: 520
        visible: true
        Rectangle {
            id: menuAnchor
            objectName: "anchor"
            x: 40; y: 80; width: 160; height: 32
            color: Theme.surfaceRaised
        }
        PlannerPopup {
            id: menu
            parent: menuAnchor
            trigger: menuAnchor
            width: 224
            onOpened: list.forceActiveFocus()
            contentItem: ListView {
                id: list
                clip: true
                spacing: 0
                implicitHeight: contentHeight
                model: ["row zero", "row one", "row two", "row three"]
                delegate: PlannerMenuItem {
                    required property string modelData
                    label: modelData
                }
            }
        }
    }

    // Rows are the only children carrying a label + highlighted without an objectName.
    function rows() {
        var out = []
        function walk(item) {
            for (var i = 0; i < item.children.length; ++i) {
                var c = item.children[i]
                if (c.objectName === "" && c.label !== undefined && c.highlighted !== undefined
                    && c.visible)
                    out.push(c)
                walk(c)
            }
        }
        walk(host.contentItem)
        return out
    }

    // Rows painting a selection background (non-zero fill alpha, crossfade included);
    // callers settle with wait() first.
    function painted() {
        var n = 0
        rows().forEach(function (r) { if (!!r.background && r.background.color.a > 0) ++n })
        return n
    }

    function openMenu() {
        host.requestActivate()
        menu.open()
        for (var t = 0; t < 40 && rows().length !== 4; ++t)
            wait(50)
        compare(rows().length, 4, "four menu rows present")
        rows().forEach(function (r) { r.hoverEnabled = true }) // desktop hover effects on
        wait(400) // enter transition and any crossfade settled
    }

    function init() {
        if (menu.visible) menu.close()
        mouseMove(host, 5, 5)
        wait(150)
    }

    // Baseline: opened and focused, nothing hovered — the current row paints once.
    function test_open_focused_one_painted() {
        openMenu()
        compare(painted(), 1)
    }

    // Hover a different row while the list keeps focus and its currentIndex: before the fix
    // the hovered row painted NEXT TO the focused current one (painted=2, persistent).
    function test_hover_other_row_keeps_one_painted() {
        openMenu()
        var r = rows()
        mouseMove(r[2], r[2].width / 2, r[2].height / 2)
        wait(300)
        compare(painted(), 1)
    }

    // Hover the current row itself: one fill, no doubling.
    function test_hover_current_row_keeps_one_painted() {
        openMenu()
        var r = rows()
        mouseMove(r[0], r[0].width / 2, r[0].height / 2)
        wait(300)
        compare(painted(), 1)
    }

    // Leaving the list hands the single fill back to the focused current row.
    function test_pointer_leaves_keeps_one_painted() {
        openMenu()
        var r = rows()
        mouseMove(r[2], r[2].width / 2, r[2].height / 2)
        wait(300)
        mouseMove(host, 5, 5)
        wait(300)
        compare(painted(), 1)
    }
}
