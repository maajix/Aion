import QtQuick
import QtQuick.Window
import QtTest
import "../../src"
import aion

// Issue #55 class B, Loader variant: Home's goalFilters menu wraps every row in a Loader
// (separator rows share the delegate) and its comment warns that attached ListView.view is
// unreliable there — measured true: inside a Loader's sourceComponent it is null, so those
// rows never see the view's focus state and only ever paint on hover. This suite pins that
// goalFilters' shape can never show two selected-looking rows at once under the fix, through
// the real shared components. Same hover-forcing and mouse-only constraints as
// tst_MenuSingleHighlight.
TestCase {
    id: testCase
    name: "MenuSingleHighlightLoader"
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
                delegate: Loader {
                    id: rowDelegate
                    required property var modelData
                    width: list.width
                    height: item ? item.implicitHeight : 0
                    sourceComponent: rowComp
                    // Exactly the shipped goalFilters shape (Main.qml): the component lives inside
                    // the delegate, so it can read the Loader's modelData — a file-level Component
                    // cannot see ids declared in a delegate's inner component scope (the committed
                    // version referenced rowDelegate from there and threw ReferenceError).
                    Component {
                        id: rowComp
                        PlannerMenuItem {
                            // Inside a Loader the attached ListView.view is unreliable; size to the delegate.
                            width: rowDelegate.width
                            label: rowDelegate.modelData
                        }
                    }
                }
            }
        }
    }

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

    // Baseline: opened and focused, nothing hovered. Loader-wrapped rows cannot see the
    // attached view state (ListView.view is null inside a Loader's sourceComponent — measured,
    // and why goalFilters sizes rows to its Loader host), so the keyboard cursor never paints
    // there; that invisibility predates issue #55 and is out of scope. What IS in scope: no
    // second fill ever appears next to another paint reason.
    function test_open_focused_never_more_than_one() {
        openMenu()
        verify(painted() <= 1, "at most one row paints, got " + painted())
    }

    // Hover a different row: the hovered row lights exactly once — no companion fill.
    function test_hover_other_row_keeps_one_painted() {
        openMenu()
        var r = rows()
        mouseMove(r[2], r[2].width / 2, r[2].height / 2)
        wait(300)
        compare(painted(), 1)
    }

    // Hover the row at currentIndex: still one fill.
    function test_hover_current_row_keeps_one_painted() {
        openMenu()
        var r = rows()
        mouseMove(r[0], r[0].width / 2, r[0].height / 2)
        wait(300)
        compare(painted(), 1)
    }

    // Leaving the list: nothing is left glowing.
    function test_pointer_leaves_keeps_one_painted() {
        openMenu()
        var r = rows()
        mouseMove(r[2], r[2].width / 2, r[2].height / 2)
        wait(300)
        mouseMove(host, 5, 5)
        wait(300)
        verify(painted() <= 1, "at most one row paints after leaving, got " + painted())
    }
}
