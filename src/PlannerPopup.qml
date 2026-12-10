import QtQuick
import QtQuick.Controls
import aion

// Shared shell for every menu, dropdown and picker popup.
//
// One card style: `surfaceRaised` fill, 1px `Theme.border`, radius 8, 4px padding,
// a subtle offset drop shadow, enter as opacity + scale from the trigger's corner
// (`Motion.popover`), exit as opacity only (`Motion.exit`). Reduced motion comes
// from the Motion tokens — call sites write no ternaries.
//
// Placement: set `trigger` (defaults to the parent) and the side/alignment flags;
// the popup flips above when there is no room below and clamps its x/y so it never
// leaves the window. Set `autoPlace: false` only for popups that keep their own x/y.
Popup {
    id: popup

    // The item this popup opens from. Defaults to the parent. Placement, transform
    // origin and focus return follow it.
    property Item trigger: null
    readonly property Item anchor: trigger ?? (parent as Item)

    // Preferred placement relative to `anchor`.
    property bool preferAbove: false     // open above instead of below
    property bool alignRight: false      // right edge flush with the trigger's right edge
    property bool matchWidth: false      // width follows the trigger (comboboxes)
    property int gap: 5                  // px between the trigger's edge and the popup
    property bool autoPlace: true        // false keeps caller-set x/y
    property bool returnFocusOnClose: false
    // Side actually used after flipping; read-only by convention.
    property bool placedAbove: false
    // Height the shell clamped to on the last placement, -1 when it did not clamp.
    property real clampedHeight: -1

    padding: 4
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside | Popup.CloseOnPressOutsideParent

    // Offset fills instead of a blur effect: the QtQuick.Effects shadow pass renders
    // nothing on this software-GL stack, and unblurred 2px/4px slabs under a radius-8
    // card read as elevation without the shader dependency.
    background: Item {
        Rectangle {
            anchors.fill: parent
            y: 4
            radius: 9
            color: Qt.alpha(Theme.popupShadow, Theme.dark ? 0.5 : 0.13)
        }
        Rectangle {
            anchors.fill: parent
            y: 2
            radius: 8
            color: Qt.alpha(Theme.popupShadow, Theme.dark ? 0.35 : 0.09)
        }
        Rectangle {
            anchors.fill: parent
            radius: 8
            color: Theme.surfaceRaised
            border.width: 1
            border.color: Theme.border
        }
    }

    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Motion.popover; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut }
            NumberAnimation { property: "scale"; from: Motion.enterScale; to: 1; duration: Motion.popover; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut }
        }
    }
    exit: Transition {
        NumberAnimation { property: "opacity"; from: 1; to: 0; duration: Motion.exit; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut }
    }

    onAboutToShow: place()
    // Popups shown through a `visible` binding (not open()) never emit aboutToShow,
    // so re-run placement there too; a second pass with unchanged values is a no-op.
    onVisibleChanged: if (visible) Qt.callLater(place)
    onClosed: if (returnFocusOnClose && anchor) anchor.forceActiveFocus()

    function place() {
        const a = anchor, p = popup.parent
        if (!autoPlace || !a || !p) return
        const frame = Overlay.overlay ?? (Window.window ? Window.window.contentItem : null)
        if (!frame) return
        const po = p.mapToItem(frame, 0, 0)
        const ao = a.mapToItem(frame, 0, 0)
        if (matchWidth) width = a.width
        // Only undo our own clamp: a caller that sets `height` or sizes from content
        // keeps whatever it asked for.
        if (clampedHeight >= 0 && height === clampedHeight) height = implicitHeight
        clampedHeight = -1

        const roomBelow = frame.height - (ao.y + a.height + gap)
        const roomAbove = ao.y - gap
        const above = preferAbove || (height > roomBelow && roomAbove > roomBelow)
        placedAbove = above
        // Never overflow: cap the height at what the chosen side can show.
        if (above ? height > roomAbove : height > roomBelow) {
            clampedHeight = Math.max(40, above ? roomAbove : roomBelow)
            height = clampedHeight
        }

        y = above ? ao.y - po.y - height - gap : ao.y + a.height - po.y + gap
        const left = alignRight ? ao.x + a.width - width : ao.x
        x = Math.max(0, Math.min(left, frame.width - width)) - po.x

        popup.transformOrigin = alignRight
            ? (above ? Item.BottomRight : Item.TopRight)
            : (above ? Item.BottomLeft : Item.TopLeft)
    }
}
