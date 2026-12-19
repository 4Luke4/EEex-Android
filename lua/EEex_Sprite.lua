-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- EEex_Sprite.lua - the functions that fetch the creatures the player controls: the selected
-- sprites (leader, iteration, collection), the party size and the portrait slots (ADR-0019).
--
-- WHAT THEY READ
--   * the SELECTION is the member list of the party group: a linked list of nodes whose `data` is
--     an object id (EngineGlobal chitin -> m_pObjectGame -> m_group -> m_memberList -> nodes);
--   * the PARTY SIZE is `m_nCharacters` of the game object;
--   * the PORTRAITS are `m_charactersPortrait`, six object ids, one per portrait slot.
--   The offsets behind each name are data in src/engine_layout.h, chosen per game build at start-up
--   and derived from the Android libraries (ADR-0019 facts A1-A5).
--
-- BEHAVIOUR (read from upstream's CODE, not its documentation; ADR-0019 facts 1-8)
--   * No null checks: before the world exists, indexing nil is a Lua error, as upstream.
--   * Which GLOBAL each function calls is observable by mods, so it is part of the contract and is
--     kept exactly (never cache a global in a local):
--       GetSelected             -> EEex_Sprite_GetSelectedID, EEex_GameObject_Get
--       IterateSelected         -> EEex_Sprite_IterateSelectedIDs, EEex_GameObject_Get
--       GetAllSelectedIDs       -> EEex_Sprite_IterateSelectedIDs, table.insert
--       GetAllSelected          -> EEex_Sprite_IterateSelected, table.insert
--       GetInPortrait           -> EEex_GameObject_Get
--     The other functions walk the engine's structures themselves.
--   * GetNumCharacters starts from `EngineGlobals`; all the others from the alias
--     `EEex_EngineGlobal_CBaldurChitin` (see EEex_UserDataGlobals.lua).
--   * The five deprecated EEex_GameObject_*Selected* names are assigned once, when this file loads:
--     they keep the function that existed THEN (fact 8).
--
-- This file was written from the ADR's table and compared with upstream's behaviour by
-- tools/lua/diff_sprite_selection.lua; it shares only API names, field names and the forced order
-- of the walk.

--- Returns the object id of the "leader" of the selected sprites, or `-1` when none is selected.
---
--- The leader is the first member of the engine's list of controlled sprites.
---@return number objectID The leader's object id, or -1.
function EEex_Sprite_GetSelectedID()
	local head = EEex_EngineGlobal_CBaldurChitin.m_pObjectGame.m_group.m_memberList.m_pNodeHead
	if head == nil then
		return -1
	end
	return head.data
end

--- Returns the sprite that is the leader of the selected sprites, or `nil` when none is selected.
---@return CGameSprite|nil sprite The leader.
function EEex_Sprite_GetSelected()
	local id = EEex_Sprite_GetSelectedID()
	-- `Get` casts the object to its true class; the editor only knows the base class here.
	return EEex_GameObject_Get(id) --[[@as CGameSprite|nil]]
end

--- Calls `func` with the object id of each selected sprite, in list order; stops when `func`
--- returns a true value.
---@param func fun(objectID: number): any? Called once per selected sprite.
function EEex_Sprite_IterateSelectedIDs(func)
	local node = EEex_EngineGlobal_CBaldurChitin.m_pObjectGame.m_group.m_memberList.m_pNodeHead
	while node ~= nil do
		if func(node.data) then
			return
		end
		node = node.pNext
	end
end

--- Calls `func` with each selected sprite, in list order; stops when `func` returns a true value.
---@param func fun(sprite: CGameSprite|nil): any? Called once per selected sprite.
function EEex_Sprite_IterateSelected(func)
	EEex_Sprite_IterateSelectedIDs(function(id)
		-- The stop request is passed on as the literal `true`, whatever true value `func` gave.
		if func(EEex_GameObject_Get(id) --[[@as CGameSprite|nil]]) then
			return true
		end
	end)
end

--- Returns a table with the object ids of all selected sprites, in list order.
---@return number[] objectIDs The ids.
function EEex_Sprite_GetAllSelectedIDs()
	local ids = {}
	EEex_Sprite_IterateSelectedIDs(function(id)
		table.insert(ids, id)
	end)
	return ids
end

--- Returns a table with all selected sprites, in list order.
---@return CGameSprite[] sprites The sprites.
function EEex_Sprite_GetAllSelected()
	local sprites = {}
	EEex_Sprite_IterateSelected(function(sprite)
		table.insert(sprites, sprite)
	end)
	return sprites
end

--- Returns the number of characters in the party.
---@return number count The party size.
function EEex_Sprite_GetNumCharacters()
	return EngineGlobals.g_pBaldurChitin.m_pObjectGame.m_nCharacters
end

--- Returns the sprite in portrait slot `portraitIndex` (0-5), or `nil` when there is none.
---@param portraitIndex number The portrait slot, 0 to 5.
---@return CGameSprite|nil sprite The sprite in that slot.
function EEex_Sprite_GetInPortrait(portraitIndex)
	local id = EEex_EngineGlobal_CBaldurChitin.m_pObjectGame.m_charactersPortrait:get(portraitIndex)
	return EEex_GameObject_Get(id) --[[@as CGameSprite|nil]]
end

--- Returns the object id in portrait slot `portraitIndex` (0-5).
---
--- The engine's array returns `0` for an index outside 0-5 (not `-1`, not `nil`; ADR-0019 fact 10).
---@param portraitIndex number The portrait slot, 0 to 5.
---@return number objectID The object id in that slot.
function EEex_Sprite_GetInPortraitID(portraitIndex)
	return EEex_EngineGlobal_CBaldurChitin.m_pObjectGame.m_charactersPortrait:get(portraitIndex)
end

-- The deprecated names: copies of the functions above taken NOW (ADR-0019 fact 8).

--- Deprecated name of `EEex_Sprite_GetSelectedID`.
---@see EEex_Sprite_GetSelectedID
EEex_GameObject_GetSelectedID = EEex_Sprite_GetSelectedID

--- Deprecated name of `EEex_Sprite_GetSelected`.
---@see EEex_Sprite_GetSelected
EEex_GameObject_GetSelected = EEex_Sprite_GetSelected

--- Deprecated name of `EEex_Sprite_IterateSelectedIDs`.
---@see EEex_Sprite_IterateSelectedIDs
EEex_GameObject_IterateSelectedIDs = EEex_Sprite_IterateSelectedIDs

--- Deprecated name of `EEex_Sprite_IterateSelected`.
---@see EEex_Sprite_IterateSelected
EEex_GameObject_IterateSelected = EEex_Sprite_IterateSelected

--- Deprecated name of `EEex_Sprite_GetAllSelectedIDs`.
---@see EEex_Sprite_GetAllSelectedIDs
EEex_GameObject_GetAllSelectedIDs = EEex_Sprite_GetAllSelectedIDs
