// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// real_api.h - the bridge's Api table filled from the REAL Lua 5.2 library linked into a test.
//
// The shipped module reaches Lua only through `eeex::lua::Api` (src/lua_api.h): on a device the
// pointers are the engine's exports, here they are the stock library's functions of the same
// names and signatures. Every host test shares this one table so that adding a function to the
// Api cannot be forgotten in one of them.
#pragma once

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include "lua_api.h"

namespace eeex_test {

inline eeex::lua::Api real_lua_api() {
    eeex::lua::Api api;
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
    api.newuserdata = &lua_newuserdata;
    api.touserdata = &lua_touserdata;
    api.pushnil = &lua_pushnil;
    api.pushlightuserdata = &lua_pushlightuserdata;
    api.pushvalue = &lua_pushvalue;
    api.createtable = &lua_createtable;
    api.setfield = &lua_setfield;
    api.rawget = &lua_rawget;
    api.rawset = &lua_rawset;
    api.rawgetp = &lua_rawgetp;
    api.rawsetp = &lua_rawsetp;
    api.getmetatable = &lua_getmetatable;
    api.setmetatable = &lua_setmetatable;
    api.typename_of = &lua_typename;
    api.toboolean = &lua_toboolean;
    api.pushboolean = &lua_pushboolean;
    api.getglobal = &lua_getglobal;
    return api;
}

}  // namespace eeex_test
