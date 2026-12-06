// Behaviour tests for src/ClockTime.mjs — the pure conversions behind
// TimeEditor's clock fields and DateField's ISO formatting.
import QtQuick
import QtTest
import "../../src/ClockTime.mjs" as Clock

TestCase {
    name: "ClockTime"

    function test_toMinute_validTimes_data() {
        return [
            {tag: "midnight", text: "00:00", expected: 0},
            {tag: "last minute", text: "23:59", expected: 1439},
            {tag: "half nine", text: "09:30", expected: 570},
            {tag: "noon", text: "12:00", expected: 720}
        ]
    }

    function test_toMinute_validTimes(data) {
        compare(Clock.toMinute(data.text), data.expected)
    }

    function test_toMinute_rejectsMalformed_data() {
        return [
            {tag: "empty", text: ""},
            {tag: "unpadded hour", text: "9:30"},
            {tag: "hour 24", text: "24:00"},
            {tag: "minute 60", text: "09:60"},
            {tag: "seconds suffix", text: "09:30:00"},
            {tag: "no colon", text: "0930"},
            {tag: "letters", text: "ab:cd"},
            {tag: "leading space", text: " 09:30"},
            {tag: "trailing junk", text: "09:30 pm"},
            {tag: "single digit minute", text: "09:3"}
        ]
    }

    function test_toMinute_rejectsMalformed(data) {
        compare(Clock.toMinute(data.text), -1)
    }

    function test_toClock_formatting_data() {
        return [
            {tag: "midnight", minute: 0, expected: "00:00"},
            {tag: "one hour", minute: 60, expected: "01:00"},
            {tag: "last minute", minute: 1439, expected: "23:59"},
            {tag: "single digit padded", minute: 5, expected: "00:05"}
        ]
    }

    function test_toClock_formatting(data) {
        compare(Clock.toClock(data.minute), data.expected)
    }

    function test_toClock_wrapsOutsideDay() {
        compare(Clock.toClock(1440), "00:00")      // next midnight
        compare(Clock.toClock(1530), "01:30")      // one hour past midnight
        compare(Clock.toClock(-60), "23:00")       // one hour before midnight wraps back
        compare(Clock.toClock(-1), "23:59")
    }

    function test_roundTrip() {
        var minutes = [0, 1, 59, 60, 570, 720, 1080, 1439]
        for (var i = 0; i < minutes.length; ++i)
            compare(Clock.toMinute(Clock.toClock(minutes[i])), minutes[i])
    }

    function test_isoDate_padsAndOrders() {
        compare(Clock.isoDate(new Date(2024, 0, 5)), "2024-01-05")
        compare(Clock.isoDate(new Date(2024, 10, 30)), "2024-11-30")
        compare(Clock.isoDate(new Date(2024, 11, 31)), "2024-12-31")
        // JS months are zero based; February in a leap year must not shift.
        compare(Clock.isoDate(new Date(2024, 1, 29)), "2024-02-29")
        var shortYear = new Date(2024, 0, 1)
        shortYear.setFullYear(999)
        compare(Clock.isoDate(shortYear), "0999-01-01")
    }

    function test_isoDate_usesLocalCalendar() {
        // A date constructed from local components must survive the round trip,
        // even late in the evening when UTC would already be the next day.
        var evening = new Date(2024, 5, 30, 23, 30)
        compare(Clock.isoDate(evening), "2024-06-30")
    }
}
