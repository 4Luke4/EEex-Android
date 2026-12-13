// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// input_mode.h - pure (engine- and Android-independent) logic of the desktop-input feature.
//
// BACKGROUND (evidence: InfinityLoader-Android ADR-0006, EEex-Android ADR-0003 and ADR-0004)
//   The Android builds always run the engine's *touch* UI (CChitin::IsTouchUI() is a constant
//   true), so an external mouse gets no hover, no edge scrolling and no in-game pointer. This
//   module family can switch the engine to its *desktop* UI. Three modes exist:
//       touch    never switch: the game behaves exactly like the unpatched game.
//       desktop  always switch.
//       auto     switch when a mouse is attached while the game starts (decided once per launch).
//   The default is `auto` (maintainer's decision, ADR-0004).
//
// HOW THE MODE IS CHOSEN (first match wins)
//   1. the Android system property `debug.eeex.input_mode`  (developer override; `adb shell
//   setprop`)
//   2. the line `input_mode = <mode>` in `eeex.conf` inside the game's data folder (the folder that
//      holds the saves; the engine's `home:/`), which a user can create without a computer
//   3. the default.
//   An unknown value is ignored (and logged by the caller), never guessed.
//
// WHY A SEPARATE FILE
//   Everything here is plain string/number handling, so it is unit-tested on the build machine
//   (tests/test_input_mode.cpp) instead of only on a phone. Nothing allocates.
#pragma once

#include <cstddef>

namespace eeex::input {

/// Name of the Android system property that overrides everything else.
inline constexpr const char* kModeProperty = "debug.eeex.input_mode";
/// Name of the configuration file in the game's data folder.
inline constexpr const char* kConfigFileName = "eeex.conf";
/// Key looked up in the configuration file.
inline constexpr const char* kConfigKey = "input_mode";

enum class Mode { Touch, Desktop, Auto };

/// Where the effective mode came from (logged so a person can see why).
enum class Source { Default, File, Property };

/// The mode used when neither the property nor the file says anything valid.
inline constexpr Mode kDefaultMode = Mode::Auto;

/// Result of looking for the mode in one place.
enum class Lookup { NotFound, Valid, Invalid };

struct Resolved {
    Mode mode = kDefaultMode;
    Source source = Source::Default;
    bool property_invalid = false;  ///< the property was set to something that is not a mode
    bool file_invalid = false;      ///< the file's key had a value that is not a mode
};

/// Parse one mode word. Exact, case-sensitive matching on purpose: a typo must not change the UI.
bool parse_mode_value(const char* text, Mode* out) noexcept;

/// Interpret the property value (`value` may be null or empty = "not set").
Lookup parse_property(const char* value, Mode* out) noexcept;

/// Interpret the text of eeex.conf: lines of `key = value`; blank lines and lines starting with
/// '#' or ';' are ignored; spaces/tabs around key and value are ignored; the first line whose key
/// is kConfigKey decides. `text` need not be NUL-terminated.
Lookup parse_config(const char* text, std::size_t length, Mode* out) noexcept;

/// Combine the sources in priority order (see file header). `config_text` may be null.
Resolved resolve(const char* property_value, const char* config_text,
                 std::size_t config_length) noexcept;

/// Stable short names for logs.
const char* mode_name(Mode mode) noexcept;
const char* source_name(Source source) noexcept;

/// `<directory>/<file>` into `out`. Returns false (and leaves `out` empty) if either is null/empty
/// or the result does not fit in `capacity` bytes including the terminating NUL. Never truncates.
bool join_path(const char* directory, const char* file, char* out, std::size_t capacity) noexcept;

// ---- Android input constants and decisions (values from the Android SDK reference) -------------
// They are written down here, with their origin, instead of as bare numbers at the use site.

/// InputDevice.SOURCE_MOUSE = SOURCE_CLASS_POINTER (0x2) | 0x2000.
inline constexpr int kSourceMouse = 0x00002002;
/// MotionEvent.ACTION_MOVE and ACTION_HOVER_MOVE.
inline constexpr int kActionMove = 2;
inline constexpr int kActionHoverMove = 7;

/// True for an input device that counts as "a mouse is attached": it has the mouse source, is not a
/// virtual device and is external (Bluetooth/USB/other peripheral bus; `InputDevice.isExternal()`,
/// public since Android 10). Touchscreens and styluses do not have the mouse source. Callers on
/// Android older than 10, where isExternal() is not available, pass `is_external = true` and rely
/// on the other two conditions. Note that a keyboard cover's touchpad is reported as external by
/// Android, so it counts (it produces a pointer, ADR-0004 decision 3).
bool is_mouse_device(int sources, bool is_virtual, bool is_external) noexcept;

/// MotionEvent.ACTION_DOWN, ACTION_UP and ACTION_CANCEL.
inline constexpr int kActionDown = 0;
inline constexpr int kActionUp = 1;
inline constexpr int kActionCancel = 3;

/// Tracks "a mouse button is held" from the `onNativeMouse(button, action)` stream: a press
/// (ACTION_DOWN with a button) sets it, a release or a cancel (ACTION_UP, ACTION_CANCEL) clears it,
/// everything else leaves it unchanged. A cancel must clear it too, otherwise a drag that ends
/// without a release (mouse unplugged, window lost) would leave it set.
bool update_button_held(bool held, int button, int action) noexcept;

/// The game's native `onNativeMouse(button, action, x, y)` ignores ACTION_MOVE (the SDL Android
/// backend of the games only turns ACTION_HOVER_MOVE into pointer motion; ADR-0004 fact 3). While a
/// mouse button is held Android sends ACTION_MOVE with a non-zero button state; once the patched
/// Java code forwards those (tools/patch_apk.py), they are translated into ACTION_HOVER_MOVE, which
/// updates the pointer position while SDL keeps the button pressed. Every other call is unchanged.
int remap_mouse_action(int button, int action) noexcept;

}  // namespace eeex::input
