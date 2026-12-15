-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- EEex_Utility.lua - the iterator helpers of the EEex Lua API, plus EEex_Utility_DeepCopy.
--
-- This file is compiled into libEEex.so and run in the engine's own Lua 5.2 state right after the
-- state is created (src/lua_chunks.* and src/lua_hooks.cpp). Every global below is part of the
-- public contract in api/eeex_api.json: the names and the parameter lists must never change.
--
-- The behaviour of each function is specified in docs/adr/0008-lua-utility-iterators.md and pinned
-- by tests/test_lua_utility.cpp; this implementation is written from that specification.
--
-- DOCUMENTATION STYLE: the public functions carry LuaCATS annotations (the format of the Lua
-- Language Server, https://luals.github.io/wiki/annotations/): a `---` description, then
-- `---@param name type description` and `---@return type name`. Check them with
-- `lua-language-server --check lua/` (the project's .luarc.json selects Lua 5.2).
--
-- Only globals named in the registry are defined here; everything else is local.

--- The iterator protocol used by every function in this file. An iterator returns the value(s) of
--- the next element on each call. It is finished when its FIRST returned value is nil (false does
--- not end it). One element may consist of several values: they are carried around as a table and
--- handed on with `table.unpack`, so trailing nils of an element are lost. These iterators therefore
--- also work in a generic `for`.
---@alias EEex_Utility_Iterator fun(): any?, ...

--- A function that returns a NEW iterator on every call, and nil when it has no more.
---@alias EEex_Utility_IteratorGenerator fun(): EEex_Utility_Iterator?

local unpack = table.unpack

--- Runs one iterator call and collects its results.
---@param iterator EEex_Utility_Iterator
---@return any[]? element The values of the next element, or nil when the iterator is finished.
local function nextElement(iterator)
	local element = { iterator() }
	if element[1] == nil then
		return nil
	end
	return element
end

--- An iterator that is finished from the start.
---@return nil
local function finishedIterator()
	return nil
end

---------------------
-- Building blocks --
---------------------

--- Returns an iterator over `t[1]`, `t[2]`, ... that finishes at the first nil. The table is read
--- with normal indexing, so a metatable's `__index` applies.
---@param t table Array-like table to iterate over.
---@return EEex_Utility_Iterator iterator
function EEex_Utility_TableIterator(t)
	local index = 0
	return function()
		index = index + 1
		return t[index]
	end
end

--- Returns an iterator over the arguments that finishes at the first nil argument.
---@param ... any The values to iterate over.
---@return EEex_Utility_Iterator iterator
function EEex_Utility_ValuesIterator(...)
	return EEex_Utility_TableIterator({ ... })
end

--- Returns an iterator over the numbers `startI`, `stepFunc(startI)`, `stepFunc(stepFunc(startI))`, ...
--- It finishes at the first number below `lowerBound` or above `upperBound`, and stays finished.
---@param lowerBound number Smallest number that is still produced.
---@param upperBound number Largest number that is still produced.
---@param stepFunc? fun(i: number): number Returns the number after `i`. Defaults to `i + 1` (only when nil).
---@param startI? number First number. Defaults to `lowerBound` (false counts as nil).
---@return EEex_Utility_Iterator iterator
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

--- Returns an iterator that exhausts `iterators[1]`, then `iterators[2]`, and so on. The list is
--- read lazily and ends at its first nil entry; an empty list gives a finished iterator.
---@param iterators EEex_Utility_Iterator[] The iterators to chain, in order.
---@return EEex_Utility_Iterator iterator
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

--- The same as `EEex_Utility_ChainIteratorsTable`, with the iterators as arguments.
---@param ... EEex_Utility_Iterator The iterators to chain, in order.
---@return EEex_Utility_Iterator iterator
function EEex_Utility_ChainIterators(...)
	return EEex_Utility_ChainIteratorsTable({ ... })
end

--- Returns an iterator over everything the generators' iterators yield, in order.
---
--- A generator is called again and again until it returns nil, and only then does the next
--- generator start, so one generator can supply any number of iterators (including none). The first
--- generator is called immediately (when the chain is built); every other call happens only once the
--- previous iterator is exhausted. The list of generators ends at its first nil entry.
---@param generators EEex_Utility_IteratorGenerator[] The generators to chain, in order.
---@return EEex_Utility_Iterator iterator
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

--- The same as `EEex_Utility_ChainIteratorGeneratorsTable`, with the generators as arguments.
---@param ... EEex_Utility_IteratorGenerator The generators to chain, in order.
---@return EEex_Utility_Iterator iterator
function EEex_Utility_ChainIteratorGenerators(...)
	return EEex_Utility_ChainIteratorGeneratorsTable({ ... })
end

----------------
-- Transforms --
----------------

--- Returns an iterator that returns `select(i, <the element>)` for each element: the i-th value of
--- the element AND every value after it (Lua's `select` semantics), so only the first of them
--- matters to a generic `for`.
---@param i integer Index of the first value to return. A negative index counts from the end of the element.
---@param iterator EEex_Utility_Iterator The iterator whose elements are selected from.
---@return EEex_Utility_Iterator iterator
function EEex_Utility_SelectIterator(i, iterator)
	return function()
		return select(i, iterator())
	end
end

--- Returns an iterator that returns `func(<the element's values>)` for each element, and is
--- finished at the first exhausted element. Whatever `func` returns is returned as it is, so a `func`
--- that returns nil ends the iteration early.
---@param iterator EEex_Utility_Iterator The iterator to map over.
---@param func fun(...: any): any, ... Called with all values of the current element.
---@return EEex_Utility_Iterator iterator
function EEex_Utility_ApplyIterator(iterator, func)
	return function()
		local element = nextElement(iterator)
		if element == nil then
			return nil
		end
		return func(unpack(element))
	end
end

--- Returns an iterator that returns each element unchanged, after calling
--- `func(<the element's values>)` on it. The results of `func` are ignored.
---@param iterator EEex_Utility_Iterator The iterator to observe.
---@param func fun(...: any) Called with all values of the current element, before it is returned.
---@return EEex_Utility_Iterator iterator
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

--- Returns an iterator over only those elements for which `filterFunc(<the element's values>)` is
--- truthy (any value other than nil and false, so 0 keeps an element).
---@param iterator EEex_Utility_Iterator The iterator to filter.
---@param filterFunc fun(...: any): any Called with all values of the current element.
---@return EEex_Utility_Iterator iterator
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

--- Calls `func(element)` for every element until the iterator is finished, where `element` is a NEW
--- table holding that element's values.
---@param iterator EEex_Utility_Iterator The iterator to consume.
---@param func fun(element: any[]) Called once per element.
function EEex_Utility_ProcessIteratorValues(iterator, func)
	while true do
		local element = nextElement(iterator)
		if element == nil then
			return
		end
		func(element)
	end
end

--- Collects all elements of an iterator.
---@param iterator EEex_Utility_Iterator The iterator to consume.
---@return any[][] elements Array whose n-th entry is the table of values of the n-th element.
function EEex_Utility_CollectIteratorValues(iterator)
	local collected = {}
	EEex_Utility_ProcessIteratorValues(iterator, function(element)
		collected[#collected + 1] = element
	end)
	return collected
end

--- Collects one value of each element: the first value of `select(i, <element>)`. Collection stops
--- early at an element whose selected value is nil (a generic `for` ends there).
---@param i integer Index of the value to collect (see `EEex_Utility_SelectIterator`).
---@param iterator EEex_Utility_Iterator The iterator to consume.
---@return any[] values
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

--- Maps each element's i-th value to the table of values of that element. A later element with the
--- same key replaces the earlier one; a nil key raises Lua's usual error.
---@param i integer Index of the value that becomes the key.
---@param iterator EEex_Utility_Iterator The iterator to consume.
---@return table<any, any[]> map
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

--- Returns a deep copy of `t`. Every table reachable through VALUES is copied into a new table;
--- anything else (numbers, strings, booleans, functions, userdata, a non-table `t`) is returned as it
--- is. The copy has no metatable, the keys are NOT copied (a table used as a key is the very same
--- table), and the walk ignores metamethods (raw access only).
---
--- A table that is reachable more than once is copied once PER ROUTE, so the copy of a shared
--- sub-table is not shared. A table that contains itself cannot be copied: where the native upstream
--- implementation would never finish, this one raises an error.
---
--- This follows the native `EEex.DeepCopy` of upstream EEex (read, and compared with a compiled
--- copy: docs/adr/0008-lua-utility-iterators.md). Only the depth differs: this version recurses, so
--- a deep enough nesting fails with Lua's "stack overflow" error (124,993 levels still copy on a stock
--- Lua 5.2.4, whose stack limit is 1,000,000 slots; the engine's own limit was not measured).
---@generic T
---@param t T The value to copy.
---@return T copy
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

--- Alias of `EEex_Utility_ApplyIterator`.
---@see EEex_Utility_ApplyIterator
EEex_Utility_ApplyItr = EEex_Utility_ApplyIterator

--- Alias of `EEex_Utility_ChainIteratorGeneratorsTable`.
---@see EEex_Utility_ChainIteratorGeneratorsTable
EEex_Utility_ChainIteratorGensTable = EEex_Utility_ChainIteratorGeneratorsTable

--- Alias of `EEex_Utility_ChainIteratorGeneratorsTable`.
---@see EEex_Utility_ChainIteratorGeneratorsTable
EEex_Utility_ChainIteratorGensT = EEex_Utility_ChainIteratorGeneratorsTable

--- Alias of `EEex_Utility_ChainIteratorGeneratorsTable`.
---@see EEex_Utility_ChainIteratorGeneratorsTable
EEex_Utility_ChainItrGeneratorsTable = EEex_Utility_ChainIteratorGeneratorsTable

--- Alias of `EEex_Utility_ChainIteratorGeneratorsTable`.
---@see EEex_Utility_ChainIteratorGeneratorsTable
EEex_Utility_ChainItrGeneratorsT = EEex_Utility_ChainIteratorGeneratorsTable

--- Alias of `EEex_Utility_ChainIteratorGeneratorsTable`.
---@see EEex_Utility_ChainIteratorGeneratorsTable
EEex_Utility_ChainItrGensTable = EEex_Utility_ChainIteratorGeneratorsTable

--- Alias of `EEex_Utility_ChainIteratorGeneratorsTable`.
---@see EEex_Utility_ChainIteratorGeneratorsTable
EEex_Utility_ChainItrGensT = EEex_Utility_ChainIteratorGeneratorsTable

--- Alias of `EEex_Utility_ChainIteratorGenerators`.
---@see EEex_Utility_ChainIteratorGenerators
EEex_Utility_ChainIteratorGens = EEex_Utility_ChainIteratorGenerators

--- Alias of `EEex_Utility_ChainIteratorGenerators`.
---@see EEex_Utility_ChainIteratorGenerators
EEex_Utility_ChainItrGenerators = EEex_Utility_ChainIteratorGenerators

--- Alias of `EEex_Utility_ChainIteratorGenerators`.
---@see EEex_Utility_ChainIteratorGenerators
EEex_Utility_ChainItrGens = EEex_Utility_ChainIteratorGenerators

--- Alias of `EEex_Utility_ChainIteratorsTable`.
---@see EEex_Utility_ChainIteratorsTable
EEex_Utility_ChainIteratorsT = EEex_Utility_ChainIteratorsTable

--- Alias of `EEex_Utility_ChainIteratorsTable`.
---@see EEex_Utility_ChainIteratorsTable
EEex_Utility_ChainItrsTable = EEex_Utility_ChainIteratorsTable

--- Alias of `EEex_Utility_ChainIteratorsTable`.
---@see EEex_Utility_ChainIteratorsTable
EEex_Utility_ChainItrsT = EEex_Utility_ChainIteratorsTable

--- Alias of `EEex_Utility_ChainIterators`.
---@see EEex_Utility_ChainIterators
EEex_Utility_ChainItrs = EEex_Utility_ChainIterators

--- Alias of `EEex_Utility_CollectIteratorValue`.
---@see EEex_Utility_CollectIteratorValue
EEex_Utility_CollectItrValue = EEex_Utility_CollectIteratorValue

--- Alias of `EEex_Utility_CollectIteratorValues`.
---@see EEex_Utility_CollectIteratorValues
EEex_Utility_CollectItrValues = EEex_Utility_CollectIteratorValues

--- Alias of `EEex_Utility_FilterIterator`.
---@see EEex_Utility_FilterIterator
EEex_Utility_FilterItr = EEex_Utility_FilterIterator

--- Alias of `EEex_Utility_MapIteratorValues`.
---@see EEex_Utility_MapIteratorValues
EEex_Utility_MapItrValues = EEex_Utility_MapIteratorValues

--- Alias of `EEex_Utility_MutateIterator`.
---@see EEex_Utility_MutateIterator
EEex_Utility_MutateItr = EEex_Utility_MutateIterator

--- Alias of `EEex_Utility_ProcessIteratorValues`.
---@see EEex_Utility_ProcessIteratorValues
EEex_Utility_ProcessItrValues = EEex_Utility_ProcessIteratorValues

--- Alias of `EEex_Utility_RangeIterator`.
---@see EEex_Utility_RangeIterator
EEex_Utility_RangeItr = EEex_Utility_RangeIterator

--- Alias of `EEex_Utility_SelectIterator`.
---@see EEex_Utility_SelectIterator
EEex_Utility_SelectItr = EEex_Utility_SelectIterator

--- Alias of `EEex_Utility_TableIterator`.
---@see EEex_Utility_TableIterator
EEex_Utility_TableItr = EEex_Utility_TableIterator

--- Alias of `EEex_Utility_ValuesIterator`.
---@see EEex_Utility_ValuesIterator
EEex_Utility_ValuesItr = EEex_Utility_ValuesIterator
