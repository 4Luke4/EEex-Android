// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_key.cpp - see lua_key.h. Behaviour, evidence and the named differences from upstream are in
// docs/adr/0022-key-input.md.
#include "lua_key.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "lua_arith.h"
#include "lua_userdata.h"

namespace eeex::key {

namespace {

// lua.h type tags (the same numbers lua_gamestate.cpp and lua_userdata.cpp use).
constexpr int kTypeNil = 0;
constexpr int kTypeBoolean = 1;
constexpr int kTypeNumber = 3;
constexpr int kTypeString = 4;
constexpr int kTypeTable = 5;
constexpr int kTypeFunction = 6;

// Stack slots the protected call needs: the C function, its one argument, and room for the
// hook function and the typed event while the C function runs.
constexpr int kSlotsNeeded = 6;

const lua::Api* g_api = nullptr;
const Engine* g_engine = nullptr;

/// Copies `text` into `out` (capacity `capacity`), cutting it and always terminating it.
void copy_message(char* out, std::size_t capacity, const char* text) noexcept {
    if (capacity == 0) return;
    if (text == nullptr) text = "(no message)";
    std::size_t n = std::strlen(text);
    if (n >= capacity) n = capacity - 1;
    std::memcpy(out, text, n);
    out[n] = '\0';
}

// ---- The call into Lua -------------------------------------------------------------------------

/// Runs INSIDE lua_pcallk. Stack on entry: [1] = light userdata, the engine's event buffer.
/// Returns ONE value: `nil` when the hook function is not defined, otherwise the hook's answer as
/// a boolean. Leaves with a Lua error when the hook raises, so the outer protected call reports
/// Lua's own message.
///
/// Why a C function instead of calling the hook directly? Everything that can raise has to happen
/// inside a protected call, because this runs on the game's thread with no Lua frame below it:
///   * reading the global (`lua_getglobal` honours a metatable on `_G`, and a mod's "strict
///   globals"
///     `__index` raises for a name that is not defined),
///   * wrapping the event (`push_typed` raises when the type is not registered, i.e. the engine
///     layout failed to register).
/// Inside this function such a raise lands in the outer protected call instead of escaping.
int call_hook_body(lua_State* L) {
    g_api->getglobal(L, kHookName);
    if (g_api->type(L, -1) != kTypeFunction) {
        // Not defined (the embedded Lua did not load): the caller reports "missing" and the event
        // passes.
        g_api->pushnil(L);
        return 1;
    }
    // The userdata is a box around the raw pointer (ADR-0014), so the Lua function can read
    // `event.type`, `event.key.keysym.sym`, ... straight from the engine's buffer.
    userdata::push_typed(L, kEventType, g_api->touserdata(L, 1));
    // An inner protected call so a failing hook is reported with the hook's own message. The error
    // value is turned into text FIRST (`tolstring` returns null for a non-string such as a table or
    // nil), because the format of `luaL_error` must never receive a null pointer.
    const int status = g_api->pcallk(L, 1, 1, 0, 0, nullptr);
    if (status != 0) {
        const char* text = g_api->tolstring(L, -1, nullptr);
        g_api->error(L, "%s", text != nullptr ? text : "(error object is not a string)");
        return 0;
    }
    g_api->pushboolean(L, g_api->toboolean(L, -1) != 0 ? 1 : 0);
    return 1;
}

}  // namespace

PollOutcome after_poll(const lua::Api& api, lua_State* state, void* event,
                       int original_result) noexcept {
    PollOutcome outcome;
    outcome.result = original_result;
    // The fast path: SDL reported "no event" (this ends every frame's loop). Nothing to offer.
    if (original_result == 0) return outcome;  // Skipped
    if (state == nullptr || event == nullptr) {
        outcome.status = PollStatus::NoState;
        return outcome;
    }
    g_api = &api;
    // Remember the height so every exit below can restore it, whatever happened on the stack.
    const int top = api.gettop(state);
    if (api.checkstack(state, kSlotsNeeded) == 0) {
        outcome.status = PollStatus::Failed;
        copy_message(outcome.message, sizeof outcome.message, "the Lua stack cannot grow");
        return outcome;
    }
    api.pushcclosure(state, &call_hook_body, 0);
    api.pushlightuserdata(state, event);
    const int status = api.pcallk(state, 1, 1, 0, 0, nullptr);
    if (status != 0) {
        outcome.status = PollStatus::Failed;
        outcome.lua_status = status;
        copy_message(outcome.message, sizeof outcome.message, api.tolstring(state, -1, nullptr));
    } else if (api.type(state, -1) == kTypeNil) {
        // The body's "hook not defined" answer: the event passes.
        outcome.status = PollStatus::Missing;
    } else if (api.toboolean(state, -1) != 0) {
        // "Suppress": report SDL's own answer for an empty queue. The event stays in the buffer
        // (the engine does not read it after a 0), and the next call overwrites it.
        outcome.status = PollStatus::Consumed;
        outcome.result = 0;
    } else {
        outcome.status = PollStatus::Passed;
    }
    api.settop(state, top);
    return outcome;
}

// ---- EngineGlobals.SDL_GetKeyFromName / SDL_GetKeyName -----------------------------------------

namespace {

/// Lua: `EngineGlobals.SDL_GetKeyFromName(name)` -> integer key code (0 = unknown).
/// A string or a number is accepted (Lua converts it); anything else raises.
int get_key_from_name(lua_State* L) {
    const int tag = g_api->type(L, 1);
    if (tag != kTypeString && tag != kTypeNumber) {
        g_api->error(L, "bad argument #1 to 'SDL_GetKeyFromName' (string expected, got %s)",
                     g_api->typename_of(L, tag));
        return 0;
    }
    const char* name = g_api->tolstring(L, 1, nullptr);
    g_api->pushnumber(L, static_cast<double>(g_engine->get_key_from_name(name)));
    return 1;
}

/// Lua: `EngineGlobals.SDL_GetKeyName(key)` -> string ("" for an unknown key).
/// The argument is an integer that fits 32 bits (a boolean counts as 0/1, as the engine bindings
/// of the other natives do); anything else raises.
int get_key_name(lua_State* L) {
    const int tag = g_api->type(L, 1);
    std::int64_t key = 0;
    if (tag == kTypeBoolean) {
        key = g_api->toboolean(L, 1) != 0 ? 1 : 0;
    } else if (tag == kTypeNumber) {
        key = arith::to_int64(g_api->tonumberx(L, 1, nullptr));
    } else {
        g_api->error(L, "bad argument #1 to 'SDL_GetKeyName' (number expected, got %s)",
                     g_api->typename_of(L, tag));
        return 0;
    }
    if (key < INT32_MIN || key > INT32_MAX) {
        g_api->error(L, "bad argument #1 to 'SDL_GetKeyName' (key code out of range)");
        return 0;
    }
    const char* name = g_engine->get_key_name(static_cast<int>(key));
    // pushstring COPIES the text: SDL's buffer may be overwritten by the next call.
    g_api->pushstring(L, name != nullptr ? name : "");
    return 1;
}

/// Runs INSIDE lua_pcallk (see register_key_natives).
int register_body(lua_State* L) {
    // `EngineGlobals` exists when the engine's chitin pointer was resolved; otherwise make a
    // plain table so the functions stay reachable under upstream's names (ADR-0020 does the same
    // for `popupActive`).
    g_api->getglobal(L, "EngineGlobals");
    if (g_api->type(L, -1) != kTypeTable) {
        g_api->settop(L, -2);
        g_api->createtable(L, 0, 2);
        g_api->pushvalue(L, -1);
        g_api->setglobal(L, "EngineGlobals");
    }
    g_api->pushcclosure(L, &get_key_from_name, 0);
    g_api->setfield(L, -2, "SDL_GetKeyFromName");
    g_api->pushcclosure(L, &get_key_name, 0);
    g_api->setfield(L, -2, "SDL_GetKeyName");
    g_api->settop(L, -2);
    return 0;
}

constexpr std::size_t kRegisteredCount = 2;

}  // namespace

lua::RegisterResult register_key_natives(const lua::Api& api, lua_State* L,
                                         const Engine& engine) noexcept {
    lua::RegisterResult result;
    if (!api.complete() || L == nullptr || !engine.complete()) {
        result.status = -1;
        std::strncpy(result.message, "incomplete Lua API or SDL function table, or null state",
                     sizeof result.message - 1);
        return result;
    }
    g_api = &api;
    g_engine = &engine;
    const int top_before = api.gettop(L);
    api.pushcclosure(L, &register_body, 0);
    result.status = api.pcallk(L, 0, 0, 0, 0, nullptr);
    result.ok = result.status == 0;
    result.count = result.ok ? kRegisteredCount : 0;
    if (!result.ok) {
        const char* text = api.tolstring(L, -1, nullptr);
        if (text != nullptr) std::strncpy(result.message, text, sizeof result.message - 1);
    }
    api.settop(L, top_before);
    result.stack_restored = api.gettop(L) == top_before;
    return result;
}

}  // namespace eeex::key
