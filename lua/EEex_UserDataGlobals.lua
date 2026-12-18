-- SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
--
-- EEex_UserDataGlobals.lua - the global alias `EEex_EngineGlobal_CBaldurChitin` (ADR-0018).
--
-- WHAT IT IS: upstream gives mods one global object that stands for the engine's `CBaldurChitin`
-- (the application object), so they can write `EEex_EngineGlobal_CBaldurChitin.m_pObjectGame`.
-- Upstream builds it by casting the engine's own Lua global `e` (EEex_CastUD(e, ...)).
--
-- WHY IT IS A PROXY HERE: `e` only exists after the engine's `LuaInit()`, but our Lua chunks run at
-- the end of `bootstrapLua()`, earlier (ADR-0007 fact 4), so `e` is still nil when this file runs.
-- Instead of waiting for a later hook, this table forwards every read and write to
-- `EngineGlobals.g_pBaldurChitin`, the variable the native module registers (ADR-0015). That
-- variable is read at EVERY access, so the alias is available from load time and is never stale.
--
-- DIFFERENCES FROM UPSTREAM (named in ADR-0018)
--   * it is a table, not userdata: `EEex_UDToPtr(alias)` and `EEex_CastUD(alias, ...)` do not accept
--     it (use `EngineGlobals.g_pBaldurChitin` for those);
--   * only the fields the native module exposes exist (today `m_pObjectGame`); any other field reads
--     nil, as every other typed object here (ADR-0014);
--   * while the engine has not created the application object yet, a read raises a Lua error
--     ("attempt to index field 'g_pBaldurChitin'"), as EEex_Area_GetVisible does.
--   * on a game build the module has no layouts for, `EngineGlobals` is not defined and every access
--     raises Lua's own "attempt to index global 'EngineGlobals'" error.
--
-- The global is not in api/eeex_api.json (it is a variable, not a function; ADR-0015 fact 7).

EEex_EngineGlobal_CBaldurChitin = setmetatable({}, {
	-- `EngineGlobals` is looked up on every access (never cached), so a mod that replaces it is honoured.
	__index = function(_, key)
		return EngineGlobals.g_pBaldurChitin[key]
	end,
	__newindex = function(_, key, value)
		EngineGlobals.g_pBaldurChitin[key] = value
	end,
})
