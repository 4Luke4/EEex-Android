#!/usr/bin/env bash
# diff_memory.sh - build upstream's native memory functions (EEex_Malloc, Free, Memcpy, Memset,
# Read*/Write*, ReadString, WriteString, WriteLString, WriteStringAuto, ReadPointer, WritePointer)
# as read-only ORACLES and compare our implementations (src/lua_natives.cpp) with them on random
# and edge-case inputs (tools/lua/diff_memory.lua). Same method and same limits as diff_natives.sh:
# the function bodies are cut out of your local InfinityLoader checkout into a temporary directory
# at run time, compiled with -O2 together with OUR lua_natives.cpp against the dev shell's Lua 5.2,
# run, and deleted. NOTHING OF UPSTREAM IS STORED IN THIS REPOSITORY. x86-64 only (the CPU the
# upstream behaviour comes from).
#
# What it cannot show: tagged pointers (the host has none; tests/test_lua_ptr.cpp covers the codec)
# and what happens on a bad address (the oracle would crash too, so offsets stay inside a buffer
# owned by the harness).
#
# Usage (inside `nix develop`):
#   tools/lua/diff_memory.sh /path/to/InfinityLoader-checkout [seeds...]     # default seeds: 1 2 3
set -euo pipefail

checkout=${1:?usage: diff_memory.sh /path/to/InfinityLoader-checkout [seeds...]}
shift
seeds=("$@")
if [[ ${#seeds[@]} -eq 0 ]]; then seeds=(1 2 3); fi
: "${EEEX_LUA52_ROOT:?EEEX_LUA52_ROOT is not set - run this inside 'nix develop'}"
if [[ $(uname -m) != x86_64 ]]; then
  echo "::error title=Wrong CPU::the upstream oracle must run on x86-64 (found $(uname -m))"
  exit 1
fi
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
source_file="$checkout/InfinityLoaderDLL/source/InfinityLoaderDLL/infinity_loader_dll.cpp"
if [[ ! -f "$source_file" ]]; then
  echo "::error title=Upstream source not found::$source_file does not exist (pass the InfinityLoader checkout)"
  exit 1
fi

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# Each function runs from `static int <name>(lua_State* L) {` to the first line that is exactly "}".
names=(freeLua mallocLua memcpyLua memsetLua read8Lua read16Lua read32Lua read64Lua readPointerLua
  readStringLua readU8Lua readU16Lua readU32Lua readU64Lua write8Lua write32Lua writeU8Lua
  writeU16Lua writeU32Lua writePointerLua writeLStringLua writeStringLua writeStringAutoLua)
: > "$work/functions.inc"
for name in "${names[@]}"; do
  awk -v sig="static int ${name}(lua_State* L) {" '$0==sig{on=1} on{print} on&&/^\}$/{exit}' "$source_file" >> "$work/functions.inc"
  if ! grep -q "static int ${name}(" "$work/functions.inc"; then
    echo "::error title=Function not found::${name} is not in $source_file"
    exit 1
  fi
done

cat > "$work/oracle.cpp" <<'CPP'
// Shim around the extracted upstream functions: the Windows integer type names, the allocator
// pointers and the argument-bounds macro. The bounds helper keeps C++'s own comparison rules on
// purpose (signed value against an unsigned limit converts the value to unsigned): that is what
// the original helper's templated comparisons do, and it is why a negative size is not an error.
extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

#include "lua_natives.h"

static_assert(static_cast<char>(-1) < 0, "the __int8 shim assumes a signed char (x86-64 Linux)");
#define __int8 char
#define __int16 short
#define __int32 int
#define __int64 long long
static void* (*p_malloc)(size_t) = std::malloc;
static void (*p_free)(void*) = std::free;

#pragma GCC diagnostic ignored "-Wsign-compare"
template <typename T>
static bool boundsFail(lua_State* L, int argI, T& out) {
    const lua_Integer val = lua_tointeger(L, argI);
    if (val < (std::numeric_limits<T>::lowest)()) {
        char msg[96];
        std::snprintf(msg, sizeof msg, "arg #%d (%lld) too small (min: %lld)", argI,
                      (long long)val, (long long)(std::numeric_limits<T>::lowest)());
        luaL_error(L, "%s", msg);
        return true;
    }
    if (val > (std::numeric_limits<T>::max)()) {
        char msg[96];
        std::snprintf(msg, sizeof msg, "arg #%d (%lld) too large (max: %lld)", argI,
                      (long long)val, (long long)(std::numeric_limits<T>::max)());
        luaL_error(L, "%s", msg);
        return true;
    }
    out = static_cast<T>(val);
    return false;
}
#define castLuaIntArg(argI, typeName, funcSuffix, varName) \
    typeName varName;                                      \
    if (boundsFail<typeName>(L, argI, varName)) return 0;
#include "functions.inc"

// ---- harness helpers: one buffer owned by the test ----
static unsigned char g_buf[4096];
static int h_buf(lua_State* L) { lua_pushnumber(L, (double)(uintptr_t)g_buf); return 1; }
static int h_load(lua_State* L) {
    size_t n = 0;
    const char* s = lua_tolstring(L, 1, &n);
    std::memcpy(g_buf, s, n < sizeof g_buf ? n : sizeof g_buf);
    return 0;
}
static int h_dump(lua_State* L) { lua_pushlstring(L, (const char*)g_buf, sizeof g_buf); return 1; }
static int h_peek(lua_State* L) {
    lua_pushlstring(L, (const char*)(uintptr_t)lua_tointeger(L, 1), (size_t)lua_tointeger(L, 2));
    return 1;
}

int main(int argc, char** argv) {
    lua_State* L = luaL_newstate();
    luaL_openlibs(L);
    const struct { const char* name; lua_CFunction fn; } oracles[] = {
        {"up_Free", freeLua}, {"up_Malloc", mallocLua}, {"up_Memcpy", memcpyLua},
        {"up_Memset", memsetLua}, {"up_Read8", read8Lua}, {"up_Read16", read16Lua},
        {"up_Read32", read32Lua}, {"up_Read64", read64Lua}, {"up_ReadPointer", readPointerLua},
        {"up_ReadString", readStringLua}, {"up_ReadU8", readU8Lua}, {"up_ReadU16", readU16Lua},
        {"up_ReadU32", readU32Lua}, {"up_ReadU64", readU64Lua}, {"up_Write8", write8Lua},
        {"up_Write32", write32Lua}, {"up_WriteU8", writeU8Lua}, {"up_WriteU16", writeU16Lua},
        {"up_WriteU32", writeU32Lua}, {"up_WritePointer", writePointerLua},
        {"up_WriteLString", writeLStringLua}, {"up_WriteString", writeStringLua},
        {"up_WriteStringAuto", writeStringAutoLua}, {"H_buf", h_buf}, {"H_load", h_load},
        {"H_dump", h_dump}, {"H_peek", h_peek}};
    for (const auto& o : oracles) {
        lua_pushcfunction(L, o.fn);
        lua_setglobal(L, o.name);
    }
    eeex::lua::Api api;
    api.pushcclosure = &lua_pushcclosure; api.setglobal = &lua_setglobal;
    api.pushnumber = &lua_pushnumber; api.loadbufferx = &luaL_loadbufferx;
    api.pcallk = &lua_pcallk; api.tolstring = &lua_tolstring; api.gettop = &lua_gettop;
    api.settop = &lua_settop; api.tonumberx = &lua_tonumberx; api.pushstring = &lua_pushstring;
    api.type = &lua_type; api.rawgeti = &lua_rawgeti; api.checkstack = &lua_checkstack;
    api.error = &luaL_error;
    if (!eeex::lua::register_natives(api, L).ok) { std::fprintf(stderr, "registration failed\n"); return 1; }
    lua_newtable(L);
    for (int i = 2; i < argc; ++i) { lua_pushstring(L, argv[i]); lua_rawseti(L, -2, i - 1); }
    lua_setglobal(L, "arg");
    if (argc < 2 || luaL_dofile(L, argv[1]) != 0) {
        std::fprintf(stderr, "%s\n", lua_tostring(L, -1));
        return 1;
    }
    return 0;
}
CPP

g++ -std=c++20 -O2 -I"$work" -I"$root/src" -I"$EEEX_LUA52_ROOT/include" "$work/oracle.cpp" "$root/src/lua_natives.cpp" \
  -L"$EEEX_LUA52_ROOT/lib" -llua -Wl,-rpath,"$EEEX_LUA52_ROOT/lib" -o "$work/oracle"

status=0
for seed in "${seeds[@]}"; do
  echo "seed $seed: $("$work/oracle" "$root/tools/lua/diff_memory.lua" "$seed" | tail -1)" || status=1
done
exit "$status"
