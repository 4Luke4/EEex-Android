-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- EEex_GameState.lua - game-wide state: global variables, the input mode, the pause and the
-- start-up listeners (ADR-0020).
--
-- WHICH GLOBAL EACH FUNCTION CALLS IS PART OF THE CONTRACT (a mod may replace any of them):
--   WouldWorldScreenProcessInput -> EngineGlobals.popupActive, EEex_GameState_GetInputMode,
--                                   EEex_Flags, EEex_BAnd
--   TogglePause                  -> EEex_Utility_Default
--   every Hook_* / LuaHook_*     -> EEex_Utility_TryIgnore
-- The rest reaches the engine objects through `EngineGlobals.g_pBaldurChitin`, whose
-- `m_pObjectGame` is the game and `m_pEngineWorld` the world screen. Nothing is null-checked:
-- before a game exists those are nil and the call raises a Lua error.
--
-- LISTENERS (ADR-0020 decision 3, ADR-0021)
--   The bridge calls the Hook_* functions below from engine hooks: LuaHook_OnInitialized when
--   `CLUAConsole::LuaInit()` returns, Hook_OnBeforeIncludes / Hook_OnAfterIncludes around the
--   engine's load of its `includes` script, Hook_OnDestroyed after `CInfGame::DestroyGame()`
--   returns (it discards a game session) and Hook_OnBeforeShutdown before
--   `CChitin::ShutDown()`. A hook that could not be installed on a given build is logged, and its
--   listeners simply never run.
--
-- Globals kept on purpose (they are state or data that scripts written for EEex read or replace;
-- listed in ADR-0020 decision 9): EEex_GameState_InputMode, the listener tables and the
-- EEex_GameState_Private_AlreadyInitialized flag.
--
-- Behaviour: docs/adr/0020-game-state.md; pinned by tests/test_lua_gamestate.cpp.

--- The input-mode numbers of `CGameSave::m_inputMode`. A mode is one of the VALUE_* numbers, and
--- the FLAG_* entries are single bits that some modes contain. The engine's own code uses
--- VALUE_FULL_CUTSCENE, VALUE_LIGHT_CUTSCENE and VALUE_NORMAL (ADR-0020 A5) and a device showed
--- VALUE_DIALOG_IN_CONTROL during a dialogue (ADR-0020 D6); the others are not cross-checked yet.
EEex_GameState_InputMode = {
	FLAG_WORLD_SCREEN_ALLOW_ALL_INPUT = 0x1,
	FLAG_WORLD_SCREEN_ALLOW_KEY_INPUT = 0x800,
	FLAG_WORLD_SCREEN_ALLOW_MOUSE_INTERACTION = 0x4000,
	FLAG_WORLD_SCREEN_ALLOW_INTERFACE_AUTO_HIDE = 0x10000,
	VALUE_DIALOG_NO_CONTROL = 0x182,
	VALUE_DIALOG_IN_CONTROL = 0x502,
	VALUE_PICK_PARTY = 0x802,
	VALUE_DEATH = 0x1000,
	VALUE_FULL_CUTSCENE = 0x1016E,
	VALUE_LIGHT_CUTSCENE = 0x3016E,
	VALUE_NORMAL = 0xFFFFFFFF,
}

-- The engine objects the functions below start from. Locals, so a mod cannot change the walk.
local function currentGame()
	return EngineGlobals.g_pBaldurChitin.m_pObjectGame
end

local function currentWorldScreen()
	return EngineGlobals.g_pBaldurChitin.m_pEngineWorld
end

--- Reads a GLOBAL-scope integer variable.
---@param variableName string The name of the variable.
---@return number value The stored integer, or 0 when no such variable exists.
function EEex_GameState_GetGlobalInt(variableName)
	return currentGame().m_variables:getInt(variableName)
end

--- Reads a GLOBAL-scope text variable.
---@param variableName string The name of the variable.
---@return string value The stored text (at most 32 characters), or "" when no such variable exists.
function EEex_GameState_GetGlobalString(variableName)
	return currentGame().m_variables:getString(variableName)
end

--- Writes a GLOBAL-scope integer variable, adding it when it does not exist.
---@param variableName string The name of the variable.
---@param value number The integer to store.
function EEex_GameState_SetGlobalInt(variableName, value)
	currentGame().m_variables:setInt(variableName, value)
end

--- Writes a GLOBAL-scope text variable, adding it when it does not exist. Only the first 32
--- characters are kept.
---@param variableName string The name of the variable.
---@param value string The text to store.
function EEex_GameState_SetGlobalString(variableName, value)
	currentGame().m_variables:setString(variableName, value)
end

--- Reads the engine's input mode (compare it with `EEex_GameState_InputMode`).
---@return number mode An unsigned 32-bit number.
function EEex_GameState_GetInputMode()
	return currentGame().m_gameSave.m_inputMode
end

--- Switches the input mode with the engine's own function, which also hides or shows the
--- interface and refreshes the cursor.
---@param mode number One of the `EEex_GameState_InputMode` VALUE_* numbers.
function EEex_GameState_SetInputMode(mode)
	currentGame().m_gameSave:SetInputMode(mode)
end

--- Tells whether the world screen would act on a key press at this moment: no modal popup is
--- open, the game is not in a cut scene, and the input mode contains the key-input or the
--- all-input bit. It does not check which engine is active or whether a text field has focus.
---@return boolean
function EEex_GameState_WouldWorldScreenProcessInput()
	if EngineGlobals.popupActive() then
		return false
	end
	local mode = EEex_GameState_GetInputMode()
	local names = EEex_GameState_InputMode
	if mode == names.VALUE_FULL_CUTSCENE or mode == names.VALUE_LIGHT_CUTSCENE then
		return false
	end
	local keyBits = EEex_Flags({ names.FLAG_WORLD_SCREEN_ALLOW_KEY_INPUT, names.FLAG_WORLD_SCREEN_ALLOW_ALL_INPUT })
	return EEex_BAnd(mode, keyBits) ~= 0
end

--- Pauses the game, or resumes it when it is paused.
---@param bLogPause boolean|nil Write the pause line to the combat log (default true; seen working on a device).
---@param bVisualPause boolean|nil Show the visual pause state (default true; passed to the engine's first argument).
---@param bRequireHostUnpause boolean|nil Passed to the engine's last argument (default false); its effect is not established.
---@param nIdPlayerPause number|nil The player id passed to the engine (default 0); its effect is not established.
---@param bSendMessage boolean|nil Passed to the engine's second argument (default true); its effect is not established.
function EEex_GameState_TogglePause(bLogPause, bVisualPause, bRequireHostUnpause, nIdPlayerPause, bSendMessage)
	local world = currentWorldScreen()
	-- Looking the method up first makes a missing world screen fail BEFORE any default is computed.
	local toggle = world.TogglePauseGame
	local visual = EEex_Utility_Default(bVisualPause, true)
	local sendMessage = EEex_Utility_Default(bSendMessage, true)
	local playerId = nIdPlayerPause or 0
	local logIt = EEex_Utility_Default(bLogPause, true)
	local hostOnly = bRequireHostUnpause or false
	toggle(world, visual, sendMessage, playerId, logIt, hostOnly)
end

-- Listener lists. Plain globals: scripts written for EEex register through the functions below,
-- but may read or replace these tables.
EEex_GameState_Private_BeforeIncludesListeners = {}
EEex_GameState_Private_AfterIncludesListeners = {}
EEex_GameState_Private_AlreadyInitialized = false
EEex_GameState_Private_InitializedListeners = {}
EEex_GameState_DestroyedListeners = {}
EEex_GameState_ShutdownListeners = {}

--- Registers a function to call before the engine runs its Lua includes.
---@param listener function The function to register.
function EEex_GameState_AddBeforeIncludesListener(listener)
	table.insert(EEex_GameState_Private_BeforeIncludesListeners, listener)
end

--- Registers a function to call after the engine ran its Lua includes.
---@param listener function The function to register.
function EEex_GameState_AddAfterIncludesListener(listener)
	table.insert(EEex_GameState_Private_AfterIncludesListeners, listener)
end

--- Registers a function to call once the engine's Lua set-up is complete, early in start-up.
--- When that has already happened the function is called immediately instead.
---@param listener function The function to register.
function EEex_GameState_AddInitializedListener(listener)
	if not EEex_GameState_Private_AlreadyInitialized then
		table.insert(EEex_GameState_Private_InitializedListeners, listener)
		return
	end
	listener()
end

--- Registers a function to call after the engine's `CInfGame::DestroyGame()` returned, which
--- discards a game session. Seen on a device when a loaded game was left for the main menu; loading
--- a game did not call it (ADR-0021 D2).
---@param listener function The function to register.
function EEex_GameState_AddDestroyedListener(listener)
	table.insert(EEex_GameState_DestroyedListeners, listener)
end

--- Registers a function to call before the engine shuts down.
---@param listener function The function to register.
function EEex_GameState_AddShutdownListener(listener)
	table.insert(EEex_GameState_ShutdownListeners, listener)
end

-- Calls every function of `listeners`, in order, each in a protected call. The length is
-- re-read at every step, so a listener added by a listener is called too.
local function callAll(listeners)
	local position = 1
	while listeners[position] ~= nil do
		EEex_Utility_TryIgnore(listeners[position])
		position = position + 1
	end
end

--- Calls the before-includes listeners (the bridge calls it before the engine loads `includes`).
function EEex_GameState_Hook_OnBeforeIncludes()
	callAll(EEex_GameState_Private_BeforeIncludesListeners)
end

--- Calls the after-includes listeners (the bridge calls it after the engine loaded `includes`).
function EEex_GameState_Hook_OnAfterIncludes()
	callAll(EEex_GameState_Private_AfterIncludesListeners)
end

--- Called by the bridge when `CLUAConsole::LuaInit()` returned: calls the initialized listeners
--- once and remembers that the engine is initialized. DIFFERENCE FROM UPSTREAM (ADR-0020
--- decision 5): the options module that upstream notifies afterwards does not exist here yet.
function EEex_GameState_LuaHook_OnInitialized()
	callAll(EEex_GameState_Private_InitializedListeners)
	EEex_GameState_Private_AlreadyInitialized = true
	EEex_GameState_Private_InitializedListeners = {}
end

--- Calls the destroyed listeners (the bridge calls it after a game session was discarded).
function EEex_GameState_Hook_OnDestroyed()
	callAll(EEex_GameState_DestroyedListeners)
end

--- Calls the shutdown listeners (the bridge calls it before the engine shuts down).
function EEex_GameState_Hook_OnBeforeShutdown()
	callAll(EEex_GameState_ShutdownListeners)
end
