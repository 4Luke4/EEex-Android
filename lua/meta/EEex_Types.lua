---@meta
-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- EEex_Types.lua - LuaCATS declarations of the engine userdata types the native module registers
-- for the area chain (src/engine_layout.h, ADR-0015) and of the static variables table. Editors
-- and the Lua Language Server only: this file lives in lua/meta/, is NOT embedded and never runs.
-- Only the fields established by evidence are declared; every other upstream field reads nil.

---@class CGameArea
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

---@class EEex_CInfGame
---@field m_visibleArea integer Slot of the visible area in `m_gameAreas` (an unsigned byte).
---@field m_gameAreas GameAreaArray The 12 area slots (read-only).

---@class EEex_CBaldurChitin
---@field m_pObjectGame EEex_CInfGame|nil The game object; nil until the engine creates it.

---@class EngineGlobals
---@field g_pBaldurChitin EEex_CBaldurChitin|nil The engine's global chitin object; nil until created.
EngineGlobals = {}
