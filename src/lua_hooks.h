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
//   2. the engine's own `bootstrapLua()` runs (creates the state, opens its libraries and runs
//      three built-in Lua chunks of its own, InfinityLoader-Android ADR-0008 fact 15);
//   3. the bridge registers the EEex native functions in the new state (always first among this
//      module's callbacks, so every `after` callback and the engine's later start-up code, such as
//      `CLUAConsole::LuaInit()`, can already call them; the engine's three built-in chunks ran
//      before this point);
//   4. every `after` callback runs.
//   5. later, when the engine's start-up code returns from `CLUAConsole::LuaInit()` (ADR-0020
//      decision 4), the bridge calls the Lua function `EEex_GameState_LuaHook_OnInitialized` (the
//      moment upstream's "initialized" listeners run) and then every `after_lua_init` callback.
//      This second hook is best effort: when it cannot be installed the game goes on and the
//      initialized listeners simply never run (logged).
//   6. three more best-effort hooks fire the other GameState listeners (ADR-0021), each by calling
//   a
//      Lua function of lua/EEex_GameState.lua: `uiDoFile("includes")` is surrounded by
//      `..._Hook_OnBeforeIncludes` / `..._Hook_OnAfterIncludes` (the engine's own load of the
//      script, once), `CInfGame::DestroyGame()` is followed by `..._Hook_OnDestroyed` and
//      `CChitin::ShutDown()` is preceded by `..._Hook_OnBeforeShutdown`.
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

/// Called after `CLUAConsole::LuaInit()` returned and the bridge ran its own initialized hook.
using AfterLuaInitFn = void (*)(lua_State* L);

/// Registers observers. Only valid BEFORE install() (module init is single-threaded); any
/// callback may be null. Returns false when the fixed-size table is full or install() already ran.
bool subscribe(BeforeFn before, AfterFn after, AfterLuaInitFn after_lua_init = nullptr) noexcept;

/// Resolves everything first, then installs the hook; on any failure nothing is patched.
InstallResult install(const il_host_info* host) noexcept;

}  // namespace eeex::luahooks
