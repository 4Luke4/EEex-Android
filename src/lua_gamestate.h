// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_gamestate.h - the engine-backed natives behind the EEex_GameState and EEex_Variable
// functions (ADR-0020).
//
// WHAT THIS MODULE ADDS
//   The Lua files `lua/EEex_Variable.lua` and `lua/EEex_GameState.lua` are plain Lua over a few
//   primitives that only native code can provide, because each one calls the engine:
//
//     EEex_Private_Variable.Find(hash, name)        a CVariable (userdata) or nil:
//                                                    `CVariableHash::FindKey`
//     EEex_Private_Variable.GetOrCreate(hash, name) the same, adding a zeroed record first when
//                                                    missing
//     LCharString<32>.get / .set            read / write a fixed 32-byte character array
//     CGameSave.SetInputMode(save, mode)    `CGameSave::SetInputMode`
//     EEex_CScreenWorld.TogglePauseGame(world, visual, send, player, log, host)
//     EngineGlobals.popupActive()           `popupActive()`, as a real Lua boolean
//
//   `get`/`set`, `SetInputMode` and `TogglePauseGame` are stored as entries of the corresponding
//   type tables (which are the userdata metatables, ADR-0014), so `variable.m_stringValue:get()`
//   and `world:TogglePauseGame(...)` work as upstream scripts write them.
//
// WHY A FUNCTION TABLE (`Engine`)
//   The engine functions are resolved by their exported names at install time
//   (lua_hooks.cpp) and handed in as plain pointers. The host tests pass fakes that act on
//   ordinary memory laid out like the engine's structures, so everything except the final call
//   into the real game runs on a development machine (tests/test_lua_gamestate.cpp).
#pragma once

#include <cstdint>

#include "lua_api.h"
#include "lua_natives.h"

namespace eeex::gamestate {

/// The engine functions the natives call. All are exported by the arm64 `libBaldursGate.so` of
/// both known builds (ADR-0020 fact A9); the signatures are the AArch64 Itanium-ABI translation of
/// the C++ ones (ADR-0020 fact A7: a `CString` PARAMETER is passed by address and destroyed by the
/// CALLER, unlike on Windows where the callee destroys it).
struct Engine {
    /// `CString::CString(const char*)`: constructs a CString (one pointer, 8 bytes) at `self`.
    void (*cstring_construct)(void* self, const char* text) = nullptr;
    /// `CString::~CString()`.
    void (*cstring_destruct)(void* self) = nullptr;
    /// `CVariableHash::FindKey(CString)`: `cstring` is the caller-owned copy. Returns the record
    /// inside the hash's table, or null. The record may move when a later `add_key` grows the
    /// table.
    void* (*find_key)(void* hash, void* cstring) = nullptr;
    /// `CVariableHash::AddKey(CVariable&)`: copies `variable` into the table (normalising its name
    /// in place); returns 0 when nothing was added (an empty name).
    std::int32_t (*add_key)(void* hash, void* variable) = nullptr;
    /// `CGameSave::SetInputMode(unsigned int)`.
    void (*set_input_mode)(void* game_save, std::uint32_t mode) = nullptr;
    /// `CScreenWorld::TogglePauseGame(byte, byte, int, byte, byte)`, arguments in the engine's
    /// order: visual pause, send message, player id, log pause, require host unpause.
    void (*toggle_pause)(void* world, std::uint8_t visual, std::uint8_t send_message,
                         std::int32_t player_id, std::uint8_t log_pause,
                         std::uint8_t require_host_unpause) = nullptr;
    /// `popupActive()`: non-zero while a modal popup is open.
    std::uint8_t (*popup_active)() = nullptr;

    [[nodiscard]] bool complete() const noexcept {
        return cstring_construct != nullptr && cstring_destruct != nullptr && find_key != nullptr &&
               add_key != nullptr && set_input_mode != nullptr && toggle_pause != nullptr &&
               popup_active != nullptr;
    }
};

/// Size of the engine's `CVariable` record (ADR-0020 fact A1) and of the fixed character arrays in
/// it. Exposed for the tests.
inline constexpr std::uint32_t kVariableSize = 0x54;
inline constexpr std::uint32_t kCharStringLength = 32;

/// Registers the natives listed above in `L`, inside a protected call that leaves the stack as it
/// found it. `userdata::register_types` must have run (the type tables must exist) and the
/// userdata layer must be bound. A missing type table is an error (the build is unknown).
/// `engine` must outlive the Lua state.
lua::RegisterResult register_gamestate(const lua::Api& api, lua_State* L,
                                       const Engine& engine) noexcept;

}  // namespace eeex::gamestate
