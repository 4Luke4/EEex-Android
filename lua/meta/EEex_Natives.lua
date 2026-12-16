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

--- Same clock as `EEex_Utility_GetMicroseconds`, under the name upstream also exports. The origin
--- is the start of this module's initialization, not of the loader's (a few milliseconds apart).
---@return integer microseconds
function EEex_GetMicroseconds() end

--- Bitwise AND of two numbers, each truncated to a 64-bit integer (values that do not fit become
--- -2^63, as on x86-64). Lua 5.2 numbers are doubles, so results beyond 2^53 are rounded.
---@param a integer
---@param b integer
---@return integer result
function EEex_BAnd(a, b) end

--- Bitwise OR; see `EEex_BAnd` for the number rules.
---@param a integer
---@param b integer
---@return integer result
function EEex_BOr(a, b) end

--- Bitwise NOT (all 64 bits inverted: `EEex_BNot(0)` is -1).
---@param a integer
---@return integer result
function EEex_BNot(a) end

--- Shifts left; only the low 6 bits of `count` are used (64 acts like 0).
---@param a integer
---@param count integer
---@return integer result
function EEex_LShift(a, count) end

--- Logical shift right (zero-filling, so a negative `a` becomes a large positive number); only
--- the low 6 bits of `count` are used.
---@param a integer
---@param count integer
---@return integer result
function EEex_RShift(a, count) end

--- Formats a number, truncated to a 64-bit integer, as a signed decimal string.
---@param value integer
---@return string text
function EEex_ToDecStr(value) end

--- Returns, in order, values taken from one or more tables. Arguments come in triples
--- `start, length, table`; `length` -1 means "up to the first nil". Errors when the number of
--- values would exceed the Lua stack.
---@param ... any triples of start (number), length (number), table
---@return any ... the selected values
function EEex_SelectFromTables(...) end

--- Writes `text` to the diagnostic log (Android log, tag `EEex`). Upstream's callers end their text with their own newline; none is added.
---@param text string
function EEex_Print(text) end
