-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- diff_helpers.lua - differential test of the general-purpose helpers of lua/EEex_Utility.lua and
-- lua/EEex_Support.lua against upstream EEex's own code, used as a read-only ORACLE on random
-- inputs (docs/adr/0010-lua-utility-helpers.md). The sibling diff_utility.lua does the same for the
-- iterator helpers.
--
-- WHY THIS EXISTS
--   Behaviour must come from what upstream's CODE does, not its comments (CONTRIBUTING.md section
--   1). Reading is error-prone, so this script runs both implementations side by side and compares
--   every result, every printed line, every call made to the inputs and which GLOBAL a function
--   calls (a mod can replace any global, so that is observable).
--
-- NOTHING OF UPSTREAM IS IN THIS REPOSITORY
--   Upstream's EEex_Utility.lua is loaded from the path you pass in. Upstream's EEex_Assembly.lua
--   cannot be loaded whole (it runs x86 set-up code at load time), so exactly two of its functions,
--   EEex_ErrorMessageHandler and EEex_Split, are cut out of the file in memory at run time. Nothing
--   is written to disk.
--
-- WHAT IS NOT COMPARED
--   * Text of errors is compared after normalisation: positions ("file.lua:12:"), variable names in
--     "attempt to call local 'x'" and stack tracebacks differ by construction (our code is a
--     different file), and table/function addresses differ per run.
--   * The EMPTY-MATCH separator case of EEex_Split: upstream never returns (an endless loop), ours
--     raises an error on purpose (ADR-0010), so it is checked on our side only.
--
-- USAGE (inside `nix develop`; Lua 5.2 comes from the dev shell)
--   git clone https://github.com/Bubb13/EEex /path/to/upstream-checkout      # outside this repo
--   git -C /path/to/upstream-checkout checkout <commit from api/eeex_api.json>
--   $EEEX_LUA52_ROOT/bin/lua tools/lua/diff_helpers.lua /path/to/upstream-checkout/EEex/copy/EEex_scripts [seed] [rounds]
--   Prints `runs=N mismatches=0` and exits 0 when both agree; otherwise prints the first mismatches.
--   Not part of CI (it needs an upstream checkout).

local scriptsDir = assert(arg[1], "usage: diff_helpers.lua <upstream EEex_scripts dir> [seed] [rounds]")
local seed = tonumber(arg[2]) or 1
local rounds = tonumber(arg[3]) or 3000
local rootDir = (arg[0]:match("^(.*)/tools/lua/[^/]*$")) or "."

--------------------------------------------------------------------------------------------------
-- Building the two sandboxes. Each has its own globals, `print` is captured per sandbox.
--------------------------------------------------------------------------------------------------

local function readAll(path)
	local file = assert(io.open(path, "rb"))
	local text = file:read("*a")
	file:close()
	return text
end

-- Cuts `function NAME(...)` ... up to the first line that is exactly "end" out of a source text.
local function cutFunction(source, name)
	local startAt = source:find("\nfunction " .. name .. "(", 1, true)
	assert(startAt, name .. " not found upstream")
	local endAt = select(2, source:find("\nend\n", startAt, true))
	assert(endAt, name .. " has no end")
	return source:sub(startAt + 1, endAt)
end

local function newSandbox(prints)
	local env = setmetatable({}, { __index = _G })
	env.print = function(...)
		local parts = { ... }
		for i = 1, select("#", ...) do parts[i] = tostring(parts[i]) end
		prints[#prints + 1] = table.concat(parts, "\t")
	end
	return env
end

local function runInto(env, text, chunkName)
	assert(load(text, chunkName, "t", env))()
end

local function buildUpstream()
	local prints = {}
	local env = newSandbox(prints)
	runInto(env, readAll(scriptsDir .. "/EEex_Utility.lua"), "=upstream-utility.lua")
	local assembly = readAll(scriptsDir .. "/EEex_Assembly.lua")
	runInto(env, cutFunction(assembly, "EEex_ErrorMessageHandler"), "=upstream-handler.lua")
	runInto(env, cutFunction(assembly, "EEex_Split"), "=upstream-split.lua")
	return env, prints
end

local function buildOurs()
	local prints = {}
	local env = newSandbox(prints)
	runInto(env, readAll(rootDir .. "/lua/EEex_Utility.lua"), "=ours-utility.lua")
	runInto(env, readAll(rootDir .. "/lua/EEex_Support.lua"), "=ours-support.lua")
	return env, prints
end

local U, uPrints = buildUpstream()
local O, oPrints = buildOurs()

--------------------------------------------------------------------------------------------------
-- Serialisation and normalisation
--------------------------------------------------------------------------------------------------

local function normalise(text)
	text = text:gsub("%s*stack traceback:.*$", " <traceback>")
	text = text:gsub("0x%x+", "<addr>")
	text = text:gsub("[%w_%./%-=]*%.lua:%d+:", "<pos>:")
	-- "attempt to call local 'x' (a nil value)": the variable's name differs between the two files.
	text = text:gsub("(%a+) '[^']*'", function(kind)
		if kind == "local" or kind == "upvalue" or kind == "field" or kind == "global" or kind == "method" then
			return "<name>"
		end
	end)
	return text
end

local ser
local function serKey(k) return type(k) .. ":" .. tostring(k) end
ser = function(v, depth)
	depth = depth or 0
	if type(v) == "table" and depth < 4 then
		local keys = {}
		for k in next, v do keys[#keys + 1] = k end
		table.sort(keys, function(a, b) return serKey(a) < serKey(b) end)
		local parts = {}
		for _, k in ipairs(keys) do parts[#parts + 1] = serKey(k) .. "=" .. ser(rawget(v, k), depth + 1) end
		return "{" .. table.concat(parts, ",") .. "}"
	elseif type(v) == "string" then
		return ("%q"):format(normalise(v))
	elseif type(v) == "function" or type(v) == "table" then
		return type(v)
	end
	return type(v) .. ":" .. tostring(v)
end

local function packSer(...)
	local n = select("#", ...)
	local parts = {}
	for i = 1, n do parts[i] = ser((select(i, ...))) end
	return n .. "|" .. table.concat(parts, ";")
end

-- Runs f in protected mode; returns a normalised transcript of its outcome.
local function outcome(f, ...)
	local packed = table.pack(pcall(f, ...))
	if packed[1] then
		return "OK " .. packSer(table.unpack(packed, 2, packed.n))
	end
	return "ERR " .. ser(packed[2])
end

--------------------------------------------------------------------------------------------------
-- Comparison bookkeeping
--------------------------------------------------------------------------------------------------

math.randomseed(seed)
local rnd = math.random
local runs, mismatches = 0, 0

local function compare(name, a, b, detail)
	runs = runs + 1
	if a ~= b then
		mismatches = mismatches + 1
		if mismatches <= 20 then
			print("MISMATCH " .. name .. "\n  upstream: " .. a .. "\n  ours:     " .. b .. "\n  " .. (detail or ""))
		end
	end
end

-- Runs `scenario(E, log, prints)` against both sandboxes and compares result, call log and prints.
-- `scenario` must be deterministic given the same inputs (inputs are built from fixed data).
local function both(name, scenario, detail)
	local results = {}
	for index, pair in ipairs({ { U, uPrints }, { O, oPrints } }) do
		local E, prints = pair[1], pair[2]
		for i = #prints, 1, -1 do prints[i] = nil end
		local log = {}
		local result = outcome(scenario, E, log)
		results[index] = result .. " || log=" .. table.concat(log, ",") .. " || prints=" .. normalise(table.concat(prints, "\n"))
	end
	compare(name, results[1], results[2], detail)
end

--------------------------------------------------------------------------------------------------
-- Random data
--------------------------------------------------------------------------------------------------

local function pick(list) return list[rnd(1, #list)] end

local function randomValue()
	local r = rnd(1, 12)
	if r == 1 then return false end
	if r == 2 then return nil end
	if r == 3 then return true end
	if r <= 7 then return rnd(1, 6) end
	if r == 8 then return rnd(1, 4) + 0.5 end
	return pick({ "a", "b", "c", "" })
end

local function randomArgs()
	local n = rnd(0, 3)
	local t = { n = n }
	for i = 1, n do t[i] = randomValue() end
	return t
end

local ALPHABET = { "0", "1", "2", "5", "9", ".", "a", "b", "A", " ", "-", "\0", "x", "00" }
local function randomText()
	local parts = {}
	for i = 1, rnd(0, 7) do parts[i] = pick(ALPHABET) end
	return table.concat(parts)
end
-- Number-heavy text: versions, decimals, zero-padded numbers, very long digit runs (the length
-- prefix of the sort key is 3 digits wide, so runs of 100 and more digits are a separate regime).
local function randomNumberText()
	local parts = {}
	for i = 1, rnd(1, 4) do
		local run = {}
		local width = rnd(1, 4)
		if rnd(1, 25) == 1 then width = rnd(98, 103) end
		for j = 1, width do run[j] = tostring(rnd(0, 3) == 0 and 0 or rnd(0, 9)) end
		parts[#parts + 1] = pick({ "", "v", "item" }) .. table.concat(run) .. pick({ "", ".", ".", "-", " " })
	end
	return table.concat(parts)
end

--------------------------------------------------------------------------------------------------
-- Scenarios
--------------------------------------------------------------------------------------------------

for round = 1, rounds do

	-- ---- AlphanumericCompare: strings, numbers, mixed types -----------------------------------
	do
		local kind = rnd(1, 10)
		local a, b
		if kind <= 3 then a, b = randomText(), randomText()
		elseif kind <= 6 then a, b = randomNumberText(), randomNumberText()
		elseif kind == 7 and round % 2 == 0 then
			-- Same integer part, two fractions (zeros matter here): "12.05" against "12.4".
			local base = tostring(rnd(0, 12)) .. "."
			local function fraction() local f = {} for j = 1, rnd(1, 3) do f[j] = tostring(rnd(0, 2) == 0 and 0 or rnd(0, 9)) end return table.concat(f) end
			a, b = base .. fraction(), base .. fraction()
		elseif kind == 7 then
			-- Digit runs whose lengths straddle the width of the sort key's length prefix.
			local function longRun() local f = {} for j = 1, pick({ 8, 9, 10, 11, 98, 99, 100, 101 }) do f[j] = tostring(rnd(1, 9)) end return table.concat(f) end
			a, b = longRun(), longRun()
		elseif kind == 8 then a, b = rnd(0, 20) + 0.5, rnd(0, 20)
		elseif kind == 9 then a, b = randomText(), rnd(0, 9)
		else a, b = {}, randomText() end
		both("AlphanumericCompare", function(E) return E.EEex_Utility_AlphanumericCompare(a, b) end, ("%q vs %q"):format(tostring(a), tostring(b)))
		-- A sort of random strings with a logging accessor: same order AND same accessor calls.
		if round % 4 == 0 then
			local items = {}
			for i = 1, rnd(0, 8) do items[i] = { name = randomText(), id = i } end
			both("AlphanumericSortTable", function(E, log)
				local copy = {}
				for i, item in ipairs(items) do copy[i] = item end
				local sorted = E.EEex_Utility_AlphanumericSortTable(copy, function(item) log[#log + 1] = item.id return item.name end)
				local ids = {}
				for i, item in ipairs(sorted) do ids[i] = item.id end
				return table.concat(ids, "/"), sorted == copy
			end)
		end
	end

	-- Digit runs around the width of the length prefix of the sort key (3 digits: 999 fits, 1000 does not).
	if round == 1 then
		for _, width in ipairs({ 99, 100, 999, 1000, 1001 }) do
			for _, otherWidth in ipairs({ 5, 99, 100, 999, 1000, 1001 }) do
				local a, b = ("7"):rep(width), ("7"):rep(otherWidth)
				both("AlphanumericCompare(long digit runs)", function(E) return E.EEex_Utility_AlphanumericCompare(a, b) end, width .. " vs " .. otherWidth)
				both("AlphanumericCompare(long digit runs, text)", function(E) return E.EEex_Utility_AlphanumericCompare("v" .. a .. ".5", "v" .. b .. ".25") end, width .. " vs " .. otherWidth)
			end
		end
	end

	-- ---- Split / EEex_Split -----------------------------------------------------------------
	do
		local text = rnd(1, 10) == 1 and "" or randomText() .. pick({ ",", ";", "  ", "ab" }) .. randomText() .. pick({ ",", "", ";;" })
		local plainSeps = { ",", ";", "ab", " ", "%", ".", "0" }
		local patternSeps = { "%s+", ",", "%d", "a+", "[,;]", "%.", "[ab]+", ",+", "^0", "0$" }
		local usePattern = pick({ nil, false, true, true, 1 })
		local sep = usePattern and pick(patternSeps) or pick(plainSeps)
		local allowEmpty = pick({ nil, false, true, true, 0 })
		for _, fn in ipairs({ "EEex_Split", "EEex_Utility_Split" }) do
			both(fn, function(E) return E[fn](text, sep, usePattern, allowEmpty) end, ("%q sep=%q pat=%s empty=%s"):format(text, sep, tostring(usePattern), tostring(allowEmpty)))
		end
	end

	-- ---- TryCatch / TryFinally / TryIgnore / EEex_ErrorMessageHandler --------------------------
	do
		local args = randomArgs()
		local mode = rnd(1, 7)
		local errValue = pick({ "boom", "stack traceback: already", 42, false, true })
		local function makeFunc(E, log)
			return function(...)
				log[#log + 1] = "f" .. select("#", ...)
				if mode == 1 then return ... end
				if mode == 2 then return nil, nil, 3 end
				if mode == 3 then return end
				if mode == 4 then error(errValue, 0) end
				if mode == 5 then error({ code = 7 }) end
				if mode == 6 then error() end
				return randomValue(), 2
			end
		end
		-- randomValue() is random; freeze mode 7's value by pre-drawing it.
		local frozen = randomValue()
		if mode == 7 then makeFunc = function(E, log) return function() log[#log + 1] = "f" return frozen, 2 end end end
		both("TryCatch", function(E, log) return E.EEex_Utility_TryCatch(makeFunc(E, log), table.unpack(args, 1, args.n)) end, "mode=" .. mode)
		both("TryIgnore", function(E, log) return E.EEex_Utility_TryIgnore(makeFunc(E, log), table.unpack(args, 1, args.n)) end, "mode=" .. mode)
		both("TryFinally", function(E, log) return E.EEex_Utility_TryFinally(makeFunc(E, log), function() log[#log + 1] = "finally" end, table.unpack(args, 1, args.n)) end, "mode=" .. mode)
		both("TryFinally (finally raises)", function(E, log) return E.EEex_Utility_TryFinally(makeFunc(E, log), function() log[#log + 1] = "finally" error("late", 0) end, table.unpack(args, 1, args.n)) end, "mode=" .. mode)
		local handled = pick({ "x", "stack traceback: y", 7, false })
		both("ErrorMessageHandler", function(E) return E.EEex_ErrorMessageHandler(handled) end)
	end

	-- ---- Eval -------------------------------------------------------------------------------
	do
		local chunk = pick({
			"return 1, 2", "return", "return nil, 5", "local x = 3 return x * 2", "return {a=1}.a", "x = ",
			"error('bad')", "error({1})", "error()", "error('stack traceback: z', 0)", "return (nil)(1)",
			"return ...", "for", "return 1 +", "\27Lua binary", "return string.dump(function() end) ~= nil",
		})
		local src = pick({ "origin", "%d", "" })
		both("Eval", function(E) return E.EEex_Utility_Eval(src, chunk) end, ("%q"):format(chunk))
	end

	-- ---- Find / RemoveValue -------------------------------------------------------------------
	do
		local list = {}
		for i = 1, rnd(0, 6) do list[i] = randomValue() end
		if rnd(1, 4) == 1 and #list > 0 then list[rnd(1, #list)] = nil end  -- a hole
		local needle = randomValue()
		both("Find", function(E) return E.EEex_Utility_Find(list, needle) end, ser(list) .. " needle=" .. tostring(needle))
		both("RemoveValue", function(E)
			local copy = {}
			for k, v in pairs(list) do copy[k] = v end
			local r = packSer(E.EEex_Utility_RemoveValue(copy, needle))
			return r, ser(copy)
		end, ser(list) .. " needle=" .. tostring(needle))
		-- __ipairs metamethod (Lua 5.2) is honoured by Find
		both("Find(__ipairs)", function(E, log)
			local proxy = setmetatable({}, { __ipairs = function(t) log[#log + 1] = "ipairs" return function(_, i) i = i + 1 if i <= 3 then return i, i * 10 end end, t, 0 end })
			return E.EEex_Utility_Find(proxy, 20)
		end)
	end

	-- ---- GetOrCreate / GetOrCreateTable (with __index / __newindex) -------------------------
	do
		local present = pick({ "absent", false, 0, "v" })
		local default = randomValue()
		local viaMeta = rnd(1, 3) == 1
		local function makeTable(log)
			local t = {}
			if present ~= "absent" then t.k = present end
			if viaMeta then
				return setmetatable(t, { __index = function(_, key) log[#log + 1] = "index:" .. tostring(key) end, __newindex = function(tt, key, v) log[#log + 1] = "newindex:" .. tostring(key) rawset(tt, key, v) end })
			end
			return t
		end
		both("GetOrCreate", function(E, log) local t = makeTable(log) return E.EEex_Utility_GetOrCreate(t, "k", default), ser(t) end, "present=" .. tostring(present))
		local fillKind = rnd(1, 3)
		both("GetOrCreateTable", function(E, log)
			local t = makeTable(log)
			local fill = nil
			if fillKind == 2 then fill = function(n) log[#log + 1] = "fill:" .. tostring(rawget(t, "k")) n.x = 1 end end
			if fillKind == 3 then fill = function() return 5 end end
			local result = E.EEex_Utility_GetOrCreateTable(t, "k", fill)
			return ser(result), ser(t)
		end, ("present=%s fill=%d"):format(tostring(present), fillKind))
		local candidate = pick({ false, 0, "v", true })
		if rnd(1, 3) == 1 then candidate = nil end
		both("Default", function(E) return E.EEex_Utility_Default(candidate, default) end, tostring(candidate))
	end

	-- ---- Merge ---------------------------------------------------------------------------------
	do
		local t = {}
		for i = 1, rnd(0, 3) do
			if rnd(1, 3) == 1 then t["k" .. i] = randomValue() else
				local inner = {}
				for j = 1, rnd(0, 3) do inner[pick({ "a", "b", "c", 1, 2 })] = randomValue() end
				t["k" .. i] = inner
			end
		end
		-- Key collisions depend on traversal order, which is the same for the same table in the same
		-- state; a table is rebuilt per sandbox to keep the hash layout identical.
		local function rebuild() local c = {} for k, v in pairs(t) do c[k] = v end return c end
		both("Merge", function(E) return ser(E.EEex_Utility_Merge(rebuild())) end, ser(t))
		both("Merge(__pairs)", function(E, log)
			local proxy = setmetatable({}, { __pairs = function() log[#log + 1] = "pairs" return next, { x = { y = 1 }, z = 2 }, nil end })
			return ser(E.EEex_Utility_Merge(proxy))
		end)
	end

	-- ---- CallIfExists / CallSuper / NewScope / Switch / Ternary --------------------------------
	do
		local args = randomArgs()
		local kind = rnd(1, 4)
		local func = ({ function(...) return ... end, nil, false, 5 })[kind]
		both("CallIfExists", function(E) return E.EEex_Utility_CallIfExists(func, table.unpack(args, 1, args.n)) end, "kind=" .. kind)

		local mtKind = rnd(1, 5)
		both("CallSuper", function(E, log)
			local mt = { Hello = function(...) log[#log + 1] = "hello" .. select("#", ...) return ... end }
			local t
			if mtKind == 1 then t = setmetatable({}, mt)
			elseif mtKind == 2 then t = {}
			elseif mtKind == 3 then t = setmetatable({}, { __metatable = "locked" })
			elseif mtKind == 4 then t = setmetatable({}, { __index = mt })
			else t = "text" end
			return E.EEex_Utility_CallSuper(t, "Hello", table.unpack(args, 1, args.n))
		end, "mtKind=" .. mtKind)

		both("NewScope", function(E) return E.EEex_Utility_NewScope(function(...) return randomValue ~= nil and 1, nil, 3, select("#", ...) end) end)

		local key = pick({ "a", "b", "zzz", 1 })
		local caseKind = rnd(1, 4)
		local hasDefault = rnd(1, 2) == 1
		both("Switch", function(E, log)
			local cases = { a = function(...) log[#log + 1] = "a" .. select("#", ...) return "ignored" end, b = false, [1] = function() log[#log + 1] = "one" end }
			if caseKind == 2 then cases.zzz = 7 end
			local default = hasDefault and function(...) log[#log + 1] = "default" .. select("#", ...) return "ignored" end or nil
			return E.EEex_Utility_Switch(key, cases, default)
		end, ("key=%s caseKind=%d default=%s"):format(tostring(key), caseKind, tostring(hasDefault)))

		local condition = pick({ true, false, nil, 0, "" })
		local retKind = rnd(1, 3)
		both("Ternary", function(E, log)
			local function branch(name) return function(...) log[#log + 1] = name .. select("#", ...) if retKind == 1 then return name elseif retKind == 2 then return false, nil else return end end end
			return E.EEex_Utility_Ternary(condition, branch("T"), branch("F"))
		end, ("condition=%s retKind=%d"):format(tostring(condition), retKind))
	end

	-- ---- MapToSortedTable / IterateMapAsSorted --------------------------------------------------
	do
		local map = {}
		for i = 1, rnd(0, 5) do map[pick({ "a", "b", "c", "d", 1, 2, 3 })] = rnd(1, 9) end
		local sortKind = rnd(1, 3)
		local function sortFunc(log)
			if sortKind == 1 then return nil end
			if sortKind == 2 then return function(a, b) log[#log + 1] = tostring(a[1]) .. tostring(b[1]) return tostring(a[1]) < tostring(b[1]) end end
			return function(a, b) return a[2] < b[2] or (a[2] == b[2] and tostring(a[1]) < tostring(b[1])) end
		end
		local function rebuild() local c = {} for k, v in pairs(map) do c[k] = v end return c end
		both("MapToSortedTable", function(E, log) return ser(E.EEex_Utility_MapToSortedTable(rebuild(), sortFunc(log))) end, ("sortKind=%d %s"):format(sortKind, ser(map)))
		both("IterateMapAsSorted", function(E, log)
			E.EEex_Utility_IterateMapAsSorted(rebuild(), sortFunc(log), function(i, k, v) log[#log + 1] = i .. ":" .. tostring(k) .. "=" .. tostring(v) end)
			return "done"
		end, ("sortKind=%d %s"):format(sortKind, ser(map)))
	end
end

--------------------------------------------------------------------------------------------------
-- Global replacement: which global does each helper call? Both must notice a replacement in the
-- same places, and ONLY there. Each probe replaces one global in one sandbox and runs one helper.
--------------------------------------------------------------------------------------------------
do
	local probes = {
		-- { replaced global, replacement, scenario run in the (modified) sandbox }
		{ "EEex_Utility_TryCatch", function() return { true, "via-replacement" } end, function(E) return E.EEex_Utility_TryFinally(function() return "real" end, function() end) end },
		{ "EEex_Utility_TryCatch", function() return { true, "via-replacement" } end, function(E) return E.EEex_Utility_TryIgnore(function() return "real" end) end },
		{ "EEex_Utility_TryCatch", function() return { false, "failed-by-replacement" } end, function(E) return E.EEex_Utility_TryIgnore(function() return "real" end) end },
		{ "EEex_Utility_TryCatch", function() error("unused") end, function(E) return E.EEex_Utility_Eval("s", "return 1") end },
		{ "EEex_ErrorMessageHandler", function(e) return "handled:" .. tostring(e) end, function(E) return E.EEex_Utility_TryCatch(function() error("x", 0) end) end },
		{ "EEex_ErrorMessageHandler", function(e) return "handled:" .. tostring(e) end, function(E) return E.EEex_Utility_Eval("s", "error('y', 0)") end },
		{ "EEex_ErrorMessageHandler", function(e) return "handled:" .. tostring(e) end, function(E) return E.EEex_Utility_TryIgnore(function() error("z", 0) end) end },
		{ "EEex_Split", function(...) return { "replaced", select("#", ...) } end, function(E) return E.EEex_Utility_Split("a,b", ",", true, false) end },
		{ "EEex_Utility_Split", function() error("unused") end, function(E) return E.EEex_Split("a,b", ",") end },
		{ "EEex_Utility_Find", function() return 2 end, function(E) local t = { "a", "b", "c" } E.EEex_Utility_RemoveValue(t, "c") return t end },
		{ "EEex_Utility_MapToSortedTable", function() return { { "k", "v" } } end, function(E, log) E.EEex_Utility_IterateMapAsSorted({ x = 1 }, nil, function(i, k, v) log[#log + 1] = i .. k .. v end) return "ok" end },
		{ "EEex_Utility_AlphanumericCompare", function() return false end, function(E) local t = { "b", "a" } E.EEex_Utility_AlphanumericSortTable(t, function(x) return x end) return t end },
		{ "EEex_Utility_AlphanumericCompare", function() error("unused") end, function(E) return E.EEex_Utility_AlphanumericSortTable({ "a" }, tostring) end },
		{ "tostring", function(x) return "T" end, function(E) return E.EEex_Utility_AlphanumericCompare("b", "a") end },
		{ "print", function(...) error("print replaced") end, function(E) return E.EEex_Utility_TryIgnore(function() error("e", 0) end) end },
		{ "print", function(...) error("print replaced") end, function(E) return E.EEex_Utility_Eval("s", "return 1") end },
		{ "print", function(...) error("print replaced") end, function(E) return E.EEex_Utility_Eval("s", "error('r', 0)") end },
		{ "load", function() return nil, "no load" end, function(E) return E.EEex_Utility_Eval("s", "return 1") end },
		{ "xpcall", function(f, h, ...) return false, "xpcall replaced" end, function(E) return E.EEex_Utility_TryCatch(function() end) end },
		{ "getmetatable", function() return { Hello = function() return "mt-replaced" end } end, function(E) return E.EEex_Utility_CallSuper({}, "Hello") end },
	}
	for index, probe in ipairs(probes) do
		local name, replacement, run = probe[1], probe[2], probe[3]
		local results = {}
		for sandboxIndex, pair in ipairs({ { U, uPrints }, { O, oPrints } }) do
			local E, prints = pair[1], pair[2]
			for i = #prints, 1, -1 do prints[i] = nil end
			local saved = rawget(E, name)
			E[name] = replacement
			local log = {}
			local result = outcome(run, E, log)
			E[name] = saved
			results[sandboxIndex] = result .. " || log=" .. table.concat(log, ",") .. " || prints=" .. normalise(table.concat(prints, "\n"))
		end
		compare("global replacement #" .. index .. " (" .. name .. ")", results[1], results[2])
	end
end

--------------------------------------------------------------------------------------------------
-- Our side only: the deliberate difference (ADR-0010), a separator that matches nothing must
-- raise instead of looping forever.
--------------------------------------------------------------------------------------------------
do
	for _, case in ipairs({ { "abc", "" }, { "abc", "%s*", true }, { "", "" }, { "a b", "x*", true } }) do
		runs = runs + 1
		local ok, message = pcall(O.EEex_Split, case[1], case[2], case[3], true)
		if ok or not tostring(message):find("matches an empty string", 1, true) then
			mismatches = mismatches + 1
			print("MISMATCH empty-match separator should raise: " .. ser(case) .. " -> " .. tostring(ok) .. " " .. tostring(message))
		end
	end
end

print(("runs=%d mismatches=%d"):format(runs, mismatches))
os.exit(mismatches == 0 and 0 or 1)
