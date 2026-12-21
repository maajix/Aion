import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import aion

// Issue #92: the update notes shown once after a real version change.
//
// The owner's hard rule: the content always fits completely — no scrollbar, no
// sub-pages. So there is no Flickable anywhere in this file. Instead the number of
// points that fit into the window is summed up front from word-wrap metrics —
// Qt 6.8's TextMetrics only measures single lines, so wrapping is simulated with
// per-word advances at exactly the width the rows will get — and the dialog's own
// height is set from the same sum. What does not fit is offered through "View full
// history", which opens the timeline.
PlannerDialog {
    id: notes

    objectName: "updateNotesDialog"
    signal historyRequested()

    property var entry: null
    // How many of entry.points are actually shown — below their total exactly when
    // the entry was trimmed.
    property int shownCount: 0
    property bool trimmed: false
    // Window-derived bounds handed in by Main.qml. The fit check runs against these
    // rather than against parent geometry, so popup placement can never feed back
    // into what it decided to show.
    property int maxHeight: 530
    property int maxWidth: 480

    width: Math.min(480, notes.maxWidth)
    title: qsTr("New in %1").arg(notes.entry ? notes.entry.version : "")

    // Content column and the text column inside a bullet row (dot 5 + gap 10).
    // Not "contentWidth" — Popup declares that FINAL.
    readonly property int bodyWidth: Math.max(60, width - leftPadding - rightPadding)
    readonly property int pointTextWidth: Math.max(60, bodyWidth - 15)
    // The row spacing used by bodyColumn below — kept in one place so the fit
    // calculation and the layout cannot drift apart.
    readonly property int rowSpacing: 8

    function show(entry) {
        notes.entry = entry
        layout()
        open()
    }

    // "Always fits" includes shrinking the window while the modal is open: a new
    // bound re-runs the fit, which may trim further or reveal more points again.
    onMaxHeightChanged: layout()
    onMaxWidthChanged: layout()

    function layout() {
        const points = (notes.entry && notes.entry.points) || []
        if (points.length === 0) {
            notes.shownCount = 0
            notes.trimmed = false
            return
        }
        // Chrome costs, all measured with the same fonts as the real items:
        // the header label (17 DemiBold, one line for any realistic version string)
        // plus its 22/8 vertical padding; the muted date line; and the footer —
        // button 40 + DialogButtonBox insets 4/20. "Done" is always present, so the
        // footer's space is always reserved; a trimmed entry only adds a second
        // button beside it: same row.
        titleMetrics.text = notes.title
        const titleLines = Math.max(1, Math.ceil(titleMetrics.width / Math.max(1, width - 40)))
        const headerHeight = titleLines * titleMetrics.height + 30
        dateMetrics.text = dateLine.text
        const chrome = headerHeight + topPadding + bottomPadding + 64

        // How many rows fit inside maxHeight — then size the dialog to what is shown.
        // The 28 px reserve keeps a visible gap between the last bullet and the
        // footer box; anything tighter reads as clipped even when it technically fits.
        var used = 0
        var n = 0
        for (let i = 0; i < points.length; ++i) {
            const rowHeight = wrappedHeight(points[i], pointTextWidth)
            const gap = n === 0 ? 0 : rowSpacing
            if (chrome + dateMetrics.height + rowSpacing + used + gap + rowHeight > maxHeight - 28)
                break
            used += gap + rowHeight
            ++n
        }
        notes.shownCount = Math.max(1, n)
        notes.trimmed = notes.shownCount < points.length

        // Re-sum with the final count (the loop may have stopped early) and set the
        // dialog's height explicitly: implicit content sizing cannot be trusted for
        // a Dialog whose footer is a custom box.
        var rowsHeight = 0
        for (let i = 0; i < notes.shownCount; ++i)
            rowsHeight += (i === 0 ? 0 : rowSpacing) + wrappedHeight(points[i], pointTextWidth)
        height = Math.min(maxHeight, chrome + dateMetrics.height + rowSpacing + rowsHeight + 28)
    }

    // Greedy word wrap at availWidth, counting lines with real per-word advances.
    function advance(text) {
        wordMetrics.text = text
        return wordMetrics.width
    }

    function wrappedLineCount(text, availWidth) {
        const space = advance(" ")
        let lines = 1
        let line = 0
        for (const word of text.split(/\s+/)) {
            if (!word) continue
            const widthOfWord = advance(word)
            const add = line === 0 ? widthOfWord : space + widthOfWord
            if (line + add <= availWidth)
                line += add
            else {
                ++lines
                line = widthOfWord
            }
        }
        return lines
    }

    function wrappedHeight(text, availWidth) {
        return wrappedLineCount(text, availWidth) * pointFont.height
    }

    // Same fonts as the header label and the point rows below.
    TextMetrics { id: titleMetrics; font.pixelSize: 17; font.weight: Font.DemiBold }
    TextMetrics { id: dateMetrics; font.pixelSize: 12 }
    TextMetrics { id: wordMetrics; font.pixelSize: 13 }
    FontMetrics { id: pointFont; font.pixelSize: 13 }

    // Declared here rather than as Dialog children: this app's Basic-style Dialog
    // does not adopt child Buttons into PlannerDialog's footer box.
    footer: DialogButtonBox {
        leftPadding: 20
        rightPadding: 20
        bottomPadding: 20
        topPadding: 4
        spacing: 8
        alignment: Qt.AlignRight

        PlannerButton {
            visible: notes.trimmed
            quiet: true
            text: qsTr("View full history")
            onClicked: {
                notes.close()
                notes.historyRequested()
            }
        }
        PlannerButton {
            primary: true
            text: qsTr("Done")
            onClicked: notes.close()
        }
    }

    ColumnLayout {
        width: parent ? parent.width : 0
        spacing: notes.rowSpacing

        Label {
            id: dateLine
            visible: !!notes.entry
            Layout.fillWidth: true
            // Pre-formatted by the Changelog service with a QLocale chosen from the
            // language setting — "21. Dezember 2026" in de, "December 21, 2026" in en.
            text: notes.entry ? notes.entry.dateText : ""
            font.pixelSize: 12
            color: Theme.textTertiary
        }

        Repeater {
            model: notes.shownCount
            delegate: RowLayout {
                required property int index
                Layout.fillWidth: true
                spacing: 10
                Rectangle {
                    Layout.alignment: Qt.AlignTop
                    Layout.topMargin: 7
                    width: 5
                    height: 5
                    radius: 2.5
                    color: Theme.textTertiary
                }
                Label {
                    text: notes.entry.points[index]
                    font.pixelSize: 13
                    color: Theme.textPrimary
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }
        }
    }
}
