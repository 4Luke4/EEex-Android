-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- EEex_GameObject.lua - fetching a game object by its id: EEex_GameObject_Get and the cast it
-- ends with, EEex_GameObject_CastUserType (alias EEex_GameObject_CastUT), and the two functions that
-- ask which object the pointer is over: EEex_GameObject_GetUnderCursorID and ..._GetUnderCursor
-- (ADR-0018, at the end of this file).
--
-- BEHAVIOUR (read from upstream's CODE, not its documentation; docs/adr/0017-*.md facts 1-4)
--   * Get asks the engine for the object with that id (CGameObjectArray.GetShare) and casts the
--     result with the global `EEex_GameObject_CastUT`: the ALIAS is called, so a mod that replaces
--     either global is honoured. The status code of GetShare is ignored; an id the engine does not
--     know leaves the result null, which gives nil.
--   * CastUserType looks at the object's `m_objectType` and re-types the object as the matching
--     class (an object of type NONE or of a type without a class is returned unchanged).
--
-- DIFFERENCES FROM UPSTREAM (deliberate, named in the ADR)
--   * Upstream stores the scratch pointer in a GLOBAL called `ptr` by accident (a missing `local`);
--     here it is local (maintainer decision, 2026-12-18).
--   * Upstream falls back to the object's vtable for objects whose type byte has no class
--     (projectiles, text, visual effects). That table needs build-specific engine addresses that
--     are not established yet, so such objects are returned UNCAST (ADR-0017 decision 2).
--   * On a game build without the engine bindings `Get` raises an error (upstream has no such
--     build), instead of returning nil, which would look like an invalid id (ADR-0017 decision 5).
--   * The classes returned carry only the inherited `m_objectType` field for now.
--
-- This file was written from the ADR's description of the behaviour, then compared with upstream's
-- text to make sure it shares nothing but API names and the forced order of the engine calls.

-- The classes a game object can be re-typed as, keyed by the NAME of the `CGameObjectType` member
-- that selects them. The member's number is looked up in the global `CGameObjectType` table when a
-- cast happens, never copied here, so a mod that replaces the table is honoured. NONE has no class.
local kClassOfType = {
	{ "AIBASE", "CGameAIBase" },
	{ "SOUND", "CGameSound" },
	{ "CONTAINER", "CGameContainer" },
	{ "SPAWNING", "CGameSpawning" },
	{ "DOOR", "CGameDoor" },
	{ "STATIC", "CGameStatic" },
	{ "SPRITE", "CGameSprite" },
	{ "OBJECT_MARKER", "CObjectMarker" },
	{ "TRIGGER", "CGameTrigger" },
	{ "TILED_OBJECT", "CGameTiledObject" },
	{ "TEMPORAL", "CGameTemporal" },
	{ "AREA_AI", "CGameAIArea" },
	{ "FIREBALL", "CGameFireball3d" },
	{ "GAME_AI", "CGameAIGame" },
}

--- Re-types `object` as the class its object type names, or returns it unchanged when the type
--- has no class here. A false value (`nil`) gives `nil`.
---@param object CGameObject|nil The object to cast.
---@return CGameObject|nil object The same object as its true class.
function EEex_GameObject_CastUserType(object)

	if not object then
		return nil
	end

	local objectType = object.m_objectType  -- read once
	local className
	for _, entry in ipairs(kClassOfType) do
		if CGameObjectType[entry[1]] == objectType then
			className = entry[2]
		end
	end

	if className then
		-- Both are the same pointer re-typed; the editor only knows them as userdata.
		local cast = EEex_CastUD(object --[[@as userdata]], className) --[[@as CGameObject|nil]]
		if cast then
			return cast
		end
	end
	return object
end

--- Same function under upstream's shorter name.
---@see EEex_GameObject_CastUserType
EEex_GameObject_CastUT = EEex_GameObject_CastUserType

--- Returns the object with the id `objectID`, or `nil` when the id is invalid.
---
--- Raises a Lua error on a game build this module has no engine bindings for (ADR-0017
--- decision 5): returning `nil` there would be indistinguishable from an invalid id.
---@param objectID number The id of the object to fetch.
---@return CGameObject|nil object The object, cast to its class when that class is known.
function EEex_GameObject_Get(objectID)

	if CGameObjectArray == nil then
		error("EEex_GameObject_Get: the game-object bindings are not available on this game build", 2)
	end

	local found
	EEex_RunWithStack(EEex_PointerSize, function(slot)
		local out = EEex_PtrToUD(slot, "Pointer<CGameObject>") --[[@as PointerCGameObject]]
		CGameObjectArray.GetShare(objectID, out)
		found = out.reference
	end)

	return EEex_GameObject_CastUT(found)
end

-- ---------------------------------------------------------------------------------------------
-- The object under the pointer (ADR-0018)
--
-- The engine keeps the id of the object the pointer is over in `CGameArea::m_iPicked` (a 32-bit
-- integer, -1 when nothing is picked; ADR-0017 fact A3). The area in question is the one the player
-- currently looks at: the slot `m_visibleArea` of the game object's `m_gameAreas` array.
--
-- BEHAVIOUR (read from upstream's CODE, ADR-0018 facts 1-2)
--   * The chain starts at the global `EEex_EngineGlobal_CBaldurChitin` (see EEex_UserDataGlobals.lua)
--     and is looked up at CALL time, so a mod that replaces the alias is honoured.
--   * There are NO null checks: before the world exists, or while the visible slot is empty,
--     indexing nil raises a Lua error (the same stance as EEex_Area_GetVisible, ADR-0015).
--   * The object variant ends in a call to the GLOBAL `EEex_GameObject_Get`, so a mod that replaces
--     that function sees the id.
--   Both bodies are two statements long and their order is forced by the data they walk, which is
--   why they resemble upstream's (ADR-0018 lists the forced parts).
-- ---------------------------------------------------------------------------------------------

-- Walks from the engine's global object to the area the player looks at and reads its picked id.
-- It is a LOCAL on purpose: upstream's two public functions each walk the chain themselves, so
-- neither calls the other, and a mod that replaces one must not change the other (ADR-0018 fact 2).
-- Both public functions below use this one body.
local function readPickedId()
	local chitin = EEex_EngineGlobal_CBaldurChitin
	local game = chitin.m_pObjectGame
	local area = game.m_gameAreas:get(game.m_visibleArea)
	return area.m_iPicked
end

--- Returns the id of the interactable object under the cursor, or `-1` if there is none.
---
--- Raises a Lua error while the game object or the visible area does not exist yet (as upstream).
---@return number objectID The id, or -1.
function EEex_GameObject_GetUnderCursorID()
	return readPickedId()
end

--- Returns the interactable object under the cursor, or `nil` if there is none.
---
--- The object is cast to its class by `EEex_GameObject_Get` (container, door, sprite or trigger in
--- practice). Raises a Lua error while the game object or the visible area does not exist yet.
---@return CGameObject|nil object The object under the cursor.
function EEex_GameObject_GetUnderCursor()
	return EEex_GameObject_Get(readPickedId())
end
