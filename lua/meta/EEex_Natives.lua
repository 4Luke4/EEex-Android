---@meta
-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- EEex_Natives.lua - LuaCATS declarations of the EEex functions that are implemented in C++
-- (src/lua_natives.cpp). This file is ONLY for editors and the Lua Language Server (`---@meta`
-- marks it as declarations): it lives in lua/meta/ on purpose, because only lua/*.lua is embedded
-- into libEEex.so and run, and running these empty bodies would overwrite the real functions.
-- Add an entry here whenever a function is added to `kNatives`.

--- Returns the number of microseconds that have elapsed since EEex's initialization (the start of
--- the module's init function), measured with a monotonic clock.
---@return integer microseconds
function EEex_Utility_GetMicroseconds() end
