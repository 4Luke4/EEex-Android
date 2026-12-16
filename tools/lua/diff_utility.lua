-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- diff_utility.lua - differential test of our lua/EEex_Utility.lua against upstream EEex's own
-- EEex_Utility.lua, used as a read-only ORACLE on random inputs.
--
-- WHY THIS EXISTS
--   The behaviour of each reimplemented function must come from what upstream's CODE does, not its
--   comments (CONTRIBUTING.md section 1). Reading is error-prone, so this script runs both
--   implementations side by side on random iterators (multi-value elements, nil and false values,
--   empty and early-ending iterators, generators that decline) and compares every result and every
--   call made to the inputs (laziness, order). It found that a generator is called repeatedly until
--   it returns nil, which a first reading had missed (docs/adr/0008-lua-utility-iterators.md).
--
-- NOTHING OF UPSTREAM IS IN THIS REPOSITORY
--   The upstream file is loaded from a path you pass in; it is never copied here.
--
-- USAGE (inside `nix develop`; Lua 5.2 comes from the dev shell)
--   git clone https://github.com/Bubb13/EEex /path/to/upstream-checkout    # outside this repo
--   git -C /path/to/upstream-checkout checkout <commit from api/eeex_api.json>
--   $EEEX_LUA52_ROOT/bin/lua tools/lua/diff_utility.lua \
--       /path/to/upstream-checkout/EEex/copy/EEex_scripts/EEex_Utility.lua lua/EEex_Utility.lua [seed]
--   Prints `runs=N mismatches=0` and exits 0 when both agree; otherwise prints the first mismatches.
--   Not part of CI (it needs an upstream checkout).

local upstreamPath, oursPath = arg[1], arg[2]
local function sandbox(path)
	local env = setmetatable({}, { __index = _G })
	local f = assert(loadfile(path, "t", env))
	f()
	return env
end
local U, O = sandbox(upstreamPath), sandbox(oursPath)

math.randomseed(tonumber(arg[3]) or 12345)
local rnd = math.random

-- A random "element source": array of elements, each a list of values (possibly with holes/false).
local function randomValue()
	local r = rnd(1, 10)
	if r == 1 then return false end
	if r == 2 then return nil end
	if r <= 6 then return rnd(1, 9) end
	return "s" .. rnd(1, 3)
end
local function randomElements()
	local elements = {}
	for i = 1, rnd(0, 6) do
		local e = { n = rnd(1, 3) }
		for j = 1, e.n do e[j] = randomValue() end
		if rnd(1, 8) == 1 then e[1] = nil end -- an early nil first value ends the iteration
		elements[i] = e
	end
	return elements
end
local function makeIterator(elements, log, tag)
	local i = 0
	return function()
		i = i + 1
		if log then log[#log + 1] = tag .. i end
		local e = elements[i]
		if e == nil then return nil end
		return table.unpack(e, 1, e.n)
	end
end

local function ser(v)
	if type(v) == "table" then
		local keys = {}
		for k in pairs(v) do keys[#keys + 1] = k end
		table.sort(keys, function(a, b) return tostring(a) < tostring(b) end)
		local parts = {}
		for _, k in ipairs(keys) do parts[#parts + 1] = tostring(k) .. "=" .. ser(v[k]) end
		return "{" .. table.concat(parts, ",") .. "}"
	end
	return type(v) .. ":" .. tostring(v)
end
local function packSer(...)
	local n = select("#", ...)
	local parts = {}
	for i = 1, n do parts[i] = ser((select(i, ...))) end
	return n .. "|" .. table.concat(parts, ";")
end
-- Drains an iterator for up to `limit` calls, returning a transcript of every call's results
-- (stops after the first finished call; an error is recorded as "ERR").
local function transcript(iterator, limit)
	local out = {}
	for _ = 1, limit or 12 do
		local ok, r = pcall(function() return packSer(iterator()) end)
		if not ok then out[#out + 1] = "ERR"; break end
		out[#out + 1] = r
		if r:sub(1, 1) == "0" or r:find("^%d+|nil:nil") then break end
	end
	return table.concat(out, " / ")
end

local mismatches, runs = 0, 0
local function same(name, a, b, detail)
	runs = runs + 1
	if a ~= b then
		mismatches = mismatches + 1
		if mismatches <= 15 then print("MISMATCH " .. name .. "\n  upstream: " .. a .. "\n  ours:     " .. b .. "\n  " .. (detail or "")) end
	end
end

for round = 1, 4000 do
	local elements = randomElements()
	local elements2 = randomElements()
	local i = rnd(-3, 4)
	local both = function(build)
		local logU, logO = {}, {}
		local a = build(U, logU)
		local b = build(O, logO)
		return a, b, table.concat(logU, ","), table.concat(logO, ",")
	end

	-- TableIterator / ValuesIterator
	local arr = {}
	for k = 1, rnd(0, 5) do arr[k] = randomValue() end
	same("TableIterator", transcript(U.EEex_Utility_TableIterator(arr)), transcript(O.EEex_Utility_TableIterator(arr)))
	same("ValuesIterator", transcript(U.EEex_Utility_ValuesIterator(table.unpack(arr, 1, 4))), transcript(O.EEex_Utility_ValuesIterator(table.unpack(arr, 1, 4))))

	-- RangeIterator
	local lo, hi = rnd(-3, 5), rnd(-3, 8)
	local startI = ({ false, 0, 2, 5, 9 })[rnd(1, 5)]
	if rnd(1, 3) == 1 then startI = nil end
	local stepKind = rnd(1, 3)
	local function step(i) if stepKind == 1 then return i + 1 elseif stepKind == 2 then return i + 2 else return i - 1 end end
	local stepArg = stepKind == 1 and nil or step
	same("RangeIterator", transcript(U.EEex_Utility_RangeIterator(lo, hi, stepArg, startI), 15), transcript(O.EEex_Utility_RangeIterator(lo, hi, stepArg, startI), 15), ("lo=%s hi=%s start=%s kind=%s"):format(lo, hi, tostring(startI), stepKind))

	-- Chain of iterators (call logs compare laziness)
	local a1, b1, lu, lo2 = both(function(E, log) return transcript(E.EEex_Utility_ChainIteratorsTable({ makeIterator(elements, log, "A"), makeIterator(elements2, log, "B") }), 20) end)
	same("ChainIteratorsTable", a1, b1, lu .. " || " .. lo2)
	same("ChainIteratorsTable calls", lu, lo2)
	local a2, b2 = both(function(E) return transcript(E.EEex_Utility_ChainIterators(makeIterator(elements), makeIterator(elements2)), 20) end)
	same("ChainIterators", a2, b2)
	same("ChainIteratorsTable empty", transcript(U.EEex_Utility_ChainIteratorsTable({}), 3), transcript(O.EEex_Utility_ChainIteratorsTable({}), 3))

	-- Chain of generators: some decline (nil)
	local declines = { rnd(1, 3) == 1, rnd(1, 3) == 1, rnd(1, 3) == 1 }
	local limits = { rnd(1, 3), rnd(1, 3), rnd(1, 3) }  -- drawn once: both implementations get the same generators
	local function genTable(E, log)
		local t = {}
		for g = 1, 3 do
			local handed = 0
			local limit = declines[g] and 0 or limits[g]
			t[g] = function()
				log[#log + 1] = "g" .. g
				if handed >= limit then return nil end
				handed = handed + 1
				return makeIterator(handed % 2 == 1 and elements or elements2, log, "i" .. g .. handed)
			end
		end
		return t
	end
	local ga, gb, glu, glo = both(function(E, log) return transcript(E.EEex_Utility_ChainIteratorGeneratorsTable(genTable(E, log)), 25) end)
	same("ChainIteratorGeneratorsTable", ga, gb, glu .. " || " .. glo)
	same("ChainIteratorGeneratorsTable calls", glu, glo)

	-- SelectIterator
	local sa = transcript(U.EEex_Utility_SelectIterator(i, makeIterator(elements)), 10)
	local sb = transcript(O.EEex_Utility_SelectIterator(i, makeIterator(elements)), 10)
	same("SelectIterator", sa, sb, "i=" .. i)

	-- Apply / Mutate / Filter with random funcs
	local fk = rnd(1, 4)
	local function func(...)
		if fk == 1 then return ... elseif fk == 2 then return (select("#", ...)) elseif fk == 3 then return nil else return (...), "x" end
	end
	same("ApplyIterator", transcript(U.EEex_Utility_ApplyIterator(makeIterator(elements), func)), transcript(O.EEex_Utility_ApplyIterator(makeIterator(elements), func)), "fk=" .. fk)
	local mlogU, mlogO = {}, {}
	same("MutateIterator", transcript(U.EEex_Utility_MutateIterator(makeIterator(elements), function(...) mlogU[#mlogU + 1] = packSer(...) end)), transcript(O.EEex_Utility_MutateIterator(makeIterator(elements), function(...) mlogO[#mlogO + 1] = packSer(...) end)))
	same("MutateIterator calls", table.concat(mlogU, ","), table.concat(mlogO, ","))
	local keepKind = rnd(1, 3)
	local function keep(...) if keepKind == 1 then return (...) elseif keepKind == 2 then return select("#", ...) > 1 else return false end end
	same("FilterIterator", transcript(U.EEex_Utility_FilterIterator(makeIterator(elements), keep)), transcript(O.EEex_Utility_FilterIterator(makeIterator(elements), keep)), "keepKind=" .. keepKind)

	-- Process / Collect / CollectValue / Map
	local pu, po = {}, {}
	pcall(U.EEex_Utility_ProcessIteratorValues, makeIterator(elements), function(e) pu[#pu + 1] = ser(e) end)
	pcall(O.EEex_Utility_ProcessIteratorValues, makeIterator(elements), function(e) po[#po + 1] = ser(e) end)
	same("ProcessIteratorValues", table.concat(pu, ";"), table.concat(po, ";"))
	local function ok(f, ...) local s, r = pcall(f, ...) return s and ser(r) or "ERR" end
	same("CollectIteratorValues", ok(U.EEex_Utility_CollectIteratorValues, makeIterator(elements)), ok(O.EEex_Utility_CollectIteratorValues, makeIterator(elements)))
	same("CollectIteratorValue", ok(U.EEex_Utility_CollectIteratorValue, math.max(i, 1), makeIterator(elements)), ok(O.EEex_Utility_CollectIteratorValue, math.max(i, 1), makeIterator(elements)), "i=" .. i)
	same("CollectIteratorValue(neg/zero)", ok(U.EEex_Utility_CollectIteratorValue, i, makeIterator(elements)), ok(O.EEex_Utility_CollectIteratorValue, i, makeIterator(elements)), "i=" .. i)
	local mi = rnd(1, 3)
	same("MapIteratorValues", ok(U.EEex_Utility_MapIteratorValues, mi, makeIterator(elements)), ok(O.EEex_Utility_MapIteratorValues, mi, makeIterator(elements)), "mi=" .. mi)
end

-- Global replacement: a mod may replace a global; only the right callers may notice. Both
-- implementations must be affected in exactly the same places (names are the upstream globals).
do
	local probes = {
		{ "EEex_Utility_TableIterator", function(t) return function() return "replaced", #t end end, function(E) return packSer(E.EEex_Utility_ValuesIterator("x", "y")()) end },
		{ "EEex_Utility_ChainIteratorsTable", function(t) return ser(t) end, function(E) return E.EEex_Utility_ChainIterators(1, 2) end },
		{ "EEex_Utility_ChainIteratorGeneratorsTable", function(t) return ser(t) end, function(E) return E.EEex_Utility_ChainIteratorGenerators(1, 2) end },
		{ "EEex_Utility_ProcessIteratorValues", function(it, f) f({ "k", "v" }) end, function(E) return ser(E.EEex_Utility_CollectIteratorValues(function() end)) end },
		{ "EEex_Utility_ProcessIteratorValues", function(it, f) f({ "k", "v" }) end, function(E) return ser(E.EEex_Utility_MapIteratorValues(1, function() end)) end },
		{ "EEex_Utility_SelectItr", function(i, it) return makeIterator({ { "short", n = 1 } }) end, function(E) return ser(E.EEex_Utility_CollectIteratorValue(1, makeIterator({ { 5, n = 1 } }))) end },
		{ "EEex_Utility_SelectIterator", function() error("unused") end, function(E) return ser(E.EEex_Utility_CollectIteratorValue(1, makeIterator({ { 5, n = 1 } }))) end },
		{ "EEex_Utility_SelectItr", function() error("unused") end, function(E) return select(2, pcall(E.EEex_Utility_SelectIterator, 1, makeIterator({ { 5, n = 1 } }))) and "selectIterator-unaffected" end },
	}
	for index, probe in ipairs(probes) do
		local name, replacement, run = probe[1], probe[2], probe[3]
		local results = {}
		for _, E in ipairs({ U, O }) do
			local original = E[name]
			E[name] = replacement
			local ok, value = pcall(run, E)
			E[name] = original
			results[#results + 1] = tostring(ok) .. ":" .. tostring(value)
		end
		same("global replacement #" .. index .. " (" .. name .. ")", results[1], results[2])
	end
end
print(("runs=%d mismatches=%d"):format(runs, mismatches))
os.exit(mismatches == 0 and 0 or 1)
