// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// input_mode.cpp - see input_mode.h.
#include "input_mode.h"

#include <cstring>

namespace eeex::input {

namespace {

bool is_blank(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r';
}

}  // namespace

bool parse_mode_value(const char* text, Mode* out) noexcept {
    if (text == nullptr) return false;
    if (std::strcmp(text, "touch") == 0) {
        *out = Mode::Touch;
    } else if (std::strcmp(text, "desktop") == 0) {
        *out = Mode::Desktop;
    } else if (std::strcmp(text, "auto") == 0) {
        *out = Mode::Auto;
    } else {
        return false;
    }
    return true;
}

Lookup parse_property(const char* value, Mode* out) noexcept {
    if (value == nullptr || value[0] == '\0') return Lookup::NotFound;
    return parse_mode_value(value, out) ? Lookup::Valid : Lookup::Invalid;
}

Lookup parse_config(const char* text, std::size_t length, Mode* out) noexcept {
    if (text == nullptr) return Lookup::NotFound;
    const std::size_t key_length = std::strlen(kConfigKey);
    std::size_t pos = 0;
    while (pos < length) {
        // One line: [pos, end), without the line break.
        std::size_t end = pos;
        while (end < length && text[end] != '\n') ++end;
        std::size_t a = pos;
        std::size_t b = end;
        pos = end + 1;
        while (a < b && is_blank(text[a])) ++a;
        while (b > a && is_blank(text[b - 1])) --b;
        if (a == b || text[a] == '#' || text[a] == ';') continue;  // blank or comment
        if (b - a <= key_length || std::strncmp(text + a, kConfigKey, key_length) != 0) continue;
        std::size_t k = a + key_length;
        while (k < b && is_blank(text[k])) ++k;
        if (k >= b || text[k] != '=')
            continue;  // a longer key that merely starts with ours, or no '='
        ++k;
        while (k < b && is_blank(text[k])) ++k;
        char value[16];
        const std::size_t value_length = b - k;
        if (value_length == 0 || value_length >= sizeof value) return Lookup::Invalid;
        std::memcpy(value, text + k, value_length);
        value[value_length] = '\0';
        return parse_mode_value(value, out) ? Lookup::Valid : Lookup::Invalid;
    }
    return Lookup::NotFound;
}

Resolved resolve(const char* property_value, const char* config_text,
                 std::size_t config_length) noexcept {
    Resolved result;
    Mode mode = kDefaultMode;
    const Lookup property = parse_property(property_value, &mode);
    result.property_invalid = property == Lookup::Invalid;
    if (property == Lookup::Valid) {
        result.mode = mode;
        result.source = Source::Property;
        // The file is still inspected for the log, but it cannot change the outcome.
        Mode ignored = kDefaultMode;
        result.file_invalid = parse_config(config_text, config_length, &ignored) == Lookup::Invalid;
        return result;
    }
    const Lookup file = parse_config(config_text, config_length, &mode);
    result.file_invalid = file == Lookup::Invalid;
    if (file == Lookup::Valid) {
        result.mode = mode;
        result.source = Source::File;
    }
    return result;
}

const char* mode_name(Mode mode) noexcept {
    switch (mode) {
        case Mode::Touch:
            return "touch";
        case Mode::Desktop:
            return "desktop";
        case Mode::Auto:
            return "auto";
    }
    return "unknown";  // unreachable for valid enum values; keeps -Wreturn-type quiet
}

const char* source_name(Source source) noexcept {
    switch (source) {
        case Source::Default:
            return "default";
        case Source::File:
            return "file";
        case Source::Property:
            return "property";
    }
    return "unknown";
}

bool join_path(const char* directory, const char* file, char* out, std::size_t capacity) noexcept {
    if (capacity == 0) return false;
    out[0] = '\0';
    if (directory == nullptr || file == nullptr || directory[0] == '\0' || file[0] == '\0')
        return false;
    const std::size_t dir_length = std::strlen(directory);
    const std::size_t file_length = std::strlen(file);
    const bool needs_slash = directory[dir_length - 1] != '/';
    const std::size_t total = dir_length + (needs_slash ? 1U : 0U) + file_length;
    if (total + 1 > capacity) return false;
    std::memcpy(out, directory, dir_length);
    std::size_t at = dir_length;
    if (needs_slash) out[at++] = '/';
    std::memcpy(out + at, file, file_length);
    out[total] = '\0';
    return true;
}

bool is_mouse_device(int sources, bool is_virtual, bool is_external) noexcept {
    return !is_virtual && is_external && (sources & kSourceMouse) == kSourceMouse;
}

bool update_button_held(bool held, int button, int action) noexcept {
    if (action == kActionDown && button != 0) return true;
    if (action == kActionUp || action == kActionCancel) return false;
    return held;
}

int remap_mouse_action(int button, int action) noexcept {
    return (button != 0 && action == kActionMove) ? kActionHoverMove : action;
}

}  // namespace eeex::input
