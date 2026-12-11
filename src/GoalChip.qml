import QtQuick
import QtQuick.Controls
import aion

// The goal name pill, and the one place its width ladder lives. Degrades with
// available width: full name, then elided at a word boundary keeping at least
// eight characters of the name ("Publishing…", never "Publis…"), then the colour
// dot alone — no mid-word cuts, no second line, never wider than `maxWidth`.
// Whenever the name is not fully shown the tooltip reveals it, on hover and on
// keyboard focus alike (the call site wires `hovered`/`focused`), and the full
// name always travels in `Accessible.description`.
Item {
    id: chip

    required property string goalName   // the full title; never truncated anywhere else
    required property color dotColor    // the goal's palette colour (data)
    // Budget for the pill's interior, set by the call site (-1 = natural width).
    property int maxWidth: -1
    property bool hovered: false        // wired by the call site
    property bool focused: false        // ditto, so keyboard focus shows the tooltip too

    property real dotSize: 7
    property int spacing: 6
    property int textSize: 10
    property int textWeight: Font.Normal
    property color textColor: Theme.textSecondary

    // The chosen ladder step: 0 full name, 1 word-boundary elision, 2 dot only.
    readonly property bool dotOnly: step === 2
    readonly property bool truncated: step !== 0
    property string shownText: chip.goalName

    property int step: 0
    property int measuredWidth: 0

    implicitWidth: chip.dotSize + (chip.dotOnly ? 0 : chip.spacing + chip.measuredWidth)
    implicitHeight: Math.max(chip.dotSize, label.implicitHeight)

    Accessible.description: chip.goalName
    // In the dot-only state nothing of the name is visible, so it moves into
    // the accessible name as well.
    Accessible.name: chip.dotOnly ? chip.goalName : ""

    // Word-boundary candidates run longest first; one counts only when it keeps
    // at least eight characters of the name, so single-word names have none and
    // fall straight to the dot. Measuring happens in a handler rather than a
    // binding: one TextMetrics is reused for every candidate, and writing its
    // text from inside a binding that reads its width trips QML's loop detector.
    function candidates() {
        const words = chip.goalName.split(/\s+/).filter(word => word.length > 0)
        const out = []
        for (let n = words.length - 1; n >= 1; --n) {
            const prefix = words.slice(0, n).join(" ") + "…"
            if (prefix.length - 1 >= 8)
                out.push(prefix)
        }
        return out
    }

    function widthOf(str) {
        metrics.text = str
        return Math.ceil(metrics.advanceWidth)
    }

    function remeasure() {
        const full = chip.widthOf(chip.goalName)
        const avail = chip.maxWidth < 0 ? Number.MAX_VALUE
            : Math.max(0, chip.maxWidth - chip.dotSize - chip.spacing)
        if (full <= avail) {
            chip.step = 0; chip.shownText = chip.goalName; chip.measuredWidth = full
            return
        }
        const candidates = chip.candidates()
        for (let i = 0; i < candidates.length; ++i) {
            const w = chip.widthOf(candidates[i])
            if (w <= avail) {
                chip.step = 1; chip.shownText = candidates[i]; chip.measuredWidth = w
                return
            }
        }
        chip.step = 2; chip.shownText = ""; chip.measuredWidth = 0
    }

    // The label inherits the app font from its parent chain (an `Item` has no font
    // of its own, so the chip cannot); the measurement reads that same family and
    // matches the size and weight, so what is measured is what gets drawn.
    TextMetrics {
        id: metrics
        font.family: label.font.family
        font.pixelSize: chip.textSize
        font.weight: chip.textWeight
    }

    onGoalNameChanged: remeasure()
    onMaxWidthChanged: remeasure()
    onDotSizeChanged: remeasure()
    onSpacingChanged: remeasure()
    onTextSizeChanged: remeasure()
    onTextWeightChanged: remeasure()
    // The app font is loaded by a FontLoader, so the family can land after the
    // first measurement; tracking it here re-measures when it does.
    property string measuringFamily: label.font.family
    onMeasuringFamilyChanged: remeasure()
    Component.onCompleted: remeasure()

    Rectangle {
        width: chip.dotSize
        height: chip.dotSize
        radius: chip.dotSize / 2
        anchors.verticalCenter: parent.verticalCenter
        color: chip.dotColor
    }
    Label {
        id: label
        visible: !chip.dotOnly
        x: chip.dotSize + chip.spacing
        anchors.verticalCenter: parent.verticalCenter
        width: Math.max(0, chip.width - x)
        text: chip.shownText
        textFormat: Text.PlainText
        elide: Text.ElideRight // safety net only; the ladder already measured this to fit
        font.pixelSize: chip.textSize
        font.weight: chip.textWeight
        color: chip.textColor
    }

    // Chips sit inside clipped flickables, so the tooltip lives in the overlay
    // and is positioned from the chip (docs/ui-guidelines.md).
    ToolTip {
        id: goalChipTip
        parent: Overlay.overlay
        visible: chip.visible && chip.truncated && (chip.hovered || chip.focused)
        delay: 350
        padding: 8
        text: chip.goalName
        readonly property point origin: chip.visible
            ? chip.mapToItem(Overlay.overlay, 0, chip.height + 6) : Qt.point(0, 0)
        x: origin.x
        y: origin.y
        background: Rectangle {
            radius: 6
            color: Theme.surfaceRaised
            border.color: Theme.border
        }
        contentItem: Label {
            text: goalChipTip.text
            textFormat: Text.PlainText
            color: Theme.textPrimary
            font.pixelSize: 12
        }
    }
}
