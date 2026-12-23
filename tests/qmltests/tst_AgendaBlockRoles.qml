import QtQuick
import QtTest
import aion

// Issue #49: agenda blocks without a goal colour fell back to inline hexes in
// AgendaTimeline — "#948f8a" at 22% as the light fill and "#5a5a61" for every border —
// so a theme could not own them, and `blockNeutral` covered dark only. Both fallbacks
// are roles now: `Theme.blockNeutral` resolves per theme and `Theme.blockNeutralBorder`
// owns the outline. These gates keep the fill theme-aware, hold the outline's 3:1
// non-text floor against its fill and the surface in light mode, and pin all three
// decided values so a later retune is an explicit decision, not drift. The consumer
// wiring (the delegate reading the roles) is guarded by the C++ regression
// `agendaBlockFallbackUsesThemeRoles`, which renders the real agenda in both themes.
TestCase {
    name: "AgendaBlockRoles"

    property int savedAppearance: 0
    function init() { savedAppearance = Theme.appearance }
    function cleanup() { Theme.appearance = savedAppearance }

    // WCAG relative luminance, as in tst_ThemeContrast.qml.
    function channel(c) { return c <= 0.03928 ? c / 12.92 : Math.pow((c + 0.055) / 1.055, 2.4) }
    function luminance(colour) {
        return 0.2126 * channel(colour.r) + 0.7152 * channel(colour.g) + 0.0722 * channel(colour.b)
    }
    function contrast(a, b) {
        var la = luminance(a), lb = luminance(b)
        var hi = Math.max(la, lb), lo = Math.min(la, lb)
        return (hi + 0.05) / (lo + 0.05)
    }

    // The old `blockNeutral` was a single dark hex (#29292d); light blocks had to keep
    // their own inline fallback because that value renders near-black on white. A role
    // that only serves one theme forces the other theme back to a literal.
    function test_blockNeutral_resolves_per_theme() {
        Theme.appearance = 0
        // .toString() snapshots the value — assigning a `color` to a var keeps a live
        // reference that later theme switches would mutate in place.
        var darkHex = Theme.blockNeutral.toString()
        Theme.appearance = 1
        verify(Theme.blockNeutral.toString() !== darkHex,
               "blockNeutral must resolve per theme — a single value cannot serve both")
    }

    // The block outline is a state-bearing non-text edge: ≥ 3:1 against the fill it
    // sits in and against the surface the block rests on. Pre-fix this could not even
    // run — the role did not exist, which is itself the defect.
    function test_light_block_outline_reaches_3_to_1() {
        Theme.appearance = 1
        var r = contrast(Theme.blockNeutralBorder, Theme.blockNeutral)
        verify(r >= 3.0, "light blockNeutralBorder on blockNeutral is " + r.toFixed(2) + ":1, needs ≥ 3:1")
        var s = contrast(Theme.blockNeutralBorder, Theme.surface)
        verify(s >= 3.0, "light blockNeutralBorder on surface is " + s.toFixed(2) + ":1, needs ≥ 3:1")
    }

    // Decided values pinned. Light fill #e7e6e5 is exactly what the old
    // Qt.alpha("#948f8a", 0.22) composite rendered over `surface` — the fix resolves
    // it once instead of restating it per call site; dark keeps its shipped pairing,
    // whose quieter border (2.1:1 on #29292d) is deliberate for this theme.
    function test_block_roles_pinned() {
        Theme.appearance = 1
        verify(Qt.colorEqual(Theme.blockNeutral, "#e7e6e5"),
               "light blockNeutral must keep its decided value, got " + Theme.blockNeutral.toString())
        Theme.appearance = 0
        verify(Qt.colorEqual(Theme.blockNeutral, "#29292d"),
               "dark blockNeutral must keep its value, got " + Theme.blockNeutral.toString())
        verify(Qt.colorEqual(Theme.blockNeutralBorder, "#5a5a61"),
               "blockNeutralBorder must keep its value, got " + Theme.blockNeutralBorder.toString())
    }
}
