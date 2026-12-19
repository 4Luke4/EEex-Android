-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- diff_sprite_selection.lua - differential test of our EEex_Sprite selection / portrait functions
-- and of the five deprecated EEex_GameObject_*Selected* names against upstream EEex's own
-- EEex_Sprite.lua, used as a read-only ORACLE (nothing of upstream is stored in this repo).
-- See docs/adr/0019.
--
-- Both files run in a sandbox over the same STUBBED engine objects that log every access in
-- order: the alias `EEex_EngineGlobal_CBaldurChitin`, `EngineGlobals.g_pBaldurChitin`, the game
-- object's `m_group` / `m_nCharacters` / `m_charactersPortrait`, the list head and every node's
-- `data` / `pNext`, the portrait array's `get(i)`, a stubbed `EEex_GameObject_Get` and a logging
-- `table.insert`. The compared trace therefore covers which fields are read, in which order, with
-- which arguments, which GLOBALS are called (a replaced global logs itself), and the result.
--
-- Scenarios: every public function over an empty list, one member and several members; early
-- stop with `true`, a non-boolean true value (`'x'`) and a false value; portrait indexes 0, 5, 6,
-- -1 and 2.5 (the stub forwards them untouched: the native `Array:get` is covered by
-- tests/test_lua_sprite.cpp); a replaced global for every call edge; the deprecated names after
-- the new name was replaced (they must keep the OLD function); a missing game object, a missing
-- alias (GetNumCharacters must still work, it uses EngineGlobals) and missing EngineGlobals.
--
-- Each scenario states its EXPECTED outcome ("ok" or "error") and both sides must match it, so
-- equality of two silently-failing runs cannot hide a scenario that tests nothing.
--
-- WHAT THIS DOES NOT PROVE: the engine side (offsets, real userdata, the native Array/long
-- semantics) is checked by tests/test_lua_sprite.cpp and on a device (ADR-0019).
--
-- USAGE (inside `nix develop`)
--   git clone https://github.com/Bubb13/EEex /path/to/upstream-checkout    # outside this repo
--   $EEEX_LUA52_ROOT/bin/lua tools/lua/diff_sprite_selection.lua \
--       /path/to/upstream-checkout/EEex/copy/EEex_scripts/EEex_Sprite.lua \
--       lua/EEex_Sprite.lua
-- Prints `runs=N mismatches=0` and exits 0 when both agree. Not part of CI (needs a checkout).

local upstreamPath, oursPath = arg[1], arg[2]

local dummy
dummy = setmetatable({}, { __index = function() return dummy end, __call = function() return dummy end })

--- Builds the stub engine of one scenario; every read is appended to `log`.
local function engine(scenario, log)
	local members = scenario.members or {}

	local function node(i)
		if i > #members then return nil end
		return setmetatable({}, { __index = function(_, k)
			log[#log + 1] = "node" .. i .. "." .. k
			if k == "data" then return members[i] end
			if k == "pNext" then return node(i + 1) end
		end })
	end

	local list = setmetatable({}, { __index = function(_, k)
		log[#log + 1] = "list." .. k
		if k == "m_pNodeHead" then return node(1) end
	end })
	local group = setmetatable({}, { __index = function(_, k)
		log[#log + 1] = "group." .. k
		if k == "m_memberList" then return list end
	end })
	local portraits = { get = function(_, i)
		log[#log + 1] = "portraits:get(" .. tostring(i) .. ")"
		return (scenario.portraits or {})[i] or 0
	end }
	local game = setmetatable({}, { __index = function(_, k)
		log[#log + 1] = "game." .. k
		if k == "m_group" then return group end
		if k == "m_charactersPortrait" then return portraits end
		if k == "m_nCharacters" then return scenario.count or 4 end
	end })
	return setmetatable({}, { __index = function(_, k)
		log[#log + 1] = "chitin." .. k
		if k == "m_pObjectGame" then
			if scenario.noGame then return nil end
			return game
		end
	end })
end

local function show(value)
	if type(value) == "table" then
		local parts = {}
		for i, v in ipairs(value) do parts[i] = tostring(v) end
		return "{" .. table.concat(parts, ",") .. "}"
	end
	return tostring(value)
end

local function trace(path, scenario)
	local log = {}
	-- Unknown names are permissive dummies (upstream's file touches many engine names at load
	-- time), EXCEPT the alias and EngineGlobals: a missing one must really be nil.
	local env = setmetatable({}, { __index = function(_, k)
		if k == "EEex_EngineGlobal_CBaldurChitin" or k == "EngineGlobals" then return nil end
		return dummy
	end })
	for _, name in ipairs({ "xpcall", "pcall", "debug", "tostring", "type", "select", "pairs", "ipairs",
	                        "error", "setmetatable", "string", "math" }) do
		rawset(env, name, _G[name])
	end
	-- A `table` whose insert logs, so the global call is observable.
	local tableLib = {}
	for k, v in pairs(table) do tableLib[k] = v end
	tableLib.insert = function(t, v)
		log[#log + 1] = "table.insert(" .. tostring(v) .. ")"
		return table.insert(t, v)
	end
	rawset(env, "table", tableLib)
	rawset(env, "EEex_GameObject_Get", function(id)
		log[#log + 1] = "Get(" .. tostring(id) .. ")"
		return "obj" .. tostring(id)
	end)
	local chitin = engine(scenario, log)
	if not scenario.noAlias then rawset(env, "EEex_EngineGlobal_CBaldurChitin", chitin) end
	if not scenario.noGlobals then
		rawset(env, "EngineGlobals", setmetatable({}, { __index = function(_, k)
			log[#log + 1] = "Globals." .. k
			if k == "g_pBaldurChitin" then return chitin end
		end }))
	end
	assert(loadfile(path, "t", env))()
	-- The file under test may not redefine Get; restore the stub regardless.
	rawset(env, "EEex_GameObject_Get", function(id)
		log[#log + 1] = "Get(" .. tostring(id) .. ")"
		return "obj" .. tostring(id)
	end)
	for name, result in pairs(scenario.replace or {}) do
		env[name] = function(...)
			-- A function argument is logged by type: its address differs between the two runs.
			local first = (...)
			log[#log + 1] = "replaced " .. name .. "(" ..
				(type(first) == "function" and "<function>" or tostring(first)) .. ")"
			if type(result) == "function" then return result(...) end
			return result
		end
	end

	local args = {}
	if scenario.callback then
		local calls = 0
		args[1] = function(v)
			calls = calls + 1
			log[#log + 1] = "callback(" .. tostring(v) .. ")"
			if calls == (scenario.stopAt or 2) then return scenario.stopWith end
		end
	elseif scenario.index ~= nil then
		args[1] = scenario.index
	end
	local ok, result = pcall(env[scenario.fn], table.unpack(args))
	if not ok then result = "<error>" end
	return table.concat(log, " | ") .. " => " .. tostring(ok) .. ":" .. show(result), ok
end

local scenarios = {}
local function add(s) scenarios[#scenarios + 1] = s end

local memberSets = {
	{ name = "empty", members = {} },
	{ name = "one", members = { 11 } },
	{ name = "three", members = { 11, 22, 33 } },
	{ name = "negative", members = { -5 } },
}
local plain = { "EEex_Sprite_GetSelectedID", "EEex_Sprite_GetSelected", "EEex_Sprite_GetAllSelectedIDs",
                "EEex_Sprite_GetAllSelected", "EEex_GameObject_GetSelectedID", "EEex_GameObject_GetSelected",
                "EEex_GameObject_GetAllSelectedIDs" }
local iterating = { "EEex_Sprite_IterateSelectedIDs", "EEex_Sprite_IterateSelected",
                    "EEex_GameObject_IterateSelectedIDs", "EEex_GameObject_IterateSelected" }

for _, set in ipairs(memberSets) do
	for _, fn in ipairs(plain) do
		add({ name = fn .. " " .. set.name, fn = fn, members = set.members })
	end
	for _, fn in ipairs(iterating) do
		-- stop values: a real `true`, a non-boolean true value, false and nil
		for _, stop in ipairs({ { "true", true }, { "x", "x" }, { "false", false }, { "nil", nil } }) do
			add({ name = fn .. " " .. set.name .. " stop " .. stop[1], fn = fn, members = set.members,
			      callback = true, stopWith = stop[2] })
		end
	end
end

-- Party size and portraits.
add({ name = "GetNumCharacters", fn = "EEex_Sprite_GetNumCharacters", count = 6 })
add({ name = "GetNumCharacters negative", fn = "EEex_Sprite_GetNumCharacters", count = -2 })
for _, index in ipairs({ 0, 1, 5, 6, 255, -1, 2.5 }) do
	local portraits = { [0] = 100, [1] = 101, [5] = 105 }
	add({ name = "GetInPortraitID " .. index, fn = "EEex_Sprite_GetInPortraitID", index = index, portraits = portraits })
	add({ name = "GetInPortrait " .. index, fn = "EEex_Sprite_GetInPortrait", index = index, portraits = portraits })
end

-- Replaced globals, one per call edge.
add({ name = "GetSelected, replaced GetSelectedID", fn = "EEex_Sprite_GetSelected", members = { 11 },
      replace = { EEex_Sprite_GetSelectedID = 77 } })
add({ name = "GetSelected, replaced Get", fn = "EEex_Sprite_GetSelected", members = { 11 },
      replace = { EEex_GameObject_Get = "mod" } })
add({ name = "IterateSelected, replaced IterateSelectedIDs", fn = "EEex_Sprite_IterateSelected", members = { 11, 22 },
      callback = true, stopWith = true,
      replace = { EEex_Sprite_IterateSelectedIDs = function(cb) cb(5) cb(6) end } })
add({ name = "IterateSelected, replaced Get", fn = "EEex_Sprite_IterateSelected", members = { 11, 22 },
      callback = true, stopWith = true, replace = { EEex_GameObject_Get = "mod" } })
add({ name = "GetAllSelectedIDs, replaced IterateSelectedIDs", fn = "EEex_Sprite_GetAllSelectedIDs",
      replace = { EEex_Sprite_IterateSelectedIDs = function(cb) cb(5) cb(6) end } })
add({ name = "GetAllSelected, replaced IterateSelected", fn = "EEex_Sprite_GetAllSelected",
      replace = { EEex_Sprite_IterateSelected = function(cb) cb("a") cb("b") end } })
add({ name = "GetInPortrait, replaced Get", fn = "EEex_Sprite_GetInPortrait", index = 1,
      portraits = { [1] = 101 }, replace = { EEex_GameObject_Get = "mod" } })

-- The deprecated names keep the function of load time, but the functions they hold still call
-- GLOBALS: replacing a global they call is seen, replacing the new name itself is not.
for _, pair in ipairs({
	{ "EEex_GameObject_GetSelectedID", "EEex_Sprite_GetSelectedID" },
	{ "EEex_GameObject_GetSelected", "EEex_Sprite_GetSelected" },
	{ "EEex_GameObject_GetAllSelectedIDs", "EEex_Sprite_GetAllSelectedIDs" },
}) do
	add({ name = pair[1] .. " after replacing " .. pair[2], fn = pair[1], members = { 11, 22 },
	      replace = { [pair[2]] = 999 } })
end
add({ name = "GetSelected alias after replacing GetSelectedID", fn = "EEex_GameObject_GetSelected",
      members = { 11 }, replace = { EEex_Sprite_GetSelectedID = 77 } })
add({ name = "IterateSelectedIDs alias after replacing the new name", fn = "EEex_GameObject_IterateSelectedIDs",
      members = { 11, 22 }, callback = true, stopWith = true,
      replace = { EEex_Sprite_IterateSelectedIDs = function() end } })

-- Missing objects: both sides must fail the same way (and GetNumCharacters must not need the alias).
for _, fn in ipairs({ "EEex_Sprite_GetSelectedID", "EEex_Sprite_GetSelected", "EEex_Sprite_GetAllSelectedIDs" }) do
	add({ name = fn .. " no game object", fn = fn, noGame = true, expect = "error" })
	add({ name = fn .. " no alias", fn = fn, noAlias = true, expect = "error" })
end
add({ name = "GetInPortraitID no game object", fn = "EEex_Sprite_GetInPortraitID", index = 0, noGame = true,
      expect = "error" })
add({ name = "GetInPortraitID no alias", fn = "EEex_Sprite_GetInPortraitID", index = 0, noAlias = true,
      expect = "error" })
add({ name = "GetNumCharacters no game object", fn = "EEex_Sprite_GetNumCharacters", noGame = true, expect = "error" })
add({ name = "GetNumCharacters no EngineGlobals", fn = "EEex_Sprite_GetNumCharacters", noGlobals = true,
      expect = "error" })
-- It uses EngineGlobals, so the missing ALIAS must not matter: this one must SUCCEED on both sides.
add({ name = "GetNumCharacters no alias still works", fn = "EEex_Sprite_GetNumCharacters", noAlias = true })

local runs, mismatches = 0, 0
for _, scenario in ipairs(scenarios) do
	local theirs, theirOk = trace(upstreamPath, scenario)
	local ours, ourOk = trace(oursPath, scenario)
	runs = runs + 1
	local expected = (scenario.expect or "ok") == "ok"
	if theirs ~= ours or theirOk ~= expected or ourOk ~= expected then
		mismatches = mismatches + 1
		print("MISMATCH " .. scenario.name)
		print("  upstream: " .. theirs)
		print("  ours:     " .. ours)
	end
end
print(string.format("runs=%d mismatches=%d", runs, mismatches))
os.exit(mismatches == 0 and 0 or 1)
