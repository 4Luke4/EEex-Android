// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_hooks.h - the ONE hook on the engine's `bootstrapLua()`, shared by everything in libEEex.so
// that needs to know when the engine's Lua state is created.
//
// WHY ONE HOOK WITH SUBSCRIBERS?
//   The loader refuses a second inline hook on a function that is already hooked (it would have to
//   relocate the first hook's patch; see InfinityLoader-Android ADR-0010 fact 6). The Lua bridge
//   and the opt-in Lua probe both want `bootstrapLua()`, so this module installs the hook once and
//   calls the interested parties itself.
//
// WHAT HAPPENS WHEN THE ENGINE CREATES ITS LUA STATE
//   1. every `before` callback runs (the state does not exist yet);
//   2. the engine's own `bootstrapLua()` runs (creates the state, opens its libraries);
//   3. the bridge registers the EEex native functions in the new state (always first, so every
//      later step - including the engine's own start-up scripts - can already call them);
//   4. every `after` callback runs.
#pragma once

#include <cstdint>

#include "infinityloader/loader.h"
#include "lua_api.h"

namespace eeex::luahooks {

enum class InstallResult : std::int32_t {
    Installed = 0,           ///< the hook is active and the bridge will register the natives
    Unsupported = 1,         ///< this CPU architecture has no verified support yet; nothing changed
    Failed = 2,              ///< a lookup or the hook installation failed; nothing was changed
    IncompatibleLoader = 3,  ///< the loader's ABI/table does not offer what we need
};

/// Called just before the engine's bootstrapLua() runs.
using BeforeFn = void (*)();
/// Called after bootstrapLua() returned and the bridge registered its natives; `L` is the new
/// state.
using AfterFn = void (*)(lua_State* L);

/// Registers observers. Only valid BEFORE install() (module init is single-threaded); either
/// callback may be null. Returns false when the fixed-size table is full or install() already ran.
bool subscribe(BeforeFn before, AfterFn after) noexcept;

/// Resolves everything first, then installs the hook; on any failure nothing is patched.
InstallResult install(const il_host_info* host) noexcept;

}  // namespace eeex::luahooks
