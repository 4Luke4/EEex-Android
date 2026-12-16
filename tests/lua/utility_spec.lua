-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- utility_spec.lua - executable specification of lua/EEex_Utility.lua.
--
-- Run by tests/test_lua_utility.cpp in a Lua 5.2 state where the embedded chunks have already run.
-- Each check states one observable behaviour; the text in the comments IS the specification (it was
-- derived from reading how the upstream EEex functions behave, see docs/adr/0008). The chunk
-- returns "" when everything holds, otherwise one line per failed check.

local failures = {}
local function check(condition, description)
	if not condition then
		failures[#failures + 1] = description
	end
end

-- Runs f and returns its results packed in a table, with .n the count (nil results included).
local function pack(...)
	return { n = select("#", ...), ... }
end

-- Drains an iterator into an array of element tables (with .n), stopping at the first nil.
local function drain(iterator, limit)
	local elements = {}
	for _ = 1, limit or 1000 do
		local element = pack(iterator())
		if element[1] == nil then
			return elements
		end
		elements[#elements + 1] = element
	end
	error("iterator did not finish")
end

local function firsts(iterator)
	local out = {}
	for _, element in ipairs(drain(iterator)) do
		out[#out + 1] = element[1]
	end
	return out
end

local function same(a, b)
	if #a ~= #b then
		return false
	end
	for i = 1, #a do
		if a[i] ~= b[i] then
			return false
		end
	end
	return true
end

local function show(t)
	local parts = {}
	for i = 1, #t do
		parts[i] = tostring(t[i])
	end
	return "{" .. table.concat(parts, ",") .. "}"
end

local function checkSeq(actual, expected, description)
	check(same(actual, expected), description .. ": got " .. show(actual) .. ", want " .. show(expected))
end

-- An iterator over the array t, for building inputs; counts how often it is called.
local function counting(t)
	local state = { calls = 0 }
	local i = 0
	state.iterator = function()
		state.calls = state.calls + 1
		i = i + 1
		return t[i]
	end
	return state
end

----------------------------------------------------------------------------------------------
-- TableIterator / ValuesIterator
----------------------------------------------------------------------------------------------
checkSeq(firsts(EEex_Utility_TableIterator({ 10, 20, 30 })), { 10, 20, 30 }, "TableIterator yields the array in order")
checkSeq(firsts(EEex_Utility_TableIterator({})), {}, "TableIterator on an empty table is finished")
checkSeq(firsts(EEex_Utility_TableIterator({ 1, 2, nil, 4 })), { 1, 2 }, "TableIterator stops at the first nil")
do
	-- `false` is a real value for the table iterator itself, but the protocol ends on nil only.
	local it = EEex_Utility_TableIterator({ false, 5 })
	check(it() == false and it() == 5 and it() == nil, "TableIterator returns false elements and ends only at nil")
	local viaIndex = setmetatable({}, { __index = function(_, i) if i <= 2 then return i * 11 end end })
	checkSeq(firsts(EEex_Utility_TableIterator(viaIndex)), { 11, 22 }, "TableIterator reads through __index")
	local it2 = EEex_Utility_TableIterator({ 1 })
	it2(); it2()
	check(it2() == nil and it2() == nil, "TableIterator stays finished")
end
checkSeq(firsts(EEex_Utility_ValuesIterator(7, 8, 9)), { 7, 8, 9 }, "ValuesIterator yields its arguments")
checkSeq(firsts(EEex_Utility_ValuesIterator()), {}, "ValuesIterator() is finished")
checkSeq(firsts(EEex_Utility_ValuesIterator(1, nil, 3)), { 1 }, "ValuesIterator stops at the first nil argument")

----------------------------------------------------------------------------------------------
-- RangeIterator
----------------------------------------------------------------------------------------------
checkSeq(firsts(EEex_Utility_RangeIterator(1, 5)), { 1, 2, 3, 4, 5 }, "RangeIterator is inclusive of both bounds")
checkSeq(firsts(EEex_Utility_RangeIterator(5, 1)), {}, "RangeIterator with lower > upper is empty")
checkSeq(firsts(EEex_Utility_RangeIterator(3, 3)), { 3 }, "RangeIterator with equal bounds yields one value")
checkSeq(firsts(EEex_Utility_RangeIterator(0, 10, function(i) return i + 4 end)), { 0, 4, 8 }, "RangeIterator uses stepFunc")
checkSeq(firsts(EEex_Utility_RangeIterator(1, 10, nil, 8)), { 8, 9, 10 }, "RangeIterator starts at startI")
checkSeq(firsts(EEex_Utility_RangeIterator(1, 3, nil, false)), { 1, 2, 3 }, "RangeIterator treats a false startI as nil")
checkSeq(firsts(EEex_Utility_RangeIterator(1, 5, nil, 0)), {}, "RangeIterator: a startI below the range is finished at once")
checkSeq(firsts(EEex_Utility_RangeIterator(1, 5, nil, 9)), {}, "RangeIterator: a startI above the range is finished at once")
checkSeq(firsts(EEex_Utility_RangeIterator(0, 1, function(i) return i + 0.25 end)), { 0, 0.25, 0.5, 0.75, 1 }, "RangeIterator accepts fractional steps")
checkSeq(firsts(EEex_Utility_RangeIterator(10, 1, function(i) return i - 3 end, 10)), {}, "RangeIterator: lower > upper is empty even when stepping down")
checkSeq(firsts(EEex_Utility_RangeIterator(1, 10, function(i) return i - 3 end, 10)), { 10, 7, 4, 1 }, "RangeIterator can step downwards between its bounds")
do
	local it = EEex_Utility_RangeIterator(1, 2)
	it(); it()
	check(it() == nil and it() == nil, "RangeIterator stays finished")
	local steps = 0
	local counted = EEex_Utility_RangeIterator(1, 3, function(i) steps = steps + 1 return i + 1 end)
	drain(counted)
	check(steps == 3, "RangeIterator calls stepFunc once per value returned")
	check(not pcall(EEex_Utility_RangeIterator(1, 2, false)), "RangeIterator calls a false stepFunc (only nil selects the default)")
	check(not pcall(EEex_Utility_RangeIterator("a", 2)), "RangeIterator with a non-number bound fails when iterated")
end

----------------------------------------------------------------------------------------------
-- ChainIteratorsTable / ChainIterators
----------------------------------------------------------------------------------------------
do
	local chained = EEex_Utility_ChainIteratorsTable({ EEex_Utility_ValuesIterator(1, 2), EEex_Utility_ValuesIterator(), EEex_Utility_ValuesIterator(3) })
	checkSeq(firsts(chained), { 1, 2, 3 }, "ChainIteratorsTable concatenates, skipping empty iterators")
	checkSeq(firsts(EEex_Utility_ChainIteratorsTable({})), {}, "ChainIteratorsTable({}) is finished")
	local it = EEex_Utility_ChainIteratorsTable({})
	check(it() == nil and it() == nil, "an empty chain stays finished")
	local done = EEex_Utility_ChainIteratorsTable({ EEex_Utility_ValuesIterator(1) })
	done(); done()
	check(done() == nil and done() == nil, "a chain stays finished after its last iterator")

	-- multi-value elements pass through whole
	local pairsIt = function()
		local i = 0
		return function() i = i + 1 if i <= 2 then return i, i * 10 end end
	end
	local e = drain(EEex_Utility_ChainIteratorsTable({ pairsIt(), pairsIt() }))
	check(#e == 4 and e[3][1] == 1 and e[3][2] == 10 and e[4][2] == 20, "ChainIteratorsTable keeps all values of an element")

	-- laziness: the list is read when needed, and ends at its first nil entry
	local calls = { 0, 0 }
	local a = function() calls[1] = calls[1] + 1 end
	local b = function() calls[2] = calls[2] + 1 end
	local lazy = EEex_Utility_ChainIteratorsTable({ a, b })
	check(calls[1] == 0 and calls[2] == 0, "ChainIteratorsTable calls nothing while being built")
	lazy()
	check(calls[1] == 1 and calls[2] == 1, "an exhausted iterator (nil first value) hands over to the next one")
	checkSeq(firsts(EEex_Utility_ChainIteratorsTable({ EEex_Utility_ValuesIterator(1), nil, EEex_Utility_ValuesIterator(2) })), { 1 }, "the list of iterators ends at its first nil entry")
	check(not pcall(EEex_Utility_ChainIteratorsTable({ 5 })), "a non-function entry fails when reached")
end
checkSeq(firsts(EEex_Utility_ChainIterators(EEex_Utility_ValuesIterator(1), EEex_Utility_ValuesIterator(2, 3))), { 1, 2, 3 }, "ChainIterators takes iterators as arguments")
checkSeq(firsts(EEex_Utility_ChainIterators()), {}, "ChainIterators() is finished")

----------------------------------------------------------------------------------------------
-- ChainIteratorGeneratorsTable / ChainIteratorGenerators
----------------------------------------------------------------------------------------------
do
	local log = {}
	-- A generator that hands out one iterator per batch of values, then nil. `batches` may be empty.
	local function gen(name, ...)
		local batches = { ... }
		local position = 0
		return function()
			log[#log + 1] = name
			position = position + 1
			local batch = batches[position]
			if batch == nil then
				return nil -- no more iterators from this generator
			end
			return EEex_Utility_TableIterator(batch)
		end
	end
	local chained = EEex_Utility_ChainIteratorGeneratorsTable({ gen("a", { 1, 2 }, { 3 }), gen("empty"), gen("c", { 4 }) })
	check(same(log, { "a" }), "only the first generator is called when the chain is built")
	checkSeq(firsts(chained), { 1, 2, 3, 4 }, "a generator is called again and again, each call supplying another iterator, until it returns nil")
	check(same(log, { "a", "a", "a", "empty", "c", "c" }), "calls: a (iterator 1), a (iterator 2), a (nil), then the next generator, ...; never reordered or repeated after nil")

	check(EEex_Utility_ChainIteratorGeneratorsTable({})() == nil, "no generators: finished")
	log = {}
	local onlyDecliners = EEex_Utility_ChainIteratorGeneratorsTable({ gen("x"), gen("y") })
	check(onlyDecliners() == nil and same(log, { "x", "y" }), "generators that supply nothing give a finished iterator")
	check(onlyDecliners() == nil and same(log, { "x", "y" }), "...which stays finished without calling anything again")
	log = {}
	checkSeq(firsts(EEex_Utility_ChainIteratorGeneratorsTable({ gen("p", { 1 }), nil, gen("q", { 2 }) })), { 1 }, "the generator list ends at its first nil entry")
	check(same(log, { "p", "p" }), "no generator after the list's end is called")
	check(not pcall(EEex_Utility_ChainIteratorGeneratorsTable, { 7 }), "a non-function generator fails when it is called")

	-- an exhausted iterator (nil first value) hands over to the generator's next iterator, mid-iteration
	log = {}
	local mixed = EEex_Utility_ChainIteratorGeneratorsTable({ gen("m", {}, { 5 }, {}, { 6 }) })
	checkSeq(firsts(mixed), { 5, 6 }, "empty iterators from a generator are skipped")
end
do
	local function once(value)
		local handed = false
		return function()
			if handed then
				return nil
			end
			handed = true
			return EEex_Utility_ValuesIterator(value)
		end
	end
	checkSeq(firsts(EEex_Utility_ChainIteratorGenerators(once(1), once(2))), { 1, 2 }, "ChainIteratorGenerators takes generators as arguments")
end
checkSeq(firsts(EEex_Utility_ChainIteratorGenerators()), {}, "ChainIteratorGenerators() is finished")

----------------------------------------------------------------------------------------------
-- SelectIterator / CollectIteratorValue
----------------------------------------------------------------------------------------------
do
	local function triples()
		local i = 0
		-- ends with an explicit nil: an iterator that returns NO values would make select(-1) raise
		return function() i = i + 1 if i <= 2 then return "a" .. i, "b" .. i, "c" .. i end return nil end
	end
	local e = drain(EEex_Utility_SelectIterator(2, triples()))
	check(#e == 2 and e.n == nil and e[1].n == 2 and e[1][1] == "b1" and e[1][2] == "c1", "SelectIterator(2, ...) returns the 2nd value AND everything after it")
	e = drain(EEex_Utility_SelectIterator(1, triples()))
	check(e[1].n == 3 and e[2][3] == "c2", "SelectIterator(1, ...) returns the whole element")
	e = drain(EEex_Utility_SelectIterator(-1, triples()))
	check(#e == 2 and e[1].n == 1 and e[1][1] == "c1", "SelectIterator(-1, ...) returns the last value")
	check(EEex_Utility_SelectIterator(5, triples())() == nil, "selecting past the element's end gives nothing")
	check(not pcall(EEex_Utility_SelectIterator(0, triples())), "SelectIterator(0, ...) raises select's error when iterated")
	local finished = EEex_Utility_SelectIterator(1, function() return nil end)
	check(finished() == nil, "SelectIterator passes the end of the underlying iterator through")

	checkSeq(EEex_Utility_CollectIteratorValue(2, triples()), { "b1", "b2" }, "CollectIteratorValue collects one value per element")
	checkSeq(EEex_Utility_CollectIteratorValue(1, EEex_Utility_ValuesIterator(5, 6)), { 5, 6 }, "CollectIteratorValue(1, ...) collects first values")
	checkSeq(EEex_Utility_CollectIteratorValue(1, EEex_Utility_ValuesIterator()), {}, "CollectIteratorValue of nothing is empty")
	checkSeq(EEex_Utility_CollectIteratorValue(1, EEex_Utility_ValuesIterator(false, 5)), { false, 5 }, "CollectIteratorValue keeps false values (only nil ends the collection)")
	local holes = function() local n = 0 return function() n = n + 1 if n == 1 then return 1, nil end if n == 2 then return 2, 3 end end end
	checkSeq(EEex_Utility_CollectIteratorValue(2, holes()), {}, "CollectIteratorValue stops at an element whose selected value is nil")
end

----------------------------------------------------------------------------------------------
-- ApplyIterator / MutateIterator / FilterIterator
----------------------------------------------------------------------------------------------
do
	local doubled = EEex_Utility_ApplyIterator(EEex_Utility_ValuesIterator(1, 2, 3), function(v) return v * 2 end)
	checkSeq(firsts(doubled), { 2, 4, 6 }, "ApplyIterator maps each element")
	local multi = function() local n = 0 return function() n = n + 1 if n <= 2 then return n, n + 10 end end end
	local sums = EEex_Utility_ApplyIterator(multi(), function(a, b) return a + b end)
	checkSeq(firsts(sums), { 12, 14 }, "ApplyIterator passes all values of an element to func")
	local twice = EEex_Utility_ApplyIterator(EEex_Utility_ValuesIterator(1), function(v) return v, v + 1 end)
	local e = pack(twice())
	check(e.n == 2 and e[1] == 1 and e[2] == 2, "ApplyIterator returns every value func returns")
	local early = EEex_Utility_ApplyIterator(EEex_Utility_ValuesIterator(1, 2, 3), function(v) if v < 2 then return v end end)
	checkSeq(firsts(early), { 1 }, "ApplyIterator: a func result of nil ends the iteration")
	local source = counting({ 1 })
	local lazyApply = EEex_Utility_ApplyIterator(source.iterator, function(v) return v end)
	check(source.calls == 0, "ApplyIterator consumes nothing until iterated")
	lazyApply()
	check(source.calls == 1, "ApplyIterator consumes one element per call")

	local seen = {}
	local mutated = EEex_Utility_MutateIterator(EEex_Utility_ValuesIterator("x", "y"), function(v) seen[#seen + 1] = v return "ignored" end)
	checkSeq(firsts(mutated), { "x", "y" }, "MutateIterator returns elements unchanged")
	checkSeq(seen, { "x", "y" }, "MutateIterator calls func once per element, in order")
	local viaMulti = EEex_Utility_MutateIterator(multi(), function(a, b) seen[#seen + 1] = a + b end)
	e = pack(viaMulti())
	check(e.n == 2 and e[1] == 1 and e[2] == 11, "MutateIterator passes and returns all values of an element")
	local order = {}
	local ordered = EEex_Utility_MutateIterator(EEex_Utility_ValuesIterator(1), function() order[#order + 1] = "func" end)
	ordered()
	order[#order + 1] = "after"
	check(same(order, { "func", "after" }), "MutateIterator runs func before returning the element")

	local evens = EEex_Utility_FilterIterator(EEex_Utility_RangeIterator(1, 8), function(v) return v % 2 == 0 end)
	checkSeq(firsts(evens), { 2, 4, 6, 8 }, "FilterIterator keeps elements for which filterFunc is truthy")
	local keepAll = EEex_Utility_FilterIterator(EEex_Utility_ValuesIterator(1, 2), function() return 0 end)
	checkSeq(firsts(keepAll), { 1, 2 }, "FilterIterator: any truthy value (even 0) keeps the element")
	local dropAll = EEex_Utility_FilterIterator(EEex_Utility_ValuesIterator(1, 2), function() return false end)
	checkSeq(firsts(dropAll), {}, "FilterIterator: false drops the element")
	local pairsKept = EEex_Utility_FilterIterator(multi(), function(a, b) return b == 12 end)
	e = pack(pairsKept())
	check(e.n == 2 and e[1] == 2 and e[2] == 12, "FilterIterator passes whole elements to filterFunc and returns them whole")
	local scanned = counting({ 1, 2, 3, 4 })
	local firstEven = EEex_Utility_FilterIterator(scanned.iterator, function(v) return v % 2 == 0 end)
	firstEven()
	check(scanned.calls == 2, "FilterIterator consumes only as much as needed")
end

----------------------------------------------------------------------------------------------
-- ProcessIteratorValues / CollectIteratorValues / MapIteratorValues
----------------------------------------------------------------------------------------------
do
	local multi = function() local n = 0 return function() n = n + 1 if n <= 2 then return "k" .. n, n end end end
	local got = {}
	EEex_Utility_ProcessIteratorValues(multi(), function(element) got[#got + 1] = element end)
	check(#got == 2 and got[1][1] == "k1" and got[1][2] == 1 and got[2][2] == 2, "ProcessIteratorValues hands each element over as a table of its values")
	check(got[1] ~= got[2], "ProcessIteratorValues uses a new table per element")
	check(EEex_Utility_ProcessIteratorValues(EEex_Utility_ValuesIterator(1), function() end) == nil, "ProcessIteratorValues returns nothing")

	local collected = EEex_Utility_CollectIteratorValues(multi())
	check(#collected == 2 and collected[1][1] == "k1" and collected[2][2] == 2, "CollectIteratorValues returns an array of element tables")
	check(#EEex_Utility_CollectIteratorValues(EEex_Utility_ValuesIterator()) == 0, "CollectIteratorValues of nothing is empty")

	local mapped = EEex_Utility_MapIteratorValues(1, multi())
	check(mapped.k1[2] == 1 and mapped.k2[2] == 2, "MapIteratorValues keys each element's table by value i")
	local dup = EEex_Utility_MapIteratorValues(1, EEex_Utility_ValuesIterator("a", "a"))
	check(next(dup) == "a" and next(dup, "a") == nil, "MapIteratorValues: equal keys collapse into one entry")
	local keyed = EEex_Utility_MapIteratorValues(2, multi())
	check(keyed[1][1] == "k1" and keyed[2][1] == "k2", "MapIteratorValues can key by a later value")
	check(not pcall(EEex_Utility_MapIteratorValues, 2, EEex_Utility_ValuesIterator(1)), "MapIteratorValues with a nil key raises Lua's error")
	local lastWinsIterator = function()
		local n = 0
		return function() n = n + 1 if n == 1 then return "same", "first" elseif n == 2 then return "same", "second" end end
	end
	local lastWins = EEex_Utility_MapIteratorValues(1, lastWinsIterator())
	check(lastWins.same[2] == "second", "MapIteratorValues: a later element replaces an earlier one with the same key")
end

----------------------------------------------------------------------------------------------
-- DeepCopy (specified from upstream's native EEex.DeepCopy; see docs/adr/0008)
----------------------------------------------------------------------------------------------
do
	local inner = { 1, 2, { 3 } }
	local source = { name = "x", list = inner, nested = { deeper = { value = 42 } }, flag = false }
	local copy = EEex_Utility_DeepCopy(source)
	check(copy ~= source and copy.list ~= inner and copy.nested.deeper ~= source.nested.deeper, "DeepCopy creates new tables at every depth")
	check(copy.name == "x" and copy.list[3][1] == 3 and copy.nested.deeper.value == 42 and copy.flag == false, "DeepCopy keeps the values")
	copy.list[3][1] = 99
	copy.nested.deeper.value = 0
	check(source.list[3][1] == 3 and source.nested.deeper.value == 42, "changing the copy does not change the original")

	check(EEex_Utility_DeepCopy(5) == 5 and EEex_Utility_DeepCopy("s") == "s" and EEex_Utility_DeepCopy(true) == true, "DeepCopy returns non-table values as they are")
	check(EEex_Utility_DeepCopy(nil) == nil and EEex_Utility_DeepCopy() == nil, "DeepCopy(nil) and DeepCopy() are nil")
	local f = function() end
	check(EEex_Utility_DeepCopy({ f = f }).f == f, "DeepCopy shares functions")
	check(EEex_Utility_DeepCopy(f) == f, "DeepCopy of a function is that function")
	local empty = EEex_Utility_DeepCopy({})
	check(type(empty) == "table" and next(empty) == nil, "DeepCopy of an empty table is an empty table")

	-- A table reached by two routes is copied once PER ROUTE: the copy does not share it.
	local shared = { 1 }
	local twice = EEex_Utility_DeepCopy({ a = shared, b = shared })
	check(twice.a ~= twice.b and twice.a ~= shared and twice.b ~= shared, "DeepCopy copies a table once per route (shared structure is not preserved)")
	check(twice.a[1] == 1 and twice.b[1] == 1, "...and each copy has the contents")

	-- A table that contains itself cannot be copied: a clear error instead of never finishing.
	local cyclic = { name = "loop" }
	cyclic.self = cyclic
	local ok, err = pcall(EEex_Utility_DeepCopy, cyclic)
	check(not ok and tostring(err):find("cycle", 1, true) ~= nil, "DeepCopy raises an error for a table that contains itself")
	local indirect = { child = {} }
	indirect.child.parent = indirect
	check(not pcall(EEex_Utility_DeepCopy, indirect), "DeepCopy raises an error for an indirect cycle")
	-- the error must not leave the walk in a state that breaks the next call
	check(EEex_Utility_DeepCopy({ 1 })[1] == 1, "DeepCopy works again after the error")
	-- a repeated (not cyclic) table inside the walk is fine even when its first copy has finished
	local diamond = { 1 }
	check(EEex_Utility_DeepCopy({ { diamond }, { diamond } })[2][1][1] == 1, "DeepCopy accepts a diamond (the same table under two parents)")

	-- keys are not copied; the walk is raw and the copy has no metatable
	local key = {}
	local keyCopy = EEex_Utility_DeepCopy({ [key] = { 1 } })
	check(keyCopy[key] ~= nil and keyCopy[key][1] == 1, "DeepCopy does not copy keys (a table key is the same table)")
	local meta = setmetatable({ own = 1 }, { __index = { inherited = 2 }, __pairs = function() error("not used") end })
	local metaCopy = EEex_Utility_DeepCopy(meta)
	check(getmetatable(metaCopy) == nil and metaCopy.own == 1 and metaCopy.inherited == nil, "DeepCopy ignores metamethods and the copy has no metatable")
	local nestedMeta = EEex_Utility_DeepCopy({ child = setmetatable({ x = 1 }, { __index = { y = 2 } }) })
	check(getmetatable(nestedMeta.child) == nil and nestedMeta.child.x == 1 and nestedMeta.child.y == nil, "...also for nested tables")
	local mixed = EEex_Utility_DeepCopy({ [1] = "a", [3] = "c", x = "y", [2.5] = true })
	check(mixed[1] == "a" and mixed[2] == nil and mixed[3] == "c" and mixed.x == "y" and mixed[2.5] == true, "DeepCopy keeps sparse arrays, string keys and float keys")
end

----------------------------------------------------------------------------------------------
-- Compositions that real mods write
----------------------------------------------------------------------------------------------
do
	local pipeline = EEex_Utility_ApplyIterator(
		EEex_Utility_FilterIterator(EEex_Utility_ChainIterators(EEex_Utility_RangeIterator(1, 3), EEex_Utility_ValuesIterator(10, 11)), function(v) return v ~= 2 end),
		function(v) return v * 100 end)
	checkSeq(firsts(pipeline), { 100, 300, 1000, 1100 }, "chain, filter and apply compose")
	local s = 0
	for v in EEex_Utility_RangeIterator(1, 4) do s = s + v end
	check(s == 10, "iterators work in a generic for")
end

----------------------------------------------------------------------------------------------
-- Which GLOBAL each helper calls (a mod may replace a global; only the right callers may notice)
----------------------------------------------------------------------------------------------
do
	local function withReplaced(name, replacement, body)
		local original = _G[name]
		_G[name] = replacement
		local ok, err = pcall(body)
		_G[name] = original
		if not ok then
			error(err, 0)
		end
	end

	withReplaced("EEex_Utility_TableIterator", function(t) return function() return "replaced", #t end end, function()
		local a, b = EEex_Utility_ValuesIterator("x", "y")()
		check(a == "replaced" and b == 2, "ValuesIterator calls the global TableIterator, passing its arguments as a table")
	end)
	withReplaced("EEex_Utility_ChainIteratorsTable", function(t) return t end, function()
		local t = EEex_Utility_ChainIterators(1, 2)
		check(type(t) == "table" and t[1] == 1 and t[2] == 2, "ChainIterators calls the global ChainIteratorsTable with its arguments as a table")
	end)
	withReplaced("EEex_Utility_ChainIteratorGeneratorsTable", function(t) return t end, function()
		local t = EEex_Utility_ChainIteratorGenerators(1, 2)
		check(type(t) == "table" and t[1] == 1 and t[2] == 2, "ChainIteratorGenerators calls the global ChainIteratorGeneratorsTable with its arguments as a table")
	end)
	withReplaced("EEex_Utility_ProcessIteratorValues", function(iterator, func) func({ "k", "v" }) end, function()
		local collected = EEex_Utility_CollectIteratorValues(function() end)
		check(#collected == 1 and collected[1][1] == "k", "CollectIteratorValues calls the global ProcessIteratorValues")
		local mapped = EEex_Utility_MapIteratorValues(1, function() end)
		check(mapped.k ~= nil and mapped.k[2] == "v", "MapIteratorValues calls the global ProcessIteratorValues")
	end)

	-- CollectIteratorValue goes through the SHORT name SelectItr, not SelectIterator.
	withReplaced("EEex_Utility_SelectItr", function(i, iterator) return EEex_Utility_ValuesIterator("via-short-name") end, function()
		checkSeq(EEex_Utility_CollectIteratorValue(1, EEex_Utility_ValuesIterator(5)), { "via-short-name" }, "CollectIteratorValue calls the global SelectItr")
	end)
	local longNameCalls = 0
	withReplaced("EEex_Utility_SelectIterator", function() longNameCalls = longNameCalls + 1 return function() end end, function()
		checkSeq(EEex_Utility_CollectIteratorValue(1, EEex_Utility_ValuesIterator(5)), { 5 }, "replacing SelectIterator does not affect CollectIteratorValue (SelectItr is bound separately)")
		check(longNameCalls == 0, "CollectIteratorValue never calls the global SelectIterator")
	end)

	-- everything above was restored
	check(EEex_Utility_SelectItr == EEex_Utility_SelectIterator and EEex_Utility_ValuesIterator ~= nil, "the globals were restored")
end

----------------------------------------------------------------------------------------------
-- Aliases: each older/shorter name is the very same function as its target
----------------------------------------------------------------------------------------------
do
	local aliases = {
	{ "EEex_Utility_ApplyItr", "EEex_Utility_ApplyIterator" },
	{ "EEex_Utility_ChainIteratorGens", "EEex_Utility_ChainIteratorGenerators" },
	{ "EEex_Utility_ChainIteratorGensT", "EEex_Utility_ChainIteratorGeneratorsTable" },
	{ "EEex_Utility_ChainIteratorGensTable", "EEex_Utility_ChainIteratorGeneratorsTable" },
	{ "EEex_Utility_ChainIteratorsT", "EEex_Utility_ChainIteratorsTable" },
	{ "EEex_Utility_ChainItrGenerators", "EEex_Utility_ChainIteratorGenerators" },
	{ "EEex_Utility_ChainItrGeneratorsT", "EEex_Utility_ChainIteratorGeneratorsTable" },
	{ "EEex_Utility_ChainItrGeneratorsTable", "EEex_Utility_ChainIteratorGeneratorsTable" },
	{ "EEex_Utility_ChainItrGens", "EEex_Utility_ChainIteratorGenerators" },
	{ "EEex_Utility_ChainItrGensT", "EEex_Utility_ChainIteratorGeneratorsTable" },
	{ "EEex_Utility_ChainItrGensTable", "EEex_Utility_ChainIteratorGeneratorsTable" },
	{ "EEex_Utility_ChainItrs", "EEex_Utility_ChainIterators" },
	{ "EEex_Utility_ChainItrsT", "EEex_Utility_ChainIteratorsTable" },
	{ "EEex_Utility_ChainItrsTable", "EEex_Utility_ChainIteratorsTable" },
	{ "EEex_Utility_CollectItrValue", "EEex_Utility_CollectIteratorValue" },
	{ "EEex_Utility_CollectItrValues", "EEex_Utility_CollectIteratorValues" },
	{ "EEex_Utility_FilterItr", "EEex_Utility_FilterIterator" },
	{ "EEex_Utility_MapItrValues", "EEex_Utility_MapIteratorValues" },
	{ "EEex_Utility_MutateItr", "EEex_Utility_MutateIterator" },
	{ "EEex_Utility_ProcessItrValues", "EEex_Utility_ProcessIteratorValues" },
	{ "EEex_Utility_RangeItr", "EEex_Utility_RangeIterator" },
	{ "EEex_Utility_SelectItr", "EEex_Utility_SelectIterator" },
	{ "EEex_Utility_TableItr", "EEex_Utility_TableIterator" },
	{ "EEex_Utility_ValuesItr", "EEex_Utility_ValuesIterator" },
	}
	for _, pair in ipairs(aliases) do
		local alias, target = pair[1], pair[2]
		check(type(_G[target]) == "function", target .. " is a function")
		check(_G[alias] == _G[target], alias .. " is " .. target)
	end
	check(#aliases == 24, "the alias list covers every registry alias")
end

return table.concat(failures, "\n")
