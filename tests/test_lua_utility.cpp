// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// Host unit tests for the embedded Lua sources (lua/*.lua) and the routine that runs them
// (src/lua_chunks.*).
//
// WHAT RUNS HERE
//   A real Lua 5.2.4 state (like the engine's: base, string, table, math, bit32 only, no io/os/
//   package), the bridge's natives, and then the EMBEDDED chunks exactly as the game runs them.
//   tests/lua/utility_spec.lua is the executable specification of lua/EEex_Utility.lua and
//   lua/EEex_Support.lua; it
//   returns "" when every check holds, otherwise one line per failed check.
#include <cstring>
#include <string>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

#include "check.h"
#include "lua_chunks.h"
#include "lua_natives.h"

using eeex::lua::Api;
using eeex::lua::EmbeddedChunk;

namespace {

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
    api.tonumberx = &lua_tonumberx;
    api.pushstring = &lua_pushstring;
    api.type = &lua_type;
    api.rawgeti = &lua_rawgeti;
    api.checkstack = &lua_checkstack;
    api.error = &luaL_error;
    return api;
}

/// The engine's set of libraries (ADR-0008): _G, table, string, bit32, math, debug.
lua_State* new_engine_like_state() {
    lua_State* L = luaL_newstate();
    luaL_requiref(L, "_G", luaopen_base, 1);
    luaL_requiref(L, "table", luaopen_table, 1);
    luaL_requiref(L, "string", luaopen_string, 1);
    luaL_requiref(L, "bit32", luaopen_bit32, 1);
    luaL_requiref(L, "math", luaopen_math, 1);
    luaL_requiref(L, "debug", luaopen_debug, 1);
    lua_settop(L, 0);
    return L;
}

void test_embedded_chunks_run_and_satisfy_the_spec() {
    lua_State* L = new_engine_like_state();
    const Api api = real_api();
    CHECK(eeex::lua::register_natives(api, L).ok);

    CHECK(eeex::lua::kEmbeddedChunkCount >= 1);
    CHECK(std::strcmp(eeex::lua::kEmbeddedChunks[0].name, "EEex_Utility.lua") == 0 ||
          eeex::lua::kEmbeddedChunkCount > 1);
    const int top = lua_gettop(L);
    const auto run = eeex::lua::run_embedded_chunks(api, L);
    if (!run.ok) {
        std::fprintf(stderr, "chunk %s failed (status %d): %s\n", run.failed ? run.failed : "?",
                     run.status, run.message);
    }
    CHECK(run.ok);
    CHECK(run.executed == eeex::lua::kEmbeddedChunkCount);
    CHECK(run.stack_restored && lua_gettop(L) == top);

    // The spec: loaded from the source tree, run in the same state.
    CHECK(luaL_loadfile(L, EEEX_LUA_SPEC) == 0);
    if (lua_gettop(L) == top + 1 && lua_pcall(L, 0, 1, 0) == 0) {
        const char* failures = lua_tostring(L, -1);
        CHECK(failures != nullptr);
        if (failures != nullptr && failures[0] != '\0') {
            std::fprintf(stderr, "Lua spec failures:\n%s\n", failures);
        }
        CHECK(failures != nullptr && failures[0] == '\0');
    } else {
        std::fprintf(stderr, "cannot run the spec: %s\n", lua_tostring(L, -1));
        CHECK(false);
    }
    lua_settop(L, top);
    lua_close(L);
}

/// Number of entries in the global table, and how many of their names start with "EEex_".
void count_globals(lua_State* L, int* all, int* eeex_named) {
    *all = 0;
    *eeex_named = 0;
    lua_rawgeti(L, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
    lua_pushnil(L);
    while (lua_next(L, -2) != 0) {
        lua_pop(L, 1);  // drop the value, keep the key for lua_next
        ++*all;
        // Only look at string keys: lua_tostring would convert a number key in place and confuse
        // next().
        if (lua_type(L, -1) == LUA_TSTRING && std::strncmp(lua_tostring(L, -1), "EEex_", 5) == 0) {
            ++*eeex_named;
        }
    }
    lua_pop(L, 1);
}

// Our natives and Lua sources must only add globals named EEex_*: no helper may leak into the
// game's global namespace (the registry names are checked by tools/tests/test_api.py).
void test_no_stray_globals() {
    lua_State* L = new_engine_like_state();
    const Api api = real_api();
    int before_all = 0, before_eeex = 0;
    count_globals(L, &before_all, &before_eeex);
    CHECK(before_eeex == 0);
    CHECK(eeex::lua::register_natives(api, L).ok);
    CHECK(eeex::lua::run_embedded_chunks(api, L).ok);
    int after_all = 0, after_eeex = 0;
    count_globals(L, &after_all, &after_eeex);
    CHECK(after_eeex > 0);
    CHECK(after_all - before_all == after_eeex);  // every added global is an EEex_ name
    lua_close(L);
}

// ---- run_chunks() on synthetic chunks ---------------------------------------------------------

EmbeddedChunk chunk(const char* name, const char* source) {
    return EmbeddedChunk{name, reinterpret_cast<const unsigned char*>(source), std::strlen(source)};
}

void test_chunks_run_in_order_and_share_the_state() {
    lua_State* L = new_engine_like_state();
    const Api api = real_api();
    const EmbeddedChunk chunks[] = {chunk("a.lua", "order = 'a'"),
                                    chunk("b.lua", "order = order .. 'b'")};
    lua_pushinteger(L, 5);  // unrelated stack content must survive
    const auto result = eeex::lua::run_chunks(api, L, chunks, 2);
    CHECK(result.ok && result.executed == 2 && result.failed == nullptr && result.status == 0);
    CHECK(result.stack_restored && lua_gettop(L) == 1 && lua_tointeger(L, 1) == 5);
    lua_getglobal(L, "order");
    CHECK(std::strcmp(lua_tostring(L, -1), "ab") == 0);
    lua_close(L);
}

void test_a_failing_chunk_stops_the_run_and_is_named() {
    lua_State* L = new_engine_like_state();
    const Api api = real_api();
    struct Case {
        const char* label;
        EmbeddedChunk bad;
        const char* expect_in_message;
    };
    const Case cases[] = {
        {"syntax error", chunk("syntax.lua", "this is not lua"), "syntax.lua"},
        {"runtime error", chunk("runtime.lua", "\nerror('boom', 0)"), "boom"},
        {"binary chunk", chunk("binary.lua", "\x1bLua"), "binary"},
    };
    for (const Case& c : cases) {
        const EmbeddedChunk chunks[] = {chunk("first.lua", "ran_first = true"), c.bad,
                                        chunk("never.lua", "ran_never = true")};
        const auto result = eeex::lua::run_chunks(api, L, chunks, 3);
        CHECK(!result.ok);
        CHECK(result.executed == 1);
        CHECK(result.failed != nullptr && std::strcmp(result.failed, c.bad.name) == 0);
        CHECK(result.status != 0);
        CHECK(std::strstr(result.message, c.expect_in_message) != nullptr);
        CHECK(result.stack_restored && lua_gettop(L) == 0);
        lua_getglobal(L, "ran_never");
        CHECK(lua_isnil(L, -1));  // nothing after the failure ran
        lua_pop(L, 1);
    }
    lua_close(L);
}

void test_refuses_unusable_input() {
    lua_State* L = new_engine_like_state();
    Api empty;
    const EmbeddedChunk one[] = {chunk("a.lua", "x = 1")};
    CHECK(!eeex::lua::run_chunks(empty, L, one, 1).ok);
    CHECK(!eeex::lua::run_chunks(real_api(), nullptr, one, 1).ok);
    CHECK(!eeex::lua::run_chunks(real_api(), L, nullptr, 1).ok);
    CHECK(eeex::lua::run_chunks(real_api(), L, nullptr, 0).ok);  // nothing to run is fine
    Api partial = real_api();
    partial.loadbufferx = nullptr;
    CHECK(!partial.complete() && !eeex::lua::run_chunks(partial, L, one, 1).ok);
    lua_close(L);
}

}  // namespace

int main() {
    test_embedded_chunks_run_and_satisfy_the_spec();
    test_no_stray_globals();
    test_chunks_run_in_order_and_share_the_state();
    test_a_failing_chunk_stops_the_run_and_is_named();
    test_refuses_unusable_input();
    return TEST_MAIN_RETURN();
}
