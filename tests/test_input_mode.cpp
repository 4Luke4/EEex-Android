// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// Host unit tests for the desktop-input decision logic (src/input_mode.*).
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <string>

#include "check.h"
#include "input_mode.h"

using namespace eeex::input;

namespace {

Lookup config(const char* text, Mode* out) {
    return parse_config(text, std::strlen(text), out);
}

void test_mode_values() {
    Mode m = Mode::Touch;
    CHECK(parse_mode_value("desktop", &m) && m == Mode::Desktop);
    CHECK(parse_mode_value("touch", &m) && m == Mode::Touch);
    CHECK(parse_mode_value("auto", &m) && m == Mode::Auto);
    // Exact, case-sensitive: near misses are invalid, never a silent mode change.
    for (const char* bad : {"", "Desktop", "AUTO", "off", "on", "desktop ", "0", "touch\n"}) {
        CHECK(!parse_mode_value(bad, &m));
    }
    CHECK(!parse_mode_value(nullptr, &m));
}

void test_property() {
    Mode m = Mode::Touch;
    CHECK(parse_property(nullptr, &m) == Lookup::NotFound);
    CHECK(parse_property("", &m) == Lookup::NotFound);
    CHECK(parse_property("auto", &m) == Lookup::Valid && m == Mode::Auto);
    CHECK(parse_property("off", &m) == Lookup::Invalid);
}

void test_config() {
    Mode m = Mode::Touch;
    CHECK(config("input_mode=desktop", &m) == Lookup::Valid && m == Mode::Desktop);
    CHECK(config("input_mode = touch\n", &m) == Lookup::Valid && m == Mode::Touch);
    CHECK(config("  input_mode\t=\tauto  \r\n", &m) == Lookup::Valid && m == Mode::Auto);
    CHECK(config("# comment\n; other comment\n\ninput_mode=desktop\n", &m) == Lookup::Valid &&
          m == Mode::Desktop);
    CHECK(config("other=1\ninput_mode=touch\nmore=2\n", &m) == Lookup::Valid && m == Mode::Touch);
    // The first matching line decides; a later one does not override it.
    CHECK(config("input_mode=touch\ninput_mode=desktop\n", &m) == Lookup::Valid &&
          m == Mode::Touch);
    CHECK(config("input_mode=bogus\ninput_mode=desktop\n", &m) == Lookup::Invalid);
    // Missing/other keys, comments that mention the key, longer keys that only start with it.
    CHECK(config("", &m) == Lookup::NotFound);
    CHECK(config("\n\n", &m) == Lookup::NotFound);
    CHECK(config("foo=bar", &m) == Lookup::NotFound);
    CHECK(config("# input_mode=desktop", &m) == Lookup::NotFound);
    CHECK(config("input_mode_extra=desktop", &m) == Lookup::NotFound);
    CHECK(config("input_mode", &m) == Lookup::NotFound);  // no '='
    // A comment after a value on the same line is part of the value, so it is rejected (the
    // template says so).
    CHECK(config("input_mode = auto # note", &m) == Lookup::Invalid);
    CHECK(config("input_mode=", &m) == Lookup::Invalid);
    CHECK(config("input_mode=averyveryverylongvalue", &m) == Lookup::Invalid);
    CHECK(parse_config(nullptr, 0, &m) == Lookup::NotFound);
    // Not NUL-terminated: only `length` bytes are looked at.
    CHECK(parse_config("input_mode=desktopXYZ", 18, &m) == Lookup::Valid && m == Mode::Desktop);
}

void test_resolve() {
    const char* file_desktop = "input_mode=desktop";
    const std::size_t n = std::strlen(file_desktop);
    // Default when nothing is set.
    Resolved r = resolve(nullptr, nullptr, 0);
    CHECK(r.mode == Mode::Auto && r.source == Source::Default && !r.property_invalid &&
          !r.file_invalid);
    CHECK(kDefaultMode == Mode::Auto);
    // File alone.
    r = resolve("", file_desktop, n);
    CHECK(r.mode == Mode::Desktop && r.source == Source::File);
    // Property beats the file.
    r = resolve("touch", file_desktop, n);
    CHECK(r.mode == Mode::Touch && r.source == Source::Property);
    // An invalid property is ignored and reported; the file then decides.
    r = resolve("off", file_desktop, n);
    CHECK(r.mode == Mode::Desktop && r.source == Source::File && r.property_invalid);
    // An invalid file value is ignored and reported; the default applies.
    r = resolve(nullptr, "input_mode=nope", 15);
    CHECK(r.mode == Mode::Auto && r.source == Source::Default && r.file_invalid);
    // Both invalid.
    r = resolve("x", "input_mode=y", 12);
    CHECK(r.source == Source::Default && r.property_invalid && r.file_invalid);
}

// The documented template (docs/eeex.conf, path given by CMake) must itself be a valid
// configuration: its only active line is `input_mode = auto`, every explanatory line is a comment,
// and each documented value is understood.
void test_template_file() {
#ifdef EEEX_CONF_TEMPLATE
    std::ifstream in(EEEX_CONF_TEMPLATE);
    CHECK(in.good());
    std::stringstream buffer;
    buffer << in.rdbuf();
    const std::string text = buffer.str();
    CHECK(!text.empty());
    Mode m = Mode::Touch;
    CHECK(parse_config(text.data(), text.size(), &m) == Lookup::Valid &&
          m == Mode::Auto);  // the shipped default
    const std::string active = "input_mode = auto";
    const std::size_t at = text.rfind(active);
    CHECK(at != std::string::npos);
    for (const char* value : {"touch", "desktop", "auto"}) {
        std::string edited = text;
        edited.replace(at, active.size(), std::string("input_mode = ") + value);
        Mode parsed = Mode::Auto;
        CHECK(parse_config(edited.data(), edited.size(), &parsed) == Lookup::Valid);
        Mode expected = Mode::Auto;
        CHECK(parse_mode_value(value, &expected) && parsed == expected);
    }
    // No uncommented line other than the one above (the comments mention the key but start with
    // '#').
    std::istringstream lines(text);
    std::string line;
    int active_lines = 0;
    while (std::getline(lines, line)) {
        const std::size_t first = line.find_first_not_of(" \t\r");
        if (first != std::string::npos && line[first] != '#' && line[first] != ';') ++active_lines;
    }
    CHECK(active_lines == 1);
#endif
}

void test_join_path() {
    char out[32];
    CHECK(join_path("/a/b", "eeex.conf", out, sizeof out) &&
          std::strcmp(out, "/a/b/eeex.conf") == 0);
    CHECK(join_path("/a/b/", "eeex.conf", out, sizeof out) &&
          std::strcmp(out, "/a/b/eeex.conf") == 0);
    CHECK(!join_path(nullptr, "f", out, sizeof out) && out[0] == '\0');
    CHECK(!join_path("/a", nullptr, out, sizeof out));
    CHECK(!join_path("", "f", out, sizeof out));
    CHECK(!join_path("/a", "", out, sizeof out));
    CHECK(!join_path("/a", "f", out, 0));
    // Exactly fits (6 chars + NUL = 7) and one byte too small: never truncated.
    CHECK(join_path("/ab", "cde", out, 8) && std::strcmp(out, "/ab/cde") == 0);
    CHECK(!join_path("/ab", "cde", out, 7) && out[0] == '\0');
}

void test_button_held() {
    CHECK(update_button_held(false, 1, kActionDown));  // left press
    CHECK(update_button_held(false, 2, kActionDown));  // right press
    CHECK(update_button_held(false, 3, kActionDown));  // both
    CHECK(
        !update_button_held(false, 0, kActionDown));  // a down without a button (not a mouse press)
    CHECK(update_button_held(true, 1, 2));            // MOVE / HOVER / scroll leave it set ...
    CHECK(update_button_held(true, 0, kActionHoverMove));
    CHECK(!update_button_held(false, 0, kActionHoverMove));  // ... or unset
    CHECK(!update_button_held(true, 0, kActionUp));          // release
    CHECK(!update_button_held(true, 2, kActionUp));
    CHECK(!update_button_held(
        true, 1, kActionCancel));  // cancel (mouse unplugged, window lost) must not leave it stuck
    CHECK(!update_button_held(false, 1, kActionCancel));
}

void test_android_decisions() {
    CHECK(is_mouse_device(kSourceMouse, false, true));
    CHECK(is_mouse_device(kSourceMouse | 0x00100008, false,
                          true));                         // mouse + touchpad (keyboard cover)
    CHECK(!is_mouse_device(kSourceMouse, true, true));    // virtual device
    CHECK(!is_mouse_device(kSourceMouse, false, false));  // built-in pointer (not external)
    CHECK(!is_mouse_device(0x00001002, false, true));     // touchscreen-like (SOURCE_TOUCHSCREEN)
    CHECK(!is_mouse_device(0x00004002, false, true));     // stylus
    CHECK(!is_mouse_device(0x00000101, false, true));     // keyboard
    CHECK(!is_mouse_device(0, false, true));
    // A button held (left 1, right 2, middle 4, combinations) and moving -> hover motion; the rest
    // is untouched.
    for (int button : {1, 2, 4, 3, 6}) {
        CHECK(remap_mouse_action(button, kActionMove) == kActionHoverMove);
        CHECK(remap_mouse_action(button, 0) == 0);  // press
        CHECK(remap_mouse_action(button, 1) == 1);  // release
    }
    CHECK(remap_mouse_action(0, kActionHoverMove) == kActionHoverMove);
    CHECK(remap_mouse_action(0, kActionMove) ==
          kActionMove);                    // no button: not a mouse drag, left alone
    CHECK(remap_mouse_action(0, 8) == 8);  // scroll
}

}  // namespace

int main() {
    test_mode_values();
    test_property();
    test_config();
    test_resolve();
    test_template_file();
    test_join_path();
    test_button_held();
    test_android_decisions();
    return TEST_MAIN_RETURN();
}
