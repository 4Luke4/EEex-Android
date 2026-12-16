// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_natives.h - the EEex Lua functions that are implemented in native code, and the routine that
// registers them as globals of the engine's Lua state. Pure logic: it knows nothing about the
// engine's memory, so it is unit-tested on the host (tests/test_lua_natives.cpp).
//
// A function belongs here only when its behaviour needs no engine structure. Its contract comes
// from what upstream's code actually does (comments can lie), written down in our own words in the
// ADR and the tests; the implementation is ours (CONTRIBUTING.md section 1). Never copy upstream
// code.
#pragma once

#include <cstddef>
#include <cstdint>

#include "lua_api.h"

namespace eeex::lua {

/// Outcome of register_natives().
struct RegisterResult {
    bool ok = false;             ///< all natives registered
    std::size_t count = 0;       ///< how many natives were registered (kNativeCount when ok)
    int status = 0;              ///< the Lua status code of the protected call (0 = LUA_OK)
    char message[160] = {};      ///< Lua's error message when !ok (truncated), else empty
    bool stack_restored = true;  ///< the stack height after the call equals the height before
};

/// Number of native functions this module registers.
[[nodiscard]] std::size_t native_count() noexcept;

/// Name of native `index` (< native_count()), as a global Lua name; for logs and tests.
[[nodiscard]] const char* native_name(std::size_t index) noexcept;

/// Records "now" as the moment EEex initialised, the origin of EEex_Utility_GetMicroseconds().
/// Idempotent: only the first call has an effect.
void mark_initialized() noexcept;

/// Where EEex_Print sends its text. nullptr (the default) = Android's log, tag "EEex"; on the
/// host the default discards the text. Tests install their own to observe it.
using PrintSink = void (*)(const char* text);
void set_print_sink(PrintSink sink) noexcept;

/// Diagnostics only (the opt-in Lua probe, lua_probe.cpp): the Lua number the pointer natives use
/// for `p`, so a probe can hand a native pointer to a script. Learns the pointer's tag like
/// EEex_Malloc does. False when the pointer cannot be represented (lua_ptr.h).
[[nodiscard]] bool pointer_to_number(const void* p, double& out) noexcept;

/// Registers every native as a global of `L` (a function value under its EEex name).
///
/// It runs the registration inside a protected call, so an error such as out-of-memory is turned
/// into a status instead of a `longjmp` through the game, and it leaves the Lua stack exactly as
/// it found it. `api` must be complete() and must outlive the Lua state: the natives keep the
/// pointer to call `pushnumber` later.
RegisterResult register_natives(const Api& api, lua_State* L) noexcept;

}  // namespace eeex::lua
