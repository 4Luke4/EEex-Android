-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- EEex_Area.lua - area functions of the public EEex API that need engine structures.
--
-- Only `EEex_Area_GetVisible` lives here so far. It walks the typed userdata chain
--   EngineGlobals.g_pBaldurChitin -> m_pObjectGame -> m_gameAreas:get(m_visibleArea)
-- which the native module registers (ADR-0015): the chain is the contract, because mods walk the
-- same objects themselves. The offsets behind each step are data in src/engine_layout.h, chosen per
-- game build at start-up.
--
-- BEHAVIOUR (read from upstream's CODE, not from its documentation; docs/adr/0015-*.md facts 1 and 5)
--   * no null checks: when the game object does not exist yet, indexing it is a Lua error, as
--     upstream; when the slot of the visible area is empty (or the index is out of range) the result
--     is nil;
--   * every global is looked up at CALL time, so a mod that replaces `EngineGlobals` is honoured.
--
-- One deliberate difference: on a game build this module has no layouts for, `EngineGlobals` is
-- not defined and the call fails with Lua's own "attempt to index global 'EngineGlobals'" error.

--- Returns the currently visible area, or `nil` when the visible slot holds no area.
---
--- While the world screen is not initialised the engine's game object may not exist yet; indexing
--- it then raises a Lua error (this mirrors upstream, which does not check either).
---@return CGameArea|nil area
function EEex_Area_GetVisible()
	local game = EngineGlobals.g_pBaldurChitin.m_pObjectGame
	-- No nil check, as upstream (see the header): the editor warning is expected.
	return game.m_gameAreas:get(game.m_visibleArea) ---@diagnostic disable-line: need-check-nil
end
