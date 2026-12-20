-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- diff_resource_ids.lua - differential test of our IDS functions (the IDS part of
-- lua/EEex_Resource.lua) against upstream EEex's own EEex_Resource.lua, used as a read-only ORACLE
-- (nothing of upstream is stored in this repo). See docs/adr/0024.
--
-- Both files run in a sandbox over the same STUBBED CAIIdList that logs every access in order:
-- the fields `m_nArray`, `m_pIdArray` and `m_idList`, every `get(i)` on the array, the fields of
-- every entry (`m_id`, `m_line`, `m_start`) and the `:get()` of their texts, and every native
-- method call. The global `EEex_Utility_IterateCPtrList` is a logging stub that walks the entries
-- in file order and honours an early stop, and `EEex_SetUDGCFunc` / `EEex_FreeUD` log themselves.
-- The compared trace therefore covers which fields are read, in which order, which GLOBALS are
-- called, and the results.
--
-- Scenarios: every public function and every instance-method name, over a list WITHOUT the array
-- (linear walk) and a list WITH it (holes, a duplicated id, ids past the end), an empty list, ids
-- inside / at the edges / outside, early stop with `true`, a non-boolean true value and a false
-- value, and a replaced instance method (the functions must call THE INSTANCE METHODS).
--
-- NOT compared, on purpose:
--   * `EEex_Resource_LoadIDS` (it differs by design: upstream builds a CResRef on a scratch stack
--     through EEex_RunWithStackManager, we pass the string, ADR-0024 decision 3). Its observable
--     result, a list with a finalizer, is covered by tests/test_lua_ids.cpp.
--   * `getEntry` of a NEGATIVE id on a list that has the array (ADR-0024 decision 4: upstream
--     reads before the array, we answer nil).
--
-- A built-in sanity run checks that the harness can fail (a stub with a wrong `m_nArray` must
-- change at least one result).
--
-- USAGE (inside `nix develop`)
--   git clone https://github.com/Bubb13/EEex /path/to/upstream-checkout    # outside this repo
--   $EEEX_LUA52_ROOT/bin/lua tools/lua/diff_resource_ids.lua \
--       /path/to/upstream-checkout/EEex/copy/EEex_scripts/EEex_Resource.lua \
--       lua/EEex_Resource.lua
-- Prints `runs=N mismatches=0` and exits 0 when both agree. Not part of CI (needs a checkout).

local upstreamPath, oursPath = arg[1], arg[2]
if not upstreamPath or not oursPath then
	io.stderr:write("usage: lua diff_resource_ids.lua <upstream EEex_Resource.lua> <our EEex_Resource.lua>\n")
	os.exit(2)
end

local dummy
dummy = setmetatable({}, { __index = function() return dummy end, __call = function() return dummy end })

--- A CString stub: `entry.m_line.m_pchData:get()` is what the functions use.
local function cstring(log, text)
	return { m_pchData = { get = function()
		log[#log + 1] = "get(" .. tostring(text) .. ")"
		return text
	end } }
end

--- A CAIId stub.
local function newEntry(log, row)
	local fields = {
		m_id = function() return row.id end,
		m_line = function() return cstring(log, row.line) end,
		m_start = function() return cstring(log, row.start) end,
	}
	return setmetatable({}, { __index = function(_, k)
		if fields[k] then
			log[#log + 1] = "entry." .. k
			return fields[k]()
		end
	end })
end

--- Builds the stub list of one scenario. `spec` = { rows = { {id, line, start} ... }, cached }.
--- `class` is the per-run `CAIIdList` table the files under test fill with instance methods.
local function newList(spec, log, class, wrong)
	local entries = {}
	for i, row in ipairs(spec.rows) do
		entries[i] = newEntry(log, { id = row[1], line = row[2], start = row[3] })
	end
	local byId, highest = {}, -1
	if spec.cached then
		for i, row in ipairs(spec.rows) do
			byId[row[1]] = entries[i]  -- the last line of a duplicated id wins, as the engine's loader
			if row[1] > highest then highest = row[1] end
		end
	end
	local idList = { entries = entries }
	local fields = {
		m_nArray = function() return (spec.cached and highest + 1 or 0) + (wrong and 1 or 0) end,
		m_pIdArray = function()
			if not spec.cached then return nil end
			return { get = function(_, i)
				log[#log + 1] = "array:get(" .. tostring(i) .. ")"
				return byId[i]
			end }
		end,
		m_idList = function() return idList end,
	}
	local natives = {
		Destruct = function() log[#log + 1] = "Destruct" end,
	}
	return setmetatable({}, { __index = function(_, k)
		if fields[k] then
			log[#log + 1] = "." .. k
			return fields[k]()
		end
		if natives[k] then return natives[k] end
		return class[k]  -- instance methods the file under test assigned
	end })
end

local show
function show(value)
	if type(value) == "table" then
		local parts = {}
		for i = 1, #value do parts[i] = show(value[i]) end
		return "{" .. table.concat(parts, ",") .. "}"
	end
	if type(value) == "userdata" then return "entry" end
	if type(value) == "table" then return "table" end
	return tostring(value)
end

--- Runs `scenario.call(env, list)` against the file at `path`; returns the result and the log.
local function trace(path, spec, scenario, wrong)
	local log = {}
	local class = {}
	local env = setmetatable({}, { __index = function() return dummy end })
	for _, name in ipairs({ "xpcall", "pcall", "debug", "tostring", "type", "select", "pairs", "ipairs",
	                        "error", "setmetatable", "string", "math", "table", "next", "unpack" }) do
		rawset(env, name, _G[name])
	end
	rawset(env, "CAIIdList", class)
	rawset(env, "EEex_SetUDGCFunc", function(_, f) log[#log + 1] = "SetUDGCFunc(" .. type(f) .. ")" end)
	rawset(env, "EEex_FreeUD", function() log[#log + 1] = "FreeUD" end)
	-- Both files hand `m_idList` to this global: log it and walk the entries in file order.
	rawset(env, "EEex_Utility_IterateCPtrList", function(list, func)
		log[#log + 1] = "IterateCPtrList"
		for _, entry in ipairs(list.entries) do
			if func(entry) then return end
		end
	end)
	assert(loadfile(path, "t", env))()
	local list = newList(spec, log, class, wrong)
	local ok, result = pcall(scenario.call, env, list, log, class)
	return (ok and "ok:" or "error:") .. (ok and show(result) or ""), log
end

-- ---- The scenarios ------------------------------------------------------------------------------

local rows = {
	{ 5, "FIVE(X)", "FIVE" }, { 2, "TWO", "TWO" }, { 7, "SEVEN(A,B)", "SEVEN" },
	{ 7, "SEVEN_AGAIN", "SEVEN_AGAIN" }, { 0, "ZERO", "ZERO" }, { 12, "TWELVE()", "TWELVE" },
}
local lists = {
	linear = { rows = rows, cached = false },
	cached = { rows = rows, cached = true },
	negative = { rows = { { -5, "MINUS_FIVE", "MINUS_FIVE" }, { 3, "THREE", "THREE" } }, cached = false },
	empty = { rows = {}, cached = false },
	emptyCached = { rows = {}, cached = true },
}

local scenarios = {}
local function add(name, call, onlyUncached)
	scenarios[#scenarios + 1] = { name = name, call = call, onlyUncached = onlyUncached }
end

-- Negative ids are compared on lists WITHOUT the array only (named difference, see above).
for _, id in ipairs({ -5, -1, 0, 1, 2, 3, 5, 6, 7, 8, 11, 12, 13, 1000 }) do
	local negative = id < 0
	add("getEntry " .. id, function(env, l) local e = env.EEex_Resource_GetIDSEntry(l, id) return e and e.m_id or "nil" end, negative)
	add("getLine " .. id, function(env, l) return env.EEex_Resource_GetIDSLine(l, id) end, negative)
	add("getStart " .. id, function(env, l) return env.EEex_Resource_GetIDSStart(l, id) end, negative)
	add("hasID " .. id, function(env, l) return env.EEex_Resource_IDSHasID(l, id) end, negative)
	add("instance " .. id, function(_, l)
		local e = l:getEntry(id)
		return { e and e.m_id or "nil", l:getLine(id), l:getStart(id), l:hasID(id) }
	end, negative)
end
add("count", function(env, l) return env.EEex_Resource_GetIDSCount(l) end)
add("instance count", function(_, l) return l:getCount() end)

--- A callback that records its calls and stops according to `mode`.
local function entryCallback(calls, mode)
	return function(entry)
		calls[#calls + 1] = tostring(entry.m_id)
		if mode == "stop2" then return #calls == 2 end
		if mode == "truthy" then return "yes" end
		if mode == "false" then return false end
		return nil
	end
end
local function unpackedCallback(calls, mode)
	return function(id, line, start)
		calls[#calls + 1] = tostring(id) .. "=" .. tostring(line) .. "/" .. tostring(start)
		if mode == "stop2" then return #calls == 2 end
		if mode == "truthy" then return "yes" end
		if mode == "false" then return false end
		return nil
	end
end
for _, mode in ipairs({ "none", "stop2", "truthy", "false" }) do
	add("iterateEntries " .. mode, function(env, l)
		local calls = {}
		env.EEex_Resource_IterateIDSEntries(l, entryCallback(calls, mode))
		return calls
	end)
	add("iterateUnpacked " .. mode, function(env, l)
		local calls = {}
		env.EEex_Resource_IterateUnpackedIDSEntries(l, unpackedCallback(calls, mode))
		return calls
	end)
	add("instance iterate " .. mode, function(_, l)
		local calls = {}
		l:iterateEntries(entryCallback(calls, mode))
		l:iterateUnpackedEntries(unpackedCallback(calls, mode))
		return calls
	end)
end
add("free", function(env, l) env.EEex_Resource_FreeIDS(l) return "freed" end)
add("instance free", function(_, l) l:free() return "freed" end)

-- The functions must call the INSTANCE methods: replace each one and look at what is called.
add("replaced getEntry", function(env, l, log, class)
	class.getEntry = function(_, id) log[#log + 1] = "custom getEntry(" .. tostring(id) .. ")" return nil end
	return { env.EEex_Resource_GetIDSLine(l, 5), env.EEex_Resource_GetIDSStart(l, 5), env.EEex_Resource_IDSHasID(l, 5) }
end)
add("replaced iterateEntries", function(env, l, log, class)
	class.iterateEntries = function(_, f) log[#log + 1] = "custom iterateEntries" f({ m_id = 99, m_line = cstring(log, "L"), m_start = cstring(log, "S") }) end
	local calls = {}
	env.EEex_Resource_IterateUnpackedIDSEntries(l, unpackedCallback(calls, "none"))
	return { calls, env.EEex_Resource_GetIDSLine(l, 99) }
end, true)

-- ---- Running them ---------------------------------------------------------------------------------

local runs, mismatches = 0, 0
for listName, spec in pairs(lists) do
	for _, scenario in ipairs(scenarios) do
		-- Negative ids on a list that builds the array are excluded (named difference).
		if not (scenario.onlyUncached and spec.cached) then
			local theirs, theirLog = trace(upstreamPath, spec, scenario, false)
			local ours, ourLog = trace(oursPath, spec, scenario, false)
			runs = runs + 1
			local a, b = theirs .. "\n" .. table.concat(theirLog, "|"), ours .. "\n" .. table.concat(ourLog, "|")
			if a ~= b then
				mismatches = mismatches + 1
				print("MISMATCH [" .. listName .. "] " .. scenario.name)
				print("  upstream: " .. a:gsub("\n", " // "))
				print("  ours:     " .. b:gsub("\n", " // "))
			end
		end
	end
end

-- Sanity: the harness must be able to fail. A stub that lies about `m_nArray` has to change at
-- least one result, or the comparison above would prove nothing.
local detected = 0
for _, scenario in ipairs(scenarios) do
	if not scenario.onlyUncached then
		local honest = trace(oursPath, lists.cached, scenario, false)
		local lying = trace(oursPath, lists.cached, scenario, true)
		if honest ~= lying then detected = detected + 1 end
	end
end
if detected == 0 then
	print("SANITY FAILED: a wrong stub changed no result")
	mismatches = mismatches + 1
end

print(string.format("runs=%d mismatches=%d (a wrong m_nArray changes %d result(s))", runs, mismatches, detected))
os.exit(mismatches == 0 and 0 or 1)
