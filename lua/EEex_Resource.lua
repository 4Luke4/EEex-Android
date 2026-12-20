-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- EEex_Resource.lua - the 2DA part of EEex_Resource: loading a .2DA table (EEex_Resource_Load2DA),
-- reading it, searching it and iterating over it (docs/adr/0023-resource-2da.md).
--
-- WHAT A "C2DArray" IS
--   The engine's in-memory 2DA table: `m_nSizeX` columns, `m_nSizeY` rows, a label for every column
--   and every row, and the cells. Two counts are easy to misread (ADR-0023 fact A4):
--     * `m_nSizeX` is the number of column labels PLUS ONE: it counts the row-label column, so a
--       table with columns A and B has `m_nSizeX == 3`. Cell indexes never include that column.
--     * `m_nSizeY` is the number of data rows; the header line is not counted.
--   A cell value is a text (a `CString` userdata); `cell.m_pchData:get()` is the Lua string. Reading
--   outside the table gives the table's DEFAULT value (the second line of the file, usually "*").
--
-- BEHAVIOUR (read from upstream's CODE, not its documentation; ADR-0023 "What upstream does")
--   * Load2DA allocates the table with EEex_NewUD, constructs it, loads it, and attaches
--     EEex_Resource_Free2DA as its finalizer with EEex_SetUDGCFunc, so a table that is no longer
--     used is released by the garbage collector. Free2DA is for tables a script wants to release
--     at once; it detaches the finalizer first.
--   * The label searches upper-case what they are given (the engine stored the labels upper-cased).
--     The value searches (Find2DAColumnIndex / Find2DARowIndex) upper-case the searched TEXT with
--     Lua's own `upper` and compare it with the stored cell, which is not upper-cased: a cell that
--     contains lower-case letters is therefore never found. That is how upstream behaves.
--   * Every function reads the table through the same method names a script can call itself
--     (`array:getAtPoint(...)` and so on): they are the instance names assigned at the end of each
--     function, and the iterators call THESE, so a mod that replaces a method is honoured.
--
-- THE IDS PART (docs/adr/0024-resource-ids.md, at the end of this file)
--   An .IDS file maps numbers to symbols ("0x4010 ... SPIN101"). The engine keeps one `CAIId` per
--   line (`m_id`, `m_line` = the text after the number, `m_start` = that text up to its first '(')
--   in a list (`m_idList`) and, when the file was loaded with `cacheAsArray` and no id is negative,
--   also in an array indexed by id (`m_pIdArray`, `m_nArray` entries). Looking an id up uses the
--   array when it exists and walks the list otherwise.
--
-- DIFFERENCES FROM UPSTREAM (deliberate, named in the ADR)
--   * `array:Load(resref)` also accepts a Lua string (decision 3), so Load2DA needs no scratch
--     structure; a script that passes a CResRef userdata works as before.
--   * `getReference` refuses a negative index (decision 4).
--
-- This file was written from the ADR's description of the behaviour, then compared with upstream's
-- text to make sure it shares nothing but API names and the forced order of the engine calls.

-- Gives the table type `C2DArray` an instance method (`array:getAtPoint(...)`). The type table is
-- registered by the native bridge before this file runs; where it is missing (a state without the
-- bridge, such as the host tests of the other files) the method is simply not bound, so one missing
-- type cannot stop the chunks that follow this one. The natives fail loudly when they are used.
local function bindMethod(name, func)
	if C2DArray ~= nil then
		C2DArray[name] = func
	end
end

---@alias EEex_Resource_ColumnFunc fun(rowIndex: integer, value: string): boolean?
---@alias EEex_Resource_RowFunc fun(columnIndex: integer, value: string): boolean?
---@alias EEex_Resource_IDSEntryFunc fun(entry: CAIId): boolean?
---@alias EEex_Resource_IDSUnpackedFunc fun(id: integer, line: string, start: string): boolean?

--- Releases the memory of a 2DA table at once. Only for a table the script wants to get rid of
--- before the garbage collector would: a table from `EEex_Resource_Load2DA` is released by the
--- collector and must not be freed twice.
---@param array C2DArray The table to release; it must not be used afterwards.
function EEex_Resource_Free2DA(array)
	EEex_SetUDGCFunc(array, nil)
	array:Destruct()
	EEex_FreeUD(array)
end
bindMethod("free", EEex_Resource_Free2DA)

--- Returns the label of the column `columnIndex` (an empty string when it does not exist).
---@param array C2DArray The table to read.
---@param columnIndex integer The column, counted from 0 (the row-label column is not counted).
---@return string label The upper-case column label.
function EEex_Resource_Get2DAColumnLabel(array, columnIndex)
	local sizeX = array.m_nSizeX
	if columnIndex < 0 or columnIndex >= sizeX then
		return ""
	end
	return array.m_pNamesX:getReference(columnIndex).m_pchData:get()
end
bindMethod("getColumnLabel", EEex_Resource_Get2DAColumnLabel)

--- Returns the table's default value: what every read outside the table gives.
---@param array C2DArray The table to read.
---@return string default The default value, usually `"*"`.
function EEex_Resource_Get2DADefault(array)
	return array.m_default.m_pchData:get()
end
bindMethod("getDefault", EEex_Resource_Get2DADefault)

--- Returns the dimensions of the table as the engine counts them: the number of columns INCLUDING
--- the row-label column, then the number of data rows.
---@param array C2DArray The table to read.
---@return integer sizeX The number of columns plus one.
---@return integer sizeY The number of rows.
function EEex_Resource_Get2DADimensions(array)
	return array.m_nSizeX, array.m_nSizeY
end
bindMethod("getDimensions", EEex_Resource_Get2DADimensions)

--- Returns the label of the row `rowIndex` (an empty string when it does not exist).
---@param array C2DArray The table to read.
---@param rowIndex integer The row, counted from 0.
---@return string label The upper-case row label.
function EEex_Resource_Get2DARowLabel(array, rowIndex)
	if rowIndex < 0 or rowIndex >= array.m_nSizeY then
		return ""
	end
	return array.m_pNamesY:getReference(rowIndex).m_pchData:get()
end
bindMethod("getRowLabel", EEex_Resource_Get2DARowLabel)

--- Returns the cell where the column and the row with these labels meet, or the default value
--- when either label does not exist. The labels are upper-cased before the search.
---@param array C2DArray The table to read.
---@param columnLabel string The label of the column.
---@param rowLabel string The label of the row.
---@return string value The cell's text.
function EEex_Resource_GetAt2DALabels(array, columnLabel, rowLabel)
	return array:GetAtLabels(columnLabel, rowLabel).m_pchData:get()
end
bindMethod("getAtLabels", EEex_Resource_GetAt2DALabels)

--- Returns the cell at a column and a row index, or the default value when either is outside
--- the table.
---@param array C2DArray The table to read.
---@param columnIndex integer The column, counted from 0.
---@param rowIndex integer The row, counted from 0.
---@return string value The cell's text.
function EEex_Resource_GetAt2DAPoint(array, columnIndex, rowIndex)
	return array:GetAtPoint(columnIndex, rowIndex).m_pchData:get()
end
bindMethod("getAtPoint", EEex_Resource_GetAt2DAPoint)

--- Returns the largest column index and the largest row index that can be read.
---@param array C2DArray The table to read.
---@return integer maxX The last column index.
---@return integer maxY The last row index.
function EEex_Resource_GetMax2DAIndices(array)
	return array.m_nSizeX - 2, array.m_nSizeY - 1
end
bindMethod("getMaxIndices", EEex_Resource_GetMax2DAIndices)

--- Calls `func(rowIndex, value)` for every cell of a column, top to bottom, until it returns true.
--- A column index outside the table does nothing.
---@param array C2DArray The table to read.
---@param columnIndex integer The column, counted from 0.
---@param func EEex_Resource_ColumnFunc Called with the row index and the cell's text.
function EEex_Resource_Iterate2DAColumnIndex(array, columnIndex, func)
	local sizeX, sizeY = array:getDimensions()
	if columnIndex < 0 or columnIndex >= sizeX then
		return
	end
	local cells = array.m_pArray
	local cellIndex = columnIndex
	for rowIndex = 0, sizeY - 1 do
		if func(rowIndex, cells:getReference(cellIndex).m_pchData:get()) then
			break
		end
		cellIndex = cellIndex + sizeX
	end
end
bindMethod("iterateColumnIndex", EEex_Resource_Iterate2DAColumnIndex)

--- Calls `func(rowIndex, value)` for every cell of the column with this label. An unknown label
--- does nothing.
---@param array C2DArray The table to read.
---@param columnLabel string The label of the column.
---@param func EEex_Resource_ColumnFunc Called with the row index and the cell's text.
function EEex_Resource_Iterate2DAColumnLabel(array, columnLabel, func)
	array:iterateColumnIndex(array:findColumnLabel(columnLabel), func)
end
bindMethod("iterateColumnLabel", EEex_Resource_Iterate2DAColumnLabel)

--- Calls `func(columnIndex, value)` for every cell of a row, left to right, until it returns true.
--- A row index outside the table does nothing.
---@param array C2DArray The table to read.
---@param rowIndex integer The row, counted from 0.
---@param func EEex_Resource_RowFunc Called with the column index and the cell's text.
function EEex_Resource_Iterate2DARowIndex(array, rowIndex, func)
	local sizeX, sizeY = array:getDimensions()
	if rowIndex < 0 or rowIndex >= sizeY then
		return
	end
	local cells = array.m_pArray
	local cellIndex = sizeX * rowIndex
	for columnIndex = 0, sizeX - 2 do
		if func(columnIndex, cells:getReference(cellIndex).m_pchData:get()) then
			break
		end
		cellIndex = cellIndex + 1
	end
end
bindMethod("iterateRowIndex", EEex_Resource_Iterate2DARowIndex)

--- Calls `func(columnIndex, value)` for every cell of the row with this label. An unknown label
--- does nothing.
---@param array C2DArray The table to read.
---@param rowLabel string The label of the row.
---@param func EEex_Resource_RowFunc Called with the column index and the cell's text.
function EEex_Resource_Iterate2DARowLabel(array, rowLabel, func)
	array:iterateRowIndex(array:findRowLabel(rowLabel), func)
end
bindMethod("iterateRowLabel", EEex_Resource_Iterate2DARowLabel)

--- Returns the index of the column with this label, or -1.
---@param array C2DArray The table to search.
---@param toSearchFor string The label (case does not matter).
---@return integer columnIndex The column index, or -1.
function EEex_Resource_Find2DAColumnLabel(array, toSearchFor)
	return array:FindColumnLabel(toSearchFor)
end
bindMethod("findColumnLabel", EEex_Resource_Find2DAColumnLabel)

--- Returns the index of the row with this label, or -1.
---@param array C2DArray The table to search.
---@param toSearchFor string The label (case does not matter).
---@return integer rowIndex The row index, or -1.
function EEex_Resource_Find2DARowLabel(array, toSearchFor)
	return array:FindRowLabel(toSearchFor)
end
bindMethod("findRowLabel", EEex_Resource_Find2DARowLabel)

--- Searches a row for a value and returns the index of the first column that holds it, or -1.
--- The searched text is upper-cased first; the cells are compared as they are stored.
---@param array C2DArray The table to search.
---@param rowIndex integer The row, counted from 0.
---@param toSearchFor string The value to find.
---@return integer columnIndex The column index, or -1.
function EEex_Resource_Find2DAColumnIndex(array, rowIndex, toSearchFor)
	toSearchFor = toSearchFor:upper()
	local found = -1
	array:iterateRowIndex(rowIndex, function(columnIndex, value)
		if value == toSearchFor then
			found = columnIndex
			return true
		end
	end)
	return found
end
bindMethod("findColumnIndex", EEex_Resource_Find2DAColumnIndex)

--- Searches a column for a value and returns the index of the first row that holds it, or -1.
--- The searched text is upper-cased first; the cells are compared as they are stored.
---@param array C2DArray The table to search.
---@param columnIndex integer The column, counted from 0.
---@param toSearchFor string The value to find.
---@return integer rowIndex The row index, or -1.
function EEex_Resource_Find2DARowIndex(array, columnIndex, toSearchFor)
	toSearchFor = toSearchFor:upper()
	local found = -1
	array:iterateColumnIndex(columnIndex, function(rowIndex, value)
		if value == toSearchFor then
			found = rowIndex
			return true
		end
	end)
	return found
end
bindMethod("findRowIndex", EEex_Resource_Find2DARowIndex)

--- Loads a 2DA table from the game's resources. The table is released by the garbage collector.
---@param resref string The resource name, without the extension (for example `"KITLIST"`).
---@return C2DArray array The table. A name the game does not have gives an empty table.
function EEex_Resource_Load2DA(resref)
	local array = EEex_NewUD("C2DArray") --[[@as C2DArray]]
	array:Construct()
	array:Load(resref)
	EEex_SetUDGCFunc(array, EEex_Resource_Free2DA)
	return array
end

--- Returns an iterator over the rows of a table; each step gives ONE Lua table with the row's
--- values, left to right.
---@param array C2DArray The table to read.
---@param bIncludeLabel boolean? When true the row's label is the first entry of each table.
---@return fun(): string[]? iterator A function that gives the next row, or nil at the end.
function EEex_Resource_Get2DARowTableIterator(array, bIncludeLabel)
	local sizeX, sizeY = array:getDimensions()
	local columnCount = sizeX - 1
	local rowIndex = 0
	return function()
		if rowIndex >= sizeY then
			return nil
		end
		local row = {}
		local offset = 0
		if bIncludeLabel then
			row[1] = array:getRowLabel(rowIndex)
			offset = 1
		end
		for i = 1, columnCount do
			row[i + offset] = array:getAtPoint(i - 1, rowIndex)
		end
		rowIndex = rowIndex + 1
		return row
	end
end
--- Alias of `EEex_Resource_Get2DARowTableIterator`.
---@see EEex_Resource_Get2DARowTableIterator
EEex_Resource_Get2DARowTableItr = EEex_Resource_Get2DARowTableIterator
bindMethod("getRowTableIterator", EEex_Resource_Get2DARowTableItr)
bindMethod("getRowTableItr", EEex_Resource_Get2DARowTableItr)

--- Returns an iterator over the rows of a table; each step gives the row's values as separate
--- results, left to right.
---@param array C2DArray The table to read.
---@param bIncludeLabel boolean? When true the row's label comes first.
---@return fun(): ... iterator A function that gives the next row's values, or nothing at the end.
function EEex_Resource_Get2DARowValuesIterator(array, bIncludeLabel)
	return EEex_Utility_ApplyItr(array:getRowTableItr(bIncludeLabel), function(row)
		return table.unpack(row)
	end)
end
--- Alias of `EEex_Resource_Get2DARowValuesIterator`.
---@see EEex_Resource_Get2DARowValuesIterator
EEex_Resource_Get2DARowValuesItr = EEex_Resource_Get2DARowValuesIterator
bindMethod("getRowValuesIterator", EEex_Resource_Get2DARowValuesItr)
bindMethod("getRowValuesItr", EEex_Resource_Get2DARowValuesItr)

-- Shared by the two "columns" iterators below. `columnIndexes` lists the columns to read, in the
-- order they are returned. When `labelI` is not nil the row's LABEL is inserted as result number
-- `labelI` (so the columns before it come first and the rest follow).
local function rowColumnsIterator(array, labelI, columnIndexes)
	local _, sizeY = array:getDimensions()
	local rowIndex = 0
	return function()
		if rowIndex >= sizeY then
			return nil
		end
		local values = {}
		if labelI == nil then
			for i, columnIndex in ipairs(columnIndexes) do
				values[i] = array:getAtPoint(columnIndex, rowIndex)
			end
		else
			for i = 1, labelI - 1 do
				values[i] = array:getAtPoint(columnIndexes[i], rowIndex)
			end
			values[labelI] = array:getRowLabel(rowIndex)
			local i = labelI
			while columnIndexes[i] ~= nil do
				values[i + 1] = array:getAtPoint(columnIndexes[i], rowIndex)
				i = i + 1
			end
		end
		rowIndex = rowIndex + 1
		return table.unpack(values)
	end
end

--- Returns an iterator that gives, for each row, the cells of the listed columns.
---@param array C2DArray The table to read.
---@param labelI integer? When not nil, the row's label is returned as result number `labelI`.
---@param ... integer The column indexes, in the order they are returned.
---@return fun(): ... iterator A function that gives the next row's values, or nothing at the end.
function EEex_Resource_Get2DARowColumnsIterator(array, labelI, ...)
	return rowColumnsIterator(array, labelI, { ... })
end
--- Alias of `EEex_Resource_Get2DARowColumnsIterator`.
---@see EEex_Resource_Get2DARowColumnsIterator
EEex_Resource_Get2DARowColumnsItr = EEex_Resource_Get2DARowColumnsIterator
bindMethod("getRowColumnsIterator", EEex_Resource_Get2DARowColumnsItr)
bindMethod("getRowColumnsItr", EEex_Resource_Get2DARowColumnsItr)

--- Like `EEex_Resource_Get2DARowColumnsIterator`, but the columns are given by label.
---@param array C2DArray The table to read.
---@param labelI integer? When not nil, the row's label is returned as result number `labelI`.
---@param ... string The column labels, in the order the cells are returned.
---@return fun(): ... iterator A function that gives the next row's values, or nothing at the end.
function EEex_Resource_Get2DARowColumnsByLabelIterator(array, labelI, ...)
	local columnIndexes = {}
	local i = 1
	while select(i, ...) ~= nil do
		columnIndexes[i] = array:findColumnLabel((select(i, ...)))
		i = i + 1
	end
	return rowColumnsIterator(array, labelI, columnIndexes)
end
--- Alias of `EEex_Resource_Get2DARowColumnsByLabelIterator`.
---@see EEex_Resource_Get2DARowColumnsByLabelIterator
EEex_Resource_Get2DARowColumnsByLabelItr = EEex_Resource_Get2DARowColumnsByLabelIterator
bindMethod("getRowColumnsByLabelIterator", EEex_Resource_Get2DARowColumnsByLabelItr)
bindMethod("getRowColumnsByLabelItr", EEex_Resource_Get2DARowColumnsByLabelItr)

-- ---------------------------------------------------------------------------------------------
-- IDS files (ADR-0024)
-- ---------------------------------------------------------------------------------------------

-- Gives the table type `CAIIdList` an instance method, and keeps the type usable when it is
-- missing (see `bindMethod` above for why a missing type must not stop the chunk).
local function bindIdsMethod(name, func)
	if CAIIdList ~= nil then
		CAIIdList[name] = func
	end
end

-- The names upstream scripts use for the overloads of the engine's constructor and loader. The
-- natives are registered under the long names; the short ones are what `EEex_Resource_LoadIDS`
-- (and mods that build a list themselves) call.
if CAIIdList ~= nil then
	CAIIdList.Construct1 = CAIIdList.Construct_Overload_Default
	CAIIdList.LoadList2 = CAIIdList.LoadList_Overload_Resref
end

--- Releases an .IDS list at once. A list from `EEex_Resource_LoadIDS` is released by the garbage
--- collector, so this must not be called on it; it exists for a list the script built itself.
---@param ids CAIIdList The list to release; it must not be used afterwards.
function EEex_Resource_FreeIDS(ids)
	EEex_SetUDGCFunc(ids, nil)
	ids:Destruct()
	EEex_FreeUD(ids)
end
bindIdsMethod("free", EEex_Resource_FreeIDS)

--- Returns how many slots the array indexed by id has (the highest id plus one, and at least 1: the
--- engine starts counting at 0, so an existing file with no entry loaded with `cacheAsArray` has 1).
--- Only meaningful for a list that has the array (`cacheAsArray` and no negative id); any other list
--- has 0 (the block is cleared before loading, ADR-0024 decision 5).
---@param ids CAIIdList The list to read.
---@return integer count The number of slots of the array.
function EEex_Resource_GetIDSCount(ids)
	return ids.m_nArray
end
bindIdsMethod("getCount", EEex_Resource_GetIDSCount)

--- Returns the `CAIId` entry that has the given id, or nil when the file has no such id. With the
--- array the answer is one read; without it the entries are walked in file order (so the first
--- of several lines with the same id wins).
---@param ids CAIIdList The list to search.
---@param id integer The number to look up.
---@return CAIId? entry The entry, or nil.
function EEex_Resource_GetIDSEntry(ids, id)
	local byId = ids.m_pIdArray
	if byId then
		-- The slots of the array are 0 .. m_nArray - 1. A negative id has no slot (and the engine
		-- builds no array for a file that has negative ids): answer nil instead of reading before
		-- the array (ADR-0024 decision 4).
		if id >= 0 and id < ids.m_nArray then
			return byId:get(id)
		end
		return nil
	end
	local found = nil
	ids:iterateEntries(function(entry)
		if entry.m_id == id then
			found = entry
			return true
		end
	end)
	return found
end
bindIdsMethod("getEntry", EEex_Resource_GetIDSEntry)

--- Returns the symbol text of an id (everything after the number on its line), or nil.
---@param ids CAIIdList The list to search.
---@param id integer The number to look up.
---@return string? line The text, or nil when the id is not in the file.
function EEex_Resource_GetIDSLine(ids, id)
	local entry = ids:getEntry(id)
	if entry then
		return entry.m_line.m_pchData:get()
	end
	return nil
end
bindIdsMethod("getLine", EEex_Resource_GetIDSLine)

--- Returns the symbol text of an id up to (not including) its first `(`, or nil.
---@param ids CAIIdList The list to search.
---@param id integer The number to look up.
---@return string? start The text, or nil when the id is not in the file.
function EEex_Resource_GetIDSStart(ids, id)
	local entry = ids:getEntry(id)
	if entry then
		return entry.m_start.m_pchData:get()
	end
	return nil
end
bindIdsMethod("getStart", EEex_Resource_GetIDSStart)

--- Returns true when the file has an entry for `id`.
---@param ids CAIIdList The list to search.
---@param id integer The number to look up.
---@return boolean found Whether the id is present.
function EEex_Resource_IDSHasID(ids, id)
	return ids:getEntry(id) ~= nil
end
bindIdsMethod("hasID", EEex_Resource_IDSHasID)

--- Calls `func(entry)` for every entry in file order; a true result from `func` ends the walk.
---@param ids CAIIdList The list to walk.
---@param func EEex_Resource_IDSEntryFunc Called with each `CAIId`.
function EEex_Resource_IterateIDSEntries(ids, func)
	EEex_Utility_IterateCPtrList(ids.m_idList, func)
end
bindIdsMethod("iterateEntries", EEex_Resource_IterateIDSEntries)

--- Like `EEex_Resource_IterateIDSEntries`, but `func` receives the entry's members as
--- `(id, line, start)` (the two texts as Lua strings); a true result ends the walk.
---@param ids CAIIdList The list to walk.
---@param func EEex_Resource_IDSUnpackedFunc Called with each entry's members.
function EEex_Resource_IterateUnpackedIDSEntries(ids, func)
	ids:iterateEntries(function(entry)
		return func(entry.m_id, entry.m_line.m_pchData:get(), entry.m_start.m_pchData:get())
	end)
end
bindIdsMethod("iterateUnpackedEntries", EEex_Resource_IterateUnpackedIDSEntries)

--- Loads an .IDS file from the game's resources. The list is released by the garbage collector.
---@param resref string The resource name, without the extension (for example `"KIT"`).
---@param cacheAsArray boolean? When true the engine also builds an array indexed by id (fast
--- lookups, memory proportional to the HIGHEST id: a bad idea for a file with huge ids such as
--- `KIT.IDS`). The engine skips the array when any id is negative.
---@return CAIIdList ids The list. A name the game does not have gives an empty list.
function EEex_Resource_LoadIDS(resref, cacheAsArray)
	local ids = EEex_NewUD("CAIIdList") --[[@as CAIIdList]]
	ids:Construct1()
	ids:LoadList2(resref, cacheAsArray or false)
	EEex_SetUDGCFunc(ids, EEex_Resource_FreeIDS)
	return ids
end
