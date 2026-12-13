// Table-driven behaviour tests for the conservative natural-language date/time
// grammar in src/DateToken.mjs (issue #26). Every class carries de and en cases
// plus the false-positive guards ("Morgenroutine", "Task 9", bare numbers,
// slash dates); year rollovers are checked against fixed reference days so the
// suite is independent of the host clock and timezone.
import QtQuick
import QtTest
import "../../src/DateToken.mjs" as DateToken

TestCase {
    name: "DateToken"

    // Friday 2026-12-11 — a fixed reference day keeps every expectation exact.
    readonly property string fri: "2026-12-11"

    function spanKey(tok) { return tok.start + ":" + tok.end }

    // --- relative days -----------------------------------------------------

    function test_relative_days_german_data() {
        return [
            {tag: "heute", raw: "zahnarzt heute", day: "2026-12-11", title: "zahnarzt"},
            {tag: "morgen", raw: "einkaufen morgen", day: "2026-12-12", title: "einkaufen"},
            {tag: "uebermorgen", raw: "anruf übermorgen", day: "2026-12-13", title: "anruf"},
            {tag: "leading token", raw: "morgen meeting mit team", day: "2026-12-12", title: "meeting mit team"},
            {tag: "uppercase", raw: "MORGEN standup", day: "2026-12-12", title: "standup"}
        ]
    }
    function test_relative_days_german(data) {
        const r = DateToken.parse(data.raw, fri)
        compare(r.day, data.day, data.tag)
        compare(r.title, data.title, data.tag)
    }

    function test_relative_days_english_data() {
        return [
            {tag: "today", raw: "call mom today", day: "2026-12-11", title: "call mom"},
            {tag: "tomorrow", raw: "pay rent tomorrow", day: "2026-12-12", title: "pay rent"},
            {tag: "day after tomorrow", raw: "fly day after tomorrow", day: "2026-12-13", title: "fly"},
            {tag: "uppercase", raw: "TOMORROW standup", day: "2026-12-12", title: "standup"}
        ]
    }
    function test_relative_days_english(data) {
        const r = DateToken.parse(data.raw, fri)
        compare(r.day, data.day, data.tag)
        compare(r.title, data.title, data.tag)
    }

    // --- false-positive guards around relative days ------------------------

    function test_guards_relative_data() {
        return [
            {tag: "Morgenroutine", raw: "Morgenroutine etablieren"},
            {tag: "morgenrot", raw: "morgenrot gemalt"},
            {tag: "today's", raw: "today's special offer"},
            {tag: "am Morgen (morning, not tomorrow)", raw: "kaffee am Morgen"}
        ]
    }
    function test_guards_relative(data) {
        const r = DateToken.parse(data.raw, fri)
        compare(r.tokens.length, 0, data.tag)
        compare(r.day, "", data.tag)
        compare(r.clock, "", data.tag)
        compare(r.title, data.raw, data.tag)
    }

    // --- weekdays (german) --------------------------------------------------

    function test_weekdays_german_data() {
        return [
            {tag: "heutiger Wochentag = heute", raw: "termin am fr", day: "2026-12-11", title: "termin"},
            {tag: "langform", raw: "review montag", day: "2026-12-14", title: "review"},
            {tag: "kurzform ohne praefix", raw: "mi workshop", day: "2026-12-16", title: "workshop"},
            {tag: "am + langform", raw: "am sonntag fußball", day: "2026-12-13", title: "fußball"},
            {tag: "naechster in sieben tagen", raw: "donnerstag abgabe", day: "2026-12-17", title: "abgabe"}
        ]
    }
    function test_weekdays_german(data) {
        const r = DateToken.parse(data.raw, fri)
        compare(r.day, data.day, data.tag)
        compare(r.title, data.title, data.tag)
    }

    // --- weekdays (english) --------------------------------------------------

    function test_weekdays_english_data() {
        return [
            {tag: "on + kurz", raw: "standup on mon", day: "2026-12-14", title: "standup"},
            {tag: "heutiger Wochentag = heute", raw: "release friday", day: "2026-12-11", title: "release"},
            {tag: "langform", raw: "call on sunday", day: "2026-12-13", title: "call"},
            {tag: "kurzform", raw: "wed review", day: "2026-12-16", title: "review"}
        ]
    }
    function test_weekdays_english(data) {
        const r = DateToken.parse(data.raw, fri)
        compare(r.day, data.day, data.tag)
        compare(r.title, data.title, data.tag)
    }

    // --- next week ------------------------------------------------------------

    function test_next_week_data() {
        return [
            {tag: "de allein", raw: "zahnarzt nächste woche", day: "2026-12-18", title: "zahnarzt"},
            {tag: "en allein", raw: "sync next week", day: "2026-12-18", title: "sync"},
            {tag: "de mit Wochentag", raw: "job nächsten freitag", day: "2026-12-18", title: "job"},
            {tag: "en mit Wochentag", raw: "review next friday", day: "2026-12-18", title: "review"},
            {tag: "de Woche + Wochentag", raw: "training nächste woche dienstag", day: "2026-12-15", title: "training"}
        ]
    }
    function test_next_week(data) {
        const r = DateToken.parse(data.raw, fri)
        compare(r.day, data.day, data.tag)
        compare(r.title, data.title, data.tag)
    }

    // --- explicit dates --------------------------------------------------------

    function test_explicit_dates_data() {
        return [
            {tag: "ohne Jahr vor heute", raw: "zahnarzt 17.12.", day: "2026-12-17", title: "zahnarzt"},
            {tag: "mit Jahr", raw: "feier 24.12.2026", day: "2026-12-24", title: "feier"},
            {tag: "am-Praefix", raw: "termin am 17.12.", day: "2026-12-17", title: "termin"},
            {tag: "einstellig", raw: "abgabe 5.1.", day: "2027-01-05", title: "abgabe"}
        ]
    }
    function test_explicit_dates(data) {
        const r = DateToken.parse(data.raw, fri)
        compare(r.day, data.day, data.tag)
        compare(r.title, data.title, data.tag)
    }

    // A yearless date that already passed this year rolls over to next year;
    // an explicit year is honoured even when it lies in the past.
    function test_explicit_date_rollover_data() {
        return [
            {tag: "vorbei ohne Jahr -> naechstes Jahr", today: "2026-12-20", raw: "17.12. party", day: "2027-12-17", title: "party"},
            {tag: "explizites Jahr bleibt", today: fri, raw: "archiv 17.12.2025", day: "2025-12-17", title: "archiv"},
            {tag: "heute ohne Jahr", today: fri, raw: "jetzt 11.12.", day: "2026-12-11", title: "jetzt"}
        ]
    }
    function test_explicit_date_rollover(data) {
        const r = DateToken.parse(data.raw, data.today)
        compare(r.day, data.day, data.tag)
        compare(r.title, data.title, data.tag)
    }

    // --- date guards -----------------------------------------------------------

    function test_guards_dates_data() {
        return [
            {tag: "Slash-Format nie", raw: "treffen 17/12"},
            {tag: "unexistenter Tag", raw: "31.4. urlaub"},
            {tag: "fehlender Punkt", raw: "version 1.2 release"},
            {tag: "Jahrestag ohne Punkt", raw: "seit 2026. denken"}
        ]
    }
    function test_guards_dates(data) {
        const r = DateToken.parse(data.raw, fri)
        compare(r.tokens.length, 0, data.tag)
        compare(r.day, "", data.tag)
        compare(r.clock, "", data.tag)
        compare(r.title, data.raw, data.tag)
    }

    // --- times ------------------------------------------------------------------

    function test_times_german_data() {
        return [
            {tag: "9 uhr", raw: "meeting 9 uhr", clock: "09:00", title: "meeting"},
            {tag: "9:30 uhr", raw: "termin 9:30 uhr", clock: "09:30", title: "termin"},
            {tag: "09:30", raw: "sync 09:30", clock: "09:30", title: "sync"},
            {tag: "18:00", raw: "party 18:00", clock: "18:00", title: "party"},
            {tag: "UHR gross", raw: "start 13 UHR", clock: "13:00", title: "start"}
        ]
    }
    function test_times_german(data) {
        const r = DateToken.parse(data.raw, fri)
        compare(r.clock, data.clock, data.tag)
        compare(r.title, data.title, data.tag)
    }

    function test_times_english_data() {
        return [
            {tag: "9am", raw: "call 9am", clock: "09:00", title: "call"},
            {tag: "9:30 pm", raw: "dinner 9:30 pm", clock: "21:30", title: "dinner"},
            {tag: "12pm", raw: "lunch at noon? no — 12pm here", clock: "12:00", title: "lunch at noon? no — here"},
            {tag: "12am", raw: "shift 12am", clock: "00:00", title: "shift"}
        ]
    }
    function test_times_english(data) {
        const r = DateToken.parse(data.raw, fri)
        compare(r.clock, data.clock, data.tag)
        compare(r.title, data.title, data.tag)
    }

    // --- time guards -------------------------------------------------------------

    function test_guards_times_data() {
        return [
            {tag: "Task 9", raw: "Task 9"},
            {tag: "karge Zahl mittendrin", raw: "kapitel 12 lesen"},
            {tag: "9 lives", raw: "cats have 9 lives"},
            {tag: "gueltige Uhrzeit ohne uhr-Kontext bleibt Titel? nein: 25 uhr invalid", raw: "termin 25 uhr"}
        ]
    }
    function test_guards_times(data) {
        const r = DateToken.parse(data.raw, fri)
        compare(r.clock, "", data.tag)
        compare(r.day, "", data.tag)
        compare(r.tokens.length, 0, data.tag)
        compare(r.title, data.raw, data.tag)
    }

    // --- combinations -------------------------------------------------------------

    function test_combination_data() {
        return [
            {tag: "Kriterium 1", raw: "Zahnarzt morgen 9:30", day: "2026-12-12", clock: "09:30", title: "Zahnarzt"},
            {tag: "Zeit vor Tag", raw: "9 Uhr zahnarzt morgen", day: "2026-12-12", clock: "09:00", title: "zahnarzt"},
            {tag: "Goal-Token bleibt unangetastet", raw: "review next friday #team", day: "2026-12-18", clock: "", title: "review #team"}
        ]
    }
    function test_combination(data) {
        const r = DateToken.parse(data.raw, fri)
        compare(r.day, data.day, data.tag)
        compare(r.clock, data.clock, data.tag)
        compare(r.title, data.title, data.tag)
    }

    // --- issue #42: every resolved section is one continuous highlight -------------
    // Recognised day and clock spans merge into a single section when only spaces or
    // a connecting "um"/"at" sit between them, so the field marks the whole phrase —
    // leading, trailing or mid-sentence. Each case pins the exact covered substrings.

    function spansOf(raw, tokens) {
        return tokens.map(t => raw.substring(t.start, t.end))
    }

    function test_phrase_sections_german_data() {
        return [
            {tag: "Am dienstag um 13 Uhr", raw: "Am dienstag um 13 Uhr", day: "2026-12-15", clock: "13:00", title: "", spans: ["Am dienstag um 13 Uhr"]},
            {tag: "am Montag um 15 (nackte Stunde)", raw: "am Montag um 15", day: "2026-12-14", clock: "15:00", title: "", spans: ["am Montag um 15"]},
            {tag: "morgen um 13 Uhr", raw: "morgen um 13 Uhr", day: "2026-12-12", clock: "13:00", title: "", spans: ["morgen um 13 Uhr"]},
            {tag: "führende Zeit + Tag (Issue #42)", raw: "13 Uhr Zahnarzt am Dienstag", day: "2026-12-15", clock: "13:00", title: "Zahnarzt", spans: ["13 Uhr", "am Dienstag"]},
            {tag: "führende Kolon-Zeit", raw: "9:30 Uhr Abholung", day: "", clock: "09:30", title: "Abholung", spans: ["9:30 Uhr"]},
            {tag: "führendes um 15", raw: "um 15 Telefonat", day: "", clock: "15:00", title: "Telefonat", spans: ["um 15"]},
            {tag: "Tag + Zeit ohne Füllwort verschmelzen", raw: "Zahnarzt morgen 9:30", day: "2026-12-12", clock: "09:30", title: "Zahnarzt", spans: ["morgen 9:30"]},
            {tag: "Datum + um-Zeit", raw: "termin am 17.12. um 9 uhr", day: "2026-12-17", clock: "09:00", title: "termin", spans: ["am 17.12. um 9 uhr"]},
            {tag: "Satzteil dazwischen bleibt Lücke", raw: "morgen übermorgen 9 uhr", day: "2026-12-12", clock: "09:00", title: "übermorgen", spans: ["morgen", "9 uhr"]}
        ]
    }
    function test_phrase_sections_german(data) {
        const r = DateToken.parse(data.raw, fri)
        compare(r.day, data.day, data.tag)
        compare(r.clock, data.clock, data.tag)
        compare(r.title, data.title, data.tag)
        compare(spansOf(data.raw, r.tokens), data.spans, data.tag)
    }

    function test_phrase_sections_english_data() {
        return [
            {tag: "on monday at 15 (bare hour)", raw: "call on monday at 15", day: "2026-12-14", clock: "15:00", title: "call", spans: ["on monday at 15"]},
            {tag: "tomorrow at 3pm", raw: "tomorrow at 3pm dentist", day: "2026-12-12", clock: "15:00", title: "dentist", spans: ["tomorrow at 3pm"]},
            {tag: "leading time + day", raw: "7am call on friday", day: "2026-12-11", clock: "07:00", title: "call", spans: ["7am", "on friday"]},
            {tag: "next friday at 9:30", raw: "review next friday at 9:30", day: "2026-12-18", clock: "09:30", title: "review", spans: ["next friday at 9:30"]}
        ]
    }
    function test_phrase_sections_english(data) {
        const r = DateToken.parse(data.raw, fri)
        compare(r.day, data.day, data.tag)
        compare(r.clock, data.clock, data.tag)
        compare(r.title, data.title, data.tag)
        compare(spansOf(data.raw, r.tokens), data.spans, data.tag)
    }

    // --- guards for the bare hour after "um"/"at" (issue #42) ----------------------
    // The hour must still be a bounded, plausible number: percentages, decimals and
    // invalid hours stay plain title text exactly like every other bare number.

    function test_guards_bare_hour_data() {
        return [
            {tag: "Task 9", raw: "Task 9"},
            {tag: "kapitel 12 lesen", raw: "kapitel 12 lesen"},
            {tag: "um 100 prozent", raw: "es geht um 100 prozent"},
            {tag: "um 3,5 prozent (Komma-Dezimal)", raw: "es geht um 3,5 prozent"},
            {tag: "at 3.5 hours", raw: "look at 3.5 hours"},
            {tag: "25 uhr invalid", raw: "termin 25 uhr"},
            {tag: "Indium 2 (um im Wort)", raw: "Indium 2 testen"}
        ]
    }
    function test_guards_bare_hour(data) {
        const r = DateToken.parse(data.raw, fri)
        compare(r.clock, "", data.tag)
        compare(r.day, "", data.tag)
        compare(r.tokens.length, 0, data.tag)
        compare(r.title, data.raw, data.tag)
    }

    // The first token of a class wins; later ones stay plain title text.
    function test_first_token_wins_per_class() {
        let r = DateToken.parse("morgen übermorgen x", fri)
        compare(r.day, "2026-12-12")
        compare(r.title, "übermorgen x")

        r = DateToken.parse("9 uhr 10 uhr termin", fri)
        compare(r.clock, "09:00")
        compare(r.title, "10 uhr termin")
    }

    // Adjacent tokens merge into one continuous section so the field can highlight
    // the whole phrase at once (issue #42); a word in between keeps two sections.
    function test_token_spans() {
        let r = DateToken.parse("zahnarzt morgen 9:30", fri)
        compare(r.tokens.length, 1)
        compare(r.tokens[0].kind, "day")
        compare("zahnarzt morgen 9:30".substring(r.tokens[0].start, r.tokens[0].end), "morgen 9:30")

        r = DateToken.parse("zahnarzt morgen termin 9:30", fri)
        compare(r.tokens.length, 2)
        compare(r.tokens[0].kind, "day")
        compare("zahnarzt morgen termin 9:30".substring(r.tokens[0].start, r.tokens[0].end), "morgen")
        compare(r.tokens[1].kind, "clock")
        compare("zahnarzt morgen termin 9:30".substring(r.tokens[1].start, r.tokens[1].end), "9:30")
    }

    // --- excluded spans (Backspace pull-back / Esc) ---------------------------------

    function test_excluded_spans_never_rematch() {
        const raw = "zahnarzt morgen termin 9:30"
        const first = DateToken.parse(raw, fri)
        compare(first.tokens.length, 2)
        const dayKey = spanKey(first.tokens[0])

        // Excluding the day section keeps it in the title; the clock stays parsed.
        let r = DateToken.parse(raw, fri, [dayKey])
        compare(r.day, "")
        compare(r.clock, "09:30")
        compare(r.title, "zahnarzt morgen termin")

        // Excluding both returns the whole text as title.
        r = DateToken.parse(raw, fri, [dayKey, spanKey(first.tokens[1])])
        compare(r.day, "")
        compare(r.clock, "")
        compare(r.title, raw)
    }

    // Pulling back a merged section excludes day and clock together — the unit the
    // user sees marked is the unit Backspace restores (issue #42).
    function test_excluded_merged_section_blocks_both_classes() {
        const raw = "zahnarzt morgen 9:30"
        const first = DateToken.parse(raw, fri)
        compare(first.tokens.length, 1)
        const r = DateToken.parse(raw, fri, [spanKey(first.tokens[0])])
        compare(r.day, "")
        compare(r.clock, "")
        compare(r.title, raw)
    }

    // An excluded combined token ("next friday") must not resurface as its
    // inner weekday alone.
    function test_excluded_compact_span_blocks_inner_token() {
        const raw = "review next friday"
        const first = DateToken.parse(raw, fri)
        compare(first.tokens.length, 1)
        const r = DateToken.parse(raw, fri, [spanKey(first.tokens[0])])
        compare(r.day, "")
        compare(r.title, raw)
    }

    // --- no-token input is untouched (criterion 4) ---------------------------------

    function test_no_tokens_title_is_byte_identical_data() {
        return [
            {tag: "plain", raw: "fix parser bug"},
            {tag: "leading and trailing spaces kept", raw: "  double  spaced  "},
            {tag: "empty", raw: ""},
            {tag: "hash text untouched", raw: "buy #milk right now"}
        ]
    }
    function test_no_tokens_title_is_byte_identical(data) {
        const r = DateToken.parse(data.raw, fri)
        compare(r.tokens.length, 0, data.tag)
        verify(r.title === data.raw, data.tag + " (byte identical)")
    }

    // Without a usable reference day nothing is resolved at all.
    function test_empty_today_disables_parsing() {
        const r = DateToken.parse("zahnarzt morgen 9:30", "")
        compare(r.tokens.length, 0)
        compare(r.day, "")
        verify(r.title === "zahnarzt morgen 9:30")
    }

    // --- year and month rollovers ------------------------------------------------------

    function test_rollover_data() {
        return [
            {tag: "morgen vor Jahreswechsel", today: "2026-12-31", raw: "silvester morgen", day: "2027-01-01", title: "silvester"},
            {tag: "uebermorgen vor Jahreswechsel", today: "2026-12-31", raw: "neujahr übermorgen", day: "2027-01-02", title: "neujahr"},
            {tag: "naechste woche vor Monatsende", today: "2026-12-28", raw: "termin nächste woche", day: "2027-01-04", title: "termin"}
        ]
    }
    function test_rollover(data) {
        const r = DateToken.parse(data.raw, data.today)
        compare(r.day, data.day, data.tag)
        compare(r.title, data.title, data.tag)
    }
}
