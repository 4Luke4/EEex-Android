---@meta
-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- EEex_Types.lua - LuaCATS declarations of the engine userdata types the native module registers
-- for the area chain (src/engine_layout.h, ADR-0015) and of the static variables table. Editors
-- and the Lua Language Server only: this file lives in lua/meta/, is NOT embedded and never runs.
-- Only the fields established by evidence are declared; every other upstream field reads nil.

---@class CGameArea
---@field m_iPicked integer Id of the object under the pointer (32-bit).
-- An area of the loaded game. Opaque for now: no field is exposed yet.

-- Upstream (and `usertype_m_gameAreas`) names this type `Array<CGameArea*,12>`; that is not a legal
-- LuaCATS class name, so the editor type is called GameAreaArray.
---@class GameAreaArray
---@field size integer Number of slots (12).
---@field lastIndex integer Index of the last slot (11).
local GameAreaArray = {}

--- Returns the area in slot `index`, or `nil` for an empty slot or an index outside 0..11.
---@param index integer
---@return CGameArea|nil area
function GameAreaArray:get(index) end

--- Returns a userdata located AT slot `index` (so a pointer to the slot), or `nil` outside 0..11.
---@param index integer
---@return userdata|nil reference
function GameAreaArray:getReference(index) end

--- Stores `area` in slot `index` (`nil` empties it); an index outside 0..11 is ignored.
---@param index integer
---@param area CGameArea|nil
function GameAreaArray:set(index, area) end

-- The party group (ADR-0019): only the member list is exposed.
---@class CTypedPtrList_long_CNode
---@field pNext CTypedPtrList_long_CNode|nil Next node, or nil at the end.
---@field pPrev CTypedPtrList_long_CNode|nil Previous node, or nil at the start.
---@field data integer The payload: an object id (a 64-bit signed integer; read-only).

---@class CTypedPtrList_long
---@field m_pNodeHead CTypedPtrList_long_CNode|nil First node, or nil for an empty list.
---@field m_pNodeTail CTypedPtrList_long_CNode|nil Last node, or nil for an empty list.
---@field m_nCount integer Number of nodes.

---@class CAIGroup
---@field m_memberList CTypedPtrList_long The member ids, in order (read-only field).

-- Upstream's `Array<int,6>`: six 32-bit integers. An index outside 0-5 gives 0 from `get`, nil
-- from `getReference`, and `set` is not implemented (ADR-0019 decision 2).
---@class IntArray6
---@field size integer Number of slots (6).
---@field lastIndex integer Index of the last slot (5).
local IntArray6 = {}

--- Returns the integer in slot `index`, or `0` for an index outside 0-5.
---@param index integer
---@return integer value
function IntArray6:get(index) end

--- Returns a userdata located AT slot `index`, or `nil` outside 0-5.
---@param index integer
---@return userdata|nil reference
function IntArray6:getReference(index) end

---@class EEex_CInfGame
---@field m_visibleArea integer Slot of the visible area in `m_gameAreas` (an unsigned byte).
---@field m_gameAreas GameAreaArray The 12 area slots (read-only).
---@field m_group CAIGroup The party group (read-only field).
---@field m_charactersPortrait IntArray6 The object id in each portrait slot (read-only field).
---@field m_nCharacters integer Number of party members (a signed 16-bit integer).

---@class EEex_CBaldurChitin
---@field m_pObjectGame EEex_CInfGame|nil The game object; nil until the engine creates it.

---@class EngineGlobals
---@field g_pBaldurChitin EEex_CBaldurChitin|nil The engine's global chitin object; nil until created.
EngineGlobals = {}

---@class CGameObject
---@field m_objectType integer The object's `CGameObjectType` (one byte). Inherited by every class below.
-- Classes `EEex_GameObject_CastUserType` can return (ADR-0017): opaque apart from `m_objectType`.
---@class PointerCGameObject : userdata
---@field reference CGameObject|nil The object the pointer holds (`Pointer<CGameObject>`).
---@class CGameAIArea : CGameObject
---@class CGameAIBase : CGameObject
---@class CGameAIGame : CGameObject
---@class CGameContainer : CGameObject
---@class CGameDoor : CGameObject
---@class CGameFireball3d : CGameObject
---@class CGameSound : CGameObject
---@class CGameSpawning : CGameObject
---@class CGameSprite : CGameObject
---@class CGameStatic : CGameObject
---@class CGameTemporal : CGameObject
---@class CGameTiledObject : CGameObject
---@class CGameTrigger : CGameObject
---@class CObjectMarker : CGameObject

---@class CGameObjectTypeEnum
---@field NONE integer
---@field AIBASE integer
---@field SOUND integer
---@field CONTAINER integer
---@field SPAWNING integer
---@field DOOR integer
---@field STATIC integer
---@field SPRITE integer
---@field OBJECT_MARKER integer
---@field TRIGGER integer
---@field TILED_OBJECT integer
---@field TEMPORAL integer
---@field AREA_AI integer
---@field FIREBALL integer
---@field GAME_AI integer
---@type CGameObjectTypeEnum
CGameObjectType = nil

---@class CGameObjectArrayStatics
local CGameObjectArrayStatics = {}
--- Fetches the object with `id` into the pointer `out` (a `Pointer<CGameObject>`); returns the engine's status code (0 = found).
---@param id integer
---@param out PointerCGameObject
---@return integer status
function CGameObjectArrayStatics.GetShare(id, out) end
---@type CGameObjectArrayStatics
CGameObjectArray = nil

--- Size of a pointer in bytes.
---@type integer
EEex_PointerSize = nil

-- Variables, the input mode and the world screen (ADR-0020).
--- A fixed 32-byte character array (the name and the text value of a variable).
---@class LCharString32
local LCharString32 = {}
--- The text up to the first NUL, at most 32 characters.
---@return string text
function LCharString32:get() end
--- Stores `text` (cut to 32 characters, zero-padded).
---@param text string
function LCharString32:set(text) end

---@class CVariable
---@field m_name LCharString32 The variable's name, normalised by the engine (upper case, no spaces).
---@field m_intValue integer The integer value (32-bit, writable).
---@field m_stringValue LCharString32 The text value.

---@class CVariableHash
local CVariableHash = {}
--- Finds a variable (the engine ignores case and spaces); nil when absent.
---@param name string
---@return CVariable|nil variable
function CVariableHash:find(name) end
--- The integer value, or 0 when the variable does not exist.
---@param name string
---@return integer value
function CVariableHash:getInt(name) end
--- The text value, or "" when the variable does not exist.
---@param name string
---@return string value
function CVariableHash:getString(name) end
--- The variable, added empty when it does not exist.
---@param name string
---@return CVariable|nil variable
function CVariableHash:getOrCreate(name) end
--- Sets the integer value, creating the variable.
---@param name string
---@param value integer
function CVariableHash:setInt(name, value) end
--- Sets the text value (at most 32 characters), creating the variable.
---@param name string
---@param value string
function CVariableHash:setString(name, value) end

---@class CGameSave
---@field m_inputMode integer The input mode (unsigned 32-bit; read-only here: use SetInputMode).
local CGameSave = {}
--- Changes the input mode through the engine.
---@param mode integer
function CGameSave:SetInputMode(mode) end

---@class EEex_CScreenWorld
local EEex_CScreenWorld = {}
--- Toggles the pause (the engine's argument order). Returns nothing here.
---@param visualPause integer
---@param sendMessage integer
---@param idPlayerPause integer
---@param logPause integer
---@param requireHostUnpause integer
function EEex_CScreenWorld:TogglePauseGame(visualPause, sendMessage, idPlayerPause, logPause, requireHostUnpause) end

---@class EngineGlobalsFunctions
--- True while a modal popup is open.
---@return boolean
function EngineGlobals.popupActive() end

-- ---- SDL events and key helpers (ADR-0022) ----
---@class SDL_Keysym
---@field sym integer The SDL key code (`SDL_Keycode`, signed 32-bit).

---@class SDL_KeyboardEvent
---@field type integer The event type (unsigned 32-bit).
---@field repeat integer Non-zero for an auto-repeat (unsigned byte).
---@field keysym SDL_Keysym The key (a sub-object at the same address, never nil).

---@class SDL_MouseButtonEvent
---@field type integer The event type (unsigned 32-bit).
---@field button integer The button: 1 left, 2 middle, 3 right (unsigned byte).

--- The event buffer SDL filled. `key` and `button` are the same bytes seen as two structures; read
--- the one that matches `type`. Valid only during the call it was passed to.
---@class SDL_Event
---@field type integer The event type (unsigned 32-bit): compare with `SDL_EventType`.
---@field key SDL_KeyboardEvent The event as a key event.
---@field button SDL_MouseButtonEvent The event as a mouse-button event.

--- The event types EEex's key hook looks at (SDL 2.0.4 values).
---@class SDL_EventTypeTable
---@field SDL_KEYDOWN integer
---@field SDL_KEYUP integer
---@field SDL_MOUSEBUTTONDOWN integer
---@field SDL_MOUSEBUTTONUP integer
---@type SDL_EventTypeTable
SDL_EventType = {}

--- SDL's `SDL_GetKeyFromName`: the key code for a name, 0 when unknown.
---@param name string
---@return integer key
function EngineGlobals.SDL_GetKeyFromName(name) end

--- SDL's `SDL_GetKeyName`: the name of a key code, "" when unknown.
---@param key integer
---@return string name
function EngineGlobals.SDL_GetKeyName(key) end

-- ---- 2DA tables (ADR-0023) -------------------------------------------------------------------

---@class CharString
local CharString = {}
--- The NUL-terminated text this pointer refers to.
---@return string text
function CharString:get() end

---@class CString
---@field m_pchData CharString The characters of the text (`:get()` reads them).

---@class VariableArray<CString>
local VariableArray = {}
--- The CString at `index`. There is no bounds check (the array does not know its length): use
--- the table's `m_nSizeX` / `m_nSizeY`. A negative index raises an error.
---@param index integer
---@return CString string
function VariableArray:getReference(index) end

---@class CResRef An engine resource name: 8 bytes, upper case, zero padded.

---@class C2DArray The engine's in-memory 2DA table.
---@field m_pNamesX VariableArray<CString> The column labels (`m_nSizeX` entries, the last one empty; nil on a table that was never loaded).
---@field m_pNamesY VariableArray<CString> The row labels (`m_nSizeY` entries; nil on a table that was never loaded).
---@field m_pArray VariableArray<CString> The cells, row by row, with a stride of `m_nSizeX` (nil on a table that was never loaded).
---@field m_default CString The value every out-of-range read gives.
---@field m_nSizeX integer The number of columns plus one (the row-label column).
---@field m_nSizeY integer The number of rows.
C2DArray = {}
--- Puts a block of `C2DArray.sizeof` bytes into the engine's empty-table state.
function C2DArray:Construct() end
--- Releases what the table owns (not the block itself).
function C2DArray:Destruct() end
--- Loads the 2DA with this resource name. A Lua string is also accepted (ADR-0023 decision 3).
---@param resref CResRef|string
function C2DArray:Load(resref) end
--- The cell at a column and a row index, or `m_default` outside the table.
---@param x integer
---@param y integer
---@return CString cell
function C2DArray:GetAtPoint(x, y) end
--- The cell where a column label and a row label meet (case does not matter), or `m_default`.
---@param columnLabel string
---@param rowLabel string
---@return CString cell
function C2DArray:GetAtLabels(columnLabel, rowLabel) end
--- The index of a column label (case does not matter), or -1.
---@param label string
---@return integer index
function C2DArray:FindColumnLabel(label) end
--- The index of a row label (case does not matter), or -1.
---@param label string
---@return integer index
function C2DArray:FindRowLabel(label) end
C2DArray.free = EEex_Resource_Free2DA
C2DArray.getColumnLabel = EEex_Resource_Get2DAColumnLabel
C2DArray.getDefault = EEex_Resource_Get2DADefault
C2DArray.getDimensions = EEex_Resource_Get2DADimensions
C2DArray.getRowLabel = EEex_Resource_Get2DARowLabel
C2DArray.getAtLabels = EEex_Resource_GetAt2DALabels
C2DArray.getAtPoint = EEex_Resource_GetAt2DAPoint
C2DArray.getMaxIndices = EEex_Resource_GetMax2DAIndices
C2DArray.iterateColumnIndex = EEex_Resource_Iterate2DAColumnIndex
C2DArray.iterateColumnLabel = EEex_Resource_Iterate2DAColumnLabel
C2DArray.iterateRowIndex = EEex_Resource_Iterate2DARowIndex
C2DArray.iterateRowLabel = EEex_Resource_Iterate2DARowLabel
C2DArray.findColumnIndex = EEex_Resource_Find2DAColumnIndex
C2DArray.findColumnLabel = EEex_Resource_Find2DAColumnLabel
C2DArray.findRowIndex = EEex_Resource_Find2DARowIndex
C2DArray.findRowLabel = EEex_Resource_Find2DARowLabel
C2DArray.getRowTableIterator = EEex_Resource_Get2DARowTableIterator
C2DArray.getRowTableItr = EEex_Resource_Get2DARowTableIterator
C2DArray.getRowValuesIterator = EEex_Resource_Get2DARowValuesIterator
C2DArray.getRowValuesItr = EEex_Resource_Get2DARowValuesIterator
C2DArray.getRowColumnsIterator = EEex_Resource_Get2DARowColumnsIterator
C2DArray.getRowColumnsItr = EEex_Resource_Get2DARowColumnsIterator
C2DArray.getRowColumnsByLabelIterator = EEex_Resource_Get2DARowColumnsByLabelIterator
C2DArray.getRowColumnsByLabelItr = EEex_Resource_Get2DARowColumnsByLabelIterator

---@class CAIId One line of an .IDS file (ADR-0024).
---@field m_id integer The number.
---@field m_line CString The text after the number.
---@field m_start CString That text up to its first `(`.

---@class CAIIdArray The engine type `VariableArray<CAIId*>`: an array of entry pointers indexed by id.
local IdArray = {}
--- The entry at `index`, or nil for an empty slot. There is no upper bound check (the array does
--- not know its length): compare with `CAIIdList.m_nArray`. A negative index raises an error.
---@param index integer
---@return CAIId? entry
function IdArray:get(index) end

---@class CAIIdList The engine's in-memory .IDS list.
---@field m_idList userdata The entries in file order (`EEex_Utility_IterateCPtrList` walks it).
---@field m_pIdArray CAIIdArray? The array indexed by id; nil unless it was built.
---@field m_nArray integer The length of that array (0 when there is none).
CAIIdList = {}
--- Zeroes the block, then runs the engine's constructor (upstream name `Construct1`).
function CAIIdList:Construct_Overload_Default() end
--- Releases what the list owns (not the block itself).
function CAIIdList:Destruct() end
--- Loads the .IDS with this resource name (upstream name `LoadList2`). A Lua string is also accepted.
---@param resref CResRef|string
---@param faster boolean|integer? Ask for the array indexed by id.
function CAIIdList:LoadList_Overload_Resref(resref, faster) end
CAIIdList.Construct1 = CAIIdList.Construct_Overload_Default
CAIIdList.LoadList2 = CAIIdList.LoadList_Overload_Resref
CAIIdList.free = EEex_Resource_FreeIDS
CAIIdList.getCount = EEex_Resource_GetIDSCount
CAIIdList.getEntry = EEex_Resource_GetIDSEntry
CAIIdList.getLine = EEex_Resource_GetIDSLine
CAIIdList.getStart = EEex_Resource_GetIDSStart
CAIIdList.hasID = EEex_Resource_IDSHasID
CAIIdList.iterateEntries = EEex_Resource_IterateIDSEntries
CAIIdList.iterateUnpackedEntries = EEex_Resource_IterateUnpackedIDSEntries
