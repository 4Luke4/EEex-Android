-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- EEex_Variable.lua - reading and writing the engine's variable tables (ADR-0020).
--
-- WHAT A "VARIABLE HASH" IS
--   The engine keeps its GLOBAL variables (and the variables of each area and creature) in a
--   `CVariableHash`: a table of fixed-size `CVariable` records, each with a name of at most 32
--   characters, a 32-bit integer and a text value of at most 32 characters. Scripts in the game
--   (`SetGlobal`, `Global`, ...) use the same table, so what is written here is visible to them.
--
-- WHAT IS NATIVE
--   Finding and adding records calls the engine (`CVariableHash::FindKey` / `AddKey`), which needs
--   a temporary engine string; that lives in src/lua_gamestate.cpp and is reached through the
--   private table `EEex_Private_Variable`. The engine normalises names itself (spaces removed,
--   upper case), so lookups here are case-insensitive exactly like the game's own scripts.
--
-- The functions below also become METHODS of `CVariableHash` (`hash:getInt(name)`), the way
-- scripts written for EEex call them (`m_variables:getInt(...)`).
--
-- The private table with the two natives is captured into a local at load time and removed from
-- the globals: only the registry's public names stay visible to mods (lua/CLAUDE.md).
--
-- Behaviour: docs/adr/0020-game-state.md; pinned by tests/test_lua_gamestate.cpp.

local natives = EEex_Private_Variable
EEex_Private_Variable = nil

--- Looks up a variable by name in a variable table.
---@param variableHash userdata The `CVariableHash` to search.
---@param variableName string The name (the engine ignores case and spaces).
---@return userdata|nil variable The `CVariable` record, or nil when there is none.
function EEex_Variable_Find(variableHash, variableName)
	return natives.Find(variableHash, variableName)
end

--- Reads the integer of a variable.
---@param variableHash userdata The `CVariableHash` to search.
---@param variableName string The name of the variable.
---@return number value The stored integer, or 0 when the variable does not exist.
function EEex_Variable_GetInt(variableHash, variableName)
	local record = variableHash:find(variableName)
	if record == nil then
		return 0
	end
	return record.m_intValue
end

--- Reads the text of a variable.
---@param variableHash userdata The `CVariableHash` to search.
---@param variableName string The name of the variable.
---@return string value The stored text (at most 32 characters), or "" when the variable does not exist.
function EEex_Variable_GetString(variableHash, variableName)
	local record = variableHash:find(variableName)
	if record == nil then
		return ""
	end
	return record.m_stringValue:get()
end

--- Looks a variable up and, when it is missing, adds an empty one (integer 0, empty text) and
--- returns that. An empty name cannot be added, so the result is then nil.
---@param variableHash userdata The `CVariableHash` to search and extend.
---@param variableName string The name of the variable.
---@return userdata|nil variable The `CVariable` record.
function EEex_Variable_GetOrCreate(variableHash, variableName)
	return natives.GetOrCreate(variableHash, variableName)
end

--- Stores an integer in a variable, adding the variable first when it is missing.
---@param variableHash userdata The `CVariableHash` to change.
---@param variableName string The name of the variable.
---@param value number The integer to store.
function EEex_Variable_SetInt(variableHash, variableName, value)
	local record = variableHash:getOrCreate(variableName)
	record.m_intValue = value
end

--- Stores text in a variable, adding the variable first when it is missing. Only the first 32
--- characters are kept.
---@param variableHash userdata The `CVariableHash` to change.
---@param variableName string The name of the variable.
---@param value string The text to store.
function EEex_Variable_SetString(variableHash, variableName, value)
	local record = variableHash:getOrCreate(variableName)
	record.m_stringValue:set(value)
end

-- Attach the functions as methods where the engine type exists (a game build whose layouts are
-- known, ADR-0015); on any other build they stay callable with a table obtained elsewhere.
if CVariableHash ~= nil then
	CVariableHash.find = EEex_Variable_Find
	CVariableHash.getInt = EEex_Variable_GetInt
	CVariableHash.getString = EEex_Variable_GetString
	CVariableHash.getOrCreate = EEex_Variable_GetOrCreate
	CVariableHash.setInt = EEex_Variable_SetInt
	CVariableHash.setString = EEex_Variable_SetString
end
