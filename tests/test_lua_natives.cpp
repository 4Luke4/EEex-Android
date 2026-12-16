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
    api.tonumberx = &lua_tonumberx;
    api.pushstring = &lua_pushstring;
    api.type = &lua_type;
    api.rawgeti = &lua_rawgeti;
    api.checkstack = &lua_checkstack;
    api.error = &luaL_error;
    return api;
}

/// A fresh state with the same standard libraries the engine opens (no io/os/package).
lua_State* new_state() {
    lua_State* L = luaL_newstate();
    luaL_requiref(L, "_G", luaopen_base, 1);
    luaL_requiref(L, "string", luaopen_string, 1);
    luaL_requiref(L, "math", luaopen_math, 1);
    luaL_requiref(L, "table", luaopen_table, 1);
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

// ---- Integer natives: the specification, with explicit expected values -----------------------
//
// The expected strings below are written by hand from the rules in lua_arith.h, NOT produced by
// running the code under test. Results are compared as text because Lua 5.2 prints doubles with
// "%.14g": values beyond 14 digits would be shown rounded, so the large cases are compared with
// string.format('%.0f') or as booleans instead.

std::string with_natives(const char* source) {
    lua_State* L = new_state();
    const Api api = real_api();
    CHECK(eeex::lua::register_natives(api, L).ok);
    const std::string out = run(L, source);
    lua_close(L);
    return out;
}

void test_bit_operations() {
    // Plain cases.
    CHECK(with_natives("return EEex_BAnd(0xFF0, 0x0FF)") == "240");
    CHECK(with_natives("return EEex_BOr(0xF0, 0x0F)") == "255");
    CHECK(with_natives("return EEex_LShift(1, 10)") == "1024");
    CHECK(with_natives("return EEex_RShift(1024, 10)") == "1");
    CHECK(with_natives("return EEex_BNot(0)") == "-1");
    CHECK(with_natives("return EEex_BNot(-1)") == "0");
    // 32-bit patterns stay positive (the operands are 64-bit).
    CHECK(with_natives("return EEex_BAnd(0xFFFFFFFF, 0xFFFFFFFF)") == "4294967295");
    CHECK(with_natives("return EEex_LShift(1, 31)") == "2147483648");
    CHECK(with_natives("return EEex_BNot(0xFFFFFFFF)") == "-4294967296");
    // Right shift is logical: a negative operand becomes a huge positive one.
    CHECK(with_natives("return string.format('%.0f', EEex_RShift(-1, 1))") ==
          "9223372036854775808");
    CHECK(with_natives("return EEex_RShift(-1, 63)") == "1");
    // Fractions truncate toward zero (the double -> integer conversion).
    CHECK(with_natives("return EEex_BOr(3.9, 0)") == "3");
    CHECK(with_natives("return EEex_BOr(-3.9, 0)") == "-3");
    // Shift counts use their low 6 bits: 64 -> 0, 65 -> 1, -1 -> 63 (the x86-64 rule).
    CHECK(with_natives("return EEex_LShift(1, 64)") == "1");
    CHECK(with_natives("return EEex_LShift(1, 65)") == "2");
    CHECK(with_natives("return EEex_RShift(8, 67)") == "1");
    CHECK(with_natives("return EEex_LShift(1, -1) == -2^63 and 1 or 0") == "1");
    // Values that do not fit become INT64_MIN ("integer indefinite") on x86-64: NaN, +-inf,
    // 2^63, 2^64, and anything below -2^63. -2^63 itself is representable.
    CHECK(with_natives("return EEex_BOr(0/0, 0) == -2^63 and 1 or 0") == "1");
    CHECK(with_natives("return EEex_BOr(math.huge, 0) == -2^63 and 1 or 0") == "1");
    CHECK(with_natives("return EEex_BOr(-math.huge, 0) == -2^63 and 1 or 0") == "1");
    CHECK(with_natives("return EEex_BOr(2^63, 0) == -2^63 and 1 or 0") == "1");
    CHECK(with_natives("return EEex_BOr(2^64, 0) == -2^63 and 1 or 0") == "1");
    CHECK(with_natives("return EEex_BOr(-2^63, 0) == -2^63 and 1 or 0") == "1");
    CHECK(with_natives("return EEex_BOr(-2^63 - 2^11, 0) == -2^63 and 1 or 0") == "1");
    // The largest double below 2^63 passes through unchanged.
    CHECK(with_natives("return EEex_BOr(2^63 - 2^10, 0) == 2^63 - 2^10 and 1 or 0") == "1");
    // Missing / non-numeric arguments read as 0; numeric strings are converted.
    CHECK(with_natives("return EEex_BOr(5)") == "5");
    CHECK(with_natives("return EEex_BOr(nil, {})") == "0");
    CHECK(with_natives("return EEex_BOr('0x10', '2')") == "18");
    CHECK(with_natives("return select('#', EEex_BAnd(1, 1))") == "1");
}

void test_to_dec_str() {
    CHECK(with_natives("return EEex_ToDecStr(0)") == "0");
    CHECK(with_natives("return EEex_ToDecStr(-12345)") == "-12345");
    CHECK(with_natives("return EEex_ToDecStr(4294967295)") == "4294967295");
    CHECK(with_natives("return EEex_ToDecStr(2^53)") == "9007199254740992");
    CHECK(with_natives("return EEex_ToDecStr(-2^63)") == "-9223372036854775808");
    CHECK(with_natives("return EEex_ToDecStr(2^63)") == "-9223372036854775808");  // indefinite
    CHECK(with_natives("return EEex_ToDecStr(3.99)") == "3");
    CHECK(with_natives("return EEex_ToDecStr()") == "0");
    CHECK(with_natives("return type(EEex_ToDecStr(1))") == "string");
}

void test_select_from_tables() {
    CHECK(with_natives("return select('#', EEex_SelectFromTables())") == "0");
    CHECK(
        with_natives("return table.concat({EEex_SelectFromTables(2, 3, {10,20,30,40,50})}, ',')") ==
        "20,30,40");
    // -1 = up to the first nil, counting from `start`.
    CHECK(with_natives("return table.concat({EEex_SelectFromTables(1, -1, {7,8,9})}, ',')") ==
          "7,8,9");
    CHECK(with_natives("return table.concat({EEex_SelectFromTables(2, -1, {7,8,9})}, ',')") ==
          "8,9");
    CHECK(with_natives("return select('#', EEex_SelectFromTables(1, -1, {}))") == "0");
    CHECK(with_natives("return select('#', EEex_SelectFromTables(1, -1, {nil, 2}))") == "0");
    // A fixed length returns nils for missing entries (it counts, it does not look).
    CHECK(with_natives("return select('#', EEex_SelectFromTables(1, 4, {1, 2}))") == "4");
    CHECK(with_natives("return select('#', EEex_SelectFromTables(5, 0, {1, 2}))") == "0");
    // Several triples are concatenated in order.
    CHECK(with_natives("return table.concat({EEex_SelectFromTables(1, 2, {1,2,3}, 1, -1, "
                       "{'a','b'}, 3, 1, {4,5,6})}, ',')") == "1,2,a,b,6");
    // Raw access: metamethods are ignored.
    CHECK(with_natives("local t = setmetatable({}, {__index = function() return 9 end}) "
                       "return select('#', EEex_SelectFromTables(1, -1, t))") == "0");
    // The length is read like upstream: a non-number length counts as 0 (it is not type-checked).
    CHECK(with_natives("return select('#', EEex_SelectFromTables(1, 'x', {1,2}))") == "0");
    // Errors.
    CHECK(with_natives("return EEex_SelectFromTables(1, 2)") ==
          "ERR: [string \"return EEex_SelectFromTables(1, 2)\"]:1: Expected number of args to be a "
          "multiple of 3 (got 2)");
    CHECK(with_natives("return EEex_SelectFromTables('a', 2, {})")
              .find("Expected number (nStart) at arg 1") != std::string::npos);
    CHECK(with_natives("return EEex_SelectFromTables(1, 2, 5)").find("Expected table at arg 3") !=
          std::string::npos);
    CHECK(with_natives("return EEex_SelectFromTables(1, -2, {})").find("must be -1 or larger") !=
          std::string::npos);
    CHECK(with_natives("return EEex_SelectFromTables(2^31, 1, {})").find("32-bit") !=
          std::string::npos);
    CHECK(with_natives("return EEex_SelectFromTables(1, 2^31, {})").find("32-bit") !=
          std::string::npos);
    // Safety: upstream overruns the stack beyond ~20 values; we must succeed up to the stack limit
    // and fail with a Lua error (never corrupt memory) past it.
    CHECK(with_natives("local t = {} for i = 1, 5000 do t[i] = i end "
                       "return select('#', EEex_SelectFromTables(1, -1, t))") == "5000");
    CHECK(with_natives("local t = {} for i = 1, 5000 do t[i] = i end "
                       "return select('#', EEex_SelectFromTables(1, 5000, t))") == "5000");
    CHECK(with_natives("local t = {} for i = 1, 20000 do t[i] = i end "
                       "return select('#', EEex_SelectFromTables(1, -1, t))") == "20000");
    // Lua's own stack limit is 1,000,000 slots (LUAI_MAXSTACK): past it the result is a clean Lua
    // error. Observed with the host Lua 5.2.4: "stack overflow", raised by Lua itself while growing
    // the stack (our own "too many values" message is the fallback when lua_checkstack returns 0).
    CHECK(with_natives("local t = {} for i = 1, 1100000 do t[i] = i end "
                       "return EEex_SelectFromTables(1, -1, t)")
              .rfind("ERR: ", 0) == 0);
    CHECK(with_natives("local t = {} return EEex_SelectFromTables(1, 1100000, t)")
              .rfind("ERR: ", 0) == 0);
    // The state is still usable after the error (the stack was unwound by Lua).
    CHECK(with_natives("pcall(EEex_SelectFromTables, 1, 1100000, {}) return EEex_BOr(1, 2)") ==
          "3");
}

std::string g_printed;
void capture_print(const char* text) {
    g_printed += text;
    g_printed += '|';
}

void test_print() {
    g_printed.clear();
    eeex::lua::set_print_sink(&capture_print);
    CHECK(with_natives("EEex_Print('hello') EEex_Print(42) EEex_Print('a\\0b') return select('#', "
                       "EEex_Print('x'))") == "0");
    // The sink sees C strings: an embedded NUL ends the text, as with upstream's C string.
    CHECK(g_printed == "hello|42|a|x|");
    // A non-string argument raises an error instead of handing a null pointer on.
    CHECK(with_natives("return EEex_Print(nil)").find("string expected") != std::string::npos);
    CHECK(with_natives("return EEex_Print({})").find("string expected") != std::string::npos);
    CHECK(with_natives("return EEex_Print()").find("string expected") != std::string::npos);
    eeex::lua::set_print_sink(nullptr);
    CHECK(with_natives("EEex_Print('default sink does not crash') return 1") ==
          "1");  // host: discarded
}

void test_second_clock_name() {
    CHECK(
        with_natives(
            "return (EEex_GetMicroseconds() >= 0 and EEex_GetMicroseconds() < 60e6) and 1 or 0") ==
        "1");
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

// ---- Memory natives (ADR-0012) ---------------------------------------------------------------
// Expected values are written by hand from the rules in the ADR. Host pointers are untagged (the
// tag handling itself is tested in test_lua_ptr.cpp with simulated tagged values).

void test_memory_read_write_widths() {
    // Signed reads sign-extend, unsigned reads zero-extend, 64-bit reads agree (ADR-0012).
    CHECK(with_natives("local p = EEex_Malloc(16) EEex_WriteU32(p, 4294967295) "
                       "local r = {EEex_Read32(p), EEex_ReadU32(p), EEex_Read8(p), EEex_ReadU8(p), "
                       "EEex_Read16(p), EEex_ReadU16(p)} EEex_Free(p) "
                       "return table.concat(r, ',')") == "-1,4294967295,-1,255,-1,65535");
    // Little-endian layout: the bytes of 0x01020304 are 4,3,2,1 in memory order.
    CHECK(with_natives("local p = EEex_Malloc(8) EEex_WriteU32(p, 16909060) "
                       "local r = EEex_ReadU8(p) .. ',' .. EEex_ReadU8(p + 3) EEex_Free(p) "
                       "return r") == "4,1");
    CHECK(with_natives("local p = EEex_Malloc(8) EEex_Memset(p, 255, 8) "
                       "local a, b = EEex_Read64(p), EEex_ReadU64(p) EEex_Free(p) "
                       "return a .. ',' .. b") == "-1,-1");
    CHECK(with_natives("local p = EEex_Malloc(8) EEex_WriteU16(p, 65535) EEex_Write8(p, -2) "
                       "local r = EEex_ReadU16(p) EEex_Free(p) return r") == "65534");
}

void test_memory_value_bounds_match_upstream() {
    CHECK(with_natives("local p = EEex_Malloc(8) local ok, e = pcall(EEex_Write8, p, 128) "
                       "EEex_Free(p) return e") == "arg #2 (128) too large (max: 127)");
    CHECK(with_natives("local p = EEex_Malloc(8) local ok, e = pcall(EEex_Write8, p, -129) "
                       "EEex_Free(p) return e") == "arg #2 (-129) too small (min: -128)");
    CHECK(with_natives("local p = EEex_Malloc(8) local ok, e = pcall(EEex_WriteU8, p, 256) "
                       "EEex_Free(p) return e") == "arg #2 (256) too large (max: 255)");
    CHECK(with_natives("local p = EEex_Malloc(8) local ok, e = pcall(EEex_WriteU16, p, -1) "
                       "EEex_Free(p) return e") == "arg #2 (-1) too small (min: 0)");
    CHECK(with_natives("local p = EEex_Malloc(8) local ok, e = pcall(EEex_WriteU32, p, 4294967296) "
                       "EEex_Free(p) return e") ==
          "arg #2 (4294967296) too large (max: 4294967295)");
    CHECK(with_natives("local p = EEex_Malloc(8) EEex_Write32(p, -2147483648) "
                       "local r = EEex_Read32(p) EEex_Free(p) return r") == "-2147483648");
}

void test_memory_strings() {
    CHECK(with_natives("local p = EEex_Malloc(16) EEex_WriteString(p, 'abc') "
                       "local r = EEex_ReadString(p) .. EEex_ReadU8(p + 3) EEex_Free(p) "
                       "return r") == "abc0");
    // WriteLString writes exactly `limit` bytes: text, then NUL padding; no terminator when full.
    CHECK(
        with_natives("local p = EEex_Malloc(8) EEex_Memset(p, 90, 8) EEex_WriteLString(p, 'ab', 5) "
                     "local r = EEex_ReadU8(p+1) .. ',' .. EEex_ReadU8(p+2) .. ',' .. "
                     "EEex_ReadU8(p+4) .. ',' .. EEex_ReadU8(p+5) EEex_Free(p) "
                     "return r") == "98,0,0,90");
    CHECK(with_natives(
              "local p = EEex_Malloc(8) EEex_Memset(p, 90, 8) EEex_WriteLString(p, 'abcdef', 3) "
              "local r = EEex_ReadU8(p+2) .. ',' .. EEex_ReadU8(p+3) EEex_Free(p) "
              "return r") == "99,90");
    // WriteStringAuto: a fresh block holding text + NUL.
    CHECK(with_natives("local p = EEex_WriteStringAuto('hello') local r = EEex_ReadString(p) .. "
                       "EEex_ReadU8(p + 5) EEex_Free(p) return r") == "hello0");
    CHECK(with_natives("local p = EEex_Malloc(8) local ok, e = pcall(EEex_WriteString, p, nil) "
                       "EEex_Free(p) return e")
              .find("string expected") != std::string::npos);
}

void test_memory_pointer_roundtrip_and_copy() {
    // WritePtr(a, ReadPtr(a)) leaves memory unchanged, and a stored pointer reads back equal.
    CHECK(with_natives("local a, b = EEex_Malloc(16), EEex_Malloc(16) EEex_WritePtr(a, b) "
                       "local r1 = EEex_ReadPtr(a) == b EEex_WritePtr(a, EEex_ReadPtr(a)) "
                       "local r2 = EEex_ReadPtr(a) == b EEex_Free(a) EEex_Free(b) "
                       "return tostring(r1) .. tostring(r2)") == "truetrue");
    CHECK(with_natives("local a, b = EEex_Malloc(8), EEex_Malloc(8) EEex_WriteU32(a, 123456) "
                       "EEex_Memcpy(b, a, 4) local r = EEex_ReadU32(b) EEex_Free(a) EEex_Free(b) "
                       "return r") == "123456");
    // Plain integers keep upstream's results through WritePtr/ReadPtr.
    CHECK(with_natives("local p = EEex_Malloc(8) EEex_WritePtr(p, 12345) local r = EEex_ReadPtr(p) "
                       "EEex_Free(p) return r") == "12345");
    CHECK(with_natives("local p = EEex_Malloc(8) EEex_WritePtr(p, -1) local r = EEex_ReadPtr(p) "
                       "EEex_Free(p) return r") == "-1");
    CHECK(with_natives("return EEex_Free(0) == nil and 'ok' or 'bad'") == "ok");  // free(NULL)
}

void test_memory_reads_do_not_learn_tags() {
    // Reading data shaped like tagged pointers does not change what Malloc can do, and a value
    // that merely looks like a pointer keeps upstream's exact number: 2^56 + 8192.
    CHECK(with_natives(
              "local p = EEex_Malloc(16) EEex_WriteU32(p, 8192) EEex_WriteU32(p + 4, 16777216) "
              "local v = EEex_Read64(p) local r = string.format('%.0f', v) .. ',' .. "
              "tostring(EEex_RShift(v, 56)) EEex_Free(p) return r") == "72057594037936128,1");
    CHECK(with_natives("local p = EEex_Malloc(16) local last = 0 for t = 1, 60 do "
                       "EEex_WriteU32(p, 4096 + t) EEex_WriteU32(p + 4, t * 16777216) "
                       "EEex_Read64(p) EEex_ReadPtr(p) end "
                       "local q = EEex_Malloc(8) local ok = q ~= 0 EEex_Free(q) EEex_Free(p) "
                       "return tostring(ok)") == "true");
}

void test_memory_refusals() {
    // A number that is not a pointer of ours, an address in page 0 and absurd sizes raise errors
    // instead of faulting (a pcall cannot catch a fault).
    CHECK(with_natives("local ok, e = pcall(EEex_Read8, 0) return e").find("null or invalid") !=
          std::string::npos);
    CHECK(with_natives("local ok, e = pcall(EEex_Read8, 8) return e").find("null or invalid") !=
          std::string::npos);
    CHECK(
        with_natives("local ok, e = pcall(EEex_Read8, 3 * 2^48) return e").find("not a pointer") !=
        std::string::npos);
    CHECK(with_natives("local ok, e = pcall(EEex_Read8) return e").find("null or invalid") !=
          std::string::npos);
    CHECK(with_natives("local p = EEex_Malloc(8) local ok, e = pcall(EEex_Memset, p, 0, -1) "
                       "EEex_Free(p) return e")
              .find("too large") != std::string::npos);
    CHECK(with_natives("return EEex_Malloc(2^62)") == "0");  // allocation failure -> 0, as upstream
}

}  // namespace

int main() {
    test_registers_and_leaves_the_stack_alone();
    test_get_microseconds_contract();
    test_bit_operations();
    test_to_dec_str();
    test_select_from_tables();
    test_print();
    test_second_clock_name();
    test_error_is_contained();
    test_memory_read_write_widths();
    test_memory_value_bounds_match_upstream();
    test_memory_strings();
    test_memory_pointer_roundtrip_and_copy();
    test_memory_reads_do_not_learn_tags();
    test_memory_refusals();
    test_refuses_unusable_input();
    return TEST_MAIN_RETURN();
}
