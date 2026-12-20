// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_args.h - argument reading shared by the engine-backed natives (lua_gamestate.cpp,
// lua_resource.cpp).
//
// WHY THIS FILE EXISTS
//   Every native that takes a text or a number from a script must decide what to do with a wrong
//   argument. Upstream's bindings raise a Lua error with fixed wording (read from its code,
//   `tolua_function_tointeger<T>`, ADR-0020 decision 3), and mods can observe that wording, so all
//   natives must agree on it. Keeping the rules in ONE place guarantees they do.
//
// LUA ERRORS AND C++ OBJECTS
//   `Api::error` leaves the calling C function with a `longjmp`, which skips destructors. Callers
//   therefore validate every argument BEFORE they create an object that needs cleaning up.
//   Each function returns after raising only in the sense of "returns a failure value": in real
//   use the `longjmp` never returns; the host tests' Lua is built so that it does not either.
#pragma once

#include <cstdint>

#include "lua_api.h"
#include "lua_arith.h"
#include "lua_userdata.h"

namespace eeex::lua::args {

inline constexpr int kTypeBoolean = 1;  ///< LUA_TBOOLEAN
inline constexpr int kTypeNumber = 3;   ///< LUA_TNUMBER
inline constexpr int kTypeString = 4;   ///< LUA_TSTRING

/// The text of argument `index` for function `function`: a string, or a number (Lua converts it,
/// like `lua_tolstring`); anything else raises. Returns nullptr after raising.
inline const char* text_argument(const Api& api, lua_State* L, int index, const char* function) {
    const int tag = api.type(L, index);
    if (tag != kTypeString && tag != kTypeNumber) {
        api.error(L, "bad argument #%d to '%s' (string expected, got %s)", index, function,
                  api.typename_of(L, tag));
        return nullptr;
    }
    return api.tolstring(L, index, nullptr);
}

/// Reads argument `index` as an integer in [`min`, `max`] with the rules and messages of upstream's
/// `tolua_function_tointeger<T>` (read in InfinityLoader's `lua_bindings_core_api.h`): a missing
/// argument raises; a boolean is 0/1; a number is converted like `lua_tointeger`, a NEGATIVE one
/// is first wrapped to the type's width when the type is UNSIGNED (a script may pass -1 for 255),
/// and the result must fit; anything else raises. The argument number in a message is the Lua
/// stack index (so the first argument after `self` is #2). Returns false after raising.
inline bool integer_argument(const Api& api, lua_State* L, int index, const char* function,
                             std::int64_t min, std::int64_t max, bool is_unsigned,
                             std::int64_t& out) {
    if (api.gettop(L) < index) {
        api.error(L,
                  "integer argument #%d missing in function '%s'; 'number' or 'boolean' "
                  "expected.",
                  index, function);
        return false;
    }
    const int tag = api.type(L, index);
    if (tag == kTypeBoolean) {
        out = api.toboolean(L, index) != 0 ? 1 : 0;
        return true;
    }
    if (tag != kTypeNumber) {
        api.error(L,
                  "invalid type '%s' for integer argument #%d in function '%s'; 'number' or "
                  "'boolean' expected.",
                  api.typename_of(L, tag), index, function);
        return false;
    }
    std::int64_t value = arith::to_int64(api.tonumberx(L, index, nullptr));
    if (is_unsigned && value < 0) {
        value = static_cast<std::int64_t>(static_cast<std::uint64_t>(value) &
                                          static_cast<std::uint64_t>(max));
    }
    if (value < min || value > max) {
        char text[24];
        char low[24];
        char high[24];
        arith::to_decimal(value, text);
        arith::to_decimal(min, low);
        arith::to_decimal(max, high);
        api.error(L,
                  "invalid integer '%s' for integer argument #%d in function '%s'; "
                  "'[%s-%s]' expected.",
                  text, index, function, low, high);
        return false;
    }
    out = value;
    return true;
}

/// The object address of the userdata at argument 1, or a Lua error in upstream's words.
inline void* self_argument(const Api& api, lua_State* L, const char* function) {
    void* self = userdata::box_address(L, 1);
    if (self == nullptr) {
        api.error(L, "invalid 'self' in calling function '%s'", function);
    }
    return self;
}

}  // namespace eeex::lua::args
