// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_engine_hooks.cpp - see lua_engine_hooks.h and ADR-0021.
#include "lua_engine_hooks.h"

#include <cstddef>
#include <cstring>

namespace eeex::enginehooks {

namespace {

// lua.h: the type tag of a function (LUA_TFUNCTION). The same constant lua_hooks.cpp uses.
constexpr int kTypeFunction = 6;
// Stack slots the call needs: the function itself, plus one for the error object.
constexpr int kSlotsNeeded = 2;

/// Copies `text` into `out` (capacity `capacity`), cutting it and always terminating it.
void copy_message(char* out, std::size_t capacity, const char* text) noexcept {
    if (capacity == 0) return;
    if (text == nullptr) text = "(no message)";
    std::size_t n = std::strlen(text);
    if (n >= capacity) n = capacity - 1;
    std::memcpy(out, text, n);
    out[n] = '\0';
}

}  // namespace

CallOutcome call_lua_global(const lua::Api& api, lua_State* state, const char* name) noexcept {
    CallOutcome outcome;
    if (state == nullptr) return outcome;  // NoState: the default

    // Remember the height so every exit below can restore it, whatever happened on the stack.
    const int top = api.gettop(state);
    if (api.checkstack(state, kSlotsNeeded) == 0) {
        outcome.status = CallStatus::Failed;
        copy_message(outcome.message, sizeof outcome.message, "the Lua stack cannot grow");
        return outcome;
    }
    api.getglobal(state, name);
    if (api.type(state, -1) != kTypeFunction) {
        api.settop(state, top);
        outcome.status = CallStatus::Missing;
        return outcome;
    }
    // No arguments, no results, no message handler: a failing listener is already contained by
    // EEex_Utility_TryIgnore inside the Lua function, so an error here is a bug in the function
    // itself and its text is all we want.
    const int status = api.pcallk(state, 0, 0, 0, 0, nullptr);
    if (status != 0) {
        outcome.status = CallStatus::Failed;
        outcome.lua_status = status;
        copy_message(outcome.message, sizeof outcome.message, api.tolstring(state, -1, nullptr));
    } else {
        outcome.status = CallStatus::Called;
    }
    api.settop(state, top);
    return outcome;
}

bool IncludesGate::enter(const char* script) noexcept {
    if (script == nullptr || std::strcmp(script, kScriptName) != 0) return false;
    // exchange() returns the previous value: only the first caller sees `false`.
    return !fired_.exchange(true);
}

}  // namespace eeex::enginehooks
