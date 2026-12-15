-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- EEex_Utility.lua - the iterator helpers of the EEex Lua API, plus EEex_Utility_DeepCopy.
--
-- This file is compiled into libEEex.so and run in the engine's own Lua 5.2 state right after the
-- state is created (src/lua_bridge.* / lua_hooks.cpp). Every name below is part of the public
-- contract in api/eeex_api.json: the names and the parameter lists must never change.
--
-- The behaviour of each function is specified in docs/adr/0008-lua-utility-iterators.md and pinned
-- by tests/test_lua_utility.cpp; this implementation is written from that specification.
--
-- THE ITERATOR PROTOCOL USED THROUGHOUT
--   An "iterator" is a function that returns the next element's value(s) on each call. It is
--   finished when its FIRST returned value is nil (false does not end it). One element may be
--   several values; those are carried around as a table and handed on with table.unpack, so
--   trailing nils of an element are lost. These iterators therefore also work in a generic `for`.
--
-- Only globals named in the registry are defined here; everything else is local.

local unpack = table.unpack

-- Collects the results of one iterator call into a table, or returns nil when the iterator is
-- finished. Shared by every helper that needs to look at a whole element before deciding.
local function nextElement(iterator)
	local element = { iterator() }
	if element[1] == nil then
		return nil
	end
	return element
end

-- An iterator that is finished from the start.
local function finishedIterator()
	return nil
end

---------------------
-- Building blocks --
---------------------

-- (table) -> iterator over t[1], t[2], ... up to the first nil.
function EEex_Utility_TableIterator(t)
	local index = 0
	return function()
		index = index + 1
		return t[index]
	end
end

-- (...) -> iterator over the arguments, up to the first nil.
function EEex_Utility_ValuesIterator(...)
	return EEex_Utility_TableIterator({ ... })
end

-- (lowerBound, upperBound, [stepFunc], [startI]) -> iterator over the numbers
--   startI (default lowerBound), stepFunc(startI), stepFunc(stepFunc(startI)), ...
-- It finishes at the first number below lowerBound or above upperBound (and stays finished).
-- stepFunc defaults to adding 1 only when it is nil. `startI` being false is the same as it being nil.
function EEex_Utility_RangeIterator(lowerBound, upperBound, stepFunc, startI)
	local current = startI or lowerBound
	local step = stepFunc
	if step == nil then
		step = function(i)
			return i + 1
		end
	end
	return function()
		if current < lowerBound or current > upperBound then
			return nil
		end
		local result = current
		current = step(current)
		return result
	end
end

---------------
-- Combiners --
---------------

-- ({iterator1, iterator2, ...}) -> iterator that exhausts iterator1, then iterator2, and so on.
-- The list is read lazily and ends at its first nil entry; an empty list gives a finished iterator.
function EEex_Utility_ChainIteratorsTable(iterators)
	local position = 1
	local current = iterators[1]
	return function()
		while current ~= nil do
			local element = { current() }
			if element[1] ~= nil then
				return unpack(element)
			end
			position = position + 1
			current = iterators[position]
		end
		return nil
	end
end

-- (iterator1, iterator2, ...) -> the same as EEex_Utility_ChainIteratorsTable({...}).
function EEex_Utility_ChainIterators(...)
	return EEex_Utility_ChainIteratorsTable({ ... })
end

-- ({generator1, generator2, ...}) -> iterator over everything the generators' iterators yield.
-- A generator is a function that returns a NEW iterator each time it is called, and nil when it has
-- no more. Each generator is called again and again until it returns nil, and only then does the
-- next generator start, so one generator can supply any number of iterators (including none).
-- The first generator is called immediately (when the chain is built); every other call happens only
-- once the previous iterator is exhausted. The list of generators ends at its first nil entry.
function EEex_Utility_ChainIteratorGeneratorsTable(generators)
	local position = 1
	local generator = generators[1]
	if generator == nil then
		return finishedIterator
	end
	local current = nil

	-- Fetches the next iterator, moving on to the next generator when this one declines (returns
	-- nil). Returns false when the generators have run out.
	local function advance()
		while true do
			current = generator()
			if current ~= nil then
				return true
			end
			position = position + 1
			generator = generators[position]
			if generator == nil then
				return false
			end
		end
	end

	if not advance() then
		return finishedIterator
	end
	return function()
		while current ~= nil do
			local element = { current() }
			if element[1] ~= nil then
				return unpack(element)
			end
			if not advance() then
				current = nil
			end
		end
		return nil
	end
end

-- (generator1, generator2, ...) -> the same as EEex_Utility_ChainIteratorGeneratorsTable({...}).
function EEex_Utility_ChainIteratorGenerators(...)
	return EEex_Utility_ChainIteratorGeneratorsTable({ ... })
end

----------------
-- Transforms --
----------------

-- (i, iterator) -> iterator returning select(i, <the element>): the i-th value of each element
-- AND every value after it (Lua's `select` semantics), so only the first of them matters to a
-- generic `for`. A negative i counts from the end of the element.
function EEex_Utility_SelectIterator(i, iterator)
	return function()
		return select(i, iterator())
	end
end

-- (iterator, func) -> iterator returning func(<the element's values>) for each element, and
-- finished at the first exhausted element. Whatever func returns is returned as is, so a func that
-- returns nil ends the iteration early.
function EEex_Utility_ApplyIterator(iterator, func)
	return function()
		local element = nextElement(iterator)
		if element == nil then
			return nil
		end
		return func(unpack(element))
	end
end

-- (iterator, func) -> iterator returning each element unchanged, calling func(<the element's
-- values>) on it first. func's results are ignored.
function EEex_Utility_MutateIterator(iterator, func)
	return function()
		local element = nextElement(iterator)
		if element == nil then
			return nil
		end
		func(unpack(element))
		return unpack(element)
	end
end

-- (iterator, filterFunc) -> iterator over only those elements for which filterFunc(<the element's
-- values>) is truthy.
function EEex_Utility_FilterIterator(iterator, filterFunc)
	return function()
		while true do
			local element = nextElement(iterator)
			if element == nil then
				return nil
			end
			if filterFunc(unpack(element)) then
				return unpack(element)
			end
		end
	end
end

---------------
-- Consumers --
---------------

-- (iterator, func) -> nothing. Calls func(element) for every element, where element is a NEW table
-- holding that element's values; stops when the iterator is exhausted.
function EEex_Utility_ProcessIteratorValues(iterator, func)
	while true do
		local element = nextElement(iterator)
		if element == nil then
			return
		end
		func(element)
	end
end

-- (iterator) -> array whose n-th entry is the table of values of the n-th element.
function EEex_Utility_CollectIteratorValues(iterator)
	local collected = {}
	EEex_Utility_ProcessIteratorValues(iterator, function(element)
		collected[#collected + 1] = element
	end)
	return collected
end

-- (i, iterator) -> array of the first value of select(i, <element>) for each element. Collection
-- stops early at an element whose selected value is nil (a generic `for` ends there).
function EEex_Utility_CollectIteratorValue(i, iterator)
	local collected = {}
	local count = 0
	-- Deliberately the SHORT name: it is a separate global from EEex_Utility_SelectIterator (an alias
	-- bound at load time), and a mod that replaces one of the two must affect only what it affects
	-- in upstream, which is this call.
	for value in EEex_Utility_SelectItr(i, iterator) do
		count = count + 1
		collected[count] = value
	end
	return collected
end

-- (i, iterator) -> table mapping element[i] to the table of values of that element. A later element
-- with the same key replaces the earlier one; a nil key raises Lua's usual error.
function EEex_Utility_MapIteratorValues(i, iterator)
	local mapped = {}
	EEex_Utility_ProcessIteratorValues(iterator, function(element)
		mapped[element[i]] = element
	end)
	return mapped
end

-------------
-- Copying --
-------------

-- (t) -> a deep copy of t. Every table reachable through VALUES is copied into a new table, and
-- anything else (numbers, strings, booleans, functions, userdata, a non-table `t`) is returned as it
-- is. The copy has no metatable, the keys are NOT copied (a table used as a key is the very same
-- table), and the walk ignores metamethods (raw access only).
-- A table that is reachable more than once is copied once PER ROUTE, so the copy of a shared
-- sub-table is not shared. A table that contains itself cannot be copied: where the native upstream
-- implementation would never finish, this one raises an error.
--
-- All of this follows the native `EEex.DeepCopy` of upstream EEex (EEex.cpp, DeepCopyIndex), which was
-- read and compared with a compiled copy (docs/adr/0008-lua-utility-iterators.md). Only the depth
-- differs: this version recurses, so a nesting of more than about 100,000 levels fails with Lua's
-- "stack overflow" error where the native one keeps going.
function EEex_Utility_DeepCopy(t)
	local onPath = {} -- the tables currently being copied, from the root down to the current one
	local function copy(value)
		if type(value) ~= "table" then
			return value
		end
		if onPath[value] then
			error("EEex_Utility_DeepCopy: the table contains itself (a cycle cannot be copied)", 0)
		end
		onPath[value] = true
		local result = {}
		for k, v in next, value do
			result[k] = copy(v)
		end
		onPath[value] = nil
		return result
	end
	return copy(t)
end

-------------
-- Aliases --
-------------
-- Older and shorter spellings that existing mods call; each one is the very same function.

EEex_Utility_ApplyItr = EEex_Utility_ApplyIterator
EEex_Utility_ChainIteratorGensTable = EEex_Utility_ChainIteratorGeneratorsTable
EEex_Utility_ChainIteratorGensT = EEex_Utility_ChainIteratorGeneratorsTable
EEex_Utility_ChainItrGeneratorsTable = EEex_Utility_ChainIteratorGeneratorsTable
EEex_Utility_ChainItrGeneratorsT = EEex_Utility_ChainIteratorGeneratorsTable
EEex_Utility_ChainItrGensTable = EEex_Utility_ChainIteratorGeneratorsTable
EEex_Utility_ChainItrGensT = EEex_Utility_ChainIteratorGeneratorsTable
EEex_Utility_ChainIteratorGens = EEex_Utility_ChainIteratorGenerators
EEex_Utility_ChainItrGenerators = EEex_Utility_ChainIteratorGenerators
EEex_Utility_ChainItrGens = EEex_Utility_ChainIteratorGenerators
EEex_Utility_ChainIteratorsT = EEex_Utility_ChainIteratorsTable
EEex_Utility_ChainItrsTable = EEex_Utility_ChainIteratorsTable
EEex_Utility_ChainItrsT = EEex_Utility_ChainIteratorsTable
EEex_Utility_ChainItrs = EEex_Utility_ChainIterators
EEex_Utility_CollectItrValue = EEex_Utility_CollectIteratorValue
EEex_Utility_CollectItrValues = EEex_Utility_CollectIteratorValues
EEex_Utility_FilterItr = EEex_Utility_FilterIterator
EEex_Utility_MapItrValues = EEex_Utility_MapIteratorValues
EEex_Utility_MutateItr = EEex_Utility_MutateIterator
EEex_Utility_ProcessItrValues = EEex_Utility_ProcessIteratorValues
EEex_Utility_RangeItr = EEex_Utility_RangeIterator
EEex_Utility_SelectItr = EEex_Utility_SelectIterator
EEex_Utility_TableItr = EEex_Utility_TableIterator
EEex_Utility_ValuesItr = EEex_Utility_ValuesIterator
