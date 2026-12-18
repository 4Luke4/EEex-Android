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
--   * The classes returned carry only the inherited `m_objectType` field for now.

--- Re-types `object` as the class its object type names, or returns it unchanged when the type
--- has no class here. `nil` gives `nil`.
---@param object CGameObject|nil The object to cast.
---@return CGameObject|nil object The same object as its true class.
function EEex_GameObject_CastUserType(object)

	if not object then
		return nil
	end

	-- The table is built per call, as upstream's, so the CGameObjectType global is read at call time.
	local usertype = ({
		[CGameObjectType.AIBASE]        = "CGameAIBase",
		[CGameObjectType.AREA_AI]       = "CGameAIArea",
		[CGameObjectType.CONTAINER]     = "CGameContainer",
		[CGameObjectType.DOOR]          = "CGameDoor",
		[CGameObjectType.FIREBALL]      = "CGameFireball3d",
		[CGameObjectType.GAME_AI]       = "CGameAIGame",
		[CGameObjectType.OBJECT_MARKER] = "CObjectMarker",
		[CGameObjectType.SOUND]         = "CGameSound",
		[CGameObjectType.SPAWNING]      = "CGameSpawning",
		[CGameObjectType.SPRITE]        = "CGameSprite",
		[CGameObjectType.STATIC]        = "CGameStatic",
		[CGameObjectType.TEMPORAL]      = "CGameTemporal",
		[CGameObjectType.TILED_OBJECT]  = "CGameTiledObject",
		[CGameObjectType.TRIGGER]       = "CGameTrigger",
	})[object.m_objectType]

	-- Both userdata types are the same pointer re-typed: the editor only knows them as userdata.
	return usertype and EEex_CastUD(object --[[@as userdata]], usertype) --[[@as CGameObject]] or object
end

--- Same function under upstream's shorter name.
---@see EEex_GameObject_CastUserType
EEex_GameObject_CastUT = EEex_GameObject_CastUserType

--- Returns the object with the id `objectID`, or `nil` when the id is invalid.
---@param objectID number The id of the object to fetch.
---@return CGameObject|nil object The object, cast to its class when that class is known.
function EEex_GameObject_Get(objectID)

	local object
	EEex_RunWithStack(EEex_PointerSize, function(mem)
		local ptr = EEex_PtrToUD(mem, "Pointer<CGameObject>") --[[@as PointerCGameObject]]
		CGameObjectArray.GetShare(objectID, ptr)
		object = ptr.reference
	end)

	return EEex_GameObject_CastUT(object)
end
