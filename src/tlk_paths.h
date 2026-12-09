// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// tlk_paths.h - pure (engine-independent) logic of the dialog.tlk override tweak.
//
// BACKGROUND
//   Planescape: Torment EE 3.2.x lets mods replace the game's text without touching game
//   data: when the engine is asked for `install:/dialog.tlk` it first looks for
//   `home:/override/<LANG>/dialog.tlk`, then for `home:/override/dialog.tlk`, and only then
//   uses the original file. The 2.7.3.2 builds (BG, BG2, IWD, SoD) lack this; the tweak backports
//   it (see docs/adr/0002-dialog-tlk-override.md and InfinityLoader-Android ADR-0002).
//
// WHY THIS IS A SEPARATE FILE
//   Everything here is plain string handling and decision-making with no dependency on the
//   engine, the NDK or the loader, so it is unit-tested on the build machine
//   (tests/test_tlk_paths.cpp) instead of only on a phone. Nothing here allocates: the tweak runs
//   inside a hooked engine function and must not depend on the heap state of the game.
#pragma once

#include <cstddef>
#include <cstdint>

namespace eeex::tlk {

/// Longest path (including the terminating NUL) a candidate may have. Longer results are
/// rejected, never truncated: a truncated path could name a different file than intended.
constexpr std::size_t kMaxPath = 512;

/// A fixed-size, NUL-terminated path buffer (no heap).
struct Path {
    char text[kMaxPath];
};

/// Maximum number of override candidates produced for one request.
constexpr std::size_t kMaxCandidates = 2;

/// True if `path` starts with the engine's `install:/` prefix (compared case-insensitively over
/// ASCII, exactly like the engine's own strncasecmp-based test; ADR-0002 fact 6).
bool has_install_prefix(const char* path) noexcept;

/// True if `language` is usable as a single path component: non-empty, no '/' and no "..".
/// The value comes from the engine; it is validated anyway because it ends up in a file name.
bool is_valid_language(const char* language) noexcept;

/// Build the override paths to try *before* the original request, in priority order:
///   1. home:/override/<language>/<rest>   (omitted if `language` is not valid)
///   2. home:/override/<rest>
/// where <rest> is `path` without its `install:/` prefix. Returns the number of candidates written
/// to `out` (0 if `path` has no `install:/` prefix, is empty after it, or a result does not fit
/// in kMaxPath). `language` may be null.
std::size_t build_override_candidates(const char* path, const char* language,
                                      Path (&out)[kMaxCandidates]) noexcept;

/// What the tweak should do at start-up, given how the engine library was probed.
enum class GateDecision : std::uint8_t {
    Install,        ///< the engine lacks the feature: install the hook
    AlreadyNative,  ///< the engine already implements the override itself: do nothing
    Undecidable,    ///< the probe failed for another reason: do nothing (run vanilla)
};

/// Decide from the status of looking up the engine's `luaSavedLocale` global.
///
/// WHY THIS SYMBOL: PST 3.2.2.0 implements the override inside its own AddTlkFile and reads the
/// language through the Lua global named by `luaSavedLocale`; the 2.7.3.2 libraries do not export
/// it (InfinityLoader-Android ADR-0002 facts 8-9, re-verified in docs/adr/0002). Hooking a
/// build that already has the feature would apply the lookup twice with different language sources.
///
/// `lookup_status` uses the loader's il::Status numbering: 0 = found, 3 = not found.
GateDecision decide_gate(std::int32_t lookup_status) noexcept;

}  // namespace eeex::tlk
