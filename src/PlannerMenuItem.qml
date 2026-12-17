import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import aion

// One row inside a PlannerPopup list.
//
// 32px tall with a radius-6 hover/keyboard highlight (`Theme.fillHover`, or
// `Theme.dangerSoft` for destructive rows), a fixed-width leading checkmark slot so
// labels align whether checked or not, an optional icon or colour-dot column, and an
// optional trailing shortcut. Labels elide. Destructive rows are danger-coloured
// text only — no fill at rest.
//
// Highlight follows hover (unless `delegateHoverEnabled` is false), the keyboard
// current item of a focused ListView (or the row's own focus outside a view), or
// `active` for lists whose highlight is driven from outside (typeahead completion).
// Enter/Space activate a focused row; Up/Down move through the containing ListView.
ItemDelegate {
    id: row

    property string label: ""            // row title
    property string shortcutText: ""         // trailing hint, e.g. "Ctrl+,"
    property string iconName: ""             // leading LineIcon glyph
    property color dotColor: "transparent"   // leading colour dot; wins over the icon
    property bool selected: false             // checkmark in the fixed leading slot
    property bool destructive: false         // danger text, dangerSoft highlight
    property bool reserveCheckSlot: true     // false for menus that never check rows
    property bool active: false              // external highlight (typeahead lists)
    // False where an owner drives the highlight itself (the quick-capture goal picker): with
    // desktop hover effects on, ItemDelegate.hovered would light the row under a resting
    // pointer next to the owner's row — two rows look selected at once.
    property bool delegateHoverEnabled: true

    // A vertical ListView sizes delegates to their content, so a row inside one would be only as
    // wide as its text: the highlight stopped short and a trailing shortcut trailed the label
    // instead of sitting at the row end. Outside a view the caller or layout decides.
    width: ListView.view ? ListView.view.width : implicitWidth
    implicitHeight: 32
    horizontalPadding: 8
    verticalPadding: 0
    font.pixelSize: 13
    Accessible.name: label

    // Issue #55 class B: a focused menu paints its current row via `isCurrentItem &&
    // activeFocus` while ItemDelegate lights the hovered row — when the pointer rests on one
    // row and the keyboard highlights another, two rows look selected at once. A menu has one
    // cursor, so hovering moves it (native-menu convention): both paint reasons then always
    // land on the same row, and Enter activates the row under the pointer. Only while the
    // view is focused — unfocused lists have no cursor paint to collide with. Rows whose
    // owner drives the highlight itself (`delegateHoverEnabled: false`, quick capture and
    // GoalSelect) keep their own rules; Loader-wrapped rows never see the attached view
    // anyway (goalFilters), so both behave exactly as before. Suppression variants were
    // measured out on Qt 6.8: cross-row bindings over `ListView.view.children` never get
    // re-evaluated when a sibling's `hovered` flips, QQuickItem rejects added properties for
    // a shared claim, and HoverHandlers reparented at runtime crash popup teardown
    // (desktopFlows). Moving the cursor reacts through `currentIndex`, which notifies.
    onHoveredChanged: {
        const view = ListView.view
        if (!hovered || !delegateHoverEnabled || !view || !view.activeFocus)
            return
        // The delegate's `index` is only visible at the instantiation site, never inside a
        // separate-file type (and attached `ListView.view` in JS gives the view while rows
        // are children of its contentItem), so derive it by rank: sibling rows share one
        // parent and are laid out top to bottom in model order — y is monotonic even after
        // recycling or scrolling. PlannerMenuItem children of that host are exactly its rows.
        const host = row.parent
        if (!host)
            return
        const siblings = host.children.filter(s => s.delegateHoverEnabled !== undefined)
        siblings.sort((a, b) => a.y - b.y)
        for (let i = 0; i < siblings.length; ++i) {
            if (siblings[i] === row) {
                view.currentIndex = i
                break
            }
        }
    }

    highlighted: (row.delegateHoverEnabled && hovered) || active
        || (ListView.view
            ? ListView.isCurrentItem && ListView.view.activeFocus
            : activeFocus)

    background: Rectangle {
        radius: 6
        color: row.highlighted ? (row.destructive ? Theme.dangerSoft : Theme.fillHover) : "transparent"
        Behavior on color { ColorAnimation { duration: Motion.fast; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut } }
    }

    contentItem: RowLayout {
        spacing: 8
        // Fixed check slot — labels line up whether a row is checked or not.
        Item {
            visible: row.reserveCheckSlot
            Layout.preferredWidth: 16
            LineIcon {
                anchors.centerIn: parent
                visible: row.selected
                name: "check"
                width: 14; height: 14
                ink: Theme.textSecondary
            }
        }
        // Optional icon / dot column.
        Item {
            visible: row.iconName !== "" || row.dotColor !== "transparent"
            Layout.preferredWidth: 16
            LineIcon {
                anchors.centerIn: parent
                visible: row.iconName !== ""
                name: row.iconName
                width: 14; height: 14
                ink: Theme.textSecondary
            }
            Rectangle {
                anchors.centerIn: parent
                visible: row.dotColor !== "transparent"
                width: 7; height: 7; radius: 4
                color: row.dotColor
            }
        }
        Label {
            Layout.fillWidth: true
            text: row.label
            textFormat: Text.PlainText
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter
            color: row.destructive ? Theme.dangerText : Theme.textPrimary
        }
        Label {
            visible: row.shortcutText !== ""
            // RowLayout spacing is 8; this margin is on top of it, so the gap between label and
            // shortcut never falls below 24px even when the label elides, and layout margins count
            // towards implicitWidth, i.e. towards the width a popup sizes itself to.
            Layout.leftMargin: 16
            text: row.shortcutText
            textFormat: Text.PlainText
            color: Theme.textTertiary
            font.family: "monospace"
            font.pixelSize: 10
        }
    }
}
