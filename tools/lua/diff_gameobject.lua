-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- diff_gameobject.lua - differential test of our EEex_GameObject_Get / CastUserType against
-- upstream EEex's own EEex_GameObject.lua, used as a read-only ORACLE (nothing of upstream is
-- stored in this repo).
--
-- Both files run in a sandbox over the same STUBBED natives (EEex_RunWithStack, EEex_PtrToUD,
-- CGameObjectArray.GetShare, EEex_CastUD, ...) that log every call in order, so the compared
-- trace covers: the arguments of every native, the order of the calls, the result, and the error
-- text. Scenarios: every CGameObjectType value, an unknown type byte, a missing object, an
-- invalid id, a failing GetShare and a replaced alias.
--
-- EXPECTED, NAMED DIFFERENCES (docs/adr/0017, decisions 1 and 2), neither counted as a mismatch:
--   * upstream writes the global `ptr`; ours does not (the oracle reports the leak and we assert
--     ours leaves no global behind);
--   * upstream falls back to a vtable lookup for an object whose type has no class; ours returns
--     the object uncast (scenario "unknownType" is therefore compared only up to that point).
--
-- WHAT THIS DOES NOT PROVE: the engine side (GetShare, offsets, the cast of real userdata) is
-- checked by tests/test_lua_gameobject.cpp and on a device (ADR-0017).
--
-- USAGE (inside `nix develop`)
--   git clone https://github.com/Bubb13/EEex /path/to/upstream-checkout    # outside this repo
--   git -C /path/to/upstream-checkout checkout <commit from api/eeex_api.json>
--   $EEEX_LUA52_ROOT/bin/lua tools/lua/diff_gameobject.lua \
--       /path/to/upstream-checkout/EEex/copy/EEex_scripts/EEex_GameObject.lua lua/EEex_GameObject.lua
-- Prints `runs=N mismatches=0` and exits 0 when both agree. Not part of CI (needs a checkout).

local upstreamPath, oursPath = arg[1], arg[2]

local TYPES = {
	NONE = 0, AIBASE = 1, SOUND = 16, CONTAINER = 17, SPAWNING = 32, DOOR = 33, STATIC = 48,
	SPRITE = 49, OBJECT_MARKER = 64, TRIGGER = 65, TILED_OBJECT = 81, TEMPORAL = 96, AREA_AI = 97,
	FIREBALL = 112, GAME_AI = 113,
}

local dummy
dummy = setmetatable({}, { __index = function() return dummy end, __call = function() return dummy end })

--- Builds one sandbox: the stubbed natives log into `log`; `scenario` decides what the engine says.
local function sandbox(path, scenario, log)
	local function show(v)
		if type(v) == "table" and v.__name then return v.__name end
		return tostring(v)
	end
	local env
	-- Anything not defined below is a permissive dummy (upstream's file touches many engine names
	-- at load time); the few real standard functions both files use are copied in.
	env = setmetatable({}, { __index = function() return dummy end })
	for _, name in ipairs({ "xpcall", "debug", "tostring", "type", "select", "pairs", "ipairs", "error" }) do
		rawset(env, name, _G[name])
	end
	rawset(env, "CGameObjectType", scenario.types or TYPES)
	rawset(env, "EEex_PointerSize", 8)
	rawset(env, "EEex_Malloc", function(n) log[#log + 1] = "Malloc(" .. tostring(n) .. ")" return 4096 end)
	rawset(env, "EEex_Free", function(p) log[#log + 1] = "Free(" .. tostring(p) .. ")" end)
	rawset(env, "EEex_Print", function(text) log[#log + 1] = "Print" end)
	-- The native upstream's Get is built on: swallows errors like the real one.
	rawset(env, "EEex_RunWithStack", function(size, fn)
		log[#log + 1] = "RunWithStack(" .. tostring(size) .. ")"
		local ok = xpcall(fn, debug.traceback, 4096)
		if not ok then log[#log + 1] = "swallowed" end
	end)
	rawset(env, "EEex_PtrToUD", function(mem, name)
		log[#log + 1] = "PtrToUD(" .. tostring(mem) .. "," .. name .. ")"
		local p = { __name = "ptr" }
		return setmetatable(p, { __index = function(_, k)
			if k == "reference" then log[#log + 1] = "ptr.reference" return scenario.object end
		end })
	end)
	rawset(env, "CGameObjectArray", { GetShare = function(id, ptr)
		log[#log + 1] = "GetShare(" .. tostring(id) .. ")"
		if scenario.failing then error("engine failure") end
	end })
	rawset(env, "EEex_CastUD", function(object, name)
		log[#log + 1] = "CastUD(" .. show(object) .. "," .. name .. ")"
		return { __name = "cast:" .. name }
	end)
	rawset(env, "EEex_ReadPtr", function() log[#log + 1] = "ReadPtr" return 0 end)
	rawset(env, "EEex_UDToPtr", function() log[#log + 1] = "UDToPtr" return 0 end)
	rawset(env, "EEex_Label", function() return {} end)
	assert(loadfile(path, "t", env))()
	return env
end

local function makeObject(typeValue)
	return setmetatable({ __name = "object" }, { __index = function(_, k)
		if k == "m_objectType" then return typeValue end
	end })
end

local scenarios = {}
for name, value in pairs(TYPES) do
	if value ~= 0 then scenarios[#scenarios + 1] = { name = "type " .. name, id = 7, object = makeObject(value) } end
end
-- A mod that replaces the enum table with a permutation of the values (global replacement).
local permuted = {}
for name, value in pairs(TYPES) do permuted[name] = value end
permuted.SPRITE, permuted.DOOR, permuted.TRIGGER = TYPES.DOOR, TYPES.TRIGGER, TYPES.SPRITE
for _, value in ipairs({ 33, 49, 65 }) do
	scenarios[#scenarios + 1] = { name = "permuted enum, type " .. value, id = 7, object = makeObject(value), types = permuted }
end
scenarios[#scenarios + 1] = { name = "invalid id", id = -1, object = nil }
scenarios[#scenarios + 1] = { name = "failing GetShare", id = 7, object = nil, failing = true }
scenarios[#scenarios + 1] = { name = "alias replaced", id = 7, object = makeObject(49), replaceAlias = true }
-- Not compared further than "ours returns it uncast": see the header.
local unknowns = {
	{ name = "unknown type byte", id = 7, object = makeObject(0x50) },
	{ name = "type NONE", id = 7, object = makeObject(0) },
}

local function trace(path, scenario)
	local log = {}
	local env = sandbox(path, scenario, log)
	if scenario.replaceAlias then
		env.EEex_GameObject_CastUT = function(o) log[#log + 1] = "replacedAlias" return "replaced" end
	end
	local before = {}
	for k in pairs(env) do before[k] = true end
	local ok, result = pcall(env.EEex_GameObject_Get, scenario.id)
	local shown = type(result) == "table" and result.__name or tostring(result)
	local leaked = {}
	for k in pairs(env) do if not before[k] then leaked[#leaked + 1] = k end end
	return table.concat(log, " | ") .. " => " .. tostring(ok) .. ":" .. shown, leaked
end

local runs, mismatches = 0, 0
for _, scenario in ipairs(scenarios) do
	local theirs, theirLeak = trace(upstreamPath, scenario)
	local ours, ourLeak = trace(oursPath, scenario)
	-- Named difference 1: upstream leaks `ptr`, ours must leak nothing.
	local expectedLeak = (#theirLeak == 1 and theirLeak[1] == "ptr")
	runs = runs + 1
	if theirs ~= ours or #ourLeak ~= 0 or not expectedLeak then
		mismatches = mismatches + 1
		print("MISMATCH " .. scenario.name)
		print("  upstream: " .. theirs .. " leaked=" .. table.concat(theirLeak, ","))
		print("  ours:     " .. ours .. " leaked=" .. table.concat(ourLeak, ","))
	end
end
-- Named difference 2: ours returns an object whose type has no class uncast.
for _, scenario in ipairs(unknowns) do
	local ours = trace(oursPath, scenario)
	runs = runs + 1
	if not ours:find("=> true:object", 1, true) then
		mismatches = mismatches + 1
		print("MISMATCH " .. scenario.name .. ": ours: " .. ours)
	end
end
print(string.format("runs=%d mismatches=%d", runs, mismatches))
os.exit(mismatches == 0 and 0 or 1)
