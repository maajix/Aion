import QtQuick

// Minimal stand-in for the Planner's backup API so the view can be tested
// without a database. Mirrors src/planner.h's backup surface.
QtObject {
    id: stub
    property var items: []
    property var restoredIds: []
    property bool openFolderResult: true
    signal backupsChanged()
    signal backupFinished(bool ok, string message)
    function backups() { return stub.items }
    function backupNow() {}
    function restoreBackup(id) { stub.restoredIds.push(id); return true }
    function backupDirectory() { return "/tmp/aion-backups-stub" }
    function openBackupFolder() { return stub.openFolderResult }
}
