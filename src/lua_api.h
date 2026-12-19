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
// from this table: integers are read with tonumberx and converted by lua_arith.h, which defines
// the out-of-range behaviour instead of inheriting each CPU's.
#pragma once

#include <cstddef>

// `lua_State` is opaque to us. Declaring it as a global `struct` makes this header compatible
// with the real <lua.h> (which has `typedef struct lua_State lua_State;`) when both are included.
struct lua_State;

namespace eeex::lua {

/// Pseudo-index of the registry (Lua 5.2 `luaconf.h`: `-LUAI_MAXSTACK - 1000` with
/// `LUAI_MAXSTACK` = 1000000). InfinityLoader-Android ADR-0008 fact 9 shows the engine's
/// `lua_pushvalue` builds exactly this constant (arm64); the host tests run against the stock
/// library, which uses the same value.
inline constexpr int kRegistryIndex = -1001000;

/// Pseudo-index of upvalue `i` (1-based) of the running C closure (`lua_upvalueindex` macro).
constexpr int upvalue_index(int i) noexcept {
    return kRegistryIndex - i;
}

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
    /// lua_Number lua_tonumberx(L, index, int* isnum): converts a number or numeric string, else 0.
    /// With lua_Number == double (ADR-0010). Integers are never read through the engine: see
    /// lua_arith.h for why the double -> int64 step is done by this module.
    double (*tonumberx)(lua_State* L, int index, int* isnum) = nullptr;
    /// const char* lua_pushstring(L, s): pushes a copy of a NUL-terminated string.
    const char* (*pushstring)(lua_State* L, const char* s) = nullptr;
    /// int lua_type(L, index): LUA_TNONE (-1), LUA_TNIL (0), ... LUA_TNUMBER (3), LUA_TTABLE (5).
    int (*type)(lua_State* L, int index) = nullptr;
    /// void lua_rawgeti(L, index, int n): pushes t[n] without metamethods.
    void (*rawgeti)(lua_State* L, int index, int n) = nullptr;
    /// int lua_checkstack(L, int extra): makes room for `extra` more slots; 0 when impossible.
    int (*checkstack)(lua_State* L, int extra) = nullptr;
    /// int luaL_error(L, const char* fmt, ...): raises an error (does not return). Variadic; only
    /// ever called with "%s"/"%d" formats.
    int (*error)(lua_State* L, const char* fmt, ...) = nullptr;

    // ---- Added for the typed-userdata layer (ADR-0014). All are exported by the engine
    // (InfinityLoader-Android ADR-0008 fact 10) and have the signatures of the Lua 5.2 manual.
    /// void* lua_newuserdata(L, size_t size): pushes a new full userdata (a memory block owned by
    /// Lua) and returns its address.
    void* (*newuserdata)(lua_State* L, std::size_t size) = nullptr;
    /// void* lua_touserdata(L, index): the block of a full userdata, the pointer of a light
    /// userdata, else NULL.
    void* (*touserdata)(lua_State* L, int index) = nullptr;
    /// void lua_pushnil(L)
    void (*pushnil)(lua_State* L) = nullptr;
    /// void lua_pushlightuserdata(L, void* p): a bare pointer value (no metatable, no ownership).
    void (*pushlightuserdata)(lua_State* L, void* p) = nullptr;
    /// void lua_pushvalue(L, index): pushes a copy of the value at `index`.
    void (*pushvalue)(lua_State* L, int index) = nullptr;
    /// void lua_createtable(L, narr, nrec): pushes a new table with preallocated slots.
    void (*createtable)(lua_State* L, int narr, int nrec) = nullptr;
    /// void lua_setfield(L, index, const char* k): t[k] = (value on top); pops the value.
    void (*setfield)(lua_State* L, int index, const char* k) = nullptr;
    /// void lua_rawget(L, index): pops a key, pushes t[key] without metamethods.
    void (*rawget)(lua_State* L, int index) = nullptr;
    /// void lua_rawset(L, index): t[key] = value (key and value popped), no metamethods.
    void (*rawset)(lua_State* L, int index) = nullptr;
    /// void lua_rawgetp(L, index, const void* p): pushes t[lightuserdata(p)], no metamethods.
    void (*rawgetp)(lua_State* L, int index, const void* p) = nullptr;
    /// void lua_rawsetp(L, index, const void* p): t[lightuserdata(p)] = (value on top); pops it.
    void (*rawsetp)(lua_State* L, int index, const void* p) = nullptr;
    /// int lua_getmetatable(L, index): pushes the metatable and returns 1, or returns 0 and
    /// pushes nothing.
    int (*getmetatable)(lua_State* L, int index) = nullptr;
    /// int lua_setmetatable(L, index): pops a table (or nil) and makes it the metatable of the
    /// value at `index`.
    int (*setmetatable)(lua_State* L, int index) = nullptr;

    /// const char* lua_typename(L, int tag): the name of a type tag ("nil", "number", ...).
    const char* (*typename_of)(lua_State* L, int tag) = nullptr;
    /// int lua_toboolean(L, index): 0 for nil and false, 1 for every other value.
    int (*toboolean)(lua_State* L, int index) = nullptr;
    /// void lua_pushboolean(L, int b): pushes the boolean `b != 0` (ADR-0020: a function that
    /// returns a truth value must push a REAL boolean, since `0` is true in Lua).
    void (*pushboolean)(lua_State* L, int b) = nullptr;
    /// void lua_getglobal(L, const char* name): pushes `_G[name]` (ADR-0020: the natives that add
    /// methods to an already registered type table).
    void (*getglobal)(lua_State* L, const char* name) = nullptr;

    /// True when every pointer is set.
    [[nodiscard]] bool complete() const noexcept {
        return pushcclosure != nullptr && setglobal != nullptr && pushnumber != nullptr &&
               loadbufferx != nullptr && pcallk != nullptr && tolstring != nullptr &&
               gettop != nullptr && settop != nullptr && tonumberx != nullptr &&
               pushstring != nullptr && type != nullptr && rawgeti != nullptr &&
               checkstack != nullptr && error != nullptr && newuserdata != nullptr &&
               touserdata != nullptr && pushnil != nullptr && pushlightuserdata != nullptr &&
               pushvalue != nullptr && createtable != nullptr && setfield != nullptr &&
               rawget != nullptr && rawset != nullptr && rawgetp != nullptr && rawsetp != nullptr &&
               getmetatable != nullptr && setmetatable != nullptr && pushboolean != nullptr &&
               getglobal != nullptr;
    }
};

}  // namespace eeex::lua
