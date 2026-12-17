import QtQuick
import QtQuick.Controls
import QtQuick.Window
import QtTest
import "../../src"

// View-level guard for issue #60: a device that paired its own inventory into an already
// populated relay must show a persistent notice in the Sync-Server section — not just the
// transient pair message, which lives in the unpaired column and is gone once paired.
// The engine-side behaviour (flag semantics, no silent upload) is covered by regressions.
TestCase {
    id: testCase
    name: "SyncServerSection"
    when: windowShown

    // Plain QtObject stub — every property has an implicit notify signal, so the section's
    // bindings re-evaluate when a test flips them. Signals the section listens for but a
    // test never fires (pairFinished) simply stay unconnected.
    QtObject {
        id: engineStub
        property string state: "idle"
        property bool paired: true
        property string serverAddress: "https://127.0.0.1:8443"
        property string errorText: ""
        property int lastSyncMs: 0
        property int pendingCount: 0
        property bool conflictPossible: false
        property bool existingDataHeldBack: false
    }

    Window {
        id: window
        width: 560
        height: 530
        visible: true
        SyncServerSection {
            id: section
            anchors.fill: parent
            engine: engineStub
        }
    }

    function test_notice_hidden_when_engine_has_no_flag() {
        engineStub.existingDataHeldBack = false
        const notice = findChild(section, "syncHeldBackNotice")
        verify(notice, "the paired section must carry a held-back inventory notice")
        compare(notice.visible, false)
    }

    function test_notice_visible_with_own_data_on_populated_relay() {
        engineStub.existingDataHeldBack = true
        wait()
        const notice = findChild(section, "syncHeldBackNotice")
        verify(notice.visible, "the notice must show while the flag is up")
        verify(notice.text.length > 0)
        // It stays readable at narrow window widths: wraps instead of eliding.
        compare(notice.wrapMode, Text.WordWrap)
        compare(notice.elide, Text.ElideNone)
    }
}
