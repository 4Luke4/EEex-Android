// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// touch_ui_mode.h - pure (engine-independent) decision logic of the touch-UI experiment.
//
// BACKGROUND
//   CChitin::IsTouchUI() is a constant `return 1` in the Android builds of every supported game
//   (InfinityLoader-Android ADR-0006, facts 14-16). Because of it the engine never runs its desktop
//   mouse code: no hover/edge scrolling in the world, no in-game pointer. The experiment hooks that
//   function and makes it return 0, but ONLY when the person explicitly asks for it, because the
//   effect on menus and options is not known yet.
//
// HOW THE PERSON ASKS
//   The value of the Android system property `debug.eeex.touch_ui` (see kTouchUiProperty), read
//   once while the module initialises. The property namespace `debug.` can be written by the `adb
//   shell` user without root: `adb shell setprop debug.eeex.touch_ui off`, then restart the game.
//
// WHY A SEPARATE FILE
//   Same reason as tlk_paths.h: the decision is plain string handling, so it is unit-tested on the
//   build machine (tests/test_touch_ui_mode.cpp) instead of only on a phone. No heap use.
#pragma once

namespace eeex::touchui {

/// Name of the Android system property that selects the mode (at most 31 chars, the limit of
/// PROP_NAME_MAX before API 26; this name has 20).
inline constexpr const char* kTouchUiProperty = "debug.eeex.touch_ui";

/// What the module should do with the engine's touch-UI switch.
enum class Mode {
    LeaveEngine,   ///< property unset/empty/"auto": do not hook; the engine keeps its touch UI
    ForceDesktop,  ///< property "off": hook IsTouchUI() so that it reports "not a touch UI"
    Invalid,       ///< any other text: treated like LeaveEngine, but logged so typos are visible
};

/// Interpret the property value. `value` may be null. Matching is exact and case-sensitive on
/// purpose (a typo must not silently change the game's UI).
Mode parse_mode(const char* value) noexcept;

/// Short stable name of a mode, for log lines.
const char* mode_name(Mode mode) noexcept;

}  // namespace eeex::touchui
