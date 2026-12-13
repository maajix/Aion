// Conservative natural-language date/time grammar for the quick-capture line
// (issue #26), modelled on GoalToken.mjs: pure functions, no QML, and both
// the German and English keyword set recognised in every UI language. All day
// arithmetic runs on civil dates (days since 1970-01-01) so results never
// depend on the host timezone — resolution is driven entirely by the `today`
// string the caller passes in (planner.today, display zone).
//
// parse(text, today, excluded) -> { title, day, clock, tokens }
//   text     raw capture line.
//   today    reference day as "YYYY-MM-DD"; empty or invalid disables
//            recognition entirely (nothing highlighted, title untouched).
//   excluded optional array of "start:end" span keys the user pulled back
//            into the title (chip × / Backspace); those spans stay text.
//   title    the text with winning token spans removed and whitespace
//            tidied; byte-identical to the input when nothing was recognised.
//   day      resolved "YYYY-MM-DD" or ""; clock "HH:mm" or "".
//   tokens   highlighted sections sorted by start: {start, end, kind: "day"|"clock"}
//            — spans into the raw text. At most one day and one clock resolve per
//            line; adjacent recognised tokens joined by spaces or a single
//            "um"/"at" merge into ONE continuous section (issue #42), so every
//            resolved phrase is marked whole wherever it sits in the sentence.

var WORD_CHAR = /[a-z0-9äöüß']/

// Longest names first so alternation cannot clip a long name into a short one
// ("tuesday" must never match as "tue"). Both languages are matched always;
// the tables stay finite on purpose — no month names, no holidays, no ranges.
var WEEKDAY_NAMES = "(montag|dienstag|mittwoch|donnerstag|freitag|samstag|sonntag|" +
    "monday|friday|sunday|wednesday|tuesday|thursday|saturday|mon|tue|wed|thu|fri|sat|sun)"
var DAY_NAMES_RE = new RegExp("(?:nächste[nrs]?|next)\\s+(?:woche\\s+)?" + WEEKDAY_NAMES, "gi")
var NEXT_WEEK_RE = /(?:nächste[nrs]?\s+woche|next\s+week)/gi
var RELATIVE_RE = /(?:day after tomorrow|übermorgen|tomorrow|morgen|heute|today)/g
var DATE_RE = /(?:am\s+|on\s+)?(\d{1,2})\.(\d{1,2})\.(?:(\d{4}))?/g
// German short forms (mo/di/mi/do/fr/sa/so) and English ones, with "am"/"on"
// prefixable. Word boundaries keep compounds like "Morgenroutine" out.
var WEEKDAY_RE = new RegExp("(?:am\\s+|on\\s+)?" + WEEKDAY_NAMES + "|(?:am\\s+|on\\s+)?(mo|di|mi|do|fr|sa|so)(?![a-zäöüß])", "gi")
var CLOCK_HM_RE = /(\d{1,2}):([0-5]\d)(?:\s*(uhr|am|pm))?/gi
var CLOCK_SUFFIX_RE = /(\d{1,2})\s*(uhr|am|pm)/gi
// A bare hour is only a time behind its preposition: German "um 15", English
// "at 7". Decimals ("3.5"), longer numbers ("um 100 prozent") and anything a
// suffix pattern will claim with a better span ("um 13 uhr") are excluded —
// the suffix match starts at the digits, so it must win whenever it applies.
var CLOCK_BARE_RE = /(?:um|at)\s+(\d{1,2})(?![\d:])(?![.,]\d)(?!\s*(?:uhr|am|pm)(?![a-zäöüß']))/gi
// Between two picked tokens only spaces or one such preposition may sit for the
// pair to read as a single phrase ("morgen um 13 uhr", "am Montag um 15"); any
// other word keeps them separate marked sections (issue #42).
var MERGE_GAP_RE = /^\s*(?:(?:um|at)\b)?\s*$/i

var WEEKDAY_NUMBERS = {
    montag: 1, monday: 1, mon: 1, mo: 1,
    dienstag: 2, tuesday: 2, tue: 2, di: 2,
    mittwoch: 3, wednesday: 3, wed: 3, mi: 3,
    donnerstag: 4, thursday: 4, thu: 4, do: 4,
    freitag: 5, friday: 5, fri: 5, fr: 5,
    samstag: 6, saturday: 6, sat: 6, sa: 6,
    sonntag: 7, sunday: 7, sun: 7, so: 7
}
var RELATIVE_OFFSETS = {
    "heute": 0, today: 0, "morgen": 1, tomorrow: 1,
    "übermorgen": 2, "day after tomorrow": 2
}

function mod(a, b) { return ((a % b) + b) % b }

function isLeap(y) { return (y % 4 === 0 && y % 100 !== 0) || y % 400 === 0 }

function daysInMonth(y, m) {
    var lengths = [31, isLeap(y) ? 29 : 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31]
    return m >= 1 && m <= 12 ? lengths[m - 1] : 0
}

// Days since 1970-01-01 for a civil date and back (Howard Hinnant's
// algorithms; integer maths only, so no host timezone can interfere).
function daysFromCivil(y, m, d) {
    y -= m <= 2 ? 1 : 0
    var era = Math.floor(y / 400)
    var yoe = y - era * 400
    var doy = Math.floor((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5) + d - 1
    var doe = yoe * 365 + Math.floor(yoe / 4) - Math.floor(yoe / 100) + doy
    return era * 146097 + doe - 719468
}

function civilFromDays(z) {
    z += 719468
    var era = Math.floor(z / 146097)
    var doe = z - era * 146097
    var yoe = Math.floor((doe - Math.floor(doe / 1460) + Math.floor(doe / 36524) - Math.floor(doe / 146096)) / 365)
    var y = yoe + era * 400
    var doy = doe - (365 * yoe + Math.floor(yoe / 4) - Math.floor(yoe / 100))
    var mp = Math.floor((5 * doy + 2) / 153)
    var d = doy - Math.floor((153 * mp + 2) / 5) + 1
    var m = mp + (mp < 10 ? 3 : -9)
    return {y: y + (m <= 2 ? 1 : 0), m: m, d: d}
}

function pad2(n) { return (n < 10 ? "0" : "") + n }

function isoOf(civil) { return civil.y + "-" + pad2(civil.m) + "-" + pad2(civil.d) }

// ISO weekday of an epoch day: 1 = Monday … 7 = Sunday.
function isoWeekday(z) { return mod(z + 3, 7) + 1 }

// "YYYY-MM-DD" -> components, or null when the string is not a real date.
function fromISO(s) {
    var m = /^(\d{4})-(\d{2})-(\d{2})$/.exec(s || "")
    if (!m) return null
    var y = +m[1], mo = +m[2], d = +m[3]
    if (d < 1 || d > daysInMonth(y, mo)) return null
    return {y: y, m: mo, d: d}
}

function collect(candidates, lower, re, make) {
    re.lastIndex = 0
    var match
    while ((match = re.exec(lower)) !== null) {
        if (match[0] === "") { re.lastIndex++; continue }
        var start = match.index
        var end = start + match[0].length
        candidates.push(make(start, end, lower.slice(start, end), match))
    }
}

function boundaryOk(lower, start, end, isDate) {
    var prev = start > 0 ? lower.charAt(start - 1) : ""
    var next = end < lower.length ? lower.charAt(end) : ""
    if ((prev && WORD_CHAR.test(prev)) || (next && WORD_CHAR.test(next)))
        return false
    // Dates must not sit inside longer dotted number chains ("v1.2.3").
    if (isDate && (prev === "." || next === "."))
        return false
    return true
}

// "am Morgen" / "based on today" is morning prose, not tomorrow: a relative
// word right behind am/an/on stays plain title text.
function hasRelativePrefix(lower, start) {
    var before = lower.slice(Math.max(0, start - 4), start)
    return /(?:^|[^a-zäöüß])(?:am|an|on)\s$/.test(before)
}

// Clock candidates carry either [hour, minute?, suffix?] (colon form) or
// [hour, suffix] (bare hour with uhr/am/pm). Bare numbers never qualify:
// both shapes require a colon or a suffix to match at all.
function resolveClock(hour, minute, suffix) {
    if (minute === undefined || minute === null) minute = 0
    if (minute >= 60) return ""
    if (!suffix || suffix === "uhr")
        return hour <= 23 ? pad2(hour) + ":" + pad2(minute) : ""
    if (hour < 1 || hour > 12) return ""
    if (suffix === "am" && hour === 12) hour = 0
    else if (suffix === "pm" && hour !== 12) hour += 12
    return pad2(hour) + ":" + pad2(minute)
}

export function parse(text, today, excluded) {
    var untouched = {title: text, day: "", clock: "", tokens: []}
    if (typeof text !== "string" || !text)
        return untouched
    var refCivil = fromISO(today)
    if (!refCivil)
        return untouched
    var lower = text.toLowerCase()
    // toLowerCase can change length for exotic codepoints; spans must stay exact.
    if (lower.length !== text.length)
        return untouched

    var blocked = []
    var skip = {}
    var i
    if (excluded)
        for (i = 0; i < excluded.length; ++i) {
            var key = String(excluded[i])
            skip[key] = true
            var parts = key.split(":")
            var s = +parts[0], e = +parts[1]
            if (isFinite(s) && isFinite(e)) blocked.push({start: s, end: e})
        }

    var refZ = daysFromCivil(refCivil.y, refCivil.m, refCivil.d)
    var candidates = []
    collect(candidates, lower, DAY_NAMES_RE, function (start, end, text_, g) {
        return {start: start, end: end, text: text_, kind: "day", nextWeekWd: WEEKDAY_NUMBERS[g[1]]}
    })
    collect(candidates, lower, NEXT_WEEK_RE, function (start, end, text_) {
        return {start: start, end: end, text: text_, kind: "day", plus7: true}
    })
    collect(candidates, lower, RELATIVE_RE, function (start, end, text_) {
        return {start: start, end: end, text: text_, kind: "day", offset: RELATIVE_OFFSETS[text_]}
    })
    collect(candidates, lower, DATE_RE, function (start, end, text_, g) {
        return {start: start, end: end, text: text_, kind: "day", isDate: true,
                day: +g[1], month: +g[2], year: g[3] ? +g[3] : null}
    })
    collect(candidates, lower, WEEKDAY_RE, function (start, end, text_, g) {
        var name = g[1] !== undefined ? g[1] : g[2]
        return {start: start, end: end, text: text_, kind: "day", weekday: WEEKDAY_NUMBERS[name]}
    })
    collect(candidates, lower, CLOCK_HM_RE, function (start, end, text_, g) {
        return {start: start, end: end, text: text_, kind: "clock",
                hour: +g[1], minute: +g[2], suffix: g[3]}
    })
    collect(candidates, lower, CLOCK_SUFFIX_RE, function (start, end, text_, g) {
        return {start: start, end: end, text: text_, kind: "clock", hour: +g[1], suffix: g[2]}
    })
    collect(candidates, lower, CLOCK_BARE_RE, function (start, end, text_, g) {
        return {start: start, end: end, text: text_, kind: "clock", hour: +g[1]}
    })

    candidates.sort(function (a, b) { return a.start - b.start || b.end - a.end })

    function overlaps(start, end) {
        for (var k = 0; k < blocked.length; ++k)
            if (start < blocked[k].end && end > blocked[k].start) return true
        return false
    }

    var dayValue = "", clockValue = ""
    var picked = []
    for (i = 0; i < candidates.length; ++i) {
        var c = candidates[i]
        if (skip[c.start + ":" + c.end]) continue // pulled back: stays title text
        var value = ""
        if (c.kind === "clock")
            value = resolveClock(c.hour, c.minute, c.suffix)
        else if (c.offset !== undefined) {
            if (hasRelativePrefix(lower, c.start)) continue
            value = isoOf(civilFromDays(refZ + c.offset))
        } else if (c.plus7)
            value = isoOf(civilFromDays(refZ + 7))
        else if (c.nextWeekWd !== undefined) {
            var mondayOfThisWeek = refZ - (isoWeekday(refZ) - 1)
            value = isoOf(civilFromDays(mondayOfThisWeek + 7 + c.nextWeekWd - 1))
        } else if (c.weekday !== undefined)
            value = isoOf(civilFromDays(refZ + mod(c.weekday - isoWeekday(refZ), 7)))
        else if (c.isDate) {
            var year = c.year !== null ? c.year : refCivil.y
            if (c.day >= 1 && c.day <= daysInMonth(year, c.month)) {
                if (c.year === null &&
                    year + "-" + pad2(c.month) + "-" + pad2(c.day) < today) ++year
                value = isoOf(civilFromDays(daysFromCivil(year, c.month, c.day)))
            }
        }
        if (!value) continue // invalid hour or calendar date: stays title text
        if (!boundaryOk(lower, c.start, c.end, !!c.isDate)) continue
        if (overlaps(c.start, c.end)) continue // inner token of a longer match
        if (c.kind === "clock") {
            if (clockValue) continue // first clock wins; the rest stays title text
            clockValue = value
        } else {
            if (dayValue) continue // first day token wins likewise
            dayValue = value
        }
        blocked.push({start: c.start, end: c.end})
        picked.push({start: c.start, end: c.end, kind: c.kind})
    }

    picked.sort(function (a, b) { return a.start - b.start })
    if (!picked.length)
        return untouched

    // Issue #42: adjacent tokens joined by spaces or one "um"/"at" become a single
    // continuous section — the field highlights whole phrases, and pulling such a
    // section back restores it as the user sees it. A word in between keeps them apart.
    var sections = []
    for (i = 0; i < picked.length; ++i) {
        var last = sections[sections.length - 1]
        if (last && MERGE_GAP_RE.test(lower.slice(last.end, picked[i].start)))
            last.end = picked[i].end
        else
            sections.push({start: picked[i].start, end: picked[i].end, kind: picked[i].kind})
    }

    var title = ""
    var cursor = 0
    for (i = 0; i < sections.length; ++i) {
        title += text.slice(cursor, sections[i].start)
        cursor = sections[i].end
    }
    title += text.slice(cursor)
    title = title.replace(/[ \t]{2,}/g, " ").replace(/^[ \t]+|[ \t]+$/g, "")
    return {title: title, day: dayValue, clock: clockValue, tokens: sections}
}
