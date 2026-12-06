// Inline "#goal" grammar shared by quick add and log work.
// Autocomplete uses the last "#" to the end of the text; submission also accepts an exact
// goal name right after a leading "#".
const TOKEN = /#([^#]*)$/

function active(goals) { return goals.filter(function (goal) { return !goal.archived }) }

export function query(raw) {
    var match = TOKEN.exec(raw)
    return match ? (match[1] || "").trim().toLowerCase() : null
}

export function suggestions(goals, text) {
    var needle = String(text === undefined || text === null ? "" : text).toLowerCase()
    var matches = active(goals).filter(function (goal) { return goal.title.toLowerCase().indexOf(needle) >= 0 })
    if (matches.length === 1 && matches[0].title.toLowerCase() === needle)
        return []
    return matches
}

export function complete(raw, goal) {
    return raw.replace(TOKEN, function () { return "#" + goal.title })
}

export function resolve(raw, goals, fallback) {
    var open = active(goals)
    var match = TOKEN.exec(raw)
    if (match) {
        var wanted = (match[1] || "").trim().toLowerCase()
        var hit = open.filter(function (goal) { return goal.title.toLowerCase() === wanted })[0]
        if (hit)
            return { title: raw.slice(0, match.index).trim(), goal: hit.id }
    }
    var trimmed = raw.trim()
    if (trimmed.charAt(0) === "#") {
        var leading = open.filter(function (goal) {
            var end = goal.title.length + 1
            return trimmed.slice(1, end).toLowerCase() === goal.title.toLowerCase() && /\s/.test(trimmed.charAt(end))
        }).sort(function (a, b) { return b.title.length - a.title.length })[0]
        if (leading)
            return { title: trimmed.slice(leading.title.length + 1).trim(), goal: leading.id }
    }
    var usable = !match && fallback && open.some(function (goal) { return goal.id === fallback })
    return { title: trimmed, goal: usable ? fallback : 0 }
}
