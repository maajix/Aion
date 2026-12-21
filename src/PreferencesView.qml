import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import aion

GridLayout {
    id: preferences
    required property var settings
    required property var shell
    // The Planner context object, re-exposed so child bindings cannot shadow
    // it (`planner: planner` inside an instance would bind to itself).
    property var backend: planner
    readonly property var backendSync: syncEngine
    readonly property var widths: [160, 210, 260, 310, 360]
    columns: width >= 1020 ? 2 : 1
    columnSpacing: 20
    rowSpacing: 20

    // Focus intervals (issue #74) belong to the data file, so they live in the
    // Planner rather than in device settings. The draft mirrors what the engine
    // stored, which lets a rejected write snap the controls back.
    property var intervalDraft: planner.focusIntervalSettings
    function saveIntervals() {
        planner.setFocusIntervalSettings(focusWorkMinutes.value, focusShortBreak.value,
                                         focusLongBreak.value, focusLongEvery.value,
                                         focusAskBetween.checked)
        preferences.intervalDraft = planner.focusIntervalSettings
    }

    component Section: Rectangle {
        required property string title
        required property string icon
        default property alias rows: sectionContent.data
        Layout.fillWidth: true
        Layout.fillHeight: preferences.columns === 2
        Layout.preferredWidth: 1
        implicitHeight: sectionContent.implicitHeight + 32
        radius: 12
        color: preferences.shell.panel
        border.color: preferences.shell.edge

        ColumnLayout {
            id: sectionContent
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.margins: 16
            spacing: 0

            RowLayout {
                Layout.fillWidth: true
                Layout.bottomMargin: 14
                spacing: 9
                LineIcon {
                    name: icon
                    ink: preferences.shell.accent
                    Layout.preferredWidth: 17
                    Layout.preferredHeight: 17
                    Accessible.ignored: true
                }
                Label {
                    Layout.fillWidth: true
                    text: title
                    color: preferences.shell.ink
                    font.pixelSize: 16
                    font.weight: Font.DemiBold
                    wrapMode: Text.WordWrap
                    Accessible.role: Accessible.Heading
                }
            }
        }
    }

    component Setting: ColumnLayout {
        id: setting
        property string label
        property string description
        // Issue #88: a caller that needs to reach the description line (the
        // notification status, for instance) names it instead of rebuilding the row.
        property string descriptionObjectName
        default property alias control: slot.data
        Layout.fillWidth: true
        spacing: 0

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: preferences.shell.edge
        }

        GridLayout {
            id: row
            Layout.fillWidth: true
            Layout.topMargin: 10
            Layout.bottomMargin: 10
            columns: width >= 405 ? 2 : 1
            columnSpacing: 14
            rowSpacing: 8
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 5
                Layout.minimumWidth: 0
                Label {
                    Layout.fillWidth: true
                    text: setting.label
                    color: preferences.shell.ink
                    font.pixelSize: 14
                    wrapMode: Text.WordWrap
                }
                Label {
                    visible: !!text
                    objectName: setting.descriptionObjectName
                    Layout.fillWidth: true
                    text: setting.description
                    color: preferences.shell.muted
                    wrapMode: Text.WordWrap
                    font.pixelSize: 12
                }
            }
            RowLayout {
                id: slot
                Layout.alignment: row.columns === 1 ? Qt.AlignLeft : Qt.AlignRight | Qt.AlignVCenter
                spacing: 2
            }
        }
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
        color: Theme.surface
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
                        ? (Theme.fillHover) : "transparent"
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
        color: checked ? preferences.shell.accent : (Theme.dark ? Theme.fillSelected : Theme.fillHover)
        border.color: activeFocus ? preferences.shell.palette.highlight : preferences.shell.edge
        activeFocusOnTab: true
        Rectangle {
            width: 17
            height: 17
            radius: 9
            y: 2
            x: toggle.checked ? parent.width - width - 2 : 2
            color: toggle.checked ? preferences.shell.palette.highlightedText : Theme.textTertiary
            Behavior on x { enabled: !Motion.reduceMotion; NumberAnimation { duration: Motion.fast; easing.type: Easing.BezierSpline; easing.bezierCurve: Motion.easeOut } }
        }
        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: toggle.toggled() }
        Keys.onSpacePressed: toggled()
        Keys.onReturnPressed: toggled()
        Accessible.role: Accessible.CheckBox
        Accessible.checked: checked
        Accessible.onPressAction: toggled()
    }

    Section {
        objectName: "updatesSection"
        title: qsTr("Updates")
        icon: "arrow-down-to-line"
        visible: !!preferences.shell.releaseUpdates

        Setting {
            label: qsTr("Update channel")
            description: preferences.settings.experimentalUpdates
                ? qsTr("Experimental channel active. Aion checks for prereleases and stable releases.")
                : Qt.application.version.includes("-experimental.")
                    ? qsTr("Stable channel active. This experimental build stays installed until a newer stable release is available.")
                    : qsTr("Stable channel active. Aion checks for stable releases.")
            Segmented {
                radio: true
                enabled: preferences.shell.releaseUpdates?.status !== "installing"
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
            label: qsTr("Aion %1").arg(Qt.application.version)
            description: {
                const updates = preferences.shell.releaseUpdates
                if (!updates) return ""
                if (updates.status === "installing") return updates.windowsPlatform
                    ? qsTr("Downloading the update. The setup starts as soon as it is ready and Aion closes.")
                    : qsTr("Confirm the update in the terminal. Aion will reopen after installation.")
                if (updates.status === "install-incomplete") return qsTr("The update wasn’t installed. You can try again.")
                if (updates.status === "installed") return qsTr("Update installed. Aion will reopen when you finish your focus session or editing.")
                if (updates.availableTag && updates.securityUpdate) return qsTr("%1 is a security update. Installing it is recommended.").arg(updates.availableTag)
                if (updates.availableTag && updates.availableTag === preferences.settings.skippedUpdate) return qsTr("%1 is available and skipped.").arg(updates.availableTag)
                if (updates.availableTag) return qsTr("%1 is available.").arg(updates.availableTag)
                if (updates.status === "checking") return qsTr("Checking for updates…")
                if (updates.status === "unavailable") return qsTr("GitHub releases are unavailable. Sign in on GitHub if this repository is private.")
                if (updates.status === "error") return qsTr("Could not check GitHub for updates.")
                if (updates.status === "ready") return qsTr("You’re up to date.")
                return ""
            }
            RowLayout {
              spacing: 8
              PlannerButton {
                readonly property var updates: preferences.shell.releaseUpdates
                visible: !!updates?.availableTag && !updates.securityUpdate && updates.status !== "installed"
                    && updates.status !== "installing" && updates.availableTag !== preferences.settings.skippedUpdate
                text: qsTr("Skip this version")
                onClicked: preferences.settings.save("skippedUpdate", updates.availableTag)
              }
              PlannerButton {
                readonly property var updates: preferences.shell.releaseUpdates
                visible: updates?.status !== "installed"
                text: updates?.status === "installing" ? qsTr("Installing update…")
                    : updates?.status === "install-incomplete" ? qsTr("Retry update")
                    : updates?.availableTag ? (updates.canInstall ? qsTr("Install update") : qsTr("Download update"))
                    : updates?.status === "unavailable" ? qsTr("View releases") : qsTr("Check for updates")
                enabled: !!updates && updates.status !== "checking" && updates.status !== "installing"
                onClicked: {
                    if (updates.availableTag && updates.canInstall) preferences.shell.openUpdate()
                    else if (updates.availableTag) Qt.openUrlExternally(updates.releaseUrl)
                    else if (updates.status === "unavailable") Qt.openUrlExternally("https://github.com/maajix/Aion/releases")
                    else updates.check(preferences.settings.experimentalUpdates)
                }
              }
            }
        }
    }

    Section {
        title: qsTr("Data backup")
        icon: "check-circle"

        Label {
            Layout.fillWidth: true
            Layout.bottomMargin: 4
            text: qsTr("Aion keeps snapshots of all your plans on this device: automatically once a day and before every app update.")
            color: preferences.shell.muted
            wrapMode: Text.WordWrap
            font.pixelSize: 12
        }

        DataBackupSection {
            Layout.fillWidth: true
            planner: preferences.backend
            shell: preferences.shell
        }
    }

    Section {
        title: qsTr("Sync server")
        icon: "repeat"

        SyncServerSection {
            objectName: "syncSection"
            Layout.fillWidth: true
            engine: preferences.backendSync
        }
    }

    Section {
        title: qsTr("Planning")
        icon: "target"

        Setting {
            label: qsTr("Start page")
            description: qsTr("Which screen greets you when Aion opens.")
            Segmented {
                options: [qsTr("Home"), qsTr("Inbox")]
                current: preferences.settings.startPage === "backlog" ? 1 : 0
                onPicked: index => preferences.settings.save("startPage", index === 1 ? "backlog" : "home")
            }
        }

        Setting {
            label: qsTr("Weekly target")
            description: qsTr("Set a weekly target for time spent on goals.")
            Rectangle {
                implicitWidth: 66
                implicitHeight: 36
                radius: 5
                color: preferences.shell.palette.button
                border.color: weeklyInput.activeFocus ? preferences.shell.accent : preferences.shell.edge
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
                            if (!acceptableInput || !preferences.settings.save("weeklyHours", Number(text)))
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
            label: qsTr("Plan layout")
            description: qsTr("Choose the width of day columns.")
            GoalSelect {
                Layout.preferredWidth: 117
                model: [qsTr("Compact"), qsTr("Standard"), qsTr("Comfortable"), qsTr("Wide"), qsTr("Extra wide")]
                desiredIndex: preferences.widths.includes(preferences.settings.columnWidth)
                    ? preferences.widths.indexOf(preferences.settings.columnWidth) : 1
                Accessible.name: qsTr("Plan column width")
                onActivated: i => { if (!preferences.settings.save("columnWidth", preferences.widths[i])) currentIndex = desiredIndex }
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
    }

    Section {
        title: qsTr("Appearance & accessibility")
        icon: "sun"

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
            label: qsTr("Interface size")
            Segmented {
                options: ["100%", "110%", "125%", "150%"]
                current: Math.max(0, [100, 110, 125, 150].indexOf(preferences.settings.interfaceSize))
                onPicked: index => preferences.settings.save("interfaceSize", [100, 110, 125, 150][index])
            }
        }

        Setting {
            label: qsTr("Reduce motion")
            description: qsTr("Turn off animations and smooth scrolling on this device. Your system’s reduced-motion preference is always respected.")
            Toggle {
                checked: preferences.settings.reduceMotion
                Accessible.name: qsTr("Reduce motion")
                onToggled: preferences.settings.save("reduceMotion", !preferences.settings.reduceMotion)
            }
        }

        Setting {
            label: qsTr("Language")
            description: qsTr("Choose the language used throughout Aion.")
            GoalSelect {
                Layout.preferredWidth: 117
                model: ["English", "Deutsch"]
                desiredIndex: preferences.settings.language === "de" ? 1 : 0
                Accessible.name: qsTr("Language")
                onActivated: i => { if (!preferences.settings.save("language", i === 1 ? "de" : "en")) currentIndex = desiredIndex }
            }
        }
    }

    Section {
        title: qsTr("Time & focus")
        icon: "clock"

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
            label: qsTr("Time format")
            description: qsTr("Show times as 1:00 PM or 13:00.")
            Segmented {
                options: [qsTr("12-hour"), qsTr("24-hour")]
                current: preferences.settings.time24 ? 1 : 0
                onPicked: index => preferences.settings.save("time24", index === 1)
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
            label: qsTr("Interval length")
            description: qsTr("How long one focus interval runs before a break.")
            IntervalStepper {
                objectName: "focusWorkMinutes"
                from: 1
                to: 240
                value: preferences.intervalDraft.workMinutes
                Accessible.name: qsTr("Interval length in minutes")
                onValueModified: preferences.saveIntervals()
            }
        }

        Setting {
            label: qsTr("Short break")
            description: qsTr("Rest after an interval that does not close the cycle, in minutes.")
            IntervalStepper {
                objectName: "focusShortBreakMinutes"
                from: 1
                to: 240
                value: preferences.intervalDraft.shortBreakMinutes
                Accessible.name: qsTr("Short break in minutes")
                onValueModified: preferences.saveIntervals()
            }
        }

        Setting {
            label: qsTr("Long break")
            description: qsTr("Rest after the last interval of a cycle, in minutes.")
            IntervalStepper {
                objectName: "focusLongBreakMinutes"
                from: 1
                to: 240
                value: preferences.intervalDraft.longBreakMinutes
                Accessible.name: qsTr("Long break in minutes")
                onValueModified: preferences.saveIntervals()
            }
        }

        Setting {
            label: qsTr("Long break after")
            description: qsTr("Number of intervals before the long break.")
            IntervalStepper {
                objectName: "focusLongBreakEvery"
                from: 1
                to: 12
                value: preferences.intervalDraft.longBreakEvery
                Accessible.name: qsTr("Intervals before the long break")
                onValueModified: preferences.saveIntervals()
            }
        }

        Setting {
            label: qsTr("Ask between intervals")
            description: qsTr("Ask before each break and each new interval instead of carrying on by itself.")
            Toggle {
                objectName: "focusAskBetween"
                checked: preferences.intervalDraft.askBetweenIntervals === true
                Accessible.name: qsTr("Ask between intervals")
                onToggled: {
                    preferences.saveIntervals()
                    checked = preferences.intervalDraft.askBetweenIntervals === true
                }
            }
        }
    }

    // Issue #88: desktop reminders. One section, three switches and a line saying
    // how messages reach this desktop — no separate window anywhere in the app.
    Section {
        objectName: "notificationsSection"
        title: qsTr("Notifications")
        icon: "bell"

        Setting {
            label: qsTr("Desktop notifications")
            description: qsTr("A message when a focus run ends, and when a planned start time arrives.")
            Toggle {
                objectName: "notificationsEnabled"
                checked: preferences.settings.notifications
                Accessible.name: qsTr("Desktop notifications")
                onToggled: preferences.settings.save("notifications", !preferences.settings.notifications)
            }
        }

        Setting {
            label: qsTr("Start time reminder")
            description: qsTr("One message at the clock a task is planned for, while it is still open.")
            Toggle {
                objectName: "startReminderToggle"
                checked: preferences.settings.startReminder
                Accessible.name: qsTr("Start time reminder")
                onToggled: preferences.settings.save("startReminder", !preferences.settings.startReminder)
            }
        }

        Setting {
            label: qsTr("One minute before focus ends")
            description: qsTr("A short warning one minute ahead — of the estimate in free focus, of the last break in an interval run.")
            Toggle {
                objectName: "focusWarningToggle"
                checked: preferences.settings.focusWarning
                Accessible.name: qsTr("One minute before focus ends")
                onToggled: preferences.settings.save("focusWarning", !preferences.settings.focusWarning)
            }
        }

        Setting {
            label: qsTr("Status")
            description: preferences.shell.notificationChannel?.status ?? ""
            descriptionObjectName: "notificationStatus"
        }

        Setting {
            label: qsTr("Start Aion at login")
            description: qsTr("Writes one autostart entry to ~/.config/autostart/aion.desktop and removes it again when switched off. In Hyprland, add exec-once = aion to hyprland.conf instead if you prefer that.")
            Toggle {
                objectName: "autostartToggle"
                enabled: !!preferences.shell.autostartEntry && preferences.shell.autostartEntry.supported
                checked: preferences.shell.autostartEntry?.enabled === true
                Accessible.name: qsTr("Start Aion at login")
                onToggled: {
                    preferences.shell.autostartEntry.setEnabled(!preferences.shell.autostartEntry.enabled)
                    checked = preferences.shell.autostartEntry?.enabled === true
                }
            }
        }
    }
}
