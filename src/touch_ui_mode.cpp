// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// touch_ui_mode.cpp - see touch_ui_mode.h.
#include "touch_ui_mode.h"

#include <cstring>

namespace eeex::touchui {

Mode parse_mode(const char* value) noexcept {
    // Unset (null) and an empty property both mean "the person did not ask for anything".
    if (value == nullptr || value[0] == '\0' || std::strcmp(value, "auto") == 0) {
        return Mode::LeaveEngine;
    }
    // "off" = "touch UI off": the engine behaves like the desktop build.
    if (std::strcmp(value, "off") == 0) {
        return Mode::ForceDesktop;
    }
    return Mode::Invalid;
}

const char* mode_name(Mode mode) noexcept {
    switch (mode) {
        case Mode::LeaveEngine:
            return "leave-engine";
        case Mode::ForceDesktop:
            return "force-desktop";
        case Mode::Invalid:
            return "invalid";
    }
    return "unknown";  // unreachable for valid enum values; keeps -Wreturn-type quiet
}

}  // namespace eeex::touchui
