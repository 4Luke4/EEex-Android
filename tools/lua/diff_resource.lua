-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- diff_resource.lua - differential test of our 2DA functions (lua/EEex_Resource.lua) against
-- upstream EEex's own EEex_Resource.lua, used as a read-only ORACLE (nothing of upstream is stored
-- in this repo). See docs/adr/0023.
--
-- Both files run in a sandbox over the same STUBBED C2DArray that logs every access in order: the
-- fields `m_nSizeX`, `m_nSizeY`, `m_default`, `m_pNamesX`, `m_pNamesY`, `m_pArray`, every
-- `getReference(i)` and `:get()` on them, and every native method call (`GetAtPoint`,
-- `GetAtLabels`, `FindColumnLabel`, `FindRowLabel`) with its arguments. The compared trace
-- therefore covers which fields are read, in which order, with which arguments, which GLOBALS are
-- called (a stubbed `EEex_Utility_ApplyItr`, `EEex_SetUDGCFunc`, `EEex_FreeUD` log themselves),
-- and the results (all values an iterator yields, how many calls a callback received).
--
-- Scenarios: every public function over a normal table, a one-column table and an empty one;
-- indexes inside, at the edges, outside and negative; labels that exist and that do not; early
-- stop with `true`, with a non-boolean true value and with a false value; the row/column
-- iterators with and without a label position (1, 2, 3 and past the end) and with a gap in the
-- column list; every instance-method alias (`array:getAtPoint(...)` and the like).
--
-- NOT compared, on purpose: `EEex_Resource_Load2DA` (it differs by design: upstream builds a
-- CResRef on a scratch stack through EEex_RunWithStackManager, we pass the string, ADR-0023
-- decision 3). Its observable result, a table with a finalizer attached, is covered by
-- tests/test_lua_resource.cpp.
--
-- Each scenario states nothing but its call: BOTH sides must give the same outcome, and a
-- built-in sanity run checks that the harness can fail (a deliberately wrong stub must differ).
--
-- WHAT THIS DOES NOT PROVE: the engine side (offsets, the real userdata, the natives) is checked
-- by tests/test_lua_resource.cpp and on a device (ADR-0023).
--
-- USAGE (inside `nix develop`)
--   git clone https://github.com/Bubb13/EEex /path/to/upstream-checkout    # outside this repo
--   $EEEX_LUA52_ROOT/bin/lua tools/lua/diff_resource.lua \
--       /path/to/upstream-checkout/EEex/copy/EEex_scripts/EEex_Resource.lua \
--       lua/EEex_Resource.lua
-- Prints `runs=N mismatches=0` and exits 0 when both agree. Not part of CI (needs a checkout).

local upstreamPath, oursPath = arg[1], arg[2]
if not upstreamPath or not oursPath then
	io.stderr:write("usage: lua diff_resource.lua <upstream EEex_Resource.lua> <our EEex_Resource.lua>\n")
	os.exit(2)
end

local dummy
dummy = setmetatable({}, { __index = function() return dummy end, __call = function() return dummy end })

--- A CString stub: `cell.m_pchData:get()` is what the functions use.
local function cstring(log, text)
	return { m_pchData = { get = function()
		log[#log + 1] = "get(" .. tostring(text) .. ")"
		return text
	end } }
end

--- A VariableArray<CString> stub over the Lua list `items` (0-based access like the engine).
local function variableArray(log, name, items)
	return { getReference = function(_, i)
		log[#log + 1] = name .. ":getReference(" .. tostring(i) .. ")"
		return cstring(log, items[i + 1])
	end }
end

--- Builds the stub table of one scenario. `spec` = { columns = {...}, rows = { {label, v1, v2..} }, default }.
--- `class` is the per-run `C2DArray` table the files under test fill with instance methods.
local function newArray(spec, log, class, wrong)
	local columns, rows = spec.columns, spec.rows
	local sizeX, sizeY = #columns + 1, #rows
	local namesX, namesY, cells = {}, {}, {}
	for i, label in ipairs(columns) do namesX[i] = label:upper() end
	namesX[sizeX] = ""
	for y, row in ipairs(rows) do
		namesY[y] = row[1]:upper()
		for x = 1, sizeX - 1 do cells[(y - 1) * sizeX + x] = row[x + 1] end
		cells[(y - 1) * sizeX + sizeX] = ""
	end
	local function cellAt(x, y)
		if x >= 0 and x < sizeX and y >= 0 and y < sizeY then
			return cstring(log, cells[y * sizeX + x + 1])
		end
		return cstring(log, spec.default)
	end
	local function find(list, count, label)
		label = label:upper()
		for i = 1, count do if list[i] == label then return i - 1 end end
		return -1
	end
	local fields = {
		m_nSizeX = function() return wrong and sizeX + 1 or sizeX end,
		m_nSizeY = function() return sizeY end,
		m_default = function() return cstring(log, spec.default) end,
		m_pNamesX = function() return variableArray(log, "namesX", namesX) end,
		m_pNamesY = function() return variableArray(log, "namesY", namesY) end,
		m_pArray = function() return variableArray(log, "cells", cells) end,
	}
	local natives = {
		GetAtPoint = function(_, x, y)
			log[#log + 1] = "GetAtPoint(" .. tostring(x) .. "," .. tostring(y) .. ")"
			return cellAt(x, y)
		end,
		GetAtLabels = function(_, c, r)
			log[#log + 1] = "GetAtLabels(" .. tostring(c) .. "," .. tostring(r) .. ")"
			local x, y = find(namesX, sizeX, c), find(namesY, sizeY, r)
			if x < 0 or y < 0 then return cstring(log, spec.default) end
			return cellAt(x, y)
		end,
		FindColumnLabel = function(_, label)
			log[#log + 1] = "FindColumnLabel(" .. tostring(label) .. ")"
			return find(namesX, sizeX, label)
		end,
		FindRowLabel = function(_, label)
			log[#log + 1] = "FindRowLabel(" .. tostring(label) .. ")"
			return find(namesY, sizeY, label)
		end,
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
	return tostring(value)
end

--- Runs `scenario.call(env, array)` against the file at `path`; returns the result and the log.
local function trace(path, spec, scenario, wrong)
	local log = {}
	local class = {}
	local env = setmetatable({}, { __index = function(_, k) return dummy end })
	for _, name in ipairs({ "xpcall", "pcall", "debug", "tostring", "type", "select", "pairs", "ipairs",
	                        "error", "setmetatable", "string", "math", "table", "next", "unpack" }) do
		rawset(env, name, _G[name])
	end
	rawset(env, "C2DArray", class)
	rawset(env, "EEex_SetUDGCFunc", function(_, f) log[#log + 1] = "SetUDGCFunc(" .. type(f) .. ")" end)
	rawset(env, "EEex_FreeUD", function() log[#log + 1] = "FreeUD" end)
	-- Both files call this global for the "row values" iterators: log it and apply like a map.
	rawset(env, "EEex_Utility_ApplyItr", function(itr, f)
		log[#log + 1] = "ApplyItr"
		return function()
			local row = itr()
			if row == nil then return nil end
			return f(row)
		end
	end)
	assert(loadfile(path, "t", env))()
	local array = newArray(spec, log, class, wrong)
	local ok, result = pcall(scenario.call, env, array, log)
	return (ok and "ok:" or "error:") .. (ok and show(result) or "") , log
end

-- ---- The scenarios ------------------------------------------------------------------------------

local tables = {
	normal = { default = "*", columns = { "Alpha", "Beta", "Gamma" },
	           rows = { { "r1", "A1", "B1", "C1" }, { "r2", "A2", "B2", "C2" }, { "R3", "X", "W", "q" } } },
	single = { default = "-", columns = { "Only" }, rows = { { "row", "v" } } },
	empty = { default = "0", columns = {}, rows = {} },
}

--- Collects everything an iterator function yields (all results of every step) into one list.
local function drain(itr)
	local out = {}
	local steps = 0
	while steps < 20 do
		local first = { itr() }
		if first[1] == nil then break end
		out[#out + 1] = "[" .. show(first) .. "]"
		steps = steps + 1
	end
	return out
end

local scenarios = {}
local function add(name, call) scenarios[#scenarios + 1] = { name = name, call = call } end

for _, i in ipairs({ -1, 0, 1, 2, 3, 4 }) do
	add("columnLabel " .. i, function(env, a) return env.EEex_Resource_Get2DAColumnLabel(a, i) end)
	add("rowLabel " .. i, function(env, a) return env.EEex_Resource_Get2DARowLabel(a, i) end)
	add("instance getColumnLabel " .. i, function(_, a) return a:getColumnLabel(i) end)
	add("instance getRowLabel " .. i, function(_, a) return a:getRowLabel(i) end)
end
add("default", function(env, a) return env.EEex_Resource_Get2DADefault(a) end)
add("dimensions", function(env, a) return { env.EEex_Resource_Get2DADimensions(a) } end)
add("maxIndices", function(env, a) return { env.EEex_Resource_GetMax2DAIndices(a) } end)
add("instance default/dimensions/max", function(_, a)
	return { a:getDefault(), a:getDimensions(), a:getMaxIndices() }
end)
for _, x in ipairs({ -1, 0, 1, 2, 3, 4 }) do
	for _, y in ipairs({ -1, 0, 1, 2, 3 }) do
		add("point " .. x .. "," .. y, function(env, a) return env.EEex_Resource_GetAt2DAPoint(a, x, y) end)
	end
end
add("instance getAtPoint", function(_, a) return a:getAtPoint(1, 1) end)
for _, c in ipairs({ "alpha", "BETA", "gamma", "nope", "" }) do
	for _, r in ipairs({ "r1", "R2", "r3", "nope", "" }) do
		add("labels " .. c .. "," .. r, function(env, a) return env.EEex_Resource_GetAt2DALabels(a, c, r) end)
	end
end
add("instance getAtLabels", function(_, a) return a:getAtLabels("beta", "r2") end)
for _, label in ipairs({ "alpha", "GAMMA", "nope" }) do
	add("findColumnLabel " .. label, function(env, a) return env.EEex_Resource_Find2DAColumnLabel(a, label) end)
	add("findRowLabel " .. label, function(env, a) return env.EEex_Resource_Find2DARowLabel(a, label) end)
	add("instance findLabels " .. label, function(_, a) return { a:findColumnLabel(label), a:findRowLabel(label) } end)
end
for _, needle in ipairs({ "x", "X", "w", "q", "Q", "b2", "B2", "nothing" }) do
	for _, index in ipairs({ -1, 0, 1, 2, 3, 5 }) do
		add("findColumnIndex " .. index .. needle, function(env, a) return env.EEex_Resource_Find2DAColumnIndex(a, index, needle) end)
		add("findRowIndex " .. index .. needle, function(env, a) return env.EEex_Resource_Find2DARowIndex(a, index, needle) end)
	end
end
add("instance findColumnIndex/findRowIndex", function(_, a) return { a:findColumnIndex(2, "w"), a:findRowIndex(1, "B2") } end)

--- A callback that records its calls and stops according to `mode`.
local function callback(calls, mode)
	return function(i, value)
		calls[#calls + 1] = tostring(i) .. "=" .. tostring(value)
		if mode == "stop2" then return #calls == 2 end
		if mode == "truthy" then return "yes" end
		if mode == "false" then return false end
		return nil
	end
end
for _, mode in ipairs({ "none", "stop2", "truthy", "false" }) do
	for _, index in ipairs({ -1, 0, 1, 2, 3, 4 }) do
		add("iterateColumnIndex " .. index .. mode, function(env, a)
			local calls = {}
			env.EEex_Resource_Iterate2DAColumnIndex(a, index, callback(calls, mode))
			return calls
		end)
		add("iterateRowIndex " .. index .. mode, function(env, a)
			local calls = {}
			env.EEex_Resource_Iterate2DARowIndex(a, index, callback(calls, mode))
			return calls
		end)
	end
	for _, label in ipairs({ "alpha", "GAMMA", "nope" }) do
		add("iterateColumnLabel " .. label .. mode, function(env, a)
			local calls = {}
			env.EEex_Resource_Iterate2DAColumnLabel(a, label, callback(calls, mode))
			return calls
		end)
	end
	for _, label in ipairs({ "r1", "R3", "nope" }) do
		add("iterateRowLabel " .. label .. mode, function(env, a)
			local calls = {}
			env.EEex_Resource_Iterate2DARowLabel(a, label, callback(calls, mode))
			return calls
		end)
	end
end
add("instance iterate*", function(_, a)
	local calls = {}
	a:iterateColumnIndex(0, callback(calls)) a:iterateRowIndex(1, callback(calls))
	a:iterateColumnLabel("beta", callback(calls)) a:iterateRowLabel("r3", callback(calls))
	return calls
end)
for _, labelFlag in ipairs({ false, true }) do
	add("rowTable " .. tostring(labelFlag), function(env, a)
		local rows = {}
		for _, row in ipairs(drain(env.EEex_Resource_Get2DARowTableIterator(a, labelFlag))) do rows[#rows + 1] = row end
		return rows
	end)
	add("rowTableItr alias " .. tostring(labelFlag), function(env, a)
		return drain(env.EEex_Resource_Get2DARowTableItr(a, labelFlag))
	end)
	add("instance rowTable " .. tostring(labelFlag), function(_, a)
		return { table.concat(drain(a:getRowTableIterator(labelFlag)), ";"), table.concat(drain(a:getRowTableItr(labelFlag)), ";") }
	end)
	add("rowValues " .. tostring(labelFlag), function(env, a)
		return drain(env.EEex_Resource_Get2DARowValuesIterator(a, labelFlag))
	end)
	add("instance rowValues " .. tostring(labelFlag), function(_, a)
		return { table.concat(drain(a:getRowValuesIterator(labelFlag)), ";"), table.concat(drain(a:getRowValuesItr(labelFlag)), ";") }
	end)
end
for _, labelI in ipairs({ "nil", 1, 2, 3, 4 }) do
	local position = labelI ~= "nil" and labelI or nil
	for name, columns in pairs({ one = { 0 }, two = { 1, 0 }, three = { 2, 1, 0 }, gap = { 0, nil, 2 }, outside = { 5, -1 } }) do
		add("rowColumns " .. tostring(labelI) .. name, function(env, a)
			return drain(env.EEex_Resource_Get2DARowColumnsIterator(a, position, table.unpack(columns, 1, 3)))
		end)
		add("instance rowColumnsItr " .. tostring(labelI) .. name, function(_, a)
			return drain(a:getRowColumnsItr(position, table.unpack(columns, 1, 3)))
		end)
	end
	for name, labels in pairs({ one = { "alpha" }, two = { "gamma", "BETA" }, missing = { "nope", "alpha" }, gap = { "alpha", nil, "beta" } }) do
		add("rowColumnsByLabel " .. tostring(labelI) .. name, function(env, a)
			return drain(env.EEex_Resource_Get2DARowColumnsByLabelIterator(a, position, table.unpack(labels, 1, 3)))
		end)
		add("instance rowColumnsByLabelItr " .. tostring(labelI) .. name, function(_, a)
			return drain(a:getRowColumnsByLabelItr(position, table.unpack(labels, 1, 3)))
		end)
	end
end
add("free", function(env, a) env.EEex_Resource_Free2DA(a) return "freed" end)
add("instance free", function(_, a) a:free() return "freed" end)

-- ---- Running them ---------------------------------------------------------------------------------

local runs, mismatches = 0, 0
for tableName, spec in pairs(tables) do
	for _, scenario in ipairs(scenarios) do
		local theirs, theirLog = trace(upstreamPath, spec, scenario, false)
		local ours, ourLog = trace(oursPath, spec, scenario, false)
		runs = runs + 1
		local a, b = theirs .. "\n" .. table.concat(theirLog, "|"), ours .. "\n" .. table.concat(ourLog, "|")
		if a ~= b then
			mismatches = mismatches + 1
			print("MISMATCH [" .. tableName .. "] " .. scenario.name)
			print("  upstream: " .. a:gsub("\n", " // "))
			print("  ours:     " .. b:gsub("\n", " // "))
		end
	end
end

-- Sanity: the harness must be able to fail. A stub that lies about `m_nSizeX` has to change at
-- least one result, or the comparison above would prove nothing.
local detected = 0
for _, scenario in ipairs(scenarios) do
	local honest = trace(oursPath, tables.normal, scenario, false)
	local lying = trace(oursPath, tables.normal, scenario, true)
	if honest ~= lying then detected = detected + 1 end
end
if detected == 0 then
	print("SANITY FAILED: a wrong stub changed no result")
	mismatches = mismatches + 1
end

print(string.format("runs=%d mismatches=%d (a wrong m_nSizeX changes %d result(s))", runs, mismatches, detected))
os.exit(mismatches == 0 and 0 or 1)
