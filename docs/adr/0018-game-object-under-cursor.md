# ADR-0018: `EEex_GameObject_GetUnderCursor`, `EEex_GameObject_GetUnderCursorID` and the `EEex_EngineGlobal_CBaldurChitin` alias

- **Status:** Accepted. Host-tested, and run on one device (OnePlus Pad 3, Android 16, arm64) with IWD:EE 2.7.3.2 and PST:EE 3.2.2.0: see "Verified on a device".
- **Date:** 2026-12-18
- **Deciders:** project maintainer (scope: cursor functions and the alias only, `IsSprite`/`IsSpriteID` deferred; alias as a lazy proxy; both 2026-12-18); the other decisions follow from the facts. The forwarding of writes (decision 3) is the implementer's choice and open to the maintainer's veto.
- **Relates to:** [ADR-0007](0007-lua-bridge.md) (fact 4: when chunks run), [ADR-0013](0013-engine-structures.md), [ADR-0014](0014-engine-userdata-bridge.md), [ADR-0015](0015-area-get-visible.md) (fact 7), [ADR-0017](0017-game-object-get.md) (A3, D7); ROADMAP Milestone 2 item 9; CONTRIBUTING §1.

## Context

Mods ask "which object is the pointer over?" with `EEex_GameObject_GetUnderCursor()` (the object) and `EEex_GameObject_GetUnderCursorID()` (its id). Both need the engine's application object, which upstream reaches through the global `EEex_EngineGlobal_CBaldurChitin`. ADR-0017 left them, and the alias, pending.

## What upstream does (read from its code, not its documentation)

| # | Fact | Where it was read |
| --- | --- | --- |
| 1 | `GetUnderCursorID()` reads `EEex_EngineGlobal_CBaldurChitin.m_pObjectGame`, takes the area in slot `m_visibleArea` of its `m_gameAreas` array and returns that area's `m_iPicked`. No null checks: a missing game object or an empty slot is a Lua error (indexing nil). The alias is a global read at call time. | `EEex_GameObject.lua` |
| 2 | `GetUnderCursor()` repeats the same walk by itself (it does **not** call `GetUnderCursorID`) and returns `EEex_GameObject_Get(<picked id>)` (the global, so a replacement is honoured). | `EEex_GameObject.lua` |
| 3 | `EEex_EngineGlobal_CBaldurChitin = EEex_CastUD(e, "EEex_CBaldurChitin")`: a fixed userdata made from the engine's own Lua global `e`, executed once when the file loads. | `EEex_UserDataGlobals.lua` |

## What our environment shows

| # | Fact | Evidence |
| --- | --- | --- |
| A1 | `CGameArea::m_iPicked` is a 32-bit integer at +0x240 in both builds; -1 means nothing picked (PST reads -1; SoD read a valid id). | ADR-0017 A3, D4, D7 |
| A2 | `m_pObjectGame`, `m_visibleArea` and `m_gameAreas` are already exposed per build, and `EngineGlobals.g_pBaldurChitin` re-reads the engine's variable at every access. | ADR-0015 |
| A3 | Our Lua chunks run at the end of `bootstrapLua()`, **before** `CLUAConsole::LuaInit()`; `e` is created later, so upstream's line (fact 3) would read nil here. | ADR-0007 fact 4; ADR-0016 (the engine's `e`, device-run after `LuaInit`) |
| A4 | The sprite-state field `IsSprite` needs (`CGameSprite::m_baseStats.m_generalState`) has no layout evidenced. A symbol search (`CGameSprite::(GetGeneralState\|GetBaseStats\|IsDead\|GetKitMask)`, `CDerivedStats::GetGeneralState`, `CCreatureFileHeader::GetGeneralState`) exports no accessor of the general-state field in either library: IWD 2.7.3.2 matches only `CGameSprite::GetKitMask()`, PST 3.2.2.0 also `CGameSprite::GetBaseStatsXPField()` (the experience field, not the state). This is a search over those names only, not proof that no other route exists. | `analyze_lib.py symbols`, IWD 2.7.3.2 and PST 3.2.2.0 |

## Decisions

1. **Scope.** `GetUnderCursor`, `GetUnderCursorID` and the alias only. `EEex_GameObject_IsSprite`/`IsSpriteID` are **deferred** to their own change (fact A4: their offsets must first be derived on both libraries, and may need an embedded-struct field kind in the userdata layer). Maintainer decision.
2. **The two functions walk the chain separately**, as upstream (facts 1-2): they share one *local* helper body, so replacing one global never changes the other. Everything else is looked up at call time: the alias and `EEex_GameObject_Get`. No null checks (fact 1), same stance as `EEex_Area_GetVisible`.
3. **The alias is a lazy proxy** (maintainer decision; the write behaviour below is the implementer's). `lua/EEex_UserDataGlobals.lua` defines `EEex_EngineGlobal_CBaldurChitin` as a table whose `__index`/`__newindex` forward to `EngineGlobals.g_pBaldurChitin`. It exists from load time (fact A3) and never goes stale. Named differences from upstream: it is a table, so `EEex_UDToPtr(alias)`/`EEex_CastUD(alias, ...)` are not accepted (use `EngineGlobals.g_pBaldurChitin`); identity (`==`) with the userdata differs; only the evidenced fields exist (today `m_pObjectGame`; `cMousePosition`, `m_charactersPortrait`, ... read nil); while the engine has not created the object a read raises a Lua error. Writes are **forwarded** to the userdata (so they behave as on `EngineGlobals.g_pBaldurChitin`) rather than refused with an error, which was the first idea: forwarding is closer to upstream (whose alias is the userdata) and adds no behaviour of its own. Implementer's choice, flagged in the PR.
4. **No registry change for the alias** (a variable, not a function; ADR-0015 fact 7). Registry: two names move to `implemented` (110 of 696 public).
5. **Clean-room note.** The upstream bodies are two to four statements whose order is forced by the data they walk (chitin -> game -> area slot -> `m_iPicked`) and by the API names; the shared lines are API names, the field names and that forced order. Our helper, comments and tests are written from facts 1-3.

## Verified here (host)

- `tests/test_lua_gameobject.cpp` (real Lua 5.2.4, fake engine objects at **literal** per-build offsets, both builds): each slot's picked id, -1, other negatives, ids the engine does not know (nil), the class of the returned object, replaced `EEex_GameObject_Get` sees the id, replaced `GetUnderCursorID` does not affect `GetUnderCursor`, empty slot / missing game object / missing application object are errors, the variable is re-read at every access, a replaced alias is honoured; the alias is live, unknown fields read nil, writes behave as on `EngineGlobals` and a write to the real field `m_pObjectGame` lands in the engine object, and without `EngineGlobals` every access fails with Lua's own error. A mutation (make `GetUnderCursor` call the ID global) fails the suite.
- `tools/lua/diff_gameobject_cursor.lua`: **0 mismatches in 16 runs** against upstream's file over stubbed engine objects that log every field read in order (picked, -1, negative, replaced ID function; and empty slot, no game object, no alias, which must **fail on both sides**: each scenario states its expected outcome and both sides are checked against it, not only against each other). Mutations that the run catches: `GetUnderCursor` calling the ID global (1 mismatch), and returning -1 for an empty slot (2 mismatches).
- Build for all four ABIs with `-fno-exceptions -fno-rtti -Werror`: no engine-facing native code changed; the opt-in probe chunk gained lines and the new Lua file is embedded into the library (build result in the PR).

## Verified on a device (2026-12-19)

One device: OnePlus Pad 3 (`OPD2415`), Android 16, arm64, adb over Wi-Fi. IWD:EE 2.7.3.2 and PST:EE 3.2.2.0, originally vanilla, were backed up (OBBs and `Android/data/<pkg>/files`, SHA-256 verified against the device), uninstalled, replaced by builds patched with a **new** throw-away test key (the earlier one no longer existed) and given their OBBs and saves back. Tested build: this branch at commit `21e4b8b` (before the probe's error-text fix); `libEEex.so` SHA-256 `96856eb6dcbe53c1311556de4edd927ac37a5a51a4cee18405dd972f75ebd5bf`, `libInfinityLoader.so` `ebe9417f8aa91d0525fdd86f16bb247fee4ba161596b13834c7f6648500cf7dc` (built from the pinned commit `0f73a1a`, `v0.1.0-alpha.4`; the older copy kept in the maintainer's test folder has a different hash and was not used); patched APKs (arm64-v8a only) `iwd-test.apk` `914868ef582320d0...`, `pst-test.apk` `657b27eaed0b567a...` (first 16 hex digits); original APKs equal the hashes in `tools/games.json`. The opt-in probe (`debug.eeex.lua_probe 1`) was on and cleared afterwards. The player's own saves in `Documents/` were not touched.

| # | Observed | Meaning |
| --- | --- | --- |
| D1 | both games: the build was recognised (IWD/BG/BG2/SoD `91ad1cbb...`, PST `d0339bb7...`); no swallowed `EEex_RunWithStack()` line and no `fatal`/`SIGSEGV` in either log | the new chunks load on the real engine |
| D2 | both games, right after `bootstrapLua()`: `EEex_EngineGlobal_CBaldurChitin.m_pObjectGame` fails with the proxy's `attempt to index field 'g_pBaldurChitin' (a nil value)` (the application object does not exist yet); from `LuaInit` on it reads an object | the alias exists from load time and is live, as designed (fact A3); a fixed userdata could not have been built there |
| D3 | both games, no game loaded: `GetUnderCursorID`/`GetUnderCursor` raise `attempt to index local 'area'` | no null checks, as upstream |
| D4 | **IWD 2.7.3.2**, area loaded: `picked=134088701`, `GetUnderCursorID()` = `134088701`, `GetUnderCursor()` = a `CGameTrigger` (the same id and class as the probe's own `EEex_GameObject_Get(m_iPicked)`) | the functions work on the 2.7.3.2 library |
| D5 | **PST 3.2.2.0**, a saved game loaded, one watch tick: `picked=2555943`, `GetUnderCursorID()` = `2555943`, `GetUnderCursor()` = a `CGameTrigger`; the same tick's scan found `0:CGameAIGame:113` | the functions work on the PST library; first non-negative `m_iPicked` seen on PST (ADR-0017 D4 only saw -1) |

**Not shown:** a sprite or door under the cursor (both positive observations were triggers), BG, BG2, SoD, other devices, 32-bit ABIs. The probe sampled at intervals; the pointer was not held over a chosen object. The probe printed `alias=false:object` for a failing alias read (it printed the error text as if it were an object); fixed in the same PR. The tablet was left with the patched builds (the original APKs were not restored); the maintainer is asked whether to restore them.

## Pending

- `EEex_GameObject_IsSprite`/`IsSpriteID` (decision 1) and `CGameObject.isSprite`.
- Other fields of `CBaldurChitin` behind the alias; a device check with a sprite and a door under the cursor.
