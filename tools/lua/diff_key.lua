-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- diff_key.lua - differential test of our EEex_Key functions against upstream EEex's own
-- EEex_Key.lua, used as a read-only ORACLE (nothing of upstream is stored in this repo). See
-- docs/adr/0022.
--
-- Both sides run in a sandbox over the same STUBBED engine. Random scripts (key presses, repeats,
-- releases, listeners that return true / false / nothing / raise, capture mode, queries, mouse
-- events) are replayed on both and must agree on:
--   * the value every hook call and every query returns,
--   * the order in which listeners and capture functions ran, and with which arguments,
--   * every call to the GLOBALS the functions use (`EEex_Utility_TryIgnore`, `EEex_Utility_Find`,
--     the SDL name functions and the deep copy): a replaced global logs itself, so the trace shows
--     which globals are called, with which arguments, in which order.
--
-- NOT COMPARED (ADR-0022): the order in which the event's own fields are read (an `SDL_Event` read
-- has no side effect on a real event), and the name of the deep-copy global: upstream calls
-- `EEex.DeepCopy`, ours `EEex_Utility_DeepCopy` (named difference N2). Both are routed to the same
-- logging stub that records "DeepCopy".
--
-- Each scenario is replayed from a seed; the run fails when ANY step differs.
--
-- USAGE (inside `nix develop`)
--   git clone https://github.com/Bubb13/EEex /path/to/upstream-checkout    # outside this repo
--   U=/path/to/upstream-checkout/EEex/copy/EEex_scripts
--   $EEEX_LUA52_ROOT/bin/lua tools/lua/diff_key.lua $U/EEex_Key.lua lua/EEex_Key.lua [seeds]
-- Prints `runs=N mismatches=0` and exits 0 when both agree. Not part of CI (needs a checkout).

local upstreamPath, oursPath = arg[1], arg[2]
local seedCount = tonumber(arg[3]) or 300

local KEYDOWN, KEYUP, MOUSEDOWN, MOUSEUP, OTHER = 0x300, 0x301, 0x401, 0x402, 0x200

--- A stand-in for an SDL event with the fields the functions read.
local function makeEvent(kind, sym, isRepeat, button)
	return {
		type = kind,
		key = { keysym = { sym = sym }, ["repeat"] = isRepeat and 1 or 0 },
		button = { button = button or 0 },
	}
end

local function realDeepCopy(value)
	if type(value) ~= "table" then return value end
	local copy = {}
	for k, v in next, value do copy[k] = realDeepCopy(v) end
	return copy
end

--- Builds a sandbox and loads one EEex_Key.lua into it. `isUpstream` only changes how the deep copy
--- is reached (upstream's `EEex.DeepCopy`, ours `EEex_Utility_DeepCopy`).
local function sandbox(path, log, isUpstream)
	local env = {}
	for _, name in ipairs({ "xpcall", "pcall", "tostring", "type", "select", "pairs", "ipairs", "next",
	                        "error", "setmetatable", "string", "math", "table", "bit32", "debug" }) do
		env[name] = _G[name]
	end
	env._G = env
	-- The stubs of the other EEex functions (their own behaviour is compared elsewhere).
	env.EEex_Utility_TryIgnore = function(func, ...)
		local parts = {}
		for i = 1, select("#", ...) do parts[i] = tostring((select(i, ...))) end
		log[#log + 1] = "TryIgnore(" .. table.concat(parts, ",") .. ")"
		local ok, result = pcall(func, ...)
		if ok then return result end
	end
	env.EEex_Utility_Find = function(iterable, element)
		log[#log + 1] = "Find(" .. tostring(element) .. ")"
		for i, v in ipairs(iterable) do
			if v == element then return i end
		end
	end
	local function deepCopy(t)
		log[#log + 1] = "DeepCopy"
		return realDeepCopy(t)
	end
	if isUpstream then env.EEex = { DeepCopy = deepCopy } else env.EEex_Utility_DeepCopy = deepCopy end
	env.EngineGlobals = {
		SDL_GetKeyFromName = function(name) log[#log + 1] = "FromName(" .. tostring(name) .. ")" return #tostring(name) end,
		SDL_GetKeyName = function(key) log[#log + 1] = "KeyName(" .. tostring(key) .. ")" return "k" .. tostring(key) end,
	}
	-- Upstream relies on this table existing (the engine bindings define it); ours also defines it.
	env.SDL_EventType = { SDL_KEYDOWN = KEYDOWN, SDL_KEYUP = KEYUP, SDL_MOUSEBUTTONDOWN = MOUSEDOWN,
	                      SDL_MOUSEBUTTONUP = MOUSEUP }
	local file = assert(io.open(path, "rb"))
	local text = file:read("*a")
	file:close()
	local chunk = assert(load(text, "@" .. path, "t", env))
	chunk()
	return env
end

--- A listener's behaviour as data, so both sides get the same function.
local function makeBehaviour(log, id, behaviour)
	return function(...)
		local parts = {}
		for i = 1, select("#", ...) do parts[i] = tostring((select(i, ...))) end
		log[#log + 1] = "L" .. id .. "(" .. table.concat(parts, ",") .. ")"
		if behaviour == "true" then return true
		elseif behaviour == "false" then return false
		elseif behaviour == "error" then error("listener " .. id)
		elseif behaviour == "one" then return 1
		end -- "nil": no value
	end
end

local function show(value)
	if type(value) == "table" then
		local parts = {}
		for i, v in ipairs(value) do parts[i] = tostring(v) end
		return "{" .. table.concat(parts, ",") .. "}"
	end
	return tostring(value)
end

--- Draws the random script of one seed: a list of plain-data steps.
local function script(seed)
	math.randomseed(seed)
	local behaviours = { "true", "false", "error", "nil", "one" }
	local steps = {}
	for _ = 1, 45 do
		local roll = math.random(1, 100)
		local key = math.random(1, 4)
		if roll <= 22 then
			steps[#steps + 1] = { "down", key, math.random(1, 4) == 1 }
		elseif roll <= 40 then
			steps[#steps + 1] = { "up", key }
		elseif roll <= 52 then
			steps[#steps + 1] = { "addPressed", behaviours[math.random(1, #behaviours)], math.random(1, 2) == 1 }
		elseif roll <= 60 then
			steps[#steps + 1] = { "addReleased", behaviours[math.random(1, #behaviours)] }
		elseif roll <= 66 then
			steps[#steps + 1] = { "capture", behaviours[math.random(1, #behaviours)] }
		elseif roll <= 72 then
			steps[#steps + 1] = { "exitCapture" }
		elseif roll <= 80 then
			steps[#steps + 1] = { "query", key }
		elseif roll <= 85 then
			steps[#steps + 1] = { "names", key }
		elseif roll <= 90 then
			steps[#steps + 1] = { "mouseUp", math.random(1, 3), math.random(1, 2) == 1 }
		elseif roll <= 94 then
			steps[#steps + 1] = { "other" }
		else
			steps[#steps + 1] = { "nestedAdd", key }
		end
	end
	return steps
end

--- Replays a script on one side and returns one observation line per step: the step's result and
--- the calls it caused. The stubs write into ONE shared log table that is cleared in place at the
--- start of every step, so each line holds only that step's calls.
local function run(path, steps, isUpstream)
	local shared = {}
	local env = sandbox(path, shared, isUpstream)
	local out, nextId = {}, 0
	local function clear() for i = #shared, 1, -1 do shared[i] = nil end end
	local function behaviour(id, how) return makeBehaviour(shared, id, how) end
	for index, step in ipairs(steps) do
		clear()
		local kind, result = step[1], nil
		if kind == "down" then
			result = env.EEex_Key_Hook_AfterEventsPoll(makeEvent(KEYDOWN, step[2], step[3]))
		elseif kind == "up" then
			result = env.EEex_Key_Hook_AfterEventsPoll(makeEvent(KEYUP, step[2], false))
		elseif kind == "addPressed" then
			nextId = nextId + 1
			env.EEex_Key_AddPressedListener(behaviour(nextId, step[2]), step[3])
		elseif kind == "addReleased" then
			nextId = nextId + 1
			env.EEex_Key_AddReleasedListener(behaviour(nextId, step[2]))
		elseif kind == "capture" then
			nextId = nextId + 1
			env.EEex_Key_EnterCaptureMode(behaviour(nextId, step[2]))
		elseif kind == "exitCapture" then
			env.EEex_Key_ExitCaptureMode()
		elseif kind == "query" then
			result = show(env.EEex_Key_IsDown(step[2])) .. "|" .. show(env.EEex_Key_GetPressedCount()) .. "|" ..
				show(env.EEex_Key_GetPressedStack())
		elseif kind == "names" then
			result = tostring(env.EEex_Key_GetFromName("n" .. step[2])) .. "|" .. tostring(env.EEex_Key_GetName(step[2]))
		elseif kind == "mouseUp" then
			env.EEex_Fix_Private_IgnoreLButtonUp = step[3]
			result = tostring((env.EEex_Key_Hook_AfterEventsPoll(makeEvent(MOUSEUP, 0, false, step[2])))) .. "|" ..
				tostring(env.EEex_Fix_Private_IgnoreLButtonUp)
		elseif kind == "other" then
			result = env.EEex_Key_Hook_AfterEventsPoll(makeEvent(OTHER, 0, false))
		elseif kind == "nestedAdd" then
			nextId = nextId + 1
			local id, done = nextId, false
			env.EEex_Key_AddPressedListener(function()
				shared[#shared + 1] = "N" .. id
				if not done then
					done = true
					nextId = nextId + 1
					env.EEex_Key_AddPressedListener(behaviour(nextId, "nil"), true)
				end
			end, true)
		end
		out[#out + 1] = index .. ":" .. kind .. "=" .. tostring(result) .. " log=" .. table.concat(shared, ";")
	end
	return out
end

local runs, mismatches = 0, 0
for seed = 1, seedCount do
	local steps = script(seed)
	local expected = run(upstreamPath, steps, true)
	local actual = run(oursPath, steps, false)
	runs = runs + 1
	for i = 1, math.max(#expected, #actual) do
		if expected[i] ~= actual[i] then
			mismatches = mismatches + 1
			print(("MISMATCH seed=%d step %d\n  upstream: %s\n  ours:     %s"):format(seed, i, tostring(expected[i]),
				tostring(actual[i])))
			break
		end
	end
end
print(("runs=%d mismatches=%d"):format(runs, mismatches))
os.exit(mismatches == 0 and 0 or 1)
