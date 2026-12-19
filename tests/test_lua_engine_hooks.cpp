// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// Host tests for src/lua_engine_hooks.* (ADR-0021): the protected call that the engine hooks make
// into Lua, and the gate that picks the engine's own `includes` script.
//
// WHAT RUNS HERE
//   The real lua/EEex_Utility.lua and lua/EEex_GameState.lua in a real Lua 5.2 whose libraries
//   are the engine's set, driven through the same Api table the device uses. What the tests
//   cannot show is that the engine calls the hooks at the right moments: that is the device run
//   recorded in ADR-0021.
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

#include "check.h"
#include "lua_engine_hooks.h"
#include "lua_natives.h"
#include "real_api.h"

using eeex::enginehooks::call_lua_global;
using eeex::enginehooks::CallStatus;
using eeex::enginehooks::IncludesGate;

namespace {

const eeex::lua::Api g_api = eeex_test::real_lua_api();

lua_State* new_state() {
    lua_State* L = luaL_newstate();
    luaL_requiref(L, "_G", luaopen_base, 1);
    luaL_requiref(L, "string", luaopen_string, 1);
    luaL_requiref(L, "table", luaopen_table, 1);
    luaL_requiref(L, "bit32", luaopen_bit32, 1);
    luaL_requiref(L, "math", luaopen_math, 1);
    luaL_requiref(L, "debug", luaopen_debug, 1);
    lua_settop(L, 0);
    return L;
}

void load_file(lua_State* L, const char* path, const char* name) {
    std::ifstream file(path);
    CHECK(file.good());
    std::stringstream text;
    text << file.rdbuf();
    const std::string source = text.str();
    CHECK(luaL_loadbuffer(L, source.data(), source.size(), name) == 0);
    CHECK(lua_pcall(L, 0, 0, 0) == 0);
}

/// Runs a chunk and returns its first result as text ("" when it raised or returned nothing).
std::string run(lua_State* L, const char* chunk) {
    const int top = lua_gettop(L);
    std::string result;
    if (luaL_loadstring(L, chunk) == 0 && lua_pcall(L, 0, 1, 0) == 0) {
        const char* text = lua_tostring(L, -1);
        if (text != nullptr) result = text;
    }
    lua_settop(L, top);
    return result;
}

// ---- call_lua_global ------------------------------------------------------------------------

void test_no_state_touches_nothing() {
    const auto outcome = call_lua_global(g_api, nullptr, "anything");
    CHECK(outcome.status == CallStatus::NoState);
}

void test_missing_and_non_function_globals() {
    lua_State* L = new_state();
    const int top = lua_gettop(L);
    CHECK(call_lua_global(g_api, L, "NoSuchHook").status == CallStatus::Missing);
    CHECK(lua_gettop(L) == top);  // the nil that getglobal pushed is gone
    // A global that exists but is not callable must not be called.
    CHECK(luaL_dostring(L, "NotAFunction = 42") == 0);
    CHECK(call_lua_global(g_api, L, "NotAFunction").status == CallStatus::Missing);
    CHECK(lua_gettop(L) == top);
    lua_close(L);
}

void test_called_runs_the_current_global() {
    lua_State* L = new_state();
    CHECK(luaL_dostring(L, "n = 0; function Hook() n = n + 1 end") == 0);
    const int top = lua_gettop(L);
    CHECK(call_lua_global(g_api, L, "Hook").status == CallStatus::Called);
    CHECK(call_lua_global(g_api, L, "Hook").status == CallStatus::Called);
    CHECK(run(L, "return n") == "2");
    CHECK(lua_gettop(L) == top);
    // A mod may replace the global: the replacement is what runs (looked up at every call).
    CHECK(luaL_dostring(L, "function Hook() n = n + 100 end") == 0);
    CHECK(call_lua_global(g_api, L, "Hook").status == CallStatus::Called);
    CHECK(run(L, "return n") == "102");
    lua_close(L);
}

void test_error_is_contained_and_reported() {
    lua_State* L = new_state();
    CHECK(luaL_dostring(L, "function Boom() error('listener exploded') end") == 0);
    const int top = lua_gettop(L);
    const auto outcome = call_lua_global(g_api, L, "Boom");
    CHECK(outcome.status == CallStatus::Failed);
    CHECK(outcome.lua_status != 0);
    CHECK(std::string(outcome.message).find("listener exploded") != std::string::npos);
    CHECK(lua_gettop(L) == top);
    // A non-string error object still gives a message and a balanced stack.
    CHECK(luaL_dostring(L, "function BoomTable() error({}) end") == 0);
    const auto table_outcome = call_lua_global(g_api, L, "BoomTable");
    CHECK(table_outcome.status == CallStatus::Failed);
    CHECK(table_outcome.message[0] != '\0');
    CHECK(lua_gettop(L) == top);
    // The state is still usable afterwards.
    CHECK(luaL_dostring(L, "function Fine() ok = true end") == 0);
    CHECK(call_lua_global(g_api, L, "Fine").status == CallStatus::Called);
    CHECK(run(L, "return tostring(ok)") == "true");
    lua_close(L);
}

int refuse_stack_growth(lua_State*, int) {
    return 0;
}

void test_stack_that_cannot_grow_is_a_failure_that_touches_nothing() {
    // lua_checkstack returns 0 when the stack cannot grow. The call must then give up BEFORE it
    // pushes anything: a failure with its own message, the function never called.
    lua_State* L = new_state();
    CHECK(luaL_dostring(L, "called = false; function Hook() called = true end") == 0);
    eeex::lua::Api api = g_api;
    api.checkstack = &refuse_stack_growth;
    const int top = lua_gettop(L);
    const auto outcome = call_lua_global(api, L, "Hook");
    CHECK(outcome.status == CallStatus::Failed);
    CHECK(outcome.lua_status == 0);  // not a Lua status: the message says what happened
    CHECK(std::string(outcome.message).find("cannot grow") != std::string::npos);
    CHECK(lua_gettop(L) == top);
    CHECK(run(L, "return tostring(called)") == "false");
    lua_close(L);
}

void test_long_error_message_is_cut_not_overflowed() {
    lua_State* L = new_state();
    CHECK(luaL_dostring(L, "function Long() error(string.rep('x', 5000), 0) end") == 0);
    const auto outcome = call_lua_global(g_api, L, "Long");
    CHECK(outcome.status == CallStatus::Failed);
    CHECK(std::strlen(outcome.message) == sizeof outcome.message - 1);
    lua_close(L);
}

// ---- The real listener functions ------------------------------------------------------------

void test_game_state_hooks_run_their_listeners() {
    lua_State* L = new_state();
    CHECK(eeex::lua::register_natives(g_api, L).ok);
    load_file(L, EEEX_UTILITY_LUA, "EEex_Utility.lua");
    load_file(L, EEEX_GAMESTATE_LUA, "EEex_GameState.lua");
    const int top = lua_gettop(L);

    // One listener list per hook; the second listener of each list raises an error, the third
    // must still run (upstream isolates listeners, ADR-0021 U4).
    CHECK(luaL_dostring(L,
                        "log = {}\n"
                        "local function add(kind, adder)\n"
                        "  adder(function() log[#log+1] = kind .. '1' end)\n"
                        "  adder(function() error('bad ' .. kind) end)\n"
                        "  adder(function() log[#log+1] = kind .. '3' end)\n"
                        "end\n"
                        "add('before', EEex_GameState_AddBeforeIncludesListener)\n"
                        "add('after', EEex_GameState_AddAfterIncludesListener)\n"
                        "add('destroyed', EEex_GameState_AddDestroyedListener)\n"
                        "add('shutdown', EEex_GameState_AddShutdownListener)\n") == 0);

    CHECK(call_lua_global(g_api, L, "EEex_GameState_Hook_OnBeforeIncludes").status ==
          CallStatus::Called);
    CHECK(run(L, "return table.concat(log, ',')") == "before1,before3");
    CHECK(call_lua_global(g_api, L, "EEex_GameState_Hook_OnAfterIncludes").status ==
          CallStatus::Called);
    CHECK(run(L, "return table.concat(log, ',')") == "before1,before3,after1,after3");

    // The destroyed listeners run on EVERY call (a session can end many times)...
    CHECK(call_lua_global(g_api, L, "EEex_GameState_Hook_OnDestroyed").status ==
          CallStatus::Called);
    CHECK(call_lua_global(g_api, L, "EEex_GameState_Hook_OnDestroyed").status ==
          CallStatus::Called);
    CHECK(run(L,
              "local n = 0; for _, v in ipairs(log) do if v == 'destroyed1' then n = n + 1 end end "
              "return n") == "2");
    // ...and the shutdown ones are separate from them.
    CHECK(call_lua_global(g_api, L, "EEex_GameState_Hook_OnBeforeShutdown").status ==
          CallStatus::Called);
    CHECK(run(L, "return log[#log]") == "shutdown3");
    CHECK(lua_gettop(L) == top);
    lua_close(L);
}

void test_hook_functions_missing_before_the_lua_is_loaded() {
    // The bridge calls the hooks by name; before EEex_GameState.lua ran there is nothing to call
    // and the engine must simply go on.
    lua_State* L = new_state();
    CHECK(call_lua_global(g_api, L, "EEex_GameState_Hook_OnDestroyed").status ==
          CallStatus::Missing);
    lua_close(L);
}

// ---- IncludesGate ---------------------------------------------------------------------------

void test_gate_fires_once_for_the_includes_script() {
    IncludesGate gate;
    CHECK(!gate.enter(nullptr));
    CHECK(!gate.enter("util"));
    CHECK(!gate.enter("Includes"));   // byte for byte: case matters
    CHECK(!gate.enter("includes "));  // and so does every other character
    CHECK(!gate.enter("include"));
    CHECK(!gate.enter(""));
    // None of the rejected names used up the gate.
    CHECK(gate.enter("includes"));
    // Every later call with the same name is refused: a script calling the Lua function
    // `Infinity_DoFile("includes")` must not fire the listeners again.
    CHECK(!gate.enter("includes"));
    CHECK(!gate.enter("includes"));
}

void test_gates_are_independent() {
    IncludesGate first;
    IncludesGate second;
    CHECK(first.enter("includes"));
    CHECK(second.enter("includes"));
}

}  // namespace

int main() {
    test_no_state_touches_nothing();
    test_missing_and_non_function_globals();
    test_called_runs_the_current_global();
    test_error_is_contained_and_reported();
    test_stack_that_cannot_grow_is_a_failure_that_touches_nothing();
    test_long_error_message_is_cut_not_overflowed();
    test_game_state_hooks_run_their_listeners();
    test_hook_functions_missing_before_the_lua_is_loaded();
    test_gate_fires_once_for_the_includes_script();
    test_gates_are_independent();
    return TEST_MAIN_RETURN();
}
