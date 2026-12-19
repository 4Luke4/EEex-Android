// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_key.h - the native half of the EEex_Key functions (ADR-0022): the decision made after every
// `SDL_PollEvent()` call, and the two SDL helpers that Lua reaches as `EngineGlobals.SDL_*`.
//
// THE BIG PICTURE
//   Every frame the engine's `CChitin::ProcessEvents()` drains SDL's event queue by calling
//   `SDL_PollEvent(&event)` in a loop. EEex wants to SEE each event (a key going down or up)
//   before the engine does, and to be able to SWALLOW it. We therefore hook `SDL_PollEvent`
//   itself (its only callers are the two call sites in that loop, ADR-0022 A1) and, after the
//   original returned an event, ask the Lua function `EEex_Key_Hook_AfterEventsPoll(event)`:
//
//       Lua returns true  -> we return 0: "no event", so the engine never sees this one;
//       Lua returns false -> we return what SDL returned: the engine handles the event;
//       Lua errors / is missing / no Lua state -> as "false": a broken mod can never eat input.
//
//   Returning 0 ends the engine's loop for this frame (it stops at the first 0), exactly as it
//   does with upstream's call-site hooks; events that are still queued are polled next frame.
//
// WHY THE DECISION LIVES HERE AND NOT IN lua_hooks.cpp
//   lua_hooks.cpp only exists on a device (it needs the loader and the game library). What it
//   DECIDES does not: this file is plain C++ over the function-pointer table of the Lua API, so
//   the host tests run the very code that ships, in a real Lua (tests/test_lua_key.cpp).
//
// PERFORMANCE
//   `SDL_PollEvent` returns 0 once per frame (the last call of the loop) and once per event
//   otherwise. A return of 0 is passed straight through without touching Lua, so an idle frame
//   costs one compare. An event costs one protected Lua call; all events are offered to Lua
//   (as upstream does), because a mod may replace the Lua function and watch mouse events too.
#pragma once

#include <cstddef>

#include "lua_api.h"
#include "lua_natives.h"

namespace eeex::key {

/// The global Lua function that is called with the event (upstream's name, a public contract).
inline constexpr const char* kHookName = "EEex_Key_Hook_AfterEventsPoll";

/// The registered userdata type the event is passed as (a pointer to the engine's event buffer).
inline constexpr const char* kEventType = "SDL_Event";

/// What `after_poll` found out; the caller logs it (rate-limited) and acts on `result`.
enum class PollStatus {
    Skipped,   ///< SDL reported no event (return value 0): Lua was not called
    NoState,   ///< there is no Lua state (yet or any more): the event passes
    Missing,   ///< the global hook function is not defined: the event passes
    Passed,    ///< Lua ran and answered "do not suppress": the event passes
    Consumed,  ///< Lua ran and answered "suppress": the poll reports "no event"
    Failed,    ///< the call raised an error (see `message`) or the stack could not grow
};

struct PollOutcome {
    PollStatus status = PollStatus::Skipped;
    int result = 0;          ///< what the replacement of `SDL_PollEvent` must return
    int lua_status = 0;      ///< the status `lua_pcallk` returned when `status` is `Failed`
    char message[192] = {};  ///< Lua's error text (cut to fit), or empty
};

/// Decides what `SDL_PollEvent` returns: `original_result` is what the real function returned and
/// `event` the buffer it filled. Never raises and always leaves the Lua stack as high as it found
/// it. `state` may be null.
[[nodiscard]] PollOutcome after_poll(const lua::Api& api, lua_State* state, void* event,
                                     int original_result) noexcept;

/// The two SDL functions behind `EngineGlobals.SDL_GetKeyFromName` and `SDL_GetKeyName`. Both are
/// exported by the arm64 `libBaldursGate.so` of every known build (ADR-0022 A4).
struct Engine {
    /// `SDL_Keycode SDL_GetKeyFromName(const char* name)`: the key code, or SDLK_UNKNOWN (0).
    int (*get_key_from_name)(const char* name) = nullptr;
    /// `const char* SDL_GetKeyName(SDL_Keycode key)`: never null (ADR-0022 A4: an unknown key
    /// gives the empty string); the text lives in an SDL-owned buffer that the NEXT call may
    /// overwrite, so it is copied into Lua before anything else runs.
    const char* (*get_key_name)(int key) = nullptr;

    [[nodiscard]] bool complete() const noexcept {
        return get_key_from_name != nullptr && get_key_name != nullptr;
    }
};

/// Registers `EngineGlobals.SDL_GetKeyFromName` and `EngineGlobals.SDL_GetKeyName` (creating the
/// `EngineGlobals` table when the build has none), inside a protected call that leaves the stack
/// as it found it. `engine` must outlive the Lua state.
lua::RegisterResult register_key_natives(const lua::Api& api, lua_State* L,
                                         const Engine& engine) noexcept;

}  // namespace eeex::key
