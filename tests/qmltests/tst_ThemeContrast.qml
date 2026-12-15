import QtQuick
import QtQuick.Window
import QtTest
import "../../src"
import aion

// Issue #37: in the light theme two input tokens fell below their contrast floors —
// the dashed capture outline measured 1.47:1 on surface and placeholder text 3,56:1.
// These gates pin both roles over WCAG 2.x ratios against the surface they sit on:
// non-text UI edges ≥ 3:1, body-size text ≥ 4.5:1. Pure colour arithmetic — no
// rendering beyond one GoalField instance that proves placeholders resolve through
// the role instead of a per-widget alpha derivation. The dark theme ships lower
// contrast deliberately; its values are pinned so this fix (and any later token
// work) cannot drift them without an explicit decision.
TestCase {
    id: testCase
    name: "ThemeContrast"
    when: windowShown

    property int savedAppearance: 0

    function init() { savedAppearance = Theme.appearance }
    function cleanup() { Theme.appearance = savedAppearance }

    // WCAG relative luminance; `color` components are sRGB in [0,1].
    function channel(c) { return c <= 0.03928 ? c / 12.92 : Math.pow((c + 0.055) / 1.055, 2.4) }
    function luminance(colour) {
        return 0.2126 * channel(colour.r) + 0.7152 * channel(colour.g) + 0.0722 * channel(colour.b)
    }
    function contrast(a, b) {
        var la = luminance(a), lb = luminance(b)
        var hi = Math.max(la, lb), lo = Math.min(la, lb)
        return (hi + 0.05) / (lo + 0.05)
    }

    Window {
        id: host
        width: 320
        height: 120
        visible: true
        GoalField {
            id: field
            anchors.centerIn: parent
            width: 200
            placeholderText: "hint"
        }
    }

    // The dashed quick-capture outline is a non-text UI edge: ≥ 3:1 against the surface.
    function test_light_input_edge_reaches_3_to_1() {
        Theme.appearance = 1
        var r = contrast(Theme.borderInput, Theme.surface)
        verify(r >= 3.0, "light borderInput on surface is " + r.toFixed(2) + ":1, needs ≥ 3:1")
    }

    // Placeholder text at body size (< 18pt): ≥ 4.5:1 against the field fill.
    function test_light_placeholder_reaches_4_5_to_1() {
        Theme.appearance = 1
        var r = contrast(Theme.placeholderText, Theme.surface)
        verify(r >= 4.5, "light placeholderText on surface is " + r.toFixed(2) + ":1, needs ≥ 4.5:1")
    }

    // Placeholders resolve through the role, not an alpha derivation of the text ink.
    function test_goalfield_placeholder_uses_role() {
        verify(Qt.colorEqual(field.placeholderTextColor, Theme.placeholderText),
               "GoalField placeholder must be Theme.placeholderText, got "
               + field.placeholderTextColor.toString())
    }

    // The repair is light-side only; the dark theme's tokens stay exactly as shipped.
    function test_dark_tokens_unchanged() {
        Theme.appearance = 0
        verify(Qt.colorEqual(Theme.borderInput, "#2c2c30"), "dark borderInput must keep its value")
        verify(Qt.colorEqual(Theme.placeholderText, "#535359"), "dark placeholderText must keep its value")
    }
}
