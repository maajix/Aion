pragma Singleton
import QtQuick

// Single source of truth for colour and the dark/light decision.
//
// Screens must not declare local named colour properties or hardcode hexes;
// read roles from here instead. Values that only ever appear inline as
// Qt.alpha(...) derivations, and per-goal palette colours (data), are the
// only other colours allowed in QML files.
QtObject {
    // Appearance input: 0 = dark, 1 = light, 2 = follow system.
    // devicePreferences has no notify signals, so Main.qml binds this once;
    // everything else reads `dark`.
    property int appearance: 0

    readonly property bool dark: appearance === 0 ||
        (appearance === 2 && Qt.styleHints.colorScheme !== Qt.ColorScheme.Light)

    // ---- Core roles -------------------------------------------------------
    readonly property color bg: dark ? "#0e0e10" : "#f5f3ef"
    readonly property color surface: dark ? "#151517" : "#ffffff"
    // Elevated cards, popups and dialogs floating above `surface`.
    readonly property color surfaceRaised: dark ? "#222228" : "#f3f1ee"
    // Recessed wells: progress tracks, inset headers.
    readonly property color surfaceSunken: dark ? "#1d1d20" : "#e8e4de"

    // Hairline edges between same-level surfaces (palette.mid).
    readonly property color border: dark ? "#12ffffff" : "#1a1d1812"
    // Outlines that must read against `surface`: focus rings, controls.
    readonly property color borderStrong: dark ? "#3a3a40" : "#dedde0"

    readonly property color textPrimary: dark ? "#f4f4f5" : "#1b1715"
    readonly property color textSecondary: dark ? "#9b9ba3" : "#4b4743"
    readonly property color textTertiary: dark ? "#6a6a72" : "#716c68"

    readonly property color accent: dark ? "#b99aff" : "#6336a0"
    // Accent-tinted fill for selected/accented surfaces.
    readonly property color accentSoft: Qt.alpha(accent, dark ? 0.24 : 0.12)
    readonly property color accentInk: dark ? "#170b2a" : "#fffaff"

    readonly property color danger: dark ? "#ffab91" : "#963d34"
    // Danger-tinted fill behind destructive content (agenda goal blocks).
    readonly property color dangerSoft: dark ? "#3c2829" : Qt.alpha("#e5676a", 0.14)

    // Inactive chart bars (weekly review).
    readonly property color chartIdle: dark ? "#404046" : "#d9d3cb"

    // ---- Supporting tokens ------------------------------------------------
    // Deeper backdrop for the focus page.
    readonly property color bgDeep: dark ? "#0b0b0d" : bg
    // Row/menu hover and selected fills.
    readonly property color fillHover: dark ? "#232329" : "#ebe8e2"
    readonly property color fillSelected: dark ? "#1c1c20" : "#f1f0ee"
    // Slightly recessed strip below `surface` (editor headers).
    readonly property color surfaceInset: dark ? "#141416" : surface
    // Rail column behind the goal editor form.
    readonly property color editorRail: dark ? "#151517" : "#f6f4f1"
    // Window chrome strip (top bar).
    readonly property color chromeBar: dark ? "#09090b" : "#f2efea"
    // Raised control fill (palette.button).
    readonly property color controlFill: dark ? "#19191b" : "#edeae7"
    // Subtle tile/track fill on `surface`.
    readonly property color subtleFill: dark ? "#1b1b1e" : "#e4e1db"
    readonly property color controlHover: dark ? "#2c2c33" : "#e5e4e5"
    readonly property color pillBorder: dark ? "#303035" : "#d8d4ce"
    readonly property color menuDivider: dark ? "#323238" : "#14000000"
    // Base ink for PlannerPopup's offset drop shadow; alpha is derived at the call site.
    readonly property color popupShadow: dark ? "#000000" : "#2a211b"

    // Hairlines, weakest to strongest.
    readonly property color borderFaint: dark ? "#0affffff" : "#12000000"
    readonly property color borderHairline: dark ? "#1fffffff" : "#14000000"
    readonly property color borderElevated: dark ? "#1fffffff" : "#29000000"
    // Non-text UI edge (the dashed capture outline): ≥ 3:1 against `surface` in light
    // (was #d8d4d8 at 1.47:1, issue #37); the dark value stays as shipped by design.
    readonly property color borderInput: dark ? "#2c2c30" : "#8f8a84"
    readonly property color controlBorder: dark ? "#45454b" : "#d3d2d4"
    readonly property color borderSoft: dark ? "#26ffffff" : "#22000000"

    // Idle glyphs: dots, chevrons, secondary icons.
    readonly property color glyphIdle: dark ? "#45454b" : "#948f8a"
    readonly property color iconDefault: "#73737a"
    // Placeholder ink at body size must reach 4.5:1 against the field fill (`surface`) in
    // light and stays a floor of 2.8:1 there in dark (PR #53 review: the GoalField default's
    // old alpha derivation rendered ~2.74:1, so #535359 at 2.39:1 was a regression). Light
    // sits on textTertiary (was #8d877f at 3.56:1, issue #37); dark keeps the tint family.
    readonly property color placeholderText: dark ? "#5e5e65" : "#716c68"

    // Task checkbox and its hover.
    readonly property color checkIdle: dark ? "#3e3e44" : "#b8b2aa"
    readonly property color checkBorderHover: dark ? "#62626b" : "#8d877f"
    readonly property color cardHover: dark ? "#18181b" : "#efece7"
    readonly property color taskActiveBorder: "#71583a"
    readonly property color itemSelected: dark ? "#2c2c33" : "#f1f0ee"
    readonly property color swatchIdle: dark ? "#2a2a2e" : "#e4e1db"

    // Destructive actions.
    readonly property color dangerText: dark ? "#e68e83" : "#963d34"
    readonly property color dangerFill: dark ? "#c98a7c" : "#963d34"
    readonly property color dangerFillInk: dark ? "#251413" : "#ffffff"
    readonly property color alert: "#ef6a5a"
    readonly property color alertStrong: "#e5676a"

    // Non-destructive caution (sync conflicts): amber, measured against both
    // surfaces — #e0a458 on dark surface ≥ 8:1, #7c5310 on white ≥ 6:1.
    readonly property color warnText: dark ? "#e0a458" : "#7c5310"

    // Text selection.
    readonly property color selection: "#755939"
    readonly property color selectionText: "#ffffff"
    // Glyph drawn on a solid (goal-coloured) swatch.
    readonly property color swatchInk: "#ffffff"

    // Modal scrims.
    readonly property color scrimSoft: "#0fffffff"
    readonly property color scrimStrong: "#a0000000"

    // Weekly review value ink (near textPrimary, softened in dark).
    readonly property color valueInk: dark ? "#c8c8cd" : textPrimary
    // Goal editor quiet label ink.
    readonly property color quietInk: dark ? "#85858d" : "#6b6560"
    // Week board "today" marker.
    readonly property color dayMarker: dark ? "#27272d" : "#cfc9c1"

    // Agenda timeline.
    readonly property color todayTint: dark ? "#362c20" : "#ececea"
    readonly property color todayActiveBorder: "#3a3127"
    // Planned blocks without a goal colour (issue #49): fill and outline, owned by the
    // theme in both modes. The light fill is what `Qt.alpha("#948f8a", 0.22)` over
    // `surface` used to render, resolved once here so no call site carries a hex
    // fallback; the border clears the 3:1 non-text floor on both its fill and the
    // surface in light (5.5:1 / 6.0:1), and dark keeps its shipped quiet pairing
    // (#5a5a61 on #29292d, 2.1:1 — deliberate, pinned by tests).
    readonly property color blockNeutral: dark ? "#29292d" : "#e7e6e5"
    readonly property color blockNeutralBorder: "#5a5a61"

    // Disabled control ink.
    readonly property color disabledInk: "#606068"
    // Rich notes rule.
    readonly property color notesRule: dark ? "#36363d" : "#14000000"

    // Width at which PlannerDialog stacks its body into one column.
    readonly property int dialogStackWidth: 720
}
