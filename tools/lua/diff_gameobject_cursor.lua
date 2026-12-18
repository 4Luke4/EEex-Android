-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- diff_gameobject_cursor.lua - differential test of our EEex_GameObject_GetUnderCursor and
-- EEex_GameObject_GetUnderCursorID against upstream EEex's own EEex_GameObject.lua, used as a
-- read-only ORACLE (nothing of upstream is stored in this repo). See docs/adr/0018.
--
-- Both files run in a sandbox over the same STUBBED engine objects that log every access in order:
-- the alias `EEex_EngineGlobal_CBaldurChitin`, its `m_pObjectGame`, `m_visibleArea`,
-- `m_gameAreas:get(i)` and `m_iPicked`, plus a stubbed `EEex_GameObject_Get`. The compared trace
-- therefore covers which fields are read, in which order, with which arguments, and the result.
-- Scenarios: a picked object, nothing picked (-1), a negative id, an empty visible slot, a missing
-- game object, a missing alias, and mods that replace `EEex_GameObject_Get` or the ID function.
--
-- Each scenario also states its EXPECTED outcome ("ok" or "error") and both sides must match it,
-- so equality of two silently-passing runs cannot hide a scenario that tests nothing.
--
-- ERROR TEXTS differ only in the NAME of a local variable ("local 'curArea'" vs "local 'area'"):
-- for an error both sides must fail, and the trace up to the failure must be equal.
--
-- WHAT THIS DOES NOT PROVE: the engine side (offsets, real userdata) is checked by
-- tests/test_lua_gameobject.cpp and on a device (ADR-0018 lists what is not run yet).
--
-- USAGE (inside `nix develop`)
--   git clone https://github.com/Bubb13/EEex /path/to/upstream-checkout    # outside this repo
--   $EEEX_LUA52_ROOT/bin/lua tools/lua/diff_gameobject_cursor.lua \
--       /path/to/upstream-checkout/EEex/copy/EEex_scripts/EEex_GameObject.lua \
--       lua/EEex_GameObject.lua
-- Prints `runs=N mismatches=0` and exits 0 when both agree. Not part of CI (needs a checkout).

local upstreamPath, oursPath = arg[1], arg[2]

local dummy
dummy = setmetatable({}, { __index = function() return dummy end, __call = function() return dummy end })

--- Builds the stub engine of one scenario; every read is appended to `log`.
local function engine(scenario, log)
	local area = nil  -- `x and nil or y` would always give y: use an explicit branch
	if scenario.slot ~= "empty" then
		area = setmetatable({}, { __index = function(_, k)
			log[#log + 1] = "area." .. k
			if k == "m_iPicked" then return scenario.picked end
		end })
	end
	local areas = { get = function(_, i) log[#log + 1] = "areas:get(" .. tostring(i) .. ")" return area end }
	local game = setmetatable({}, { __index = function(_, k)
		log[#log + 1] = "game." .. k
		if k == "m_gameAreas" then return areas end
		if k == "m_visibleArea" then return 3 end
	end })
	return setmetatable({}, { __index = function(_, k)
		log[#log + 1] = "chitin." .. k
		if k == "m_pObjectGame" then
			if scenario.noGame then return nil end
			return game
		end
	end })
end

local function trace(path, scenario)
	local log = {}
	-- Unknown names are permissive dummies (upstream's file touches many engine names at load
	-- time), EXCEPT the alias: a missing alias must really be nil.
	local env = setmetatable({}, { __index = function(_, k)
		if k == "EEex_EngineGlobal_CBaldurChitin" then return nil end
		return dummy
	end })
	for _, name in ipairs({ "xpcall", "debug", "tostring", "type", "select", "pairs", "ipairs", "error" }) do
		rawset(env, name, _G[name])
	end
	rawset(env, "EEex_GameObject_Get", function(id) log[#log + 1] = "Get(" .. tostring(id) .. ")" return "obj" end)
	if not scenario.noAlias then rawset(env, "EEex_EngineGlobal_CBaldurChitin", engine(scenario, log)) end
	assert(loadfile(path, "t", env))()
	-- The file under test redefines Get? No: Get is defined in the same file, so re-stub afterwards.
	rawset(env, "EEex_GameObject_Get", function(id) log[#log + 1] = "Get(" .. tostring(id) .. ")" return "obj" end)
	if scenario.replaceId then
		env.EEex_GameObject_GetUnderCursorID = function() log[#log + 1] = "replacedID" return 5 end
	end
	local ok, result = pcall(env[scenario.fn])
	if not ok then result = "<error>" end
	return table.concat(log, " | ") .. " => " .. tostring(ok) .. ":" .. tostring(result), ok
end

local scenarios = {}
for _, fn in ipairs({ "EEex_GameObject_GetUnderCursor", "EEex_GameObject_GetUnderCursorID" }) do
	for _, picked in ipairs({ 134940682, 0, -1, -2 }) do
		scenarios[#scenarios + 1] = { name = fn .. " picked " .. picked, fn = fn, picked = picked }
	end
	scenarios[#scenarios + 1] = { name = fn .. " empty slot", fn = fn, slot = "empty", expect = "error" }
	scenarios[#scenarios + 1] = { name = fn .. " no game object", fn = fn, noGame = true, expect = "error" }
	scenarios[#scenarios + 1] = { name = fn .. " no alias", fn = fn, noAlias = true, expect = "error" }
	-- The ID function is replaced: upstream's GetUnderCursor walks the chain itself.
	scenarios[#scenarios + 1] = { name = fn .. " replaced ID function", fn = fn, picked = 9, replaceId = true }
end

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
