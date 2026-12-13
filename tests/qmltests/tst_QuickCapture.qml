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
            // Same wiring as the inbox capture, but with the reference day the real
            // planner provides — this is where natural date recognition is on.
            QuickCapture {
                id: dated
                width: parent.width
                store: stub
                day: ""
                today: "2026-12-11"
            }
        }
    }

    function init() {
        stub.saved = []
        stub.goals = []
        host.addFirst = false
        plain.field.clear()
        inbox.field.clear()
        dated.field.clear()
        // Programmatic clear() does not fire textEdited, so exclusions from a
        // previous test would otherwise leak into the next one.
        dated.dateExcluded = []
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

    // --- Natural date/time capture (issue #26) ------------------------------------

    // Date words leave the title and arrive as day and clock on the saved task.
    function test_date_words_become_day_and_clock() {
        dated.field.text = "zahnarzt morgen 9:30"
        pressEnter(dated)
        compare(stub.saved.length, 1)
        compare(stub.saved[0].title, "zahnarzt")
        compare(stub.saved[0].day, "2026-12-12")
        compare(stub.saved[0].clock, "09:30")
    }

    // Criterion 2: the chips preview the result before Enter and vanish with the text.
    function test_chips_preview_before_enter_and_clear_after() {
        const dayChip = findChild(dated, "dayChip")
        const clockChip = findChild(dated, "clockChip")
        verify(!!dayChip)
        verify(!!clockChip)
        compare(dayChip.visible, false)
        dated.field.text = "zahnarzt morgen 9:30"
        compare(dayChip.visible, true)
        compare(clockChip.visible, true)
        pressEnter(dated)
        compare(stub.saved.length, 1)
        compare(dayChip.visible, false)
        compare(clockChip.visible, false)
    }

    // Criterion 4: a token-free line maps exactly like before — same keys, no clock.
    function test_token_free_save_map_is_unchanged() {
        dated.field.text = "fix parser bug"
        pressEnter(dated)
        compare(stub.saved.length, 1)
        const saved = stub.saved[0]
        compare(saved.title, "fix parser bug")
        verify(!saved.day)
        compare(saved.clock, undefined)
    }

    // Criterion 3: Backspace at the end of a date word pulls it back into the title.
    // The decision lives in pullBackLastDateToken(); the real keystroke routing is
    // covered by the regressions suite (synthesized keys crash qmltestrunner here).
    function test_backspace_pulls_date_word_into_title() {
        dated.field.text = "zahnarzt morgen"
        dated.field.cursorPosition = dated.field.text.length
        verify(dated.pullBackLastDateToken())
        pressEnter(dated)
        compare(stub.saved.length, 1)
        compare(stub.saved[0].title, "zahnarzt morgen")
        verify(!stub.saved[0].day)
    }

    // Mid-word or with a cursor past the word, the pull-back must not trigger.
    function test_backspace_only_pulls_at_word_end() {
        dated.field.text = "zahnarzt morgen"
        dated.field.cursorPosition = 4
        verify(!dated.pullBackLastDateToken())
        compare(dated.dateExcluded.length, 0)
    }

    // Criterion 3: Esc drops only the detection — text stays untouched.
    function test_escape_drops_detection_but_keeps_text() {
        const dayChip = findChild(dated, "dayChip")
        dated.field.text = "zahnarzt nächste woche"
        compare(dayChip.visible, true)
        verify(dated.dropDateDetection())
        compare(dayChip.visible, false)
        compare(dated.field.text, "zahnarzt nächste woche")
    }

    // Criterion 3: a chip's × pulls just that token back; the clock keeps resolving.
    function test_chip_remove_button_pulls_word_back() {
        const dayRemove = findChild(dated, "dayChipRemove")
        verify(!!dayRemove)
        dated.field.text = "zahnarzt morgen 9:30"
        mouseClick(dayRemove)
        pressEnter(dated)
        compare(stub.saved.length, 1)
        compare(stub.saved[0].title, "zahnarzt morgen")
        // Without a parsed day the clock falls back to today (criterion 5).
        compare(stub.saved[0].day, "2026-12-11")
        compare(stub.saved[0].clock, "09:30")
    }

    // Criterion 5: a bare time resolves to the reference day — visible in the chips.
    function test_clock_only_resolves_to_today_in_chips() {
        const dayChip = findChild(dated, "dayChip")
        const clockChip = findChild(dated, "clockChip")
        dated.field.text = "zahnarzt 9 uhr"
        compare(clockChip.visible, true)
        compare(dayChip.visible, true)
        pressEnter(dated)
        compare(stub.saved[0].day, "2026-12-11")
        compare(stub.saved[0].clock, "09:00")
    }

    // Date words and goal tags combine: both are stripped from the title.
    function test_goal_tag_combines_with_date_words() {
        stub.goals = [{id: 3, title: "team", color: "#ff0000"}]
        dated.field.text = "review next friday #team"
        pressEnter(dated)
        compare(stub.saved.length, 1)
        compare(stub.saved[0].title, "review")
        compare(stub.saved[0].goal, 3)
        compare(stub.saved[0].day, "2026-12-18")
    }

    // A line that is only a date word captures nothing (nothing to title).
    function test_date_word_only_captures_nothing() {
        dated.field.text = "übermorgen"
        pressEnter(dated)
        compare(stub.saved.length, 0)
        compare(dated.field.text, "übermorgen")
    }
}
