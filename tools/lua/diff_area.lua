-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- diff_area.lua - differential test of our EEex_Area_GetVisible against upstream EEex's own
-- EEex_Area.lua, used as a read-only ORACLE (nothing of upstream is stored in this repo).
--
-- Both functions run over the same fake object graph built from plain Lua tables:
--   EngineGlobals.g_pBaldurChitin.m_pObjectGame.{m_visibleArea, m_gameAreas:get(i)}
-- with a recording proxy so that the ORDER of every field read and method call is compared too,
-- plus the result and the error text. Cases: every index 0..255 with a filled / empty slot, a
-- missing game object, a missing chitin object, a replaced global.
--
-- WHAT THIS DOES NOT PROVE: the userdata layer behind the real objects (offsets, `get` bounds)
-- is checked by tests/test_lua_area.cpp and on a device (ADR-0015); this test pins the Lua side.
--
-- USAGE (inside `nix develop`; Lua 5.2 comes from the dev shell)
--   git clone https://github.com/Bubb13/EEex /path/to/upstream-checkout    # outside this repo
--   git -C /path/to/upstream-checkout checkout <commit from api/eeex_api.json>
--   $EEEX_LUA52_ROOT/bin/lua tools/lua/diff_area.lua \
--       /path/to/upstream-checkout/EEex/copy/EEex_scripts/EEex_Area.lua lua/EEex_Area.lua
-- Prints `runs=N mismatches=0` and exits 0 when both agree. Not part of CI (needs a checkout).

local upstreamPath, oursPath = arg[1], arg[2]

-- Upstream's file defines many functions and touches engine types at load time (for example
-- `CGameArea.getNearestOpenPosition = ...`): any global we did not define is a permissive dummy.
local dummy
dummy = setmetatable({}, {
	__index = function() return dummy end,
	__call = function() return dummy end,
})

local function sandbox(path, globals)
	local env = setmetatable({}, {
		__index = function(_, key)
			local value = globals[key]
			if value ~= nil then return value end
			return dummy
		end,
	})
	assert(loadfile(path, "t", env))()
	return env
end

local function scenario(kind, index, log)
	local areas = {}
	for i = 0, 11 do areas[i] = { name = "area" .. i } end
	if kind == "emptySlot" then areas[index] = nil end
	local gameAreas = setmetatable({}, {
		__index = function(_, key)
			if key == "get" then
				return function(self, i)
					log[#log + 1] = "get(" .. tostring(i) .. ")"
					return areas[i] -- anything outside 0..11 is nil, like the engine's Array::get
				end
			end
		end,
	})
	local game = setmetatable({}, {
		__index = function(_, key)
			log[#log + 1] = "game." .. key
			if key == "m_visibleArea" then return index end
			if key == "m_gameAreas" then return gameAreas end
		end,
	})
	local chitin = setmetatable({}, {
		__index = function(_, key)
			log[#log + 1] = "chitin." .. key
			if key == "m_pObjectGame" and kind ~= "noGame" then return game end
		end,
	})
	local globals = setmetatable({}, {
		__index = function(_, key)
			log[#log + 1] = "EngineGlobals." .. key
			if key == "g_pBaldurChitin" and kind ~= "noChitin" then return chitin end
		end,
	})
	return globals, areas
end

local runs, mismatches = 0, 0
local function describe(ok, value, areas)
	if not ok then return "error: " .. tostring(value):gsub("^[^:]*:%d+: ", "") end
	if value == nil then return "nil" end
	for i = 0, 11 do
		if areas[i] == value then return "area" .. i end
	end
	return "other"
end

for _, kind in ipairs({ "filled", "emptySlot", "noGame", "noChitin" }) do
	for index = 0, 255 do
		local results = {}
		for which, path in ipairs({ upstreamPath, oursPath }) do
			local log = {}
			local globals, areas = scenario(kind, index, log)
			local env = sandbox(path, { EngineGlobals = globals })
			local ok, value = pcall(env.EEex_Area_GetVisible)
			results[which] = { text = describe(ok, value, areas), log = table.concat(log, ",") }
		end
		runs = runs + 1
		if results[1].text ~= results[2].text or results[1].log ~= results[2].log then
			mismatches = mismatches + 1
			print(("MISMATCH %s/%d: upstream %s [%s]  ours %s [%s]"):format(kind, index,
				results[1].text, results[1].log, results[2].text, results[2].log))
		end
	end
end

-- A mod that replaces the global `EngineGlobals` after loading is honoured by both.
for which, path in ipairs({ upstreamPath, oursPath }) do
	local log = {}
	local globals1 = scenario("filled", 3, log)
	local globals2 = scenario("filled", 4, log)
	local env = sandbox(path, { EngineGlobals = globals1 })
	rawset(env, "EngineGlobals", globals2)
	local ok, value = pcall(env.EEex_Area_GetVisible)
	runs = runs + 1
	if not ok or value == nil or value.name ~= "area4" then
		mismatches = mismatches + 1
		print(("MISMATCH replaced global (%s): ok=%s value=%s"):format(which == 1 and "upstream" or "ours", tostring(ok), tostring(value)))
	end
end

print(("runs=%d mismatches=%d"):format(runs, mismatches))
os.exit(mismatches == 0 and 0 or 1)
