-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- utility_spec.lua - executable specification of lua/EEex_Utility.lua and lua/EEex_Support.lua.
--
-- Run by tests/test_lua_utility.cpp in a Lua 5.2 state where the embedded chunks have already run.
-- Each check states one observable behaviour; the text in the comments IS the specification (it was
-- derived from reading how the upstream EEex functions behave, see docs/adr/0008 for the iterator
-- helpers and docs/adr/0010 for the rest). The chunk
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

----------------------------------------------------------------------------------------------
-- General-purpose helpers (docs/adr/0010-lua-utility-helpers.md). Same convention as above: each
-- check states one observable behaviour; the comments are the specification, in our own words.
----------------------------------------------------------------------------------------------

-- Replaces a global for the duration of f, then restores it (even if f raises).
local function withGlobal(name, replacement, f)
	local saved = _G[name]
	_G[name] = replacement
	local ok, err = pcall(f)
	_G[name] = saved
	if not ok then
		error(err, 0)
	end
end

-- Runs f with `print` captured; returns the lines printed (arguments joined by tabs).
local function capturePrint(f)
	local lines = {}
	withGlobal("print", function(...)
		local parts = pack(...)
		for i = 1, parts.n do
			parts[i] = tostring(parts[i])
		end
		lines[#lines + 1] = table.concat(parts, "\t", 1, parts.n)
	end, f)
	return lines
end

local function raises(f, ...)
	local ok, err = pcall(f, ...)
	return not ok, err
end

-- ---- Default -------------------------------------------------------------------------------
-- Only nil is replaced; false and 0 are real values.
check(EEex_Utility_Default(nil, 5) == 5, "Default: nil gives the default")
check(EEex_Utility_Default(false, 5) == false, "Default: false is kept")
check(EEex_Utility_Default(0, 5) == 0, "Default: 0 is kept")
check(EEex_Utility_Default(nil, nil) == nil, "Default: nil default is fine")

-- ---- CallIfExists --------------------------------------------------------------------------
-- Calls a truthy value with the arguments and returns every result; nil/false: nothing happens.
do
	local r = pack(EEex_Utility_CallIfExists(function(...) return ... end, 1, nil, 3))
	check(r.n == 3 and r[1] == 1 and r[2] == nil and r[3] == 3, "CallIfExists: forwards arguments and all results")
	check(select("#", EEex_Utility_CallIfExists(nil, 1)) == 0, "CallIfExists: nil returns nothing")
	check(select("#", EEex_Utility_CallIfExists(false, 1)) == 0, "CallIfExists: false returns nothing")
	check(raises(EEex_Utility_CallIfExists, 5), "CallIfExists: a truthy non-function is called and fails")
end

-- ---- CallSuper -----------------------------------------------------------------------------
-- Looks the name up in the METATABLE (plain indexing, `__metatable` wins via getmetatable) and
-- calls it WITHOUT the object, passing only the extra arguments.
do
	local seen
	local mt = { Hello = function(...) seen = pack(...) return "r1", "r2" end }
	local object = setmetatable({}, mt)
	local r = pack(EEex_Utility_CallSuper(object, "Hello", "x", nil))
	check(r.n == 2 and r[1] == "r1" and r[2] == "r2", "CallSuper: returns the function's results")
	check(seen.n == 2 and seen[1] == "x" and seen[2] == nil, "CallSuper: the object itself is not passed")
	check(select("#", EEex_Utility_CallSuper({}, "Hello")) == 0, "CallSuper: no metatable gives nothing")
	check(select("#", EEex_Utility_CallSuper(object, "Missing")) == 0, "CallSuper: missing entry gives nothing")
	local locked = setmetatable({}, { __metatable = { Hello = function() return "locked" end } })
	check(EEex_Utility_CallSuper(locked, "Hello") == "locked", "CallSuper: honours __metatable")
	local inherited = setmetatable({}, { __index = mt })
	check(select("#", EEex_Utility_CallSuper(inherited, "Hello")) == 0, "CallSuper: only the metatable itself is read, not its __index")
	withGlobal("getmetatable", function() return { Hello = function() return "replaced" end } end, function()
		check(EEex_Utility_CallSuper({}, "Hello") == "replaced", "CallSuper: uses the global getmetatable")
	end)
end

-- ---- Find / RemoveValue --------------------------------------------------------------------
do
	check(EEex_Utility_Find({ "a", "b", "c" }, "b") == 2, "Find: returns the position")
	check(EEex_Utility_Find({ "a", "b", "b" }, "b") == 2, "Find: the first match")
	check(EEex_Utility_Find({ "a" }, "z") == nil, "Find: no match gives nil")
	check(EEex_Utility_Find({ "a", nil, "c" }, "c") == nil, "Find: stops at the first nil (ipairs)")
	check(EEex_Utility_Find({ false, 0 }, false) == 1, "Find: false is a value")
	local proxy = setmetatable({}, { __ipairs = function(t) return function(_, i) i = i + 1 if i <= 3 then return i, i * 10 end end, t, 0 end })
	check(EEex_Utility_Find(proxy, 20) == 2, "Find: __ipairs applies")

	local t = { "a", "b", "c", "b" }
	check(select("#", EEex_Utility_RemoveValue(t, "b")) == 0, "RemoveValue: returns nothing")
	check(same(t, { "a", "c", "b" }), "RemoveValue: removes only the first match and shifts the rest, got " .. show(t))
	EEex_Utility_RemoveValue(t, "zzz")
	check(same(t, { "a", "c", "b" }), "RemoveValue: no match changes nothing")
	local viaFind = { "a", "b", "c" }
	withGlobal("EEex_Utility_Find", function() return 1 end, function() EEex_Utility_RemoveValue(viaFind, "c") end)
	check(same(viaFind, { "b", "c" }), "RemoveValue: locates the element with the global EEex_Utility_Find, got " .. show(viaFind))
end

-- ---- GetOrCreate / GetOrCreateTable --------------------------------------------------------
do
	local t = { present = false }
	check(EEex_Utility_GetOrCreate(t, "present", 9) == false, "GetOrCreate: false counts as present")
	check(EEex_Utility_GetOrCreate(t, "new", 9) == 9 and t.new == 9, "GetOrCreate: stores and returns the default")
	check(EEex_Utility_GetOrCreate(t, "nilDefault", nil) == nil and t.nilDefault == nil, "GetOrCreate: nil default stores nothing")
	local reads = 0
	local viaIndex = setmetatable({}, { __index = function() reads = reads + 1 return "from-index" end })
	check(EEex_Utility_GetOrCreate(viaIndex, "k", "d") == "from-index" and rawget(viaIndex, "k") == nil and reads == 1, "GetOrCreate: reads with normal indexing")

	local u = {}
	local created = EEex_Utility_GetOrCreateTable(u, "k")
	check(type(created) == "table" and u.k == created and next(created) == nil, "GetOrCreateTable: creates, stores and returns an empty table")
	check(EEex_Utility_GetOrCreateTable(u, "k") == created, "GetOrCreateTable: returns the stored table the second time")
	local sawStored
	local filled = EEex_Utility_GetOrCreateTable(u, "k2", function(new) sawStored = rawget(u, "k2") new.x = 1 end)
	check(filled.x == 1 and u.k2 == filled and sawStored == nil, "GetOrCreateTable: fills the table BEFORE it is stored")
	local called = false
	EEex_Utility_GetOrCreateTable(u, "k2", function() called = true end)
	check(not called, "GetOrCreateTable: no fill when present")
	check(EEex_Utility_GetOrCreateTable({ k = false }, "k") == false, "GetOrCreateTable: false counts as present")
end

-- ---- Merge ---------------------------------------------------------------------------------
do
	local merged = EEex_Utility_Merge({ { a = 1, b = 2 }, { b = 3, c = 4 }, plain = 5 })
	check(merged.a == 1 and merged.c == 4 and merged.plain == 5, "Merge: table values are merged, others kept by key")
	check(merged.b == 2 or merged.b == 3, "Merge: a clash keeps one of the values")
	-- The array part of a table is walked in index order, so with array-held sources the LAST one wins.
	check(EEex_Utility_Merge({ { b = 2 }, { b = 3 } }).b == 3, "Merge: on a clash the later source (in iteration order) overwrites the earlier")
	check(merged[1] == nil and merged[2] == nil, "Merge: a table value is not stored under its own key")
	local nested = EEex_Utility_Merge({ { inner = { 1 } } })
	check(type(nested.inner) == "table" and nested.inner[1] == 1, "Merge: one level only, deeper tables are kept as they are")
	local input = { { a = 1 } }
	check(EEex_Utility_Merge(input) ~= input[1], "Merge: the result is a new table")
	local proxy = setmetatable({}, { __pairs = function() return next, { x = { y = 1 }, z = 2 }, nil end })
	local viaPairs = EEex_Utility_Merge(proxy)
	check(viaPairs.y == 1 and viaPairs.z == 2 and viaPairs.x == nil, "Merge: __pairs applies")
end

-- ---- NewScope / Switch / Ternary -----------------------------------------------------------
do
	local r = pack(EEex_Utility_NewScope(function(...) return 1, nil, select("#", ...) end))
	check(r.n == 3 and r[1] == 1 and r[3] == 0, "NewScope: returns all results and passes no arguments")

	local log = {}
	local cases = { a = function(...) log[#log + 1] = "a" .. select("#", ...) return "ignored" end, off = false }
	local default = function(...) log[#log + 1] = "default" .. select("#", ...) end
	check(select("#", EEex_Utility_Switch("a", cases, default)) == 0, "Switch: returns nothing")
	EEex_Utility_Switch("zzz", cases, default)
	EEex_Utility_Switch("off", cases, default)
	EEex_Utility_Switch("zzz", cases)
	check(table.concat(log, ",") == "a0,default0,default0", "Switch: case, else default; false counts as unset; no default is fine, got " .. table.concat(log, ","))
	check(raises(EEex_Utility_Switch, "n", { n = 5 }), "Switch: a truthy non-function case is called and fails")

	local seen = {}
	local function branch(name, ...) return function(...) seen[#seen + 1] = name .. select("#", ...) return ... end end
	check(EEex_Utility_Ternary(true, branch("T"), branch("F")) == nil and table.concat(seen, ",") == "T0", "Ternary: only the true branch runs, without arguments")
	check(EEex_Utility_Ternary(0, function() return "t" end, function() return "f" end) == "t", "Ternary: 0 is truthy")
	check(EEex_Utility_Ternary(nil, function() return "t" end, function() return "f" end) == "f", "Ternary: nil selects the false branch")
	check(EEex_Utility_Ternary(false, function() return "t" end, function() return false end) == false, "Ternary: a false result is returned")
	local t3 = pack(EEex_Utility_Ternary(true, function() return 1, nil, 3 end, error))
	check(t3.n == 3, "Ternary: all results are returned")
end

-- ---- TryCatch / TryFinally / TryIgnore / EEex_ErrorMessageHandler ---------------------------
do
	local r = EEex_Utility_TryCatch(function(a, b) return a, b, "z" end, 1, 2)
	check(r[1] == true and r[2] == 1 and r[3] == 2 and r[4] == "z" and r.n == nil, "TryCatch: { true, results... } is a plain table without n")
	local failed = EEex_Utility_TryCatch(function() error("boom", 0) end)
	check(failed[1] == false and type(failed[2]) == "string" and failed[2]:find("boom", 1, true) and failed[2]:find("stack traceback:", 1, true), "TryCatch: { false, message with traceback }")
	local tableError = { code = 7 }
	local failedTable = EEex_Utility_TryCatch(function() error(tableError) end)
	check(failedTable[1] == false and failedTable[2] == tableError, "TryCatch: a table error passes through unchanged")
	withGlobal("EEex_ErrorMessageHandler", function(e) return "handled:" .. tostring(e) end, function()
		check(EEex_Utility_TryCatch(function() error("x", 0) end)[2] == "handled:x", "TryCatch: uses the global EEex_ErrorMessageHandler")
	end)

	-- EEex_ErrorMessageHandler
	check(EEex_ErrorMessageHandler("plain"):find("^plain\nstack traceback:") ~= nil, "ErrorMessageHandler: appends a traceback to a message")
	check(EEex_ErrorMessageHandler("already stack traceback: here") == "already stack traceback: here", "ErrorMessageHandler: leaves a message that has a traceback")
	check(EEex_ErrorMessageHandler(tableError) == tableError, "ErrorMessageHandler: a table passes through")
	check(EEex_ErrorMessageHandler(42):find("^42\nstack traceback:") ~= nil, "ErrorMessageHandler: a number is treated like its text")

	-- TryFinally
	local order = {}
	local results = pack(EEex_Utility_TryFinally(function(...) order[#order + 1] = "body" return "a", ... end, function() order[#order + 1] = "finally" end, "x"))
	check(table.concat(order, ",") == "body,finally" and results.n == 2 and results[1] == "a" and results[2] == "x", "TryFinally: body, then finally, then the results WITHOUT the success flag")
	order = {}
	local raised, message = raises(EEex_Utility_TryFinally, function() error("fail", 0) end, function() order[#order + 1] = "finally" end)
	check(raised and #order == 1 and type(message) == "string" and message:find("^fail") and message:find("stack traceback:", 1, true), "TryFinally: finally runs, then the error is raised again unchanged (level 0: no position is added)")
	local _, rethrown = raises(EEex_Utility_TryFinally, function() error(tableError) end, function() end)
	check(rethrown == tableError, "TryFinally: a table error is raised again unchanged")
	local _, lateError = raises(EEex_Utility_TryFinally, function() error("early", 0) end, function() error("late", 0) end)
	check(lateError == "late", "TryFinally: an error in finally wins")
	check(select("#", EEex_Utility_TryFinally(function() end, function() end)) == 0, "TryFinally: no results gives nothing")
	withGlobal("EEex_Utility_TryCatch", function() return { true, "via-replacement" } end, function()
		check(EEex_Utility_TryFinally(function() return "real" end, function() end) == "via-replacement", "TryFinally: runs the body through the global EEex_Utility_TryCatch")
		check(EEex_Utility_TryIgnore(function() return "real" end) == "via-replacement", "TryIgnore: runs the body through the global EEex_Utility_TryCatch")
	end)

	-- TryIgnore
	check(EEex_Utility_TryIgnore(function(a) return a, "b" end, "a") == "a", "TryIgnore: returns the results")
	local printed = capturePrint(function()
		check(select("#", EEex_Utility_TryIgnore(function() error("quiet", 0) end)) == 0, "TryIgnore: nothing is returned after an error")
	end)
	check(#printed == 1 and printed[1]:find("quiet", 1, true) and printed[1]:find("stack traceback:", 1, true), "TryIgnore: prints the message once")
	check(#capturePrint(function() EEex_Utility_TryIgnore(function() end) end) == 0, "TryIgnore: prints nothing on success")
	local printedTable = capturePrint(function() EEex_Utility_TryIgnore(function() error(tableError) end) end)
	check(#printedTable == 1 and printedTable[1] == tostring(tableError), "TryIgnore: print receives the error value")
end

-- ---- Eval ----------------------------------------------------------------------------------
do
	local value
	local printed = capturePrint(function() value = pack(EEex_Utility_Eval("src", "return 1, 2")) end)
	check(value.n == 2 and value[1] == true and value[2] == 1 and #printed == 0, "Eval: true and the FIRST value; nothing printed")
	value = pack(EEex_Utility_Eval("src", "local x = 1"))
	check(value.n == 2 and value[1] == true and value[2] == nil, "Eval: true, nil when the chunk returns nothing")
	printed = capturePrint(function() value = pack(EEex_Utility_Eval("my-source", "return +")) end)
	check(value.n == 1 and value[1] == false, "Eval: false after a compile error")
	check(#printed == 1 and printed[1]:find("^%[my%-source%] Compile error: "), "Eval: prints `[src] Compile error: ...`, got " .. tostring(printed[1]))
	printed = capturePrint(function() value = pack(EEex_Utility_Eval("s2", "error('bad', 0)")) end)
	check(value.n == 1 and value[1] == false, "Eval: false after a run-time error")
	check(#printed == 1 and printed[1]:find("^%[s2%] Runtime error: bad\nstack traceback:"), "Eval: prints `[src] Runtime error: <message with traceback>`, got " .. tostring(printed[1]))
	printed = capturePrint(function() value = pack(EEex_Utility_Eval("bin", string.dump(function() end))) end)
	check(value[1] == false and #printed == 1 and printed[1]:find("^%[bin%] Compile error: "), "Eval: binary chunks are refused as a compile error")
	withGlobal("EEex_ErrorMessageHandler", function(e) return "handled:" .. tostring(e) end, function()
		printed = capturePrint(function() EEex_Utility_Eval("h", "error('q', 0)") end)
	end)
	check(printed[1] == "[h] Runtime error: handled:q", "Eval: run-time errors go through the global EEex_ErrorMessageHandler, got " .. tostring(printed[1]))
end

-- ---- MapToSortedTable / IterateMapAsSorted --------------------------------------------------
do
	local byKey = function(a, b) return a[1] < b[1] end
	local sorted = EEex_Utility_MapToSortedTable({ b = 2, a = 1, c = 3 }, byKey)
	check(#sorted == 3 and sorted[1][1] == "a" and sorted[1][2] == 1 and sorted[3][1] == "c", "MapToSortedTable: a list of { key, value } pairs in comparator order")
	local seenPair
	EEex_Utility_MapToSortedTable({ x = 1, y = 2 }, function(a, b) seenPair = a return a[1] < b[1] end)
	check(type(seenPair) == "table" and seenPair[2] ~= nil, "MapToSortedTable: the comparator receives the pair tables")
	check(#EEex_Utility_MapToSortedTable({}, nil) == 0, "MapToSortedTable: an empty map is fine without a comparator")
	check(#EEex_Utility_MapToSortedTable({ only = 1 }, nil) == 1, "MapToSortedTable: one entry needs no comparison")
	check(raises(EEex_Utility_MapToSortedTable, { a = 1, b = 2 }, nil), "MapToSortedTable: two entries without comparator fail (pairs cannot be compared)")

	local log = {}
	EEex_Utility_IterateMapAsSorted({ b = 2, a = 1 }, byKey, function(i, k, v) log[#log + 1] = i .. k .. v end)
	check(table.concat(log, ",") == "1a1,2b2", "IterateMapAsSorted: func(index, key, value) in order, got " .. table.concat(log, ","))
	check(select("#", EEex_Utility_IterateMapAsSorted({}, nil, error)) == 0, "IterateMapAsSorted: returns nothing")
	log = {}
	withGlobal("EEex_Utility_MapToSortedTable", function() return { { "k", "v" } } end, function()
		EEex_Utility_IterateMapAsSorted({ ignored = 1 }, nil, function(i, k, v) log[#log + 1] = i .. k .. v end)
	end)
	check(table.concat(log, ",") == "1kv", "IterateMapAsSorted: orders with the global EEex_Utility_MapToSortedTable")
end

-- ---- AlphanumericCompare / AlphanumericSortTable --------------------------------------------
-- RULES ("natural sort"), then the checks:
--   1. The two values are turned into text with tostring.
--   2. Runs of digits compare by NUMERIC value (leading zeros do not count): item2 < item10.
--   3. Anything that is not a digit compares character by character, and sorts before any number
--      at the same position.
--   4. A run of digits right after "<number>." is a decimal fraction: it is compared digit by
--      digit as text (zeros count), so 1.05 < 1.4 < 1.5 and 1.25 < 1.5.
--   5. A "." after a number that is not followed by digits is an ordinary character.
--   6. If the texts still tie, the original values are compared with `<` (so different values do
--      not tie; mixed types raise Lua's comparison error).
do
	local less = EEex_Utility_AlphanumericCompare
	check(less("item2", "item10"), "Alphanumeric: item2 < item10")
	check(not less("item10", "item2"), "Alphanumeric: not item10 < item2")
	check(less("a9", "a10") and less("a99", "a100"), "Alphanumeric: numbers compare by value, also across a digit-count boundary")
	local nines, ones = ("9"):rep(99), ("1"):rep(100)
	check(less(nines, ones) and not less(ones, nines), "Alphanumeric: a 99-digit number sorts before a 100-digit one")
	check(less("a02", "a3") and not less("a3", "a02"), "Alphanumeric: leading zeros do not count")
	check(less("a", "b") and not less("b", "a"), "Alphanumeric: plain text by character")
	check(not less("a", "a"), "Alphanumeric: equal values are not less")
	check(less("x", "x1") and not less("x1", "x"), "Alphanumeric: a prefix sorts first")
	check(less("a", "1") and not less("1", "a"), "Alphanumeric: text before a number at the same position")
	check(less("1.05", "1.4") and less("1.4", "1.5") and less("1.25", "1.5"), "Alphanumeric: decimal fractions compare digit by digit")
	check(less("1.5", "1.10") == false and less("1.10", "1.5"), "Alphanumeric: fraction 10 < fraction 5 as text (digit by digit)")
	check(not raises(less, "v1.2.3", "v1.2.10"), "Alphanumeric: versions do not raise")
	check(less("a1.b", "a1.c") and not less("a1.c", "a1.b"), "Alphanumeric: a dot not followed by digits is an ordinary character")
	check(less("5.", "5.a") and not less("5.a", "5."), "Alphanumeric: a trailing dot sorts before text that continues")
	check(less(2, 10) and not less(10, 2), "Alphanumeric: numbers are converted with tostring")
	check(less("a\0b", "a\0c"), "Alphanumeric: NUL bytes are ordinary characters")
	check(less("007", "7") == (("007") < ("7")), "Alphanumeric: equal keys fall back to the raw values")
	check(not less("7", "7"), "Alphanumeric: identical values tie")
	check(raises(less, "7", 7), "Alphanumeric: equal keys of different types raise Lua's comparison error")
	check(not raises(less, {}, "x"), "Alphanumeric: a table is converted to text (keys differ, so no raw comparison)")

	local words = { "item10", "item2", "Item1", "item1" }
	local sortedWords = EEex_Utility_AlphanumericSortTable(words, function(x) return x end)
	check(sortedWords == words, "AlphanumericSortTable: returns the same table")
	check(same(words, { "Item1", "item1", "item2", "item10" }), "AlphanumericSortTable: sorted in place, got " .. show(words))
	local records = { { n = "f10" }, { n = "f9" } }
	EEex_Utility_AlphanumericSortTable(records, function(r) return r.n end)
	check(records[1].n == "f9", "AlphanumericSortTable: the accessor supplies the sort text")
	local order = { "b", "a" }
	withGlobal("EEex_Utility_AlphanumericCompare", function() return false end, function()
		EEex_Utility_AlphanumericSortTable(order, function(x) return x end)
	end)
	check(not raises(EEex_Utility_AlphanumericSortTable, { "b", "a" }, function(x) return x end), "AlphanumericSortTable: ordinary call works")
	withGlobal("EEex_Utility_AlphanumericCompare", function() error("replaced-compare") end, function()
		check(raises(EEex_Utility_AlphanumericSortTable, { "b", "a" }, function(x) return x end), "AlphanumericSortTable: compares with the global EEex_Utility_AlphanumericCompare")
	end)
end

-- ---- EEex_Split / Utility_Split --------------------------------------------------------------
do
	check(same(EEex_Split("a,b,c", ","), { "a", "b", "c" }), "Split: plain separator")
	check(same(EEex_Split("a,,b", ","), { "a", "b" }), "Split: empty pieces are dropped by default")
	check(same(EEex_Split("a,,b", ",", false, true), { "a", "", "b" }), "Split: allowEmptyCapture keeps empty pieces")
	check(same(EEex_Split(",a,", ",", false, true), { "", "a", "" }), "Split: allowEmptyCapture keeps leading and trailing empties")
	check(same(EEex_Split(",a,", ","), { "a" }), "Split: no empties at the ends by default")
	check(same(EEex_Split("", ",", false, true), {}), "Split: empty text gives an empty list even with allowEmptyCapture")
	check(same(EEex_Split("abc", ","), { "abc" }), "Split: no separator gives the whole text")
	check(same(EEex_Split("a.b", "."), { "a", "b" }), "Split: the separator is plain text unless usePattern")
	check(same(EEex_Split("a1b22c", "%d+", true), { "a", "b", "c" }), "Split: usePattern treats the separator as a pattern")
	check(same(EEex_Split("a%b", "%", false), { "a", "b" }), "Split: plain separator with a pattern special character")
	check(same(EEex_Split("a, b ,c", "%s*,%s*", true), { "a", "b", "c" }), "Split: pattern with optional spaces")
	check(same(EEex_Split("abab", "ab"), {}), "Split: only separators gives nothing")
	check(same(EEex_Split("abab", "ab", false, true), { "", "", "" }), "Split: only separators with allowEmptyCapture gives an empty piece before, between and after")
	-- DIFFERENCE FROM UPSTREAM: a separator that matches the empty string would never advance
	-- (upstream loops forever); it raises instead (ADR-0010).
	check(raises(EEex_Split, "abc", ""), "Split: an empty separator raises")
	check(raises(EEex_Split, "abc", "%s*", true), "Split: a pattern matching nothing at some position raises")
	check(raises(EEex_Split, "", ""), "Split: an empty separator raises even for empty text")
	check(same(EEex_Utility_Split("a,b", ","), { "a", "b" }), "Utility_Split: forwards to EEex_Split")
	local forwarded
	withGlobal("EEex_Split", function(...) forwarded = pack(...) return { "replaced" } end, function()
		check(EEex_Utility_Split("t", "s", true, false)[1] == "replaced", "Utility_Split: calls the global EEex_Split")
	end)
	check(forwarded.n == 4 and forwarded[1] == "t" and forwarded[2] == "s" and forwarded[3] == true and forwarded[4] == false, "Utility_Split: passes all four arguments on")
end

-- ---- EEex_Utility_IterateCPtrList --------------------------------------------------------------
-- Specification (from reading upstream's code, ADR-0014): start at list.m_pNodeHead; for each node
-- call func(node.data); stop (return nothing) as soon as func returns a true value (not nil, not
-- false); otherwise continue with node.pNext, which is read AFTER func returned; a nil or false
-- node ends the walk. Plain tables stand in for the engine's userdata here (the userdata itself is
-- tested in tests/test_lua_userdata.cpp).
do
	local function chain(...)
		local values = pack(...)
		local head
		for i = values.n, 1, -1 do
			head = { data = values[i], pNext = head }
		end
		return { m_pNodeHead = head }
	end
	local seen = {}
	EEex_Utility_IterateCPtrList(chain("a", "b", "c"), function(d) seen[#seen + 1] = d end)
	check(same(seen, { "a", "b", "c" }), "IterateCPtrList: visits every node in order")
	check(select("#", EEex_Utility_IterateCPtrList(chain("a"), function() end)) == 0, "IterateCPtrList: returns nothing")
	seen = {}
	EEex_Utility_IterateCPtrList(chain("a", "b", "c"), function(d) seen[#seen + 1] = d return d == "b" end)
	check(same(seen, { "a", "b" }), "IterateCPtrList: a true result stops the walk after that node")
	seen = {}
	EEex_Utility_IterateCPtrList(chain(1, 2, 3), function(d) seen[#seen + 1] = d return 0 end)
	check(same(seen, { 1 }), "IterateCPtrList: any value but nil and false counts as true (0 does)")
	seen = {}
	EEex_Utility_IterateCPtrList(chain(1, 2, 3), function(d) seen[#seen + 1] = d return false end)
	check(same(seen, { 1, 2, 3 }), "IterateCPtrList: false does not stop the walk")
	local calls = 0
	EEex_Utility_IterateCPtrList({}, function() calls = calls + 1 end)
	EEex_Utility_IterateCPtrList({ m_pNodeHead = false }, function() calls = calls + 1 end)
	check(calls == 0, "IterateCPtrList: no head, no calls")
	seen = {}
	EEex_Utility_IterateCPtrList(chain(nil, "x"), function(d) seen[#seen + 1] = tostring(d) end)
	check(same(seen, { "nil", "x" }), "IterateCPtrList: a node with nil data is still visited")
	-- pNext is read after the callback, so the callback can cut the list short or splice.
	local list = chain("a", "b", "c")
	seen = {}
	EEex_Utility_IterateCPtrList(list, function(d)
		seen[#seen + 1] = d
		if d == "a" then list.m_pNodeHead.pNext = list.m_pNodeHead.pNext.pNext end
	end)
	check(same(seen, { "a", "c" }), "IterateCPtrList: pNext is read after func returned")
	check(raises(EEex_Utility_IterateCPtrList, nil, function() end), "IterateCPtrList: a nil list raises")
	check(raises(EEex_Utility_IterateCPtrList, chain("a"), nil), "IterateCPtrList: a nil func raises when a node exists")
	check(not raises(EEex_Utility_IterateCPtrList, chain(), nil), "IterateCPtrList: a nil func is not used for an empty list")
	check(raises(EEex_Utility_IterateCPtrList, chain("a"), function() error("boom") end), "IterateCPtrList: errors of func propagate")
end

-- ---- EEex_Utility_FreeCPtrList ----------------------------------------------------------------
-- Specification (from reading upstream's code, ADR-0016 fact 5): while list.m_nCount > 0, call
-- EEex_FreeUD(list:RemoveHead()); then list:Destruct(); then EEex_FreeUD(list). Nothing is
-- returned. m_nCount is read before every iteration. A list with a count of 0 (or less) skips the
-- loop; a missing method raises. EEex_FreeUD is replaced by a recorder for these checks.
do
	local realFree = EEex_FreeUD
	local log
	EEex_FreeUD = function(...) log[#log + 1] = "free:" .. tostring((...)) end
	local function newList(elements)
		local list = { m_nCount = #elements }
		function list:RemoveHead()
			log[#log + 1] = "remove"
			local head = table.remove(elements, 1)
			self.m_nCount = self.m_nCount - 1
			return head
		end
		function list:Destruct() log[#log + 1] = "destruct" end
		return list
	end
	log = {}
	local list = newList({ "a", "b" })
	local results = pack(EEex_Utility_FreeCPtrList(list))
	check(results.n == 0, "FreeCPtrList: returns nothing")
	check(same(log, { "remove", "free:a", "remove", "free:b", "destruct", "free:" .. tostring(list) }), "FreeCPtrList: frees each head in order, then Destruct, then the list itself")
	log = {}
	local empty = newList({})
	EEex_Utility_FreeCPtrList(empty)
	check(same(log, { "destruct", "free:" .. tostring(empty) }), "FreeCPtrList: an empty list is destructed and freed without RemoveHead")
	log = {}
	local negative = newList({})
	negative.m_nCount = -3
	EEex_Utility_FreeCPtrList(negative)
	check(same(log, { "destruct", "free:" .. tostring(negative) }), "FreeCPtrList: a negative count skips the loop")
	log = {}
	local stuck = { m_nCount = 2, Destruct = function() log[#log + 1] = "destruct" end }
	local pulls = 0
	function stuck:RemoveHead() pulls = pulls + 1 self.m_nCount = self.m_nCount - 1 return nil end
	EEex_Utility_FreeCPtrList(stuck)
	check(pulls == 2 and same(log, { "free:nil", "free:nil", "destruct", "free:" .. tostring(stuck) }), "FreeCPtrList: a nil element is still passed to EEex_FreeUD, one pull per counted element")
	check(raises(EEex_Utility_FreeCPtrList, nil), "FreeCPtrList: a nil list raises")
	check(raises(EEex_Utility_FreeCPtrList, { m_nCount = 1 }), "FreeCPtrList: a list without RemoveHead raises")
	check(raises(EEex_Utility_FreeCPtrList, { m_nCount = 0 }), "FreeCPtrList: a list without Destruct raises")
	log = {}
	local failing = { m_nCount = 1, RemoveHead = function() error("boom") end, Destruct = function() log[#log + 1] = "destruct" end }
	check(raises(EEex_Utility_FreeCPtrList, failing) and #log == 0, "FreeCPtrList: an error in RemoveHead propagates before anything else runs")
	EEex_FreeUD = realFree
end

return table.concat(failures, "\n")
