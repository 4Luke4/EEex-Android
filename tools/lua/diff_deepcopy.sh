#!/usr/bin/env bash
# diff_deepcopy.sh - build upstream's native EEex.DeepCopy as a read-only ORACLE and compare our
# EEex_Utility_DeepCopy (lua/EEex_Utility.lua) with it on random inputs (tools/lua/diff_deepcopy.lua).
#
# WHY: the real function is native C++ (EEex::DeepCopyIndex in the InfinityLoader repository), so
# its behaviour cannot be compared by loading a Lua file. This script extracts that one function
# from your local checkout into a temporary directory at run time, compiles it against the dev
# shell's Lua 5.2 and deletes it again. NOTHING OF UPSTREAM IS STORED IN THIS REPOSITORY.
#
# Usage (inside `nix develop`):
#   tools/lua/diff_deepcopy.sh /path/to/InfinityLoader-checkout [seeds...]     # default seeds: 1 2 3
set -euo pipefail

checkout=${1:?usage: diff_deepcopy.sh /path/to/InfinityLoader-checkout [seeds...]}
shift
seeds=("$@")
if [[ ${#seeds[@]} -eq 0 ]]; then seeds=(1 2 3); fi
: "${EEEX_LUA52_ROOT:?EEEX_LUA52_ROOT is not set - run this inside 'nix develop'}"
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
source_file="$checkout/EEex-Core-Shared-Files/source/EEex.cpp"
if [[ ! -f "$source_file" ]]; then
  echo "::error title=Upstream source not found::$source_file does not exist (pass the InfinityLoader checkout)"
  exit 1
fi

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# The function runs from its signature line to the first line that is exactly "}".
awk '/^void EEex::DeepCopyIndex\(lua_State\* L, int tIndex\) \{/{on=1} on{print} on&&/^\}$/{exit}' "$source_file" > "$work/function.inc"
if [[ ! -s "$work/function.inc" ]]; then
  echo "::error title=Function not found::EEex::DeepCopyIndex is not in $source_file"
  exit 1
fi

cat > "$work/oracle.cpp" <<'CPP'
// Shim around the extracted upstream function: logging macros removed, Lua exposed as native_deepcopy().
extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}
#include <cstdio>
#define STUTTER_LOG_START(type, name)
#define STUTTER_LOG_END
struct EEex {
    static void DeepCopyIndex(lua_State* L, int tIndex);
};
#include "function.inc"

static int native_deepcopy(lua_State* L) {
    EEex::DeepCopyIndex(L, 1);
    return 1;  // the copy, or the argument itself for a non-table
}

int main(int argc, char** argv) {
    lua_State* L = luaL_newstate();
    luaL_openlibs(L);
    lua_pushcfunction(L, native_deepcopy);
    lua_setglobal(L, "native_deepcopy");
    lua_newtable(L);  // `arg`: the script's own arguments, as the stock lua interpreter provides them
    for (int i = 2; i < argc; ++i) {
        lua_pushstring(L, argv[i]);
        lua_rawseti(L, -2, i - 1);
    }
    lua_setglobal(L, "arg");
    if (argc < 2 || luaL_dofile(L, argv[1]) != 0) {
        std::fprintf(stderr, "%s\n", lua_tostring(L, -1));
        return 1;
    }
    return 0;
}
CPP

g++ -std=c++20 -O1 -I"$work" -I"$EEEX_LUA52_ROOT/include" "$work/oracle.cpp" \
  -L"$EEEX_LUA52_ROOT/lib" -llua -Wl,-rpath,"$EEEX_LUA52_ROOT/lib" -o "$work/oracle"

status=0
for seed in "${seeds[@]}"; do
  echo "seed $seed: $("$work/oracle" "$root/tools/lua/diff_deepcopy.lua" "$root/lua/EEex_Utility.lua" "$seed" | tail -1)" || status=1
done
exit $status
