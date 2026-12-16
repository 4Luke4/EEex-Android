-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- diff_deepcopy.lua - differential test of our EEex_Utility_DeepCopy against upstream's NATIVE
-- EEex.DeepCopy (EEex::DeepCopyIndex), compiled by tools/lua/diff_deepcopy.sh and exposed here as
-- native_deepcopy(). Compares structure AND identity relations (which tables are shared with the
-- original, which are fresh, which are shared with each other), keys, metatables and non-table
-- arguments on random acyclic inputs (the native never terminates on a cycle).
-- Run it through the script, not directly.

local env = setmetatable({}, { __index = _G })
assert(loadfile(arg[1], "t", env))()
local ours = env.EEex_Utility_DeepCopy
math.randomseed(tonumber(arg[2]) or 1)
local rnd = math.random

local function randomValue(depth, pool, origSet)
	local r = rnd(1, 12)
	if r <= 3 then return rnd(1, 9) end
	if r == 4 then return "s" .. rnd(1, 3) end
	if r == 5 then return rnd(1, 2) == 1 end
	if r == 6 then return function() end end
	if r == 7 and #pool > 0 then return pool[rnd(1, #pool)] end -- shared subtable (a DAG)
	if depth > 3 then return rnd(1, 5) end
	local t = {}
	for i = 1, rnd(0, 4) do
		local k
		local kr = rnd(1, 6)
		if kr <= 2 then k = i elseif kr <= 4 then k = "k" .. rnd(1, 5) elseif kr == 5 then k = rnd(1, 3) + 0.5 else k = {} end
		t[k] = randomValue(depth + 1, pool, origSet)
	end
	if rnd(1, 6) == 1 then setmetatable(t, { __index = { inherited = true }, __pairs = function() error("native must ignore __pairs") end }) end
	pool[#pool + 1] = t
	return t
end

-- Canonical text of `copy`, with identity relations: #n = first-visit number of a table, @n = a repeat;
-- "O" marks a table (value or key) that is identical to one in the ORIGINAL (i.e. was shared, not copied).
local function describe(copy, original)
	local origSet, ids, count = {}, {}, 0
	local function collect(t)
		if type(t) ~= "table" or origSet[t] then return end
		origSet[t] = true
		for k, v in next, t do collect(k) collect(v) end
	end
	collect(original)
	local function node(v)
		if type(v) ~= "table" then return type(v) .. ":" .. (type(v) == "function" and "f" or tostring(v)) end
		if ids[v] then return "@" .. ids[v] end
		count = count + 1
		ids[v] = count
		local keys = {}
		for k in next, v do keys[#keys + 1] = k end
		local key = function(k) if type(k) == "table" then return "table" .. (origSet[k] and "O" or "N") end return type(k) .. tostring(k) end
		table.sort(keys, function(a, b) return key(a) < key(b) end)
		local parts = {}
		for _, k in ipairs(keys) do
			parts[#parts + 1] = key(k) .. "=" .. node(v[k])
		end
		return "#" .. count .. (origSet[v] and "O" or "") .. (getmetatable(v) and "M" or "") .. "{" .. table.concat(parts, ",") .. "}"
	end
	return node(copy)
end

local mismatches, runs = 0, 0
for round = 1, 3000 do
	local pool = {}
	local original = randomValue(0, pool, {})
	if type(original) ~= "table" and rnd(1, 2) == 1 then original = pool[1] or original end
	local a = ours(original)
	local b = native_deepcopy(original)
	runs = runs + 1
	local da, db = describe(a, original), describe(b, original)
	if da ~= db then
		mismatches = mismatches + 1
		if mismatches <= 6 then print("MISMATCH\n  native: " .. db .. "\n  ours:   " .. da) end
	end
end
-- direct cases
local function check(name, cond) runs = runs + 1 if not cond then mismatches = mismatches + 1 print("MISMATCH " .. name) end end
check("nil", ours(nil) == nil and native_deepcopy(nil) == nil)
check("number", ours(5) == 5 and native_deepcopy(5) == 5)
local f = function() end
check("function shared", ours(f) == f and native_deepcopy(f) == f)
local shared = { 1 }
local n, o = native_deepcopy({ a = shared, b = shared }), ours({ a = shared, b = shared })
check("shared subtable copied twice (native)", n.a ~= n.b)
check("shared subtable copied twice (ours)", o.a ~= o.b)
print(("runs=%d mismatches=%d"):format(runs, mismatches))
os.exit(mismatches == 0 and 0 or 1)
