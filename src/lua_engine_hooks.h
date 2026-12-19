// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_engine_hooks.h - the engine-independent half of the hooks that run the EEex_GameState
// listeners (ADR-0021): the protected call of a global Lua function, and the gate that picks the
// engine's own `includes` script out of all `uiDoFile()` calls.
//
// WHY A SEPARATE MODULE?
//   The hooks themselves (lua_hooks.cpp) only exist on a device: they need the loader and the
//   game library. What they DECIDE does not. Keeping that logic here lets the host tests run the
//   very code that ships, through the same function-pointer table of the Lua API, in a real Lua.
#pragma once

#include <atomic>

#include "lua_api.h"

namespace eeex::enginehooks {

/// What `call_lua_global` did.
enum class CallStatus {
    Called,   ///< the function exists and returned normally
    NoState,  ///< there is no Lua state yet (or any more): nothing was touched
    Missing,  ///< the global is not a function (the embedded Lua did not define it)
    Failed,   ///< the function raised an error (see `message`) or the stack could not grow
};

struct CallOutcome {
    CallStatus status = CallStatus::NoState;
    int lua_status = 0;      ///< the status `lua_pcallk` returned when `status` is `Failed`
    char message[192] = {};  ///< Lua's error text (cut to fit), or empty
};

/// Calls the global Lua function `name` with no arguments and no results, in a protected call.
/// It never lets an error escape and always leaves the stack as high as it found it.
///
/// `name` is a Lua global such as `EEex_GameState_Hook_OnDestroyed`; a mod may have replaced the
/// global, in which case the replacement is what runs (as for upstream).
[[nodiscard]] CallOutcome call_lua_global(const lua::Api& api, lua_State* state,
                                          const char* name) noexcept;

/// The engine runs `uiDoFile()` for several scripts. The listeners of "before/after includes"
/// belong to ONE of those calls: the engine's own call that loads the script named `includes`
/// while it initialises its resources (ADR-0021 A3-A6). `enter()` returns true for that call
/// and for no other: the name must match AND no earlier call matched. The one-shot latch matters
/// because the engine also lets a script call `uiDoFile()` through the Lua function
/// `Infinity_DoFile`; such a call can never come first (ADR-0021 A6), but it must not fire the
/// listeners a second time.
class IncludesGate {
public:
    /// The name of the script (the argument of `uiDoFile()`), compared byte for byte.
    static constexpr const char* kScriptName = "includes";

    /// True exactly once: for the first call whose `script` is `kScriptName`.
    [[nodiscard]] bool enter(const char* script) noexcept;

private:
    std::atomic<bool> fired_{false};
};

}  // namespace eeex::enginehooks
