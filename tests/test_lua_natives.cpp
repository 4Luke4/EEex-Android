// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// Host unit tests for the Lua bridge core (src/lua_natives.*, src/lua_api.h).
//
// WHAT MAKES THESE TESTS MEANINGFUL
//   The bridge talks to Lua only through the `eeex::lua::Api` table. On the device the table holds
//   the engine's exported functions; here it holds the functions of a REAL Lua 5.2 library (the dev
//   shell provides nixpkgs `lua5_2`, 5.2.4 like the engine). So `register_natives()` and the native
//   functions run here exactly as they do in the game, against a genuine Lua VM, and the Lua code
//   below calls them the way a mod would.
//
// WHAT THEY CANNOT PROVE
//   That the engine's exports behave like the stock library (ADR-0008/0010 show the version and the
//   number types statically; the device test in ADR-0007 covers the rest).
#include <cmath>
#include <cstring>
#include <string>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

#include "check.h"
#include "lua_natives.h"

using eeex::lua::Api;

namespace {

/// An Api backed by the real Lua library linked into this test.
Api real_api() {
    Api api;
    api.pushcclosure = &lua_pushcclosure;
    api.setglobal = &lua_setglobal;
    api.pushnumber = &lua_pushnumber;
    api.loadbufferx = &luaL_loadbufferx;
    api.pcallk = &lua_pcallk;
    api.tolstring = &lua_tolstring;
    api.gettop = &lua_gettop;
    api.settop = &lua_settop;
    return api;
}

/// A fresh state with the same standard libraries the engine opens (no io/os/package).
lua_State* new_state() {
    lua_State* L = luaL_newstate();
    luaL_requiref(L, "_G", luaopen_base, 1);
    luaL_requiref(L, "string", luaopen_string, 1);
    luaL_requiref(L, "math", luaopen_math, 1);
    lua_settop(L, 0);
    return L;
}

/// Run Lua source and return its single string/number result as text; "ERR: ..." on any error.
std::string run(lua_State* L, const char* source) {
    const int top = lua_gettop(L);
    if (luaL_loadstring(L, source) != 0 || lua_pcall(L, 0, 1, 0) != 0) {
        std::string message = std::string("ERR: ") + lua_tostring(L, -1);
        lua_settop(L, top);
        return message;
    }
    const char* text = lua_tostring(L, -1);
    std::string out = text != nullptr ? text : "<non-string>";
    lua_settop(L, top);
    return out;
}

void test_registers_and_leaves_the_stack_alone() {
    lua_State* L = new_state();
    const Api api = real_api();
    CHECK(api.complete());
    lua_pushinteger(L, 42);  // an unrelated value that must survive
    const int top = lua_gettop(L);

    const auto result = eeex::lua::register_natives(api, L);
    CHECK(result.ok);
    CHECK(result.status == 0);
    CHECK(result.count == eeex::lua::native_count());
    CHECK(result.stack_restored);
    CHECK(lua_gettop(L) == top);
    CHECK(lua_tointeger(L, -1) == 42);

    // Every registered name is now a global function.
    for (std::size_t i = 0; i < eeex::lua::native_count(); ++i) {
        const std::string chunk = std::string("return type(") + eeex::lua::native_name(i) + ")";
        CHECK(run(L, chunk.c_str()) == "function");
    }
    CHECK(eeex::lua::native_name(eeex::lua::native_count()) == nullptr);
    lua_close(L);
}

void test_get_microseconds_contract() {
    lua_State* L = new_state();
    const Api api = real_api();
    CHECK(eeex::lua::register_natives(api, L).ok);

    // One number result, never negative, an integral count of microseconds, and monotonic.
    CHECK(run(L, "return select('#', EEex_Utility_GetMicroseconds())") == "1");
    CHECK(run(L, "return type(EEex_Utility_GetMicroseconds())") == "number");
    CHECK(run(L,
              "local a = EEex_Utility_GetMicroseconds() return (a >= 0 and a == math.floor(a)) "
              "and 1 or 0") == "1");
    // Monotonic across many calls, and time really passes while a loop spins for a while.
    CHECK(run(L,
              "local prev = EEex_Utility_GetMicroseconds() "
              "for i = 1, 100000 do local now = EEex_Utility_GetMicroseconds() "
              "if now < prev then return 0 end prev = now end return 1") == "1");
    CHECK(run(L,
              "local a = EEex_Utility_GetMicroseconds() "
              "local n = 0 while EEex_Utility_GetMicroseconds() - a < 2000 do n = n + 1 end "
              "return 1") == "1");  // 2 ms must elapse (otherwise this never returns)
    // The origin is initialisation: the first reading is small (a test process starts instantly).
    CHECK(run(L, "return EEex_Utility_GetMicroseconds() < 60 * 1000000 and 1 or 0") == "1");
    lua_close(L);
}

// The registration must not escape a Lua error: simulate one inside lua_setglobal.
int g_failing_calls = 0;
void failing_setglobal(lua_State* L, const char* name) {
    ++g_failing_calls;
    lua_pop(L, 1);
    lua_pushfstring(L, "cannot set %s", name);
    lua_error(L);  // longjmp (or throw) to the protected call in register_natives()
}

void test_error_is_contained() {
    lua_State* L = new_state();
    Api api = real_api();
    api.setglobal = &failing_setglobal;
    lua_pushinteger(L, 7);
    const int top = lua_gettop(L);
    const auto result = eeex::lua::register_natives(api, L);
    CHECK(!result.ok);
    CHECK(result.status != 0);
    CHECK(result.count == 0);
    CHECK(g_failing_calls == 1);
    CHECK(std::strstr(result.message, "cannot set EEex_Utility_GetMicroseconds") != nullptr);
    CHECK(result.stack_restored);
    CHECK(lua_gettop(L) == top);
    lua_close(L);
}

void test_refuses_unusable_input() {
    lua_State* L = new_state();
    Api api;  // all null
    CHECK(!api.complete());
    auto result = eeex::lua::register_natives(api, L);
    CHECK(!result.ok && result.status == -1 && result.count == 0);
    result = eeex::lua::register_natives(real_api(), nullptr);
    CHECK(!result.ok && result.status == -1);
    Api partial = real_api();
    partial.pushnumber = nullptr;
    CHECK(!partial.complete());
    CHECK(!eeex::lua::register_natives(partial, L).ok);
    lua_close(L);
}

}  // namespace

int main() {
    test_registers_and_leaves_the_stack_alone();
    test_get_microseconds_contract();
    test_error_is_contained();
    test_refuses_unusable_input();
    return TEST_MAIN_RETURN();
}
