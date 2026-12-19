-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- EEex_Support.lua - small public helpers that upstream keeps in its x86 assembly file but that
-- are plain Lua: EEex_ErrorMessageHandler, EEex_Split and EEex_Flags (ADR-0020).
--
-- WHY THEY LIVE HERE: EEex_Utility.lua calls both through their GLOBAL names (TryCatch, Eval and
-- Split), so they are part of the contract. The rest of upstream's assembly file is x86-specific
-- and is not part of this build (ROADMAP Milestone 2 item 11).
--
-- Load order does not matter: globals are resolved when a function is CALLED, and these files
-- run in file-name order before any mod can call anything.
--
-- Behaviour: docs/adr/0010-lua-utility-helpers.md; pinned by tests/lua/utility_spec.lua.

--- The message handler used by the protected calls of the Utility helpers. A string error that
--- already contains a stack traceback is returned unchanged; anything else gets the current
--- traceback appended (`debug.traceback`; a value that is neither a string nor nil, such as a
--- table, is returned unchanged by it).
---@param err any The error value caught by `xpcall`.
---@return any message
function EEex_ErrorMessageHandler(err)
	if type(err) == "string" and err:find("stack traceback:", 1, true) then
		return err
	end
	return debug.traceback(err)
end

--- Splits `text` at every occurrence of `splitBy` and returns the pieces as a list.
---
--- `splitBy` is plain text unless `usePattern` is true (then it is a Lua pattern). Empty pieces
--- (two separators in a row, or a separator at the start) are dropped unless `allowEmptyCapture`
--- is true. The piece after the last separator is kept when it is not empty; with
--- `allowEmptyCapture` it is also kept when empty, unless `text` itself is empty (an empty text
--- gives an empty list).
---
--- DIFFERENCE FROM UPSTREAM (deliberate, docs/adr/0010): a separator that matches the EMPTY string
--- (`""`, or a pattern such as `"%s*"` at a place where it matches nothing) makes upstream loop
--- forever, freezing the game. Here it raises a Lua error instead.
---@param text string The text to split.
---@param splitBy string The separator (plain text, or a pattern when `usePattern` is true).
---@param usePattern? boolean True to treat `splitBy` as a Lua pattern.
---@param allowEmptyCapture? boolean True to keep empty pieces.
---@return string[] pieces
function EEex_Split(text, splitBy, usePattern, allowEmptyCapture)
	local pieces = {}
	local count = 0
	local plain = not usePattern
	local pieceStart = 1  -- where the piece being collected begins

	while true do
		local matchStart, matchEnd = text:find(splitBy, pieceStart, plain)
		if matchStart == nil then
			break
		end
		if matchEnd < matchStart then
			-- An empty match: the search position could never advance.
			error("EEex_Split: the separator matches an empty string", 2)
		end
		if matchStart > pieceStart or allowEmptyCapture then
			count = count + 1
			pieces[count] = text:sub(pieceStart, matchStart - 1)
		end
		pieceStart = matchEnd + 1
	end

	local length = #text
	if pieceStart <= length or (allowEmptyCapture and length > 0) then
		count = count + 1
		pieces[count] = text:sub(pieceStart, length)
	end
	return pieces
end

--- Runs `func` with a scratch block of `size` bytes and returns nothing.
---
--- `func` receives the block's address (an EEex pointer number). The block is released when `func`
--- returns, and also when it raises an error: the error is NOT propagated, its message and
--- traceback are written to the log (`EEex_Print`) and the call returns normally, as upstream's
--- does (docs/adr/0017, fact 3). `func`'s results are discarded.
---
--- DIFFERENCE FROM UPSTREAM (docs/adr/0017, decision 3): upstream's block lives on the native
--- stack of the call; this one comes from `EEex_Malloc` (the stack of this platform is not
--- addressable from Lua with the pointer codec's guarantees, and a heap block needs no size cap).
--- Nothing a script can observe differs except the address itself.
---@param size integer Number of bytes to provide.
---@param func fun(address: number) Called once with the block's address.
function EEex_RunWithStack(size, func)
	local address = EEex_Malloc(size)
	if address == 0 then
		error("EEex_RunWithStack: cannot allocate a block of " .. tostring(size) .. " bytes", 2)
	end
	local ok, err = xpcall(func, debug.traceback, address)
	EEex_Free(address)
	if not ok then
		EEex_Print("[!] EEex_RunWithStack() - " .. tostring(err))
	end
end

--- Merges a list of bit masks into one with bitwise OR. The list is read from index 1 up to its
--- first hole; an empty list gives 0. Every merge calls the global `EEex_BOr`, so a replacement of
--- it is honoured.
---@param flags number[] The masks to merge.
---@return number merged
function EEex_Flags(flags)
	local merged = 0
	for _, mask in ipairs(flags) do
		merged = EEex_BOr(merged, mask)
	end
	return merged
end
