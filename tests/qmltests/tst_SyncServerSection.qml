import QtQuick
import QtQuick.Controls
import QtQuick.Window
import QtTest
import aion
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
        property bool holdbackFailed: false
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

    // Issue #63: when hold-back marking fails, pairing succeeds but nothing is held — and the honest
    // error never reached the surface (pairMessage lives in the unpaired column; errorText renders only
    // at state=="error", which stays "idle"). The paired section must own a persistent danger notice.
    function test_holdback_failure_notice_shows_in_paired_section() {
        engineStub.holdbackFailed = true
        wait()
        const failure = findChild(section, "syncHoldbackFailureNotice")
        verify(failure, "a failed hold-back needs its own visible notice in the paired section")
        verify(failure.visible, "the notice must show while the failure flag is up")
        verify(failure.text.length > 0)
        compare(failure.wrapMode, Text.WordWrap) // readable at narrow widths, never elided into nothing
        compare(failure.elide, Text.ElideNone)
        compare(failure.color, Theme.dangerText) // a failure reads as danger — via the theme role only
    }

    function test_holdback_failure_notice_hidden_without_flag() {
        engineStub.holdbackFailed = false
        wait()
        const failure = findChild(section, "syncHoldbackFailureNotice")
        verify(failure)
        compare(failure.visible, false)
    }
}
