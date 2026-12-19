-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- diff_gamestate.lua - differential test of our EEex_GameState functions and of the Lua-level
-- EEex_Variable accessors (GetInt/GetString/SetInt/SetString) against upstream EEex's own
-- EEex_GameState.lua and EEex_Variable.lua, used as a read-only ORACLE (nothing of upstream is
-- stored in this repo). See docs/adr/0020.
--
-- Both sides run in a sandbox over the same STUBBED engine that logs every access in order: the
-- chain `EngineGlobals.g_pBaldurChitin` -> `m_pObjectGame` -> `m_variables` / `m_gameSave`, `m_pEngineWorld`,
-- the variable-hash methods, `popupActive`, and the GLOBAL helpers the functions call
-- (`EEex_Utility_Default`, `EEex_Utility_TryIgnore`, `EEex_Flags`, `EEex_BAnd`,
-- `EEex_GameState_GetInputMode`). A replaced global logs itself, so the trace shows which globals
-- are called, with which arguments, and in which order.
--
-- NOT COMPARED, BECAUSE THE IMPLEMENTATION DIFFERS BY DESIGN (ADR-0020):
--   * `EEex_Variable_Find` / `GetOrCreate`: upstream builds a stack `CString` through
--     `EEex_RunWithStackManager`; ours calls a native. Their engine side is covered by
--     tests/test_lua_gamestate.cpp and the device run.
--   * The trailing `EEex_Options_Private_OnAfterGameStateInitialized()` of
--     `EEex_GameState_LuaHook_OnInitialized`: upstream calls it, ours does not (the options module
--     does not exist yet). The stub logs it on both sides; the trace of upstream is compared WITHOUT
--     that one entry, and the scenario checks it is the only difference.
--
-- Each scenario states its EXPECTED outcome ("ok" or "error") and both sides must match it, so
-- two silently failing runs cannot hide a scenario that tests nothing.
--
-- USAGE (inside `nix develop`)
--   git clone https://github.com/Bubb13/EEex /path/to/upstream-checkout    # outside this repo
--   U=/path/to/upstream-checkout/EEex/copy/EEex_scripts
--   $EEEX_LUA52_ROOT/bin/lua tools/lua/diff_gamestate.lua \
--       $U/EEex_GameState.lua $U/EEex_Variable.lua lua/EEex_GameState.lua lua/EEex_Variable.lua
-- Prints `runs=N mismatches=0` and exits 0 when both agree. Not part of CI (needs a checkout).

local upstreamState, upstreamVariable, oursState, oursVariable = arg[1], arg[2], arg[3], arg[4]

--- A table that logs every field read as `<prefix>.<key>` and answers from `values`.
local function logged(log, prefix, values)
	return setmetatable({}, { __index = function(_, k)
		log[#log + 1] = prefix .. "." .. tostring(k)
		return values[k]
	end })
end

--- The stub engine of one scenario.
local function engine(scenario, log)
	local function recorder(name)
		return function(self, ...)
			local parts = {}
			for i = 1, select("#", ...) do parts[i] = tostring((select(i, ...))) end
			log[#log + 1] = name .. "(" .. table.concat(parts, ",") .. ")"
			return scenario.hashResult
		end
	end
	local variables = { getInt = recorder("getInt"), getString = recorder("getString"),
	                    setInt = recorder("setInt"), setString = recorder("setString") }
	local game = logged(log, "game", {
		m_variables = logged(log, "variables", variables),
		m_gameSave = setmetatable({ SetInputMode = recorder("SetInputMode") },
			{ __index = function(_, k)
				log[#log + 1] = "save." .. k
				if k == "m_inputMode" then return scenario.mode end
			end }),
	})
	local chitin = logged(log, "chitin", {
		m_pObjectGame = (not scenario.noGame) and game or nil,
		m_pEngineWorld = (not scenario.noWorld) and { TogglePauseGame = recorder("TogglePauseGame") } or nil,
	})
	return chitin
end

local function show(value)
	if type(value) == "table" then
		local parts = {}
		for i, v in ipairs(value) do parts[i] = tostring(v) end
		return "{" .. table.concat(parts, ",") .. "}"
	end
	return tostring(value)
end

local function trace(statePath, variablePath, scenario, isUpstream)
	local log = {}
	local env = setmetatable({}, { __index = function() return nil end })
	for _, name in ipairs({ "xpcall", "pcall", "debug", "tostring", "type", "select", "pairs", "ipairs",
	                        "error", "setmetatable", "string", "math", "table", "bit32" }) do
		rawset(env, name, _G[name])
	end
	local chitin = engine(scenario, log)
	rawset(env, "CVariableHash", {})
	rawset(env, "EngineGlobals", setmetatable({}, { __index = function(_, k)
		log[#log + 1] = "Globals." .. k
		if k == "g_pBaldurChitin" then return chitin end
		if k == "popupActive" then
			return function()
				log[#log + 1] = "popupActive()"
				return scenario.popup
			end
		end
	end }))
	-- The helper globals both files call; each logs itself so a replaced one is visible.
	rawset(env, "EEex_Utility_Default", function(value, default)
		log[#log + 1] = "Default(" .. tostring(value) .. "," .. tostring(default) .. ")"
		if value == nil then return default end
		return value
	end)
	rawset(env, "EEex_Utility_TryIgnore", function(func, ...)
		log[#log + 1] = "TryIgnore"
		pcall(func, ...)
	end)
	rawset(env, "EEex_Flags", function(flags)
		log[#log + 1] = "Flags(" .. table.concat(flags, ",") .. ")"
		local r = 0
		for _, f in ipairs(flags) do r = bit32.bor(r, f) end
		return r
	end)
	rawset(env, "EEex_BAnd", function(a, b)
		log[#log + 1] = "BAnd(" .. tostring(a) .. "," .. tostring(b) .. ")"
		return bit32.band(a, b)
	end)
	rawset(env, "EEex_Options_Private_OnAfterGameStateInitialized", function()
		log[#log + 1] = "OPTIONS"
	end)
	assert(loadfile(statePath, "t", env))()
	-- The variable file is only needed for its accessors. Upstream's one calls the native-backed
	-- `find` through RunWithStackManager at LOAD time only for assignments, which are harmless.
	rawset(env, "EEex_RunWithStackManager", function() error("not compared") end)
	assert(loadfile(variablePath, "t", env))()
	-- Reset what the state file defined, then re-point the stubs the loading may have replaced.
	for name, value in pairs(scenario.replace or {}) do
		env[name] = function(...)
			local first = (...)
			log[#log + 1] = "replaced " .. name .. "(" ..
				((type(first) == "function" or type(first) == "table") and "<" .. type(first) .. ">" or tostring(first)) .. ")"
			if type(value) == "function" then return value(...) end
			return value
		end
	end
	if scenario.setup then scenario.setup(env, log) end

	local ok, result
	if scenario.call then
		ok, result = pcall(scenario.call, env, log)
	else
		local args = scenario.args or {}
		ok, result = pcall(env[scenario.fn], table.unpack(args, 1, scenario.nargs or #args))
	end
	if not ok then result = "<error>" end
	local lines = {}
	for i, line in ipairs(log) do
		-- Upstream's options notification is the one named difference (see the header).
		if not (isUpstream and line == "OPTIONS") then lines[#lines + 1] = line end
	end
	return table.concat(lines, " | ") .. " => " .. tostring(ok) .. ":" .. show(result), ok
end

local scenarios = {}
local function add(s) scenarios[#scenarios + 1] = s end

-- ---- Variables through the chain ------------------------------------------------------------
for _, fn in ipairs({ "EEex_GameState_GetGlobalInt", "EEex_GameState_GetGlobalString" }) do
	add({ name = fn, fn = fn, args = { "MYVAR" }, hashResult = 7 })
	add({ name = fn .. " no game", fn = fn, args = { "MYVAR" }, noGame = true, expect = "error" })
	add({ name = fn .. " no name", fn = fn, args = {}, hashResult = 0 })
end
for _, fn in ipairs({ "EEex_GameState_SetGlobalInt", "EEex_GameState_SetGlobalString" }) do
	add({ name = fn, fn = fn, args = { "MYVAR", 5 } })
	add({ name = fn .. " no game", fn = fn, args = { "MYVAR", 5 }, noGame = true, expect = "error" })
end

-- ---- Input mode ------------------------------------------------------------------------------
add({ name = "GetInputMode", fn = "EEex_GameState_GetInputMode", mode = 4294967295 })
add({ name = "GetInputMode no game", fn = "EEex_GameState_GetInputMode", noGame = true, expect = "error" })
add({ name = "SetInputMode", fn = "EEex_GameState_SetInputMode", args = { 0x1016E } })
add({ name = "SetInputMode no game", fn = "EEex_GameState_SetInputMode", args = { 1 }, noGame = true,
     expect = "error" })
for _, mode in ipairs({ 0xFFFFFFFF, 0x802, 0x1, 0x800, 0x182, 0x502, 0x1000, 0x1016E, 0x3016E, 0, 0x10000, 0x4000 }) do
	for _, popup in ipairs({ false, true }) do
		add({ name = string.format("WouldProcess mode=%x popup=%s", mode, tostring(popup)),
		      fn = "EEex_GameState_WouldWorldScreenProcessInput", mode = mode, popup = popup })
	end
end
add({ name = "WouldProcess no game", fn = "EEex_GameState_WouldWorldScreenProcessInput", noGame = true,
      popup = false, expect = "error" })
-- Replaced globals are honoured at every call edge.
add({ name = "WouldProcess replaced GetInputMode", fn = "EEex_GameState_WouldWorldScreenProcessInput",
      popup = false, mode = 0, replace = { EEex_GameState_GetInputMode = 0x800 } })
add({ name = "WouldProcess replaced Flags", fn = "EEex_GameState_WouldWorldScreenProcessInput",
      popup = false, mode = 0x1000, replace = { EEex_Flags = 0x1000 } })
add({ name = "WouldProcess replaced BAnd", fn = "EEex_GameState_WouldWorldScreenProcessInput",
      popup = false, mode = 0x800, replace = { EEex_BAnd = 0 } })

-- ---- Pause -----------------------------------------------------------------------------------
add({ name = "TogglePause defaults", fn = "EEex_GameState_TogglePause", args = {} })
add({ name = "TogglePause all false", fn = "EEex_GameState_TogglePause", args = { false, false, false, 0, false },
      nargs = 5 })
add({ name = "TogglePause explicit", fn = "EEex_GameState_TogglePause", args = { true, false, true, 5, false },
      nargs = 5 })
add({ name = "TogglePause nil visual", fn = "EEex_GameState_TogglePause", args = { false, nil, false, 2, true },
      nargs = 5 })
add({ name = "TogglePause false player", fn = "EEex_GameState_TogglePause", args = { true, true, nil, false, nil },
      nargs = 5 })
add({ name = "TogglePause no world", fn = "EEex_GameState_TogglePause", args = {}, noWorld = true, expect = "error" })
add({ name = "TogglePause replaced Default", fn = "EEex_GameState_TogglePause", args = {},
      replace = { EEex_Utility_Default = "D" } })

-- ---- Listeners -------------------------------------------------------------------------------
local function listenerScenario(name, add_fn, hook_fn)
	add({ name = name, call = function(env, log)
		-- Register three listeners (the middle one fails), run the matching hook, count the calls.
		local n = 0
		env[add_fn](function() n = n + 1 end)
		env[add_fn](function() error("boom") end)
		env[add_fn](function() n = n + 1 end)
		env[hook_fn]()
		log[#log + 1] = "ran=" .. n
		return n
	end })
end
listenerScenario("Destroyed", "EEex_GameState_AddDestroyedListener", "EEex_GameState_Hook_OnDestroyed")
listenerScenario("Shutdown", "EEex_GameState_AddShutdownListener", "EEex_GameState_Hook_OnBeforeShutdown")
listenerScenario("BeforeIncludes", "EEex_GameState_AddBeforeIncludesListener", "EEex_GameState_Hook_OnBeforeIncludes")
listenerScenario("AfterIncludes", "EEex_GameState_AddAfterIncludesListener", "EEex_GameState_Hook_OnAfterIncludes")
add({ name = "Initialized lifecycle", call = function(env)
	local order = {}
	env.EEex_GameState_AddInitializedListener(function() order[#order + 1] = "b" end)
	env.EEex_GameState_AddInitializedListener(function() error("boom") end)
	env.EEex_GameState_AddInitializedListener(function() order[#order + 1] = "c" end)
	env.EEex_GameState_LuaHook_OnInitialized()
	env.EEex_GameState_AddInitializedListener(function() order[#order + 1] = "d" end)  -- immediate now
	env.EEex_GameState_LuaHook_OnInitialized()  -- nothing left to repeat
	return table.concat(order)
end })
add({ name = "Hook replaced TryIgnore", call = function(env)
	env.EEex_GameState_AddDestroyedListener(function() end)
	env.EEex_Utility_TryIgnore = function() end  -- a replacement the hook must honour
	env.EEex_GameState_Hook_OnDestroyed()
end })

-- ---- Variable accessors (the Lua-level ones) ---------------------------------------------------
local function hashStub(log, found)
	return setmetatable({}, { __index = function(_, k)
		log[#log + 1] = "hash." .. k
		if k == "find" then
			return function(_, name)
				log[#log + 1] = "find(" .. tostring(name) .. ")"
				return found
			end
		end
		if k == "getOrCreate" then
			return function(_, name)
				log[#log + 1] = "getOrCreate(" .. tostring(name) .. ")"
				return found
			end
		end
	end })
end
local function record(log, intValue, text)
	local ud = setmetatable({ _int = intValue }, {
		__index = function(t, k)
			if k == "m_intValue" then log[#log + 1] = "record.m_intValue" return rawget(t, "_int") end
			if k == "m_stringValue" then
				log[#log + 1] = "record.m_stringValue"
				return { get = function() log[#log + 1] = "string:get()" return text end,
				         set = function(_, v) log[#log + 1] = "string:set(" .. tostring(v) .. ")" end }
			end
		end,
		__newindex = function(t, k, v) log[#log + 1] = "record." .. k .. "=" .. tostring(v) rawset(t, "_w", v) end,
	})
	return ud
end
for _, case in ipairs({ { "found", true }, { "missing", false } }) do
	local found = case[2]
	for _, fn in ipairs({ "EEex_Variable_GetInt", "EEex_Variable_GetString" }) do
		add({ name = fn .. " " .. case[1], call = function(env, log)
			return env[fn](hashStub(log, found and record(log, 12, "text") or nil), "Name")
		end })
	end
	for _, fn in ipairs({ "EEex_Variable_SetInt", "EEex_Variable_SetString" }) do
		add({ name = fn .. " " .. case[1], expect = found and "ok" or "error", call = function(env, log)
			return env[fn](hashStub(log, found and record(log, 0, "") or nil), "Name", 3)
		end })
	end
end

local runs, mismatches = 0, 0
for _, scenario in ipairs(scenarios) do
	scenario.expect = scenario.expect or "ok"
	local theirs, theirOk = trace(upstreamState, upstreamVariable, scenario, true)
	local ours, ourOk = trace(oursState, oursVariable, scenario, false)
	runs = runs + 1
	if theirs ~= ours then
		mismatches = mismatches + 1
		print("MISMATCH " .. scenario.name)
		print("  upstream: " .. theirs)
		print("  ours:     " .. ours)
	end
	local expected = scenario.expect == "ok"
	if (theirOk ~= expected or ourOk ~= expected) then
		mismatches = mismatches + 1
		print("UNEXPECTED OUTCOME " .. scenario.name .. " (upstream " .. tostring(theirOk) .. ", ours " .. tostring(ourOk) .. ")")
	end
end
print(string.format("runs=%d mismatches=%d", runs, mismatches))
os.exit(mismatches == 0 and 0 or 1)
