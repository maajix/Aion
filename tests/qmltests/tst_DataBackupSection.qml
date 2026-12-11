import QtQuick
import QtQuick.Controls
import QtQuick.Window
import QtTest
import "../../src"

// View-level tests for the settings section "Datensicherung" (issue #6):
// empty state, status line, and the manage/restore dialog against a stubbed
// planner. Behaviour with the real Planner is covered by the regressions.
TestCase {
    id: testCase
    name: "DataBackupSection"
    when: windowShown

    property var stub: StubPlanner {}
    property var shell: ({
        dark: true, ink: "#f4f4f5", muted: "#9b9ba3", edge: "#12ffffff",
        panel: "#151517", accent: "#b99aff", faint: "#6a6a72", danger: "#ffab91",
        reduceMotion: true
    })

    Window {
        id: window
        width: 720
        height: 640
        visible: true
        color: "#101014"
        DataBackupSection {
            id: section
            anchors.fill: parent
            planner: testCase.stub
            shell: testCase.shell
        }
    }

    function init() {
        testCase.stub.items = []
        testCase.stub.restoredIds = []
        testCase.stub.openFolderResult = true
        // Earlier tests leave dialogs open, and their modal overlay would eat
        // a click in later ones. Closing fades out (exit transition), so wait
        // for the popup to actually go away before continuing.
        const dialogs = [findChild(section, "backupManageDialog"), findChild(section, "backupRestoreConfirm")]
        for (const dialog of dialogs) {
            if (dialog && dialog.visible) {
                dialog.close()
                tryCompare(dialog, "visible", false, 2000)
            }
        }
        section.refresh()
    }

    // Criterion 6: the empty state explains that backups come automatically.
    function test_empty_state_explains_automatic_backups() {
        compare(section.statusText, "")
        verify(section.emptyText.length > 0)
        verify(section.emptyText.includes("No backups yet"))
        verify(section.visibleEmptyText)
    }

    // The status line names the newest snapshot.
    function test_status_line_shows_latest_backup() {
        testCase.stub.items = [
            {id: "planner-2026-12-06_1403-v6.sqlite3", label: "Dec 6, 2026, 14:03",
             dateTime: new Date(), sizeBytes: 4096, schemaVersion: 6, kind: "manual"},
            {id: "planner-2026-12-05_0800-v6.sqlite3", label: "Dec 5, 2026, 08:00",
             dateTime: new Date(), sizeBytes: 4096, schemaVersion: 6, kind: "auto"}
        ]
        section.refresh()
        verify(section.statusText.includes("Last backup"))
        verify(section.statusText.includes("Dec 6, 2026, 14:03"))
        compare(section.backupCount, 2)
    }

    // The manage dialog lists every snapshot and offers restore per row.
    function test_manage_dialog_lists_backups_with_restore() {
        testCase.stub.items = [
            {id: "planner-2026-12-06_1403-v6.sqlite3", label: "Dec 6, 2026, 14:03",
             dateTime: new Date(), sizeBytes: 4096, schemaVersion: 6, kind: "manual"},
            {id: "planner-2026-12-05_0800-v6.sqlite3", label: "Dec 5, 2026, 08:00",
             dateTime: new Date(), sizeBytes: 4096, schemaVersion: 6, kind: "pre-migration"}
        ]
        section.showManage()
        verify(section.manageOpen)
        compare(section.backupCount, 2)
    }

    // Criterion 4 (UI half): restore needs an explicit confirmation that
    // spells out the data loss and only then calls into the planner.
    function test_restore_requires_confirmation_then_calls_planner() {
        testCase.stub.items = [
            {id: "planner-2026-12-06_1403-v6.sqlite3", label: "Dec 6, 2026, 14:03",
             dateTime: new Date(), sizeBytes: 4096, schemaVersion: 6, kind: "manual"}
        ]
        section.showManage()
        section.requestRestore("planner-2026-12-06_1403-v6.sqlite3")
        verify(section.confirmOpen)
        compare(section.confirmId, "planner-2026-12-06_1403-v6.sqlite3")
        verify(section.confirmText.includes("will be lost"))
        section.cancelRestore()
        tryCompare(section, "confirmOpen", false, 2000) // dialogs close with a fade
        compare(testCase.stub.restoredIds.length, 0)
        section.requestRestore("planner-2026-12-06_1403-v6.sqlite3")
        section.confirmNow()
        compare(testCase.stub.restoredIds.length, 1)
        compare(testCase.stub.restoredIds[0], "planner-2026-12-06_1403-v6.sqlite3")
    }

    // Criterion 6: a failed backup surfaces as banner text, never silently.
    function test_error_text_is_exposed_for_banner() {
        section.showError("Backup failed: disk full")
        verify(section.errorText.includes("Backup failed"))
        verify(section.visibleErrorText)
        section.clearError()
        compare(section.errorText, "")
    }

    // Kind codes from the API render as human labels (de.json translates them).
    function test_kind_labels_are_readable() {
        testCase.stub.items = [
            {id: "a", label: "L1", dateTime: new Date(), sizeBytes: 10, schemaVersion: 6, kind: "auto"},
            {id: "b", label: "L2", dateTime: new Date(), sizeBytes: 10, schemaVersion: 6, kind: "manual"},
            {id: "c", label: "L3", dateTime: new Date(), sizeBytes: 10, schemaVersion: 6, kind: "pre-migration"},
            {id: "d", label: "L4", dateTime: new Date(), sizeBytes: 10, schemaVersion: 6, kind: "pre-restore"}
        ]
        section.refresh()
        compare(section.kindLabel("auto"), "Automatic")
        compare(section.kindLabel("manual"), "Manual")
        compare(section.kindLabel("pre-migration"), "Before update")
        compare(section.kindLabel("pre-restore"), "Before restore")
    }

    // Issue #6 follow-up: clicking "Open folder" must never be a silent
    // no-op. When the planner cannot open anything (no file:// handler,
    // xdg-open missing, folder gone), the existing banner explains it.
    function test_open_folder_failure_shows_clear_message() {
        testCase.stub.openFolderResult = false
        section.openFolder()
        verify(section.visibleErrorText)
        verify(section.errorText.includes("Could not open"))
    }

    // A successful open stays quiet and clears an earlier failure.
    function test_open_folder_success_leaves_no_feedback() {
        testCase.stub.openFolderResult = false
        section.openFolder()
        verify(section.visibleErrorText)
        testCase.stub.openFolderResult = true
        section.openFolder()
        compare(section.errorText, "")
        verify(!section.visibleErrorText)
    }

    // The reported bug was the button itself doing nothing, so the wiring
    // from the real click to the planner is pinned too.
    function test_open_folder_button_click_reaches_the_planner() {
        testCase.stub.openFolderResult = false
        const button = findChild(section, "openFolderButton")
        verify(!!button)
        verify(button.enabled)
        mouseClick(button)
        verify(section.visibleErrorText)
    }
}
