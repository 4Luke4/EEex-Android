-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- diff_freecptrlist.lua - differential test of our EEex_Utility_FreeCPtrList against upstream
-- EEex's own EEex_Utility.lua, used as a read-only ORACLE (nothing of upstream is stored here).
--
-- The function only talks to its argument and to the global `EEex_FreeUD`, so both
-- implementations run against recording stand-ins: a mock list whose `m_nCount`, `RemoveHead` and
-- `Destruct` log every access in order, and a recording `EEex_FreeUD`. For random lists (different
-- element counts, nil/false/number elements, a `RemoveHead` that does not lower the count a few
-- times, one that raises, a missing method, a negative count) the two runs must produce the same
-- ordered log of calls and field reads and the same result or error text.
--
-- USAGE (inside `nix develop`; Lua 5.2 comes from the dev shell)
--   git clone https://github.com/Bubb13/EEex /path/to/upstream-checkout    # outside this repo
--   git -C /path/to/upstream-checkout checkout <commit from api/eeex_api.json>
--   $EEEX_LUA52_ROOT/bin/lua tools/lua/diff_freecptrlist.lua \
--       /path/to/upstream-checkout/EEex/copy/EEex_scripts/EEex_Utility.lua lua/EEex_Utility.lua [seed]
-- Prints `runs=N mismatches=0` and exits 0 when both agree. Not part of CI (needs a checkout).

local upstreamPath, oursPath = arg[1], arg[2]
local log

local function sandbox(path)
	local env = setmetatable({}, { __index = _G })
	-- The only global the function calls besides its argument's methods.
	env.EEex_FreeUD = function(value)
		log[#log + 1] = "free:" .. (type(value) == "table" and value.id or tostring(value))
	end
	assert(loadfile(path, "t", env))()
	return env
end
local U, O = sandbox(upstreamPath), sandbox(oursPath)
math.randomseed(tonumber(arg[3]) or 4242)
local rnd = math.random

-- A list whose every field read and method call is logged, built from a plain description.
local function build(spec)
	local state = { count = spec.count, pulls = 0 }
	local list = { id = "LIST" }
	local methods = {}
	if not spec.noRemoveHead then
		methods.RemoveHead = function(self)
			log[#log + 1] = "RemoveHead(" .. (self == list and "list" or "?") .. ")"
			state.pulls = state.pulls + 1
			if spec.raiseAt == state.pulls then error("boom " .. state.pulls) end
			if not (spec.stuckAt and state.pulls >= spec.stuckAt) then
				state.count = state.count - 1
			end
			-- A guard so a "stuck" list cannot loop forever in the harness (both runs see it).
			if state.pulls > 12 then state.count = 0 end
			return spec.elements[state.pulls]
		end
	end
	if not spec.noDestruct then
		methods.Destruct = function(self)
			log[#log + 1] = "Destruct(" .. (self == list and "list" or "?") .. ")"
		end
	end
	return setmetatable(list, {
		__index = function(_, key)
			if key == "m_nCount" then
				log[#log + 1] = "read m_nCount"
				return state.count
			end
			log[#log + 1] = "read " .. tostring(key)
			return methods[key]
		end,
	})
end

local function randomSpec()
	local spec = { count = rnd(-2, 6), elements = {} }
	for i = 1, 14 do
		local pick = rnd(1, 5)
		spec.elements[i] = pick == 1 and nil or pick == 2 and false or pick == 3 and i or { id = "E" .. i }
	end
	if rnd(1, 8) == 1 then spec.stuckAt = rnd(1, 4) end
	if rnd(1, 8) == 1 then spec.raiseAt = rnd(1, 3) end
	spec.noRemoveHead = rnd(1, 12) == 1
	spec.noDestruct = rnd(1, 12) == 1
	return spec
end

local function run(env, spec)
	log = {}
	local results = table.pack(pcall(env.EEex_Utility_FreeCPtrList, build(spec)))
	return table.concat(log, "|") .. " => " .. tostring(results[1]) .. ":" .. tostring(results.n > 1 and results[2] or "")
end

local runs, mismatches = 0, 0
for _ = 1, 20000 do
	local spec = randomSpec()
	-- Element tables are shared by both runs (same ids), and the error text names the call site
	-- (line numbers differ between the files), so errors are reduced to "error:<message tail>".
	local a, b = run(U, spec), run(O, spec)
	local function normalize(text) return (text:gsub("[^|=>: ]*EEex_Utility%.lua:%d+: ", "")) end
	runs = runs + 1
	if normalize(a) ~= normalize(b) then
		mismatches = mismatches + 1
		if mismatches <= 5 then print("MISMATCH\n  upstream: " .. a .. "\n  ours:     " .. b) end
	end
end
-- Two argument errors outside the generator: a nil list and a list that is not a table.
for _, bad in ipairs({ { false }, { 5 } }) do
	log = {}
	local a = select(2, pcall(U.EEex_Utility_FreeCPtrList, bad[1]))
	local b = select(2, pcall(O.EEex_Utility_FreeCPtrList, bad[1]))
	local function tail(m) return (tostring(m):gsub("^.-:%d+: ", "")) end
	runs = runs + 1
	if tail(a) ~= tail(b) then
		mismatches = mismatches + 1
		print("MISMATCH (bad argument)\n  upstream: " .. tostring(a) .. "\n  ours:     " .. tostring(b))
	end
end
print(("runs=%d mismatches=%d"):format(runs, mismatches))
os.exit(mismatches == 0 and 0 or 1)
