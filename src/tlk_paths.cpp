// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// tlk_paths.cpp - implementation of the pure dialog.tlk override logic (see tlk_paths.h).
#include "tlk_paths.h"

namespace eeex::tlk {

namespace {

constexpr const char kInstallPrefix[] = "install:/";
constexpr std::size_t kInstallPrefixLen = sizeof(kInstallPrefix) - 1;  // 9
constexpr const char kOverrideDir[] = "home:/override/";

// il::Status values this file interprets (InfinityLoader-Android status.h). Duplicated on purpose:
// this file must not depend on the loader; tests/test_tlk_paths.cpp pins the numbers.
constexpr std::int32_t kStatusOk = 0;
constexpr std::int32_t kStatusNotFound = 3;

/// ASCII-only lowercase. Locale-independent on purpose: a locale-aware tolower() could treat
/// bytes of a UTF-8 path differently on different devices.
char ascii_lower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

/// Append `text` to `out` at `*len`, keeping room for the NUL. Returns false (and leaves the
/// buffer in an unspecified but NUL-free state) if it does not fit.
bool append(char (&out)[kMaxPath], std::size_t* len, const char* text) noexcept {
    for (; *text != '\0'; ++text) {
        if (*len + 1 >= kMaxPath) return false;
        out[(*len)++] = *text;
    }
    return true;
}

}  // namespace

bool has_install_prefix(const char* path) noexcept {
    if (path == nullptr) return false;
    for (std::size_t i = 0; i < kInstallPrefixLen; ++i) {
        // Stops at the NUL of a too-short string, because NUL never equals a prefix character.
        if (ascii_lower(path[i]) != kInstallPrefix[i]) return false;
        if (path[i] == '\0') return false;
    }
    return true;
}

bool is_valid_language(const char* language) noexcept {
    if (language == nullptr || language[0] == '\0') return false;
    for (const char* p = language; *p != '\0'; ++p) {
        if (*p == '/' || *p == '\\') return false;
        if (p[0] == '.' && p[1] == '.') return false;
    }
    return true;
}

std::size_t build_override_candidates(const char* path, const char* language,
                                      Path (&out)[kMaxCandidates]) noexcept {
    if (!has_install_prefix(path)) return 0;
    const char* rest = path + kInstallPrefixLen;
    if (*rest == '\0') return 0;  // "install:/" alone names a directory, not a file

    std::size_t count = 0;

    if (is_valid_language(language)) {
        std::size_t len = 0;
        char* buf = out[count].text;
        if (append(out[count].text, &len, kOverrideDir) &&
            append(out[count].text, &len, language) && append(out[count].text, &len, "/") &&
            append(out[count].text, &len, rest)) {
            buf[len] = '\0';
            ++count;
        }
    }
    {
        std::size_t len = 0;
        if (append(out[count].text, &len, kOverrideDir) && append(out[count].text, &len, rest)) {
            out[count].text[len] = '\0';
            ++count;
        }
    }
    return count;
}

GateDecision decide_gate(std::int32_t lookup_status) noexcept {
    if (lookup_status == kStatusNotFound) return GateDecision::Install;
    if (lookup_status == kStatusOk) return GateDecision::AlreadyNative;
    return GateDecision::Undecidable;
}

}  // namespace eeex::tlk
