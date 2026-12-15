import QtQuick
import QtQuick.Window
import QtTest
import "../../src"
import aion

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

    // Issue #42 point 2: the date/time chip bar is gone — the in-text marks carry
    // all the feedback. The objects must not exist at all, only hidden.
    function test_date_chips_are_gone() {
        verify(!findChild(dated, "dateChips"))
        verify(!findChild(dated, "dayChip"))
        verify(!findChild(dated, "clockChip"))
        verify(!findChild(dated, "dayChipRemove"))
        verify(!findChild(dated, "clockChipRemove"))
    }

    // The soft marks behind recognized phrases — visible delegates only. TestCase
    // has findChild but no findChildren, so walk the visual tree by hand.
    function collectMarks(root, found) {
        for (var i = 0; i < root.children.length; ++i) {
            var child = root.children[i]
            if (child.objectName === "dateMark" && child.visible) found.push(child)
            collectMarks(child, found)
        }
        return found
    }
    function visibleMarks(capture) {
        return collectMarks(capture, [])
    }

    // Issue #42 point 1: every resolved section is marked, merged into one continuous
    // highlight when only spaces or a connecting "um"/"at" sit between day and clock.
    function test_issue_examples_mark_every_resolved_section_data() {
        return [
            {tag: "Am dienstag um 13 Uhr", text: "Am dienstag um 13 Uhr", marks: 1, spans: ["Am dienstag um 13 Uhr"]},
            {tag: "am Montag um 15", text: "am Montag um 15", marks: 1, spans: ["am Montag um 15"]},
            {tag: "morgen um 13 Uhr", text: "morgen um 13 Uhr", marks: 1, spans: ["morgen um 13 Uhr"]},
            {tag: "führende Zeit bleibt eigene Sektion", text: "13 Uhr Zahnarzt am Dienstag", marks: 2, spans: ["13 Uhr", "am Dienstag"]}
        ]
    }
    function test_issue_examples_mark_every_resolved_section(data) {
        dated.field.text = data.text
        const tokens = dated.dateParse.tokens
        compare(tokens.map(t => data.text.substring(t.start, t.end)), data.spans, data.tag)
        const marks = visibleMarks(dated)
        compare(marks.length, data.marks, data.tag)
        // A section starting at the first character has no preceding text to
        // measure height from (#42: leading times were recognised but painted
        // zero-high). Every mark must have real height and width.
        for (var i = 0; i < marks.length; ++i) {
            verify(marks[i].height > 5, data.tag + " mark " + i + " height " + marks[i].height)
            verify(marks[i].width > 5, data.tag + " mark " + i + " width " + marks[i].width)
        }
    }

    // Issue #42 point 3: a leading time resolves just like a trailing one — Enter
    // files the day and clock; the phrase-with-title variants carry the title.
    function test_issue_examples_save_day_and_clock_data() {
        return [
            {tag: "führende Zeit", text: "13 Uhr Zahnarzt am Dienstag", title: "Zahnarzt", day: "2026-12-15", clock: "13:00"},
            {tag: "nackte Stunde nach um", text: "Wasserholen am Montag um 15", title: "Wasserholen", day: "2026-12-14", clock: "15:00"},
            {tag: "morgen mit Uhrzeit", text: "Anruf morgen um 13 Uhr", title: "Anruf", day: "2026-12-12", clock: "13:00"}
        ]
    }
    function test_issue_examples_save_day_and_clock(data) {
        dated.field.text = data.text
        pressEnter(dated)
        compare(stub.saved.length, 1, data.tag)
        compare(stub.saved[0].title, data.title, data.tag)
        compare(stub.saved[0].day, data.day, data.tag)
        compare(stub.saved[0].clock, data.clock, data.tag)
    }

    // A line that is only a recognized phrase captures nothing — the connecting
    // word ("um") never survives into the title (issue #42).
    function test_date_only_phrase_captures_nothing_data() {
        return [
            {tag: "Am dienstag um 13 Uhr", text: "Am dienstag um 13 Uhr"},
            {tag: "am Montag um 15", text: "am Montag um 15"},
            {tag: "morgen um 13 Uhr", text: "morgen um 13 Uhr"}
        ]
    }
    function test_date_only_phrase_captures_nothing(data) {
        dated.field.text = data.text
        pressEnter(dated)
        compare(stub.saved.length, 0, data.tag)
        compare(dated.field.text, data.text, data.tag)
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

    // Criterion 3: Esc drops only the detection — text stays untouched. The marks
    // are the feedback now (issue #42 point 2), so they must vanish with it.
    function test_escape_drops_detection_but_keeps_text() {
        dated.field.text = "zahnarzt nächste woche"
        compare(visibleMarks(dated).length, 1)
        verify(dated.dropDateDetection())
        compare(visibleMarks(dated).length, 0)
        compare(dated.field.text, "zahnarzt nächste woche")
    }

    // Backspace at the end of a merged phrase pulls the whole marked section back —
    // the unit shown highlighted is the unit restored (issue #42 replaced the
    // per-chip × with this single gesture).
    function test_pullback_restores_whole_merged_section() {
        dated.field.text = "zahnarzt morgen 9:30"
        dated.field.cursorPosition = dated.field.text.length
        verify(dated.pullBackLastDateToken())
        compare(visibleMarks(dated).length, 0)
        pressEnter(dated)
        compare(stub.saved.length, 1)
        compare(stub.saved[0].title, "zahnarzt morgen 9:30")
        verify(!stub.saved[0].day)
        verify(!stub.saved[0].clock)
    }

    // Criterion 5: a bare time resolves to the reference day.
    function test_clock_only_resolves_to_today() {
        dated.field.text = "zahnarzt 9 uhr"
        compare(visibleMarks(dated).length, 1)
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

    // --- Visible focus state (issue #36) -------------------------------------------
    // The capture box's only border is its dashed outline, and that outline never
    // changed with focus: focused vs unfocused differed by the caret alone. It now
    // speaks the same language as every other input in Home/Plan — GoalField, DateField
    // and GoalSelect all switch their 1px border to the focus colour while focused and
    // back to the idle hairline when not. Colours are Theme roles; the change animates
    // over Motion.fast, so reads wait for the animation to settle.

    // The outline is a ShapePath inside a Shape; `Shape.paths` does not resolve from QML
    // JS on Qt 6.8, so the path itself carries the objectName and is the assert target.
    function captureBorder(capture) {
        const path = findChild(capture, "captureBorder")
        verify(!!path, "the capture box exposes its outline as captureBorder")
        return path
    }

    // Offscreen windows report `active` before the window system has handed them focus,
    // and until that hand-off no item in them can hold activeFocus — requestActivate()
    // first, then focus is ordinary.
    function focusField(capture) {
        host.requestActivate()
        capture.field.forceActiveFocus()
        tryCompare(capture.field, "activeFocus", true)
    }

    // Focus is a per-window resource and all three captures share this window, so each
    // test starts from a known unfocused state — settled, so the outline reads idle.
    function blurAll() {
        plain.field.focus = false
        inbox.field.focus = false
        dated.field.focus = false
        wait(Motion.fast + 120)
    }

    // A focused capture paints the focus role on its outline; idle keeps the hairline.
    function test_focus_marks_the_capture_border() {
        blurAll()
        const border = captureBorder(plain)
        compare(border.strokeColor.toString(), Theme.borderInput.toString(), "unfocused starts idle")
        focusField(plain)
        wait(Motion.fast + 120)
        compare(border.strokeColor.toString(), Theme.accent.toString(), "focused paints the focus role")
        plain.field.focus = false
        tryCompare(plain.field, "activeFocus", false)
        wait(Motion.fast + 120)
        compare(border.strokeColor.toString(), Theme.borderInput.toString(), "blur returns the hairline")
    }

    // Exactly the focused capture lights up; a sibling in the same window stays idle.
    function test_only_the_focused_capture_shows_focus() {
        blurAll()
        focusField(plain)
        wait(Motion.fast + 120)
        compare(captureBorder(inbox).strokeColor.toString(), Theme.borderInput.toString(),
                "an unfocused sibling keeps its idle outline")
        focusField(inbox)
        wait(Motion.fast + 120)
        compare(captureBorder(plain).strokeColor.toString(), Theme.borderInput.toString(),
                "the previous field falls back to idle")
        compare(captureBorder(inbox).strokeColor.toString(), Theme.accent.toString())
    }

    // The focus marking is one channel, not a pile: the outline stays one pixel wide in
    // both states, so focus cannot read as a heavier box (and hover must never add a
    // second paint source — see the double-highlight rule in docs/ui-guidelines.md).
    function test_focus_marking_does_not_thicken_the_box() {
        blurAll()
        const border = captureBorder(plain)
        compare(border.strokeWidth, 1)
        focusField(plain)
        wait(Motion.fast + 120)
        compare(border.strokeWidth, 1)
    }
}
