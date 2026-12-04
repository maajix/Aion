import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

GridLayout {
    id: preferences
    required property var settings
    required property var shell
    readonly property var widths: [160, 210, 260, 310, 360]
    columns: width >= 900 ? 2 : 1
    columnSpacing: 40
    rowSpacing: 32

    component GroupTitle: Label {
        Layout.fillWidth: true
        color: preferences.shell.faint
        font.pixelSize: 11
        font.letterSpacing: 1
        font.weight: Font.Medium
    }

    component Setting: ColumnLayout {
        id: setting
        property string label
        property string description
        default property alias control: slot.data
        Layout.fillWidth: true
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 18
            Layout.bottomMargin: 18
            spacing: 12
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 5
                Label { Layout.fillWidth: true; text: setting.label; color: preferences.shell.ink; font.pixelSize: 14 }
                Label {
                    visible: !!text
                    Layout.fillWidth: true
                    text: setting.description
                    color: preferences.shell.faint
                    wrapMode: Text.WordWrap
                    font.pixelSize: 12
                }
            }
            RowLayout { id: slot; spacing: 2 }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: preferences.shell.dark ? "#0affffff" : "#12000000" }
    }

    component Segmented: Rectangle {
        id: seg
        property var options: []
        property int current: 0
        property bool radio: false
        signal picked(int index)
        implicitWidth: segRow.implicitWidth + 6
        implicitHeight: 36
        radius: 5
        color: preferences.shell.dark ? "#151517" : "#ffffff"
        border.color: preferences.shell.edge
        Row {
            id: segRow
            anchors.centerIn: parent
            Repeater {
                model: seg.options
                delegate: Rectangle {
                    required property string modelData
                    required property int index
                    width: segText.implicitWidth + 24
                    height: 30
                    radius: 3
                    color: seg.current === index || segmentHover.containsMouse
                        ? (preferences.shell.dark ? "#232329" : "#ebe8e2") : "transparent"
                    border.color: activeFocus ? preferences.shell.palette.highlight : "transparent"
                    activeFocusOnTab: true
                    Text {
                        id: segText
                        anchors.centerIn: parent
                        text: modelData
                        font.pixelSize: 13
                        font.weight: seg.current === index ? Font.Medium : Font.Normal
                        color: seg.current === index ? preferences.shell.ink : preferences.shell.faint
                    }
                    MouseArea {
                        id: segmentHover
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: seg.picked(index)
                    }
                    Keys.onSpacePressed: seg.picked(index)
                    Keys.onReturnPressed: seg.picked(index)
                    Accessible.role: seg.radio ? Accessible.RadioButton : Accessible.Button
                    Accessible.checked: seg.radio && seg.current === index
                    Accessible.name: modelData
                    Accessible.onPressAction: seg.picked(index)
                }
            }
        }
    }

    component Toggle: Rectangle {
        id: toggle
        property bool checked: false
        signal toggled()
        implicitWidth: 36
        implicitHeight: 21
        radius: 11
        color: checked ? preferences.shell.accent : (preferences.shell.dark ? "#1c1c20" : "#ebe8e2")
        border.color: activeFocus ? preferences.shell.palette.highlight : preferences.shell.edge
        activeFocusOnTab: true
        Rectangle {
            width: 17
            height: 17
            radius: 9
            y: 2
            x: toggle.checked ? parent.width - width - 2 : 2
            color: toggle.checked ? preferences.shell.palette.highlightedText : (preferences.shell.dark ? "#6a6a72" : "#716c68")
            Behavior on x { enabled: !preferences.shell.reduceMotion; NumberAnimation { duration: 140; easing.type: Easing.OutCubic } }
        }
        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: toggle.toggled() }
        Keys.onSpacePressed: toggled()
        Keys.onReturnPressed: toggled()
        Accessible.role: Accessible.CheckBox
        Accessible.checked: checked
        Accessible.onPressAction: toggled()
    }

    ColumnLayout {
        Layout.fillWidth: true
        Layout.preferredWidth: 485
        Layout.alignment: Qt.AlignTop
        spacing: 18

        GroupTitle { text: qsTr("WORKSPACE"); Layout.topMargin: 21 }
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 92
            color: preferences.shell.panel
            border.color: preferences.shell.edge
            radius: 10

            RowLayout {
                anchors.fill: parent
                anchors.margins: 20
                spacing: 14
                Rectangle {
                    Layout.preferredWidth: 45; Layout.maximumWidth: 45; Layout.preferredHeight: 45; radius: 23
                    color: preferences.shell.palette.button
                    border.color: preferences.shell.edge
                    Label { anchors.centerIn: parent; text: "A"; font.pixelSize: 20; color: preferences.shell.muted }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Label { Layout.fillWidth: true; text: qsTr("Local workspace"); color: preferences.shell.ink; font.pixelSize: 16 }
                    Label { Layout.fillWidth: true; text: qsTr("Aion"); color: preferences.shell.faint; font.pixelSize: 12 }
                }
            }
        }
        GroupTitle { visible: !!preferences.shell.releaseUpdates; text: qsTr("UPDATES"); Layout.topMargin: 24 }
        Setting {
            visible: !!preferences.shell.releaseUpdates
            label: qsTr("Update channel")
            description: qsTr("Opt in to experimental releases to try new features early.")
            Segmented {
                radio: true
                options: [qsTr("Stable"), qsTr("Experimental")]
                current: preferences.settings.experimentalUpdates ? 1 : 0
                onPicked: index => {
                    const experimental = index === 1
                    if (experimental !== preferences.settings.experimentalUpdates
                            && preferences.settings.save("experimentalUpdates", experimental))
                        preferences.shell.releaseUpdates.check(experimental)
                }
            }
        }
        Setting {
            visible: !!preferences.shell.releaseUpdates
            label: qsTr("Aion %1").arg(Qt.application.version)
            description: {
                const updates = preferences.shell.releaseUpdates
                if (!updates) return ""
                if (updates.status === "installing") return qsTr("Follow the installation in the terminal.")
                if (updates.status === "install-incomplete") return qsTr("Installation did not complete. You can try again.")
                if (updates.status === "installed") return qsTr("Update installed. Aion will reopen when you finish your focus session or editing.")
                if (updates.availableTag) return qsTr("%1 is available.").arg(updates.availableTag)
                if (updates.status === "checking") return qsTr("Checking for updates…")
                if (updates.status === "error") return qsTr("Could not check GitHub for updates.")
                if (updates.status === "ready") return qsTr("You’re up to date.")
                return ""
            }
            PlannerButton {
                readonly property var updates: preferences.shell.releaseUpdates
                visible: !!updates?.availableTag && !updates.canInstall && updates.status === "ready"
                text: qsTr("Check for updates")
                quiet: true
                onClicked: updates.check(preferences.settings.experimentalUpdates)
            }
            PlannerButton {
                readonly property var updates: preferences.shell.releaseUpdates
                visible: updates?.status !== "installed"
                enabled: !!updates && updates.status !== "checking" && updates.status !== "installing"
                text: updates?.status === "installing" ? qsTr("Installing update…")
                    : updates?.status === "install-incomplete" ? qsTr("Retry update")
                    : updates?.canInstall ? qsTr("Install update")
                    : updates?.availableTag ? qsTr("Download update") : qsTr("Check for updates")
                onClicked: {
                    if (updates.canInstall) updates.installUpdate()
                    else if (updates.availableTag) Qt.openUrlExternally(updates.releaseUrl)
                    else updates.check(preferences.settings.experimentalUpdates)
                }
            }
        }
        GroupTitle { text: qsTr("ACCESSIBILITY"); Layout.topMargin: 24 }
        Setting {
            label: qsTr("Reduce motion")
            description: qsTr("Turn off animations and smooth scrolling on this device. Your system’s reduced-motion preference is always respected.")
            Toggle {
                checked: preferences.settings.reduceMotion
                Accessible.name: qsTr("Reduce motion")
                onToggled: preferences.settings.save("reduceMotion", !preferences.settings.reduceMotion)
            }
        }
    }

    ColumnLayout {
        Layout.fillWidth: true
        Layout.preferredWidth: 487
        Layout.alignment: Qt.AlignTop
        spacing: 0

        GroupTitle { text: qsTr("PREFERENCES"); Layout.topMargin: 21; Layout.bottomMargin: 0 }
        Setting {
            label: qsTr("Language")
            description: qsTr("Saved on this device. Changes take effect immediately.")
            GoalSelect {
                Layout.preferredWidth: 117
                model: ["English", "Deutsch"]
                desiredIndex: preferences.settings.language === "de" ? 1 : 0
                Accessible.name: qsTr("Language")
                onActivated: i => { if (!preferences.settings.save("language", i === 1 ? "de" : "en")) currentIndex = desiredIndex }
            }
        }

        Setting {
            label: qsTr("When closing a running timer")
            description: qsTr("Choose what happens when you close the window with an active timer. Saved on this device.")
            GoalSelect {
                Layout.preferredWidth: 164
                model: [qsTr("Ask every time"), qsTr("Keep running"), qsTr("Pause timer")]
                desiredIndex: preferences.settings.timerCloseAction
                Accessible.name: qsTr("Running timer on close")
                onActivated: i => { if (!preferences.settings.save("timerCloseAction", i)) currentIndex = desiredIndex }
            }
        }

        Setting {
            label: qsTr("Weekly target")
            description: qsTr("The Goal-hours goal you’re pacing against.")
            Rectangle {
                implicitWidth: 66
                implicitHeight: 36
                radius: 5
                color: "transparent"
                border.color: weeklyInput.activeFocus ? preferences.shell.accent : (weeklyArea.containsMouse ? preferences.shell.edge : "transparent")
                Row {
                    anchors.centerIn: parent
                    TextInput {
                        id: weeklyInput
                        text: String(preferences.settings.weeklyHours)
                        color: preferences.shell.ink
                        font.pixelSize: 15
                        inputMethodHints: Qt.ImhDigitsOnly
                        validator: IntValidator { bottom: 1; top: 168 }
                        selectByMouse: true
                        Accessible.name: qsTr("Weekly target in hours")
                        onEditingFinished: {
                            const hours = parseInt(text)
                            if (hours < 1 || hours > 168 || !preferences.settings.save("weeklyHours", hours))
                                text = String(preferences.settings.weeklyHours)
                        }
                    }
                    Text { text: qsTr("h"); color: preferences.shell.ink; font.pixelSize: 15 }
                }
                MouseArea { id: weeklyArea; anchors.fill: parent; hoverEnabled: true; acceptedButtons: Qt.NoButton; cursorShape: Qt.IBeamCursor }
                ToolTip.visible: weeklyArea.containsMouse && !weeklyInput.activeFocus
                ToolTip.text: qsTr("Click to edit")
            }
        }

        Setting {
            label: qsTr("Hour format")
            Segmented {
                options: [qsTr("1.5h"), qsTr("1h 30m")]
                current: preferences.settings.decimalDuration ? 0 : 1
                onPicked: index => preferences.settings.save("decimalDuration", index === 0)
            }
        }

        Setting {
            label: qsTr("Time format")
            description: qsTr("1:00 PM or 13:00. Saved on this device.")
            Segmented {
                options: [qsTr("12-hour"), qsTr("24-hour")]
                current: preferences.settings.time24 ? 1 : 0
                onPicked: index => preferences.settings.save("time24", index === 1)
            }
        }

        Setting {
            label: qsTr("Colors as tags")
            description: qsTr("Name colors and share them across goals. Groups the task filter by tag.")
            Toggle {
                checked: preferences.settings.namedColors
                Accessible.name: qsTr("Colors as tags")
                onToggled: preferences.settings.save("namedColors", !preferences.settings.namedColors)
            }
        }

        Setting {
            label: qsTr("Appearance")
            description: qsTr("Follow the system or choose a fixed theme.")
            Segmented {
                options: [qsTr("Dark"), qsTr("Light"), qsTr("System")]
                current: preferences.settings.appearance
                onPicked: index => preferences.settings.save("appearance", index)
            }
        }

        Setting {
            label: qsTr("Display timezone")
            description: qsTr("The zone the calendar and metrics are drawn in. Auto follows this device.")
            GoalSelect {
                Layout.preferredWidth: 193
                model: [{id: "", title: qsTr("Auto · %1").arg(planner.systemTimeZone)}]
                    .concat(planner.timeZones().map(zone => ({ id: zone, title: zone })))
                textRole: "title"
                valueRole: "id"
                desiredIndex: Math.max(0, model.findIndex(zone => zone.id === preferences.settings.displayZone))
                Accessible.name: qsTr("Display timezone")
                onActivated: if (!preferences.settings.save("displayZone", currentValue)) currentIndex = desiredIndex
            }
        }

        Setting {
            label: qsTr("Plan layout")
            description: qsTr("Choose the width of day columns. Saved on this device.")
            GoalSelect {
                Layout.preferredWidth: 117
                model: [qsTr("Compact"), qsTr("Standard"), qsTr("Comfortable"), qsTr("Wide"), qsTr("Extra wide")]
                desiredIndex: Math.max(1, preferences.widths.indexOf(preferences.settings.columnWidth))
                Accessible.name: qsTr("Plan column width")
                onActivated: i => { if (!preferences.settings.save("columnWidth", preferences.widths[i])) currentIndex = desiredIndex }
            }
        }

        Setting {
            label: qsTr("Interface size")
            Segmented {
                options: ["100%", "110%", "125%", "150%"]
                current: Math.max(0, [100, 110, 125, 150].indexOf(preferences.settings.interfaceSize))
                onPicked: index => preferences.settings.save("interfaceSize", [100, 110, 125, 150][index])
            }
        }
    }
}
