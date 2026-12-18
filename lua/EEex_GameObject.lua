-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- EEex_GameObject.lua - fetching a game object by its id: EEex_GameObject_Get and the cast it
-- ends with, EEex_GameObject_CastUserType (alias EEex_GameObject_CastUT).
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
