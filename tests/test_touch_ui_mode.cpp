// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// Host unit tests for the touch-UI experiment's decision logic (src/touch_ui_mode.*).
#include <cstring>

#include "check.h"
#include "touch_ui_mode.h"

using namespace eeex::touchui;

namespace {

void test_parse() {
    CHECK(parse_mode(nullptr) == Mode::LeaveEngine);
    CHECK(parse_mode("") == Mode::LeaveEngine);
    CHECK(parse_mode("auto") == Mode::LeaveEngine);
    CHECK(parse_mode("off") == Mode::ForceDesktop);
    // Exact, case-sensitive matching: near misses are Invalid, never a silent mode change.
    CHECK(parse_mode("OFF") == Mode::Invalid);
    CHECK(parse_mode("Off") == Mode::Invalid);
    CHECK(parse_mode("off ") == Mode::Invalid);
    CHECK(parse_mode("0") == Mode::Invalid);
    CHECK(parse_mode("on") == Mode::Invalid);
}

void test_names() {
    CHECK(std::strcmp(mode_name(Mode::LeaveEngine), "leave-engine") == 0);
    CHECK(std::strcmp(mode_name(Mode::ForceDesktop), "force-desktop") == 0);
    CHECK(std::strcmp(mode_name(Mode::Invalid), "invalid") == 0);
}

void test_property_name_fits() {
    // Before Android 8 a property name could be at most 31 characters (PROP_NAME_MAX).
    CHECK(std::strlen(kTouchUiProperty) <= 31);
}

}  // namespace

int main() {
    test_parse();
    test_names();
    test_property_name_fits();
    return TEST_MAIN_RETURN();
}
