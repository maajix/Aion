// Pure clock and calendar conversions shared by the editors.
// Minutes-of-day are the common currency: 0 is midnight, 1439 is 23:59.

export function toMinute(value) {
    if (!/^([01][0-9]|2[0-3]):[0-5][0-9]$/.test(value)) return -1
    return Number(value.slice(0, 2)) * 60 + Number(value.slice(3, 5))
}

export function toClock(minute) {
    const wrapped = Math.round(minute) % 1440
    const positive = wrapped < 0 ? wrapped + 1440 : wrapped
    return String(Math.floor(positive / 60)).padStart(2, "0") + ":"
        + String(positive % 60).padStart(2, "0")
}

export function isoDate(day) {
    return String(day.getFullYear()).padStart(4, "0") + "-"
        + String(day.getMonth() + 1).padStart(2, "0") + "-" + String(day.getDate()).padStart(2, "0")
}
