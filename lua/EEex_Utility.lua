-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- EEex_Utility.lua - the engine-independent EEex_Utility_* functions of the EEex Lua API: the
-- general-purpose helpers, the sorting helpers and the iterator helpers, plus EEex_Utility_DeepCopy.
--
-- This file is compiled into libEEex.so and run in the engine's own Lua 5.2 state right after the
-- state is created (src/lua_chunks.* and src/lua_hooks.cpp). Every global below is part of the
-- public contract in api/eeex_api.json: the names and the parameter lists must never change.
--
-- The behaviour of each function is specified in docs/adr/0008-lua-utility-iterators.md (iterators)
-- and docs/adr/0010-lua-utility-helpers.md (the rest), and pinned by tests/test_lua_utility.cpp;
-- this implementation is written from those specifications.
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

-----------------------------------
-- General-purpose helpers (no engine)
-----------------------------------
--
-- A note on GLOBAL LOOK-UPS in this section. Mods may replace any global at run time (a mod that
-- wraps `print`, or `EEex_Utility_TryCatch`, is common), and which global a helper calls is
-- therefore observable. Each helper below calls exactly the globals listed in its description,
-- looked up at CALL time (nothing is cached in a local), so a replacement is seen by the same
-- callers as in the original EEex. docs/adr/0010-lua-utility-helpers.md has the full table.

--- Calls `func` with the given arguments if `func` is not nil or false, and returns its results.
--- When `func` is nil or false nothing is called and nothing is returned. Any other value is
--- called as well, so a non-function raises Lua's "attempt to call" error.
---@param func? function The function to call, if any.
---@param ... any Arguments passed on to `func`.
---@return any ... Whatever `func` returns.
function EEex_Utility_CallIfExists(func, ...)
	if func then
		return func(...)
	end
end

--- Calls the function stored under `funcName` in the METATABLE of `t`, without passing `t`.
--- The arguments after `funcName` are passed on as they are, so the caller must supply the
--- instance itself if the function needs it. Returns nothing when `t` has no metatable or the
--- metatable has no such entry. `getmetatable` is used, so a `__metatable` field wins.
---@param t any The object whose metatable is searched.
---@param funcName any Key of the function in the metatable.
---@param ... any Arguments passed on to the function.
---@return any ... Whatever the function returns.
function EEex_Utility_CallSuper(t, funcName, ...)
	local metatable = getmetatable(t)
	if metatable == nil then
		return
	end
	local superFunction = metatable[funcName]
	if superFunction == nil then
		return
	end
	return superFunction(...)
end

--- Returns `value`, or `default` when `value` is nil. `false` is a real value and is kept.
---@param value any The value to test.
---@param default any Returned when `value` is nil.
---@return any value
function EEex_Utility_Default(value, default)
	if value == nil then
		return default
	end
	return value
end

--- Returns the 1-based position of the first element of `iterable` that equals `element`
--- (compared with `==`), or nil. The list is read with `ipairs`, so it ends at its first nil and
--- an `__ipairs` metamethod applies.
---@param iterable any[] The list to search.
---@param element any The value to look for.
---@return integer? index
function EEex_Utility_Find(iterable, element)
	for index, candidate in ipairs(iterable) do
		if candidate == element then
			return index
		end
	end
	return nil
end

--- Returns `t[key]`; when that is nil, stores `default` under `key` and returns it. The table is
--- accessed with normal indexing (`__index` and `__newindex` apply); `false` counts as present.
---@param t table The table to read and fill.
---@param key any The key to look up.
---@param default any The value stored (and returned) when the key is absent.
---@return any value
function EEex_Utility_GetOrCreate(t, key, default)
	local value = t[key]
	if value ~= nil then
		return value
	end
	t[key] = default
	return default
end

--- Returns `t[key]`; when that is nil, creates an empty table, lets `fillFunc` fill it (if given),
--- stores it under `key` and returns it. The new table is stored AFTER `fillFunc` ran, so
--- `fillFunc` does not find it in `t` yet.
---@param t table The table to read and fill.
---@param key any The key to look up.
---@param fillFunc? fun(newTable: table) Called with the new, empty table.
---@return any value
function EEex_Utility_GetOrCreateTable(t, key, fillFunc)
	local value = t[key]
	if value ~= nil then
		return value
	end
	local created = {}
	if fillFunc then
		fillFunc(created)
	end
	t[key] = created
	return created
end

--- Returns a new table with the contents of the tables inside `t` merged key by key, plus every
--- non-table value of `t` under its own key. One level deep only: a table value is not stored
--- itself, its entries are. `t` is walked with `pairs` (so `__pairs` applies, and the iteration
--- order decides which entry wins when two sources share a key).
---@param t table A table whose values are tables to merge (other values are copied by key).
---@return table merged
function EEex_Utility_Merge(t)
	local merged = {}
	for key, value in pairs(t) do
		if type(value) == "table" then
			for innerKey, innerValue in pairs(value) do
				merged[innerKey] = innerValue
			end
		else
			merged[key] = value
		end
	end
	return merged
end

--- Calls `func` and returns what it returns. Its purpose is to give a block of code its own
--- local variables.
---@param func function The function to call (no arguments are passed).
---@return any ... Whatever `func` returns.
function EEex_Utility_NewScope(func)
	return func()
end

--- Removes the first element of `t` that equals `element` (shifting the rest down), if there is
--- one. The element is located with the global `EEex_Utility_Find` and removed with `table.remove`.
---@param t any[] The list to change.
---@param element any The value to remove.
function EEex_Utility_RemoveValue(t, element)
	local index = EEex_Utility_Find(t, element)
	if index ~= nil then
		table.remove(t, index)
	end
end

--- Calls `cases[toSwitchOn]` if it is set, otherwise `defaultCase` if that is set. Neither is
--- given arguments and nothing is returned. A `false` entry counts as unset.
---@param toSwitchOn any The key to look up in `cases`.
---@param cases table<any, function> Maps keys to the functions to run.
---@param defaultCase? function Called when `cases` has no (truthy) entry for the key.
function EEex_Utility_Switch(toSwitchOn, cases, defaultCase)
	local case = cases[toSwitchOn]
	if case then
		case()
	elseif defaultCase then
		defaultCase()
	end
end

--- Calls `ifTrue` when `condition` is truthy and `ifFalse` otherwise, and returns the result.
--- Unlike the `and`/`or` idiom only the chosen function runs, and it may return false or nil.
---@param condition any Anything; nil and false select `ifFalse`.
---@param ifTrue function Called (no arguments) when `condition` is truthy.
---@param ifFalse function Called (no arguments) when `condition` is nil or false.
---@return any ... Whatever the chosen function returns.
function EEex_Utility_Ternary(condition, ifTrue, ifFalse)
	if condition then
		return ifTrue()
	end
	return ifFalse()
end

--- Runs `func` in protected mode and returns a plain table `{ success, ... }`: `success` is true
--- followed by the function's results, or false followed by the error value. The error value
--- passes through the global `EEex_ErrorMessageHandler`, so a string error gains a stack
--- traceback. The table is built with a constructor (it has no `n` field), so a result list with
--- holes is measured by `#` exactly as in any `{ ... }`.
---@param func function The function to run.
---@param ... any Arguments passed to `func`.
---@return table result `{ true, ... }` or `{ false, errorValue }`.
function EEex_Utility_TryCatch(func, ...)
	return { xpcall(func, EEex_ErrorMessageHandler, ...) }
end

--- Runs `func` like `EEex_Utility_TryCatch`, then ALWAYS calls `finally`. If `func` failed, the
--- error is raised again afterwards (level 0, so no position is added), otherwise its results are
--- returned. If `finally` itself raises, that error wins. Runs `func` through the global
--- `EEex_Utility_TryCatch`.
---@param func function The function to run.
---@param finally function Called (no arguments) after `func`, whatever happened.
---@param ... any Arguments passed to `func`.
---@return any ... The results of `func`.
function EEex_Utility_TryFinally(func, finally, ...)
	local result = EEex_Utility_TryCatch(func, ...)
	finally()
	if not result[1] then
		error(result[2], 0)
	end
	return select(2, table.unpack(result))
end

--- Runs `func` like `EEex_Utility_TryCatch`. On success its results are returned. On failure the
--- error text is printed with the global `print` and nothing is returned. Runs `func` through the
--- global `EEex_Utility_TryCatch`.
---@param func function The function to run.
---@param ... any Arguments passed to `func`.
---@return any ... The results of `func`; nothing after an error.
function EEex_Utility_TryIgnore(func, ...)
	local result = EEex_Utility_TryCatch(func, ...)
	if not result[1] then
		print(result[2])
		return
	end
	return select(2, table.unpack(result))
end

--- Compiles and runs the text `chunk` (text chunks only, never binary). On success returns true
--- and the FIRST value the chunk returned. On a compile error or a run-time error makes ONE call of the global `print` with
--- `[src] Compile error: ...` or `[src] Runtime error: ...` (the latter carries a multi-line
--- traceback from the global `EEex_ErrorMessageHandler`), and returns false.
---@param src string A label for the code's origin, shown in the printed message.
---@param chunk string The Lua source text to run.
---@return boolean success
---@return any? value The first value returned by the chunk (only when `success` is true).
function EEex_Utility_Eval(src, chunk)
	local compiled, compileError = load(chunk, nil, "t")
	if compiled then
		local success, value = xpcall(compiled, EEex_ErrorMessageHandler)
		if success then
			return true, value
		end
		print(string.format("[%s] Runtime error: %s", src, value))
	else
		print(string.format("[%s] Compile error: %s", src, compileError))
	end
	return false
end

-----------------------------
-- Sorting and key/value maps
-----------------------------

--- Turns `map` into a list of `{ key, value }` pairs, sorted with `sortFunc`. `sortFunc` receives
--- two of those pair tables (not keys), as `table.sort` does with its comparator. Without a
--- `sortFunc` the pairs are compared with `<`, which raises an error as soon as there are two or
--- more entries. The map is walked with `pairs` (`__pairs` applies).
---@param map table The map to convert.
---@param sortFunc? fun(a: any[], b: any[]): boolean Returns true when pair `a` sorts before pair `b`.
---@return any[][] sorted List of `{ key, value }` pairs.
function EEex_Utility_MapToSortedTable(map, sortFunc)
	local pairsList = {}
	local count = 0
	for key, value in pairs(map) do
		count = count + 1
		pairsList[count] = { key, value }
	end
	table.sort(pairsList, sortFunc)
	return pairsList
end

--- Walks the nodes of an engine pointer list, front to back, and calls `func(node.data)` for each.
--- The walk ends at the last node, or right after the first call of `func` that returns a true
--- value (anything but nil and false). A node's `pNext` is read AFTER `func` returned for that
--- node, so `func` may change what follows it.
---
--- `list` is a `CPtrList` userdata (see `EEex_PtrToUD`); any value with the same fields
--- (`m_pNodeHead`, and nodes with `data` and `pNext`) works. A list whose `m_pNodeHead` is nil is
--- empty and `func` is never called.
---@param list CPtrList The list to walk.
---@param func fun(data: userdata?): boolean? Called with each node's `data`; return a true value to stop.
function EEex_Utility_IterateCPtrList(list, func)
	local node = list.m_pNodeHead
	while node do
		if func(node.data) then
			return
		end
		node = node.pNext
	end
end

--- Empties and releases an engine pointer list that the caller owns (one the engine handed over
--- or that `EEex_NewUD` allocated): while `list.m_nCount` is above 0 it takes the head with
--- `list:RemoveHead()` and frees that element with `EEex_FreeUD`; then it calls `list:Destruct()`
--- and frees the list object itself with `EEex_FreeUD`. Elements are freed, so the list must own
--- them. `list` must carry `m_nCount`, `RemoveHead` and `Destruct` (the typed list userdata of the
--- engine); on a `CPtrList` userdata, which has no such methods, the call raises Lua's own
--- "attempt to call method" error (ADR-0016).
---@param list userdata The list to empty and free; it must not be used afterwards.
function EEex_Utility_FreeCPtrList(list)
	while list.m_nCount > 0 do
		EEex_FreeUD(list:RemoveHead())
	end
	list:Destruct()
	EEex_FreeUD(list)
end

--- Calls `func(index, key, value)` for every entry of `map`, in the order given by `sortFunc`.
--- The order comes from the global `EEex_Utility_MapToSortedTable`.
---@param map table The map to walk.
---@param sortFunc? fun(a: any[], b: any[]): boolean Comparator over `{ key, value }` pairs.
---@param func fun(index: integer, key: any, value: any) Called once per entry.
function EEex_Utility_IterateMapAsSorted(map, sortFunc, func)
	local sorted = EEex_Utility_MapToSortedTable(map, sortFunc)
	for index, pair in ipairs(sorted) do
		func(index, pair[1], pair[2])
	end
end

--- Builds the text that `EEex_Utility_AlphanumericCompare` compares.
---
--- The idea ("natural sort"): numbers inside the text compare by value, everything else compares
--- character by character. The text is cut into TOKENS, and each token is written as a piece of
--- a key that ordinary string comparison (`<`) sorts correctly:
---   * NUMBER: a run of digits. Written as its length (3 digits, leading zeros of the number
---     dropped) followed by the digits, so a longer number always sorts after a shorter one and
---     numbers of equal length compare digit by digit.
---   * FRACTION: a run of digits that follows a decimal point, i.e. a "." directly between two
---     digit runs. The point itself is absorbed. Written as "." followed by the digits exactly as
---     they are (zeros included), so fractions compare digit by digit: 1.05 < 1.4 < 1.5.
---   * OTHER: any single character (a "." that is not a decimal point included). Written as a NUL
---     byte followed by the character. NUL is the smallest byte, so every such piece sorts before
---     the length of any number at the same position.
--- The exact bytes matter because the final comparison is Lua's string `<`: two keys that differ
--- in any byte may order differently, so the format is fixed by the observable order of
--- existing mods' sorted lists, not a free design choice.
---@param value any Anything `tostring` accepts.
---@return string key
local function alphanumericKey(value)
	local text = tostring(value)
	local length = #text
	local pieces = {}
	local pieceCount = 0
	local position = 1
	local followsDigits = false  -- the previous token was a number or a fraction
	local followsPoint = false   -- the previous token was a decimal point: the next digits are a fraction

	while position <= length do
		local run = text:match("^%d+", position)
		if run then
			local piece
			if followsPoint then
				piece = "." .. run
			else
				local significant = run:gsub("^0+", "")
				piece = string.format("%03d%s", #significant, significant)
			end
			pieceCount = pieceCount + 1
			pieces[pieceCount] = piece
			position = position + #run
			followsDigits = true
			followsPoint = false
		elseif followsDigits and text:sub(position, position) == "." and text:find("^%d", position + 1) then
			followsPoint = true  -- a decimal point: absorbed, it has no piece of its own
			position = position + 1
		else
			pieceCount = pieceCount + 1
			pieces[pieceCount] = "\0" .. text:sub(position, position)
			position = position + 1
			followsDigits = false
		end
	end
	return table.concat(pieces)
end

--- Orders two values the way a person expects: numbers inside the text compare by value
--- ("item2" before "item10"), everything else character by character. Use it as a `table.sort`
--- comparator. Values are turned into text with `tostring` first (`a` before `b`). When the two
--- keys are equal the original values are compared with `<`, so two different values never tie
--- (values of different types then raise Lua's comparison error).
---@param a any First value.
---@param b any Second value.
---@return boolean aSortsFirst
function EEex_Utility_AlphanumericCompare(a, b)
	local keyA = alphanumericKey(a)
	local keyB = alphanumericKey(b)
	if keyA ~= keyB then
		return keyA < keyB
	end
	return a < b
end

--- Sorts the list `o` in place with `EEex_Utility_AlphanumericCompare` applied to
--- `stringAccessor(element)`, and returns it. The comparison goes through the global
--- `EEex_Utility_AlphanumericCompare`.
---@param o any[] The list to sort (changed in place).
---@param stringAccessor fun(element: any): any Returns the sort key of an element.
---@return any[] o The same table.
function EEex_Utility_AlphanumericSortTable(o, stringAccessor)
	table.sort(o, function(a, b)
		return EEex_Utility_AlphanumericCompare(stringAccessor(a), stringAccessor(b))
	end)
	return o
end

--- Splits `text` at every occurrence of `splitBy` and returns the pieces as a list. A thin
--- forwarder to the global `EEex_Split`, which holds the rules (plain text or pattern, handling
--- of empty pieces).
---@param text string The text to split.
---@param splitBy string The separator.
---@param usePattern? boolean True to treat `splitBy` as a Lua pattern, otherwise plain text.
---@param allowEmptyCapture? boolean True to keep empty pieces.
---@return string[] pieces
function EEex_Utility_Split(text, splitBy, usePattern, allowEmptyCapture)
	return EEex_Split(text, splitBy, usePattern, allowEmptyCapture)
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
