import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import aion

// Issue #92: the full release history — every bundled version newest-first along a
// vertical rail, points already in the app's language. Unlike the update-notes
// modal this view may scroll internally: it is the route *to* completeness, so the
// list itself is the scroller and the dialog frame never grows past the window.
PlannerDialog {
    id: history

    objectName: "changelogTimeline"

    property var entries: []
    property int maxHeight: 620
    property int maxWidth: 560

    width: Math.min(560, history.maxWidth)
    height: Math.min(640, history.maxHeight)
    title: qsTr("What's New & History")

    // The dialog does not take focus by itself; the list takes it on open so
    // Escape and the arrow keys work from the first frame (ui-guidelines).
    onOpened: historyList.forceActiveFocus()

    contentItem: ListView {
        id: historyList
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        spacing: 0
        model: history.entries
        ScrollBar.vertical: ScrollBar {}

        delegate: Item {
            required property var modelData
            required property int index
            width: historyList.width
            height: entryColumn.height + 28

            // Rail segment. The last release's dot ends the line; above the first
            // dot there is never rail because the list starts at that dot.
            Rectangle {
                x: 5
                y: index === 0 ? 19 : 0
                width: 2
                height: index === history.entries.length - 1
                    ? entryColumn.y + 19 - y : parent.height - y
                color: Theme.borderStrong
            }
            // Stable releases carry a filled dot, pre-releases an outlined one —
            // the subtle mark; the text tag spells it out.
            Rectangle {
                x: 1.5
                y: 14
                width: 9
                height: 9
                radius: 4.5
                color: modelData.prerelease ? "transparent" : Theme.accent
                border.width: modelData.prerelease ? 2 : 0
                border.color: Theme.accent
            }

            Column {
                id: entryColumn
                x: 26
                // Keep clear of the overlay scrollbar on the right.
                width: parent.width - x - 24
                spacing: 6

                RowLayout {
                    width: parent.width
                    spacing: 8
                    Label {
                        text: modelData.version
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                        color: Theme.textPrimary
                    }
                    Label {
                        text: modelData.dateShort
                        font.pixelSize: 12
                        color: Theme.textTertiary
                    }
                    Rectangle {
                        visible: modelData.prerelease
                        height: 18
                        // A Rectangle does not size itself to its children — without this
                        // the pill was 0 wide and its label spilled over the date (found
                        // in the #92 screenshot matrix). Label.implicitWidth includes its
                        // side padding, so the text is centred with equal inset.
                        width: prereleaseLabel.implicitWidth
                        radius: 9
                        color: "transparent"
                        border.color: Theme.pillBorder
                        Label {
                            id: prereleaseLabel
                            anchors.centerIn: parent
                            leftPadding: 7
                            rightPadding: 7
                            text: qsTr("pre-release")
                            font.pixelSize: 10
                            color: Theme.textSecondary
                        }
                    }
                    Item { Layout.fillWidth: true }
                }

                Repeater {
                    model: modelData.points
                    delegate: RowLayout {
                        required property var modelData
                        width: entryColumn.width
                        spacing: 10
                        Rectangle {
                            Layout.alignment: Qt.AlignTop
                            Layout.topMargin: 7
                            width: 4
                            height: 4
                            radius: 2
                            color: Theme.textTertiary
                        }
                        Label {
                            text: modelData
                            font.pixelSize: 13
                            color: Theme.textSecondary
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                    }
                }
            }
        }
    }
}
