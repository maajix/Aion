import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Settings section "Datensicherung" (issue #6): status line, manual backup,
// the manage/restore dialog, and an error banner. The planner is injected so
// the view can also be exercised against a stub in tests/qmltests.
ColumnLayout {
    id: section
    required property var planner
    required property var shell
    spacing: 0

    property var entries: []
    property string errorText: ""
    property bool running: false
    property string confirmId: ""

    readonly property string statusText: entries.length > 0
        ? qsTr("Last backup: %1").arg(entries[0].label) : ""
    readonly property string emptyText: qsTr("No backups yet — the next one is created automatically.")
    readonly property bool visibleEmptyText: entries.length === 0 && !running
    readonly property bool visibleErrorText: errorText.length > 0
    readonly property int backupCount: entries.length
    readonly property bool manageOpen: manageDialog.visible
    readonly property bool confirmOpen: confirmDialog.visible
    readonly property string confirmText: confirmDialog.lostWarning

    function refresh() {
        section.entries = planner && planner.backups ? planner.backups() : []
    }
    function showError(message) { errorText = qsTr("Backup failed: %1").arg(message) }
    function showRestoreError(message) { errorText = qsTr("Restore failed: %1").arg(message) }
    function showOpenFolderError() { errorText = qsTr("Could not open the backup folder.") }
    function clearError() { errorText = "" }
    function kindLabel(kind) {
        switch (kind) {
            case "manual": return qsTr("Manual")
            case "pre-migration": return qsTr("Before update")
            case "pre-restore": return qsTr("Before restore")
            default: return qsTr("Automatic")
        }
    }
    function sizeLabel(bytes) { return (bytes / 1048576).toFixed(1) }

    function showManage() { refresh(); manageDialog.open() }
    // Opening the folder must never be a silent no-op (issue #6): the C++
    // side checks the desktop-services result and falls back to xdg-open,
    // and when even that fails the banner says so.
    function openFolder() {
        clearError()
        if (!planner.openBackupFolder())
            showOpenFolderError()
    }
    function requestRestore(id) { confirmId = id; confirmDialog.open() }
    function cancelRestore() { confirmDialog.close(); confirmId = "" }
    function confirmNow() {
        const id = confirmId
        cancelRestore()
        if (!planner.restoreBackup(id))
            showRestoreError(planner.error ? planner.error : "")
    }

    Connections {
        target: section.planner
        function onBackupsChanged() { section.refresh() }
        function onBackupFinished(ok, message) {
            section.running = false
            if (ok) section.refresh()
            else section.showError(message)
        }
    }

    Component.onCompleted: refresh()

    Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: section.shell.edge }

    RowLayout {
        Layout.fillWidth: true
        Layout.topMargin: 10
        Layout.bottomMargin: 10
        spacing: 14
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 5
            Label {
                Layout.fillWidth: true
                text: section.statusText || section.emptyText
                color: section.shell.ink
                font.pixelSize: 14
                wrapMode: Text.WordWrap
            }
        }
        RowLayout {
            spacing: 8
            PlannerButton {
                text: section.running ? qsTr("Backing up…") : qsTr("Create backup now")
                enabled: !section.running && !!section.planner
                onClicked: {
                    section.clearError()
                    section.running = true
                    section.planner.backupNow()
                }
            }
        }
    }

    Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: section.shell.edge }

    RowLayout {
        Layout.fillWidth: true
        Layout.topMargin: 10
        Layout.bottomMargin: 10
        spacing: 8
        PlannerButton {
            text: qsTr("Manage backups…")
            enabled: !!section.planner
            onClicked: section.showManage()
        }
        PlannerButton {
            objectName: "openFolderButton"
            text: qsTr("Open folder")
            enabled: !!section.planner
            onClicked: section.openFolder()
        }
    }

    Label {
        Layout.fillWidth: true
        visible: section.visibleErrorText
        text: section.errorText
        color: section.shell.danger
        wrapMode: Text.WordWrap
        font.pixelSize: 13
    }

    PlannerDialog {
        id: manageDialog
        objectName: "backupManageDialog"
        title: qsTr("Backups")
        width: 520
        anchors.centerIn: parent

        ColumnLayout {
            width: parent.width
            spacing: 12

            ListView {
                id: backupList
                Layout.fillWidth: true
                // Height must not depend on implicitHeight: delegates only
                // instantiate once the viewport has a height (chicken-egg).
                Layout.preferredHeight: Math.min(section.backupCount * 58, 300)
                clip: true
                visible: section.backupCount > 0
                model: section.entries
                boundsBehavior: Flickable.StopAtBounds
                spacing: 4
                delegate: RowLayout {
                    required property var modelData
                    width: backupList.width
                    spacing: 10
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Label {
                            Layout.fillWidth: true
                            text: section.kindLabel(modelData.kind) + " · " + modelData.label
                            color: section.shell.ink
                            font.pixelSize: 14
                            elide: Text.ElideMiddle
                        }
                        Label {
                            text: qsTr("%1 · %2 MB").arg("v" + modelData.schemaVersion).arg(section.sizeLabel(modelData.sizeBytes))
                            color: section.shell.muted
                            font.pixelSize: 12
                        }
                    }
                    PlannerButton {
                        text: qsTr("Restore")
                        Accessible.name: qsTr("Restore %1").arg(modelData.label)
                        onClicked: section.requestRestore(modelData.id)
                    }
                }
            }

            Label {
                Layout.fillWidth: true
                visible: section.backupCount === 0
                text: qsTr("No backups yet — create one or wait for the next automatic snapshot.")
                color: section.shell.muted
                wrapMode: Text.WordWrap
            }

            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                PlannerButton {
                    text: qsTr("Close")
                    onClicked: manageDialog.close()
                }
            }
        }
    }

    PlannerDialog {
        id: confirmDialog
        objectName: "backupRestoreConfirm"
        title: qsTr("Restore backup?")
        width: 460
        anchors.centerIn: parent
        readonly property var target: section.entries.find(entry => entry.id === section.confirmId)
        readonly property string lostWarning: qsTr("Everything you planned after %1 will be lost. "
            + "Aion saves the current state as a new backup first, so you can undo this.")
              .arg(target ? target.label : section.confirmId)

        ColumnLayout {
            width: parent.width
            spacing: 16
            Label {
                Layout.fillWidth: true
                text: confirmDialog.lostWarning
                color: section.shell.ink
                wrapMode: Text.WordWrap
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                PlannerButton {
                    text: qsTr("Cancel")
                    onClicked: section.cancelRestore()
                }
                PlannerButton {
                    text: qsTr("Restore")
                    primary: true
                    onClicked: section.confirmNow()
                }
            }
        }
    }
}
