import QtQuick
import QtQuick.Window
import QtTest
import "../../src"

// Component-level tests for the quick-capture field behind the Inbox feature (issue #21):
// whitespace-only Enter is discarded, Enter creates a title-only task (no day, no goal),
// the field stays open for the next thought, and an inbox capture pins new entries to the
// top while asking for undo feedback. The planner is stubbed; behaviour with the real
// Planner is covered by the regressions suite.
TestCase {
    id: testCase
    name: "QuickCapture"
    when: windowShown

    QtObject {
        id: stub
        property var goals: []
        property var saved: []
        function saveTask(id, data) { stub.saved.push(data); return true }
    }

    Window {
        id: host
        width: 520
        height: 400
        visible: true
        // QuickCapture reads the insertion order and its setter from the window shell.
        property bool addFirst: false
        function setTaskInsertion(first) { host.addFirst = first; return true }

        Column {
            anchors.fill: parent
            QuickCapture {
                id: plain
                width: parent.width
                day: ""
                store: stub
            }
            QuickCapture {
                id: inbox
                width: parent.width
                store: stub
                day: ""
                pinNewToTop: true
                undoFeedback: true
            }
        }
    }

    function init() {
        stub.saved = []
        host.addFirst = false
        plain.field.clear()
        inbox.field.clear()
    }

    // Pressing Enter in the field is what onAccepted reacts to; emitting the signal
    // drives exactly that handler. Real keystrokes are covered by the regressions suite.
    function pressEnter(capture) { capture.field.accepted() }

    // Multiple Enter presses on an empty or whitespace-only field create nothing.
    function test_blank_enter_creates_nothing() {
        pressEnter(plain)
        pressEnter(plain)
        pressEnter(inbox)
        compare(stub.saved.length, 0)
        plain.field.text = "   \t  "
        pressEnter(plain)
        inbox.field.text = " "
        pressEnter(inbox)
        compare(stub.saved.length, 0)
    }

    // Enter creates a task with exactly the title — no day, no goal — trimmed.
    function test_enter_creates_title_only_task() {
        plain.day = ""
        plain.field.text = "  fix parser bug  "
        pressEnter(plain)
        compare(stub.saved.length, 1)
        const saved = stub.saved[0]
        compare(saved.title, "fix parser bug")
        verify(!saved.day)
        verify(!saved.goal)
    }

    // The field stays open for the next thought: cleared after a successful capture.
    function test_field_stays_open_after_capture() {
        plain.field.text = "first"
        pressEnter(plain)
        compare(plain.field.text, "")
        plain.field.text = "second"
        pressEnter(plain)
        compare(stub.saved.length, 2)
        compare(stub.saved[1].title, "second")
    }

    // The inbox capture inserts on top even when the device setting says bottom,
    // and it asks for the undo toast; a plain capture keeps honouring addFirst.
    function test_inbox_capture_pins_new_entries_and_requests_undo() {
        host.addFirst = false
        plain.field.text = "home entry"
        pressEnter(plain)
        inbox.field.text = "inbox entry"
        pressEnter(inbox)
        compare(stub.saved.length, 2)
        verify(!stub.saved[0].first)
        verify(!stub.saved[0].undo)
        verify(stub.saved[1].first)
        verify(stub.saved[1].undo)

        host.addFirst = true
        plain.field.text = "top entry"
        pressEnter(plain)
        verify(stub.saved[2].first)
    }

    // The Top/Bottom chips steer the shared addFirst setting; on the pinned inbox
    // field they would contradict the fixed behaviour, so they are hidden there.
    function test_insertion_toggle_hidden_when_pinned() {
        const plainToggle = findChild(plain, "insertionToggle")
        const inboxToggle = findChild(inbox, "insertionToggle")
        verify(!!plainToggle)
        verify(!!inboxToggle)
        verify(plainToggle.visible)
        verify(!inboxToggle.visible)
    }
}
