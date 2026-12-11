pragma Singleton
import QtQuick

// Single source of truth for motion: easing, durations and the reduced-motion fallbacks.
//
// Every NumberAnimation / ColorAnimation / Behavior / Transition in QML files binds its
// duration and easing here instead of hardcoding numbers. When `reduceMotion` is on — fed
// once from Main.qml, the same way Theme.appearance is fed — UI durations collapse to a
// 100 ms fade and movement values (`enterScale`, `pressScale`, `riseOffset`) resolve to
// their end state: reduced motion degrades feedback to opacity fades instead of removing
// it. Decorative loops are the exception; call sites switch them off entirely with
// `running` / `enabled`, so their durations never collapse and stay fixed here.
QtObject {
    // Reduced-motion input: fed once from Main.qml. Call sites read this (or a duration
    // token); `window.reduceMotion` is kept as an alias for one release.
    property bool reduceMotion: false

    // ---- Easing -----------------------------------------------------------
    readonly property var easeOut: [0.23, 1, 0.32, 1]

    // ---- Durations (ms) ---------------------------------------------------
    readonly property int fast: reduceMotion ? 100 : 140      // press and hover feedback
    readonly property int enter: reduceMotion ? 100 : 180     // dialogs, cards, panels entering
    readonly property int exit: 100                           // fade out; also the collapse value
    readonly property int popover: reduceMotion ? 100 : 150   // popups and menus

    // ---- Movement values --------------------------------------------------
    // Resolve to the end state under reduced motion, so the binding sites need no ternary.
    readonly property real enterScale: reduceMotion ? 1.0 : 0.96  // dialog/panel enter scale
    readonly property real pressScale: reduceMotion ? 1.0 : 0.97  // button press dip
    readonly property real riseOffset: reduceMotion ? 0 : 10      // entrance lift

    // ---- Loops and feedback gated at the call site ------------------------
    // These run only while motion is allowed (reduced motion turns them off rather than
    // shortening them), so their durations do not collapse.
    readonly property int shake: 72          // invalid quick-capture shake, per step
    readonly property int pulse: 900         // live-task dot breathing (focus bar, task card)
    readonly property int nowBreath: 1500    // agenda "now" line breathing
    readonly property int sparkleRise: 1200  // celebration spark travel
    readonly property int sparkleIn: 240     // celebration spark fade in
    readonly property int sparkleOut: 960    // celebration spark fade out
}
