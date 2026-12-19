-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- EEex_Key.lua - keyboard input for scripts: which keys are down, listeners for presses and
-- releases, and a "capture the next key" mode (ADR-0022).
--
-- HOW AN EVENT GETS HERE
--   The native module (src/lua_key.cpp) hooks the engine's `SDL_PollEvent()`. For every event SDL
--   hands to the engine it calls `EEex_Key_Hook_AfterEventsPoll(event)` below with the event's
--   buffer as a typed userdata (`SDL_Event`). The function's answer decides the event's fate:
--   `true` swallows it (the engine never sees it), anything else lets it through. An error in
--   here, or in a listener, can never swallow input: listeners run through
--   `EEex_Utility_TryIgnore`, and the native side treats a failing hook as "let it through".
--
-- WHICH GLOBAL EACH FUNCTION CALLS IS PART OF THE CONTRACT (a mod may replace any of them):
--   GetFromName, GetName          -> EngineGlobals.SDL_GetKeyFromName / SDL_GetKeyName
--   GetPressedStack               -> EEex_Utility_DeepCopy
--   Private_RemoveFromPressedStack-> EEex_Utility_Find
--   Private_OnPressed / OnReleased-> EEex_Utility_TryIgnore, EEex_Key_Private_RemoveFromPressedStack
--   Hook_AfterEventsPoll          -> EEex_Key_Private_OnPressed / OnReleased
-- (upstream calls `EEex.DeepCopy` where we call `EEex_Utility_DeepCopy`: they are the same function,
-- ADR-0008 fact 5, and no `EEex` table exists here, ADR-0022 N2.)
--
-- Globals kept on purpose (state that scripts written for EEex read or replace; ADR-0022
-- decision 6): EEex_Key_IsDownMap, EEex_Key_PressedListeners, EEex_Key_ReleasedListeners,
-- EEex_Key_Private_CaptureFunc, EEex_Key_Private_PressedStack, EEex_Key_Private_PressedStackSize
-- and the table SDL_EventType.
--
-- Behaviour: docs/adr/0022-key-input.md; pinned by tests/test_lua_key.cpp.

-- The event types the hook looks at. They are SDL's own numbers (SDL 2.0.4 is statically linked in
-- the games, ADR-0022 A2/A3); only the ones the engine's event loop also tests are listed. A
-- script that compares `event.type` with `SDL_EventType.SDL_KEYDOWN` keeps working. Values already
-- present (a later binding may define the table) are left alone.
SDL_EventType = SDL_EventType or {}
SDL_EventType.SDL_KEYDOWN = SDL_EventType.SDL_KEYDOWN or 0x300
SDL_EventType.SDL_KEYUP = SDL_EventType.SDL_KEYUP or 0x301
SDL_EventType.SDL_MOUSEBUTTONDOWN = SDL_EventType.SDL_MOUSEBUTTONDOWN or 0x401
SDL_EventType.SDL_MOUSEBUTTONUP = SDL_EventType.SDL_MOUSEBUTTONUP or 0x402

-- ---------------------------------------------------------------------------------------------
-- State
-- ---------------------------------------------------------------------------------------------

-- key code -> true (down) / false (released); a key never seen is absent (nil). Kept across a
-- reload of this file so a key that is held down while scripts are re-run stays "down".
EEex_Key_IsDownMap = EEex_Key_IsDownMap or {}
-- Entries are { function, handlesRepeats }, in registration order.
EEex_Key_PressedListeners = {}
-- Entries are functions, in registration order.
EEex_Key_ReleasedListeners = {}
-- While set, every key goes to this function and nothing else sees it.
EEex_Key_Private_CaptureFunc = nil
-- The keys that are currently down, oldest first; `PressedStackSize` is how many.
EEex_Key_Private_PressedStack = {}
EEex_Key_Private_PressedStackSize = 0

-- ---------------------------------------------------------------------------------------------
-- Names
-- ---------------------------------------------------------------------------------------------

--- Returns the SDL key code (`SDL_Keycode`) for a key name. Names are the ones SDL knows
--- ("Return", "Escape", "Space", "F1" ... "F12", a single character such as "a" or "$", ...); an
--- unknown name gives 0.
---@param name string The name of the key.
---@return integer key The SDL key code, or 0 when the name is not known.
function EEex_Key_GetFromName(name)
	return EngineGlobals.SDL_GetKeyFromName(name)
end

--- Returns the name SDL gives to a key code.
---@param key integer The SDL key code.
---@return string name The key's name, or "" when the code is not known.
function EEex_Key_GetName(key)
	return EngineGlobals.SDL_GetKeyName(key)
end

-- ---------------------------------------------------------------------------------------------
-- Queries
-- ---------------------------------------------------------------------------------------------

--- Tells whether a key is currently held down. Key presses that were swallowed by capture mode
--- are not counted.
---@param key integer The SDL key code.
---@return boolean|nil isDown true while held, false once released, nil when the key was never seen.
function EEex_Key_IsDown(key)
	return EEex_Key_IsDownMap[key]
end

--- Returns a copy of the list of keys that are held down, oldest first.
---@return integer[] keys The SDL key codes.
function EEex_Key_GetPressedStack()
	return EEex_Utility_DeepCopy(EEex_Key_Private_PressedStack)
end

--- Returns how many keys are held down.
---@return integer count
function EEex_Key_GetPressedCount()
	return EEex_Key_Private_PressedStackSize
end

-- ---------------------------------------------------------------------------------------------
-- Registration
-- ---------------------------------------------------------------------------------------------

--- Registers a function that runs when a key goes down. The listeners run in registration order;
--- the first one that returns a true value swallows the event, so the later listeners and the
--- game never see it. A listener that raises an error is ignored.
---@param func fun(key: integer, bRepeat: boolean): any Called with the key code and whether this is an auto-repeat.
---@param bHandlesRepeats boolean|nil Pass true to also be called for auto-repeats (otherwise only for the first press).
function EEex_Key_AddPressedListener(func, bHandlesRepeats)
	local list = EEex_Key_PressedListeners
	list[#list + 1] = { func, bHandlesRepeats }
end

--- Registers a function that runs when a key goes up. Same rules as for pressed listeners: the
--- first one that returns a true value swallows the event, errors are ignored.
---@param func fun(key: integer): any Called with the key code.
function EEex_Key_AddReleasedListener(func)
	local list = EEex_Key_ReleasedListeners
	list[#list + 1] = func
end

--- Starts capture mode: until `EEex_Key_ExitCaptureMode` is called, every key press is given to
--- `func` (once per press, not for auto-repeats) and is hidden from the listeners and the game.
--- Useful to let the player pick a key for a setting. Calling it again replaces the function.
---@param func fun(key: integer) Called with the key code of each press.
function EEex_Key_EnterCaptureMode(func)
	EEex_Key_Private_CaptureFunc = func
end

--- Ends capture mode.
function EEex_Key_ExitCaptureMode()
	EEex_Key_Private_CaptureFunc = nil
end

-- ---------------------------------------------------------------------------------------------
-- The event handlers (called from the native hook)
-- ---------------------------------------------------------------------------------------------

--- Removes the first occurrence of a key from the list of held keys; does nothing when it is not
--- in the list.
---@param key integer The SDL key code.
function EEex_Key_Private_RemoveFromPressedStack(key)
	local position = EEex_Utility_Find(EEex_Key_Private_PressedStack, key)
	if position == nil then return end
	table.remove(EEex_Key_Private_PressedStack, position)
	EEex_Key_Private_PressedStackSize = EEex_Key_Private_PressedStackSize - 1
end

--- Handles a key going down (or an auto-repeat of it). Returns true to swallow the event.
---@param key integer The SDL key code.
---@param bRepeat boolean Whether this is an auto-repeat.
---@return boolean|nil swallow
function EEex_Key_Private_OnPressed(key, bRepeat)
	-- Capture mode takes the key before anything is recorded: the key does not count as held.
	if EEex_Key_Private_CaptureFunc ~= nil then
		if not bRepeat then
			EEex_Utility_TryIgnore(EEex_Key_Private_CaptureFunc, key)
		end
		return true
	end
	EEex_Key_IsDownMap[key] = true
	if not bRepeat then
		-- Only the first press adds to the list; its length is the next free slot.
		local slot = EEex_Key_Private_PressedStackSize + 1
		EEex_Key_Private_PressedStackSize = slot
		EEex_Key_Private_PressedStack[slot] = key
	end
	-- `ipairs` on the live table on purpose: a listener registered by a listener is visited too.
	for _, entry in ipairs(EEex_Key_PressedListeners) do
		local wantsThis = (not bRepeat) or entry[2]
		if wantsThis and EEex_Utility_TryIgnore(entry[1], key, bRepeat) then
			return true
		end
	end
end

--- Handles a key going up. Returns true to swallow the event.
---@param key integer The SDL key code.
---@return boolean|nil swallow
function EEex_Key_Private_OnReleased(key)
	-- The bookkeeping happens even in capture mode, so a key that went down before the capture
	-- started cannot stay "down" forever.
	EEex_Key_IsDownMap[key] = false
	EEex_Key_Private_RemoveFromPressedStack(key)
	if EEex_Key_Private_CaptureFunc ~= nil then
		return true
	end
	for _, func in ipairs(EEex_Key_ReleasedListeners) do
		if EEex_Utility_TryIgnore(func, key) then
			return true
		end
	end
end

--- Called by the native hook for every SDL event, right after `SDL_PollEvent` returned it.
--- Returns true to swallow the event (the engine then sees no event), anything else to let it pass.
---@param event SDL_Event The event buffer (valid only during this call).
---@return boolean|nil swallow
function EEex_Key_Hook_AfterEventsPoll(event)
	local kind = event.type
	if kind == SDL_EventType.SDL_KEYDOWN then
		local key = event.key
		return EEex_Key_Private_OnPressed(key.keysym.sym, key["repeat"] ~= 0)
	elseif kind == SDL_EventType.SDL_KEYUP then
		return EEex_Key_Private_OnReleased(event.key.keysym.sym)
	elseif kind == SDL_EventType.SDL_MOUSEBUTTONUP and event.button.button == 1
		and EEex_Fix_Private_IgnoreLButtonUp then
		-- A fix elsewhere asks for the next left-button release to be dropped, once.
		EEex_Fix_Private_IgnoreLButtonUp = false
		return true
	end
end
