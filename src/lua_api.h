// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_api.h - the part of the Lua 5.2 C API that the EEex bridge calls, as a table of function
// pointers.
//
// WHY A TABLE OF POINTERS AND NOT `#include <lua.h>`?
//   * libEEex.so must NEVER contain a Lua of its own. The game already embeds Lua 5.2.4 and
//     exports its C API (InfinityLoader-Android ADR-0008); a second copy would be a second VM
//     that does not understand the game's `lua_State`. So on the device every pointer below is the
//     address of the ENGINE's exported function, resolved by name through the loader.
//   * The same code must also run in the host unit tests. There the pointers are filled from a real
//     Lua 5.2 library (nixpkgs `lua5_2`, which is 5.2.4 like the engine). Because the bridge only
//     ever talks to Lua through this table, the code the tests execute is the code that ships.
//
// SIGNATURES come from the official Lua 5.2 reference manual (section 4, "The Application
// Program Interface"). The two numeric types are NOT assumed: InfinityLoader-Android ADR-0010
// proved from the game libraries that on arm64 `lua_Number` is a `double` (the value travels in
// the floating-point register d0 and is stored as a double). `lua_Integer` is deliberately absent
// from this table until it is needed and proven for the ABI in question.
#pragma once

#include <cstddef>

// `lua_State` is opaque to us. Declaring it as a global `struct` makes this header compatible
// with the real <lua.h> (which has `typedef struct lua_State lua_State;`) when both are included.
struct lua_State;

namespace eeex::lua {

/// `int (*lua_CFunction)(lua_State*)`: a native function callable from Lua. It returns the number
/// of results it pushed (Lua manual, section 4.6).
using CFunction = int (*)(lua_State* L);

/// The engine functions the bridge needs. Every member must be non-null before the table is used
/// (see `complete()`); the device installer resolves all of them before it changes any code.
struct Api {
    /// void lua_pushcclosure(lua_State* L, lua_CFunction fn, int n)  -- manual 4.7
    void (*pushcclosure)(lua_State* L, CFunction fn, int n) = nullptr;
    /// void lua_setglobal(lua_State* L, const char* name): pops a value, stores it as a global.
    void (*setglobal)(lua_State* L, const char* name) = nullptr;
    /// void lua_pushnumber(lua_State* L, lua_Number n), with lua_Number == double (ADR-0010).
    void (*pushnumber)(lua_State* L, double n) = nullptr;
    /// int luaL_loadbufferx(L, buff, sz, name, mode): compiles a chunk without running it and
    /// pushes it (or an error message); returns a Lua status (0 = LUA_OK). `mode` "t" accepts text
    /// only, which refuses precompiled binary chunks (an unsafe surface in Lua 5.2).
    int (*loadbufferx)(lua_State* L, const char* buff, std::size_t sz, const char* name,
                       const char* mode) = nullptr;
    /// int lua_pcallk(L, nargs, nresults, errfunc, ctx, k): protected call. In Lua 5.2 the macro
    /// `lua_pcall` expands to this with ctx = 0 and k = NULL; the engine exports only the "k" form.
    int (*pcallk)(lua_State* L, int nargs, int nresults, int errfunc, int ctx,
                  CFunction k) = nullptr;
    /// const char* lua_tolstring(lua_State* L, int index, size_t* len)
    const char* (*tolstring)(lua_State* L, int index, std::size_t* len) = nullptr;
    /// int lua_gettop(lua_State* L): number of values on the stack.
    int (*gettop)(lua_State* L) = nullptr;
    /// void lua_settop(lua_State* L, int index): sets the stack height (pops when lowering it).
    void (*settop)(lua_State* L, int index) = nullptr;

    /// True when every pointer is set.
    [[nodiscard]] bool complete() const noexcept {
        return pushcclosure != nullptr && setglobal != nullptr && pushnumber != nullptr &&
               loadbufferx != nullptr && pcallk != nullptr && tolstring != nullptr &&
               gettop != nullptr && settop != nullptr;
    }
};

}  // namespace eeex::lua
