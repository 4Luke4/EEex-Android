#!/usr/bin/env bash
# diff_natives.sh - build upstream's native EEex_BAnd / BOr / BNot / LShift / RShift / ToDecStr /
# SelectFromTables as read-only ORACLES and compare our implementations (src/lua_natives.cpp) with
# them on random and edge-case inputs (tools/lua/diff_natives.lua).
#
# HOW: the upstream functions are plain C++ functions of the InfinityLoader repository. This script
# cuts exactly those function bodies out of your local checkout into a temporary directory at run
# time, compiles them (with -O2, like a release build) together with OUR lua_natives.cpp against the
# dev shell's Lua 5.2, runs the comparison and deletes everything. NOTHING OF UPSTREAM IS STORED IN
# THIS REPOSITORY. The oracle runs on the build machine's CPU (x86-64 expected: that is the CPU the
# upstream results were produced on); on another CPU the comparison of out-of-range values would be
# meaningless, so the script refuses to run elsewhere.
#
# Usage (inside `nix develop`):
#   tools/lua/diff_natives.sh /path/to/InfinityLoader-checkout [seeds...]     # default seeds: 1 2 3
set -euo pipefail

checkout=${1:?usage: diff_natives.sh /path/to/InfinityLoader-checkout [seeds...]}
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
: > "$work/functions.inc"
for name in bandLua borLua bnotLua lshiftLua rshiftLua toDecimalStringLua selectFromTablesLua; do
  awk -v sig="static int ${name}(lua_State* L) {" '$0==sig{on=1} on{print} on&&/^\}$/{exit}' "$source_file" >> "$work/functions.inc"
  if ! grep -q "static int ${name}(" "$work/functions.inc"; then
    echo "::error title=Function not found::${name} is not in $source_file"
    exit 1
  fi
done

cat > "$work/oracle.cpp" <<'CPP'
// Shim around the extracted upstream functions. Only the names they use are provided here:
// the unsigned integer type, the argument-bounds macro and the decimal formatter.
extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <type_traits>

#include "lua_natives.h"

typedef std::make_unsigned<lua_Integer>::type UnsignedLuaInt;
static std::string PtrDiffToDecStrA(ptrdiff_t v) { return std::to_string(v); }
// Bounds check as upstream's helper behaves: a value outside the target type is an error.
#define castLuaIntArg(argI, typeName, funcSuffix, varName)                               \
    typeName varName;                                                                    \
    {                                                                                    \
        const lua_Integer v_ = lua_tointeger(L, argI);                                   \
        if (v_ < (std::numeric_limits<typeName>::lowest)() ||                            \
            v_ > (std::numeric_limits<typeName>::max)()) {                               \
            luaL_error(L, "arg out of range");                                           \
            return 0;                                                                    \
        }                                                                                \
        varName = static_cast<typeName>(v_);                                             \
    }
#include "functions.inc"

static int ours_clock(lua_State*) { return 0; }

int main(int argc, char** argv) {
    lua_State* L = luaL_newstate();
    luaL_openlibs(L);
    const struct { const char* name; lua_CFunction fn; } oracles[] = {
        {"up_BAnd", bandLua}, {"up_BOr", borLua}, {"up_BNot", bnotLua}, {"up_LShift", lshiftLua},
        {"up_RShift", rshiftLua}, {"up_ToDecStr", toDecimalStringLua},
        {"up_SelectFromTables", selectFromTablesLua}};
    for (const auto& o : oracles) {
        lua_pushcfunction(L, o.fn);
        lua_setglobal(L, o.name);
    }
    (void)ours_clock;
    // OUR natives, registered through the same Api table as on the device.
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
  echo "seed $seed: $("$work/oracle" "$root/tools/lua/diff_natives.lua" "$seed" | tail -1)" || status=1
done
exit $status
