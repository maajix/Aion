import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: dateField
    property string text
    signal committed()
    property alias placeholderText: field.placeholderText
    implicitWidth: 140
    implicitHeight: 36
    color: palette.base
    border.color: field.activeFocus || calendar.visible ? palette.highlight : palette.mid
    radius: 6

    function iso(day) {
        return String(day.getFullYear()).padStart(4, "0") + "-"
            + String(day.getMonth() + 1).padStart(2, "0") + "-" + String(day.getDate()).padStart(2, "0")
    }

    RowLayout {
        anchors.fill: parent
        spacing: 2
        GoalField {
            id: field
            Layout.fillWidth: true
            bordered: false
            background: null
            placeholderText: qsTr("YYYY-MM-DD")
            text: !activeFocus && /^\d{4}-\d{2}-\d{2}$/.test(dateField.text)
                ? planner.localDayLabel(planner.localeRevision, dateField.text, "MMM d, yyyy") : dateField.text
            Accessible.name: qsTr("Date in YYYY-MM-DD format")
            onTextEdited: dateField.text = text
            onEditingFinished: dateField.committed()
        }
        PlannerButton {
            id: picker
            iconName: "calendar"
            quiet: true
            padding: 7
            Accessible.name: qsTr("Choose a date")
            onClicked: {
                const date = new Date((dateField.text || planner.today) + "T12:00:00")
                calendar.month = isNaN(date) ? new Date() : date
                calendar.open()
            }
        }
    }

    Popup {
        id: calendar
        parent: picker
        x: picker.width - width
        y: picker.height + 5
        width: 284
        padding: 10
        property date month: new Date()
        background: Rectangle { color: dateField.palette.alternateBase; border.color: dateField.palette.mid; radius: 8 }
        contentItem: ColumnLayout {
            RowLayout {
                Layout.fillWidth: true
                PlannerButton {
                    text: "‹"; quiet: true
                    Accessible.name: qsTr("Previous month")
                    onClicked: calendar.month = new Date(calendar.month.getFullYear(), calendar.month.getMonth() - 1, 1)
                }
                Label {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    text: Qt.formatDate(calendar.month, "MMMM yyyy")
                }
                PlannerButton {
                    text: "›"; quiet: true
                    Accessible.name: qsTr("Next month")
                    onClicked: calendar.month = new Date(calendar.month.getFullYear(), calendar.month.getMonth() + 1, 1)
                }
            }
            DayOfWeekRow { Layout.fillWidth: true; locale: Qt.locale() }
            MonthGrid {
                Layout.fillWidth: true
                Layout.preferredHeight: 210
                month: calendar.month.getMonth()
                year: calendar.month.getFullYear()
                delegate: PlannerButton {
                    required property var model
                    text: model.day
                    padding: 0
                    quiet: true
                    opacity: model.month === calendar.month.getMonth() ? 1 : .35
                    selected: dateField.iso(model.date) === dateField.text
                    onClicked: {
                        dateField.text = dateField.iso(model.date)
                        dateField.committed()
                        calendar.close()
                    }
                }
            }
            PlannerButton {
                Layout.alignment: Qt.AlignRight
                text: qsTr("Today")
                quiet: true
                onClicked: { dateField.text = planner.today; dateField.committed(); calendar.close() }
            }
        }
    }
}
