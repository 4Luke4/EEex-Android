# ADR-0015: `EEex_Area_GetVisible`, the game-build selector and the first per-build engine types

- **Status:** Accepted for the design and the host-tested behaviour. The arm64 offsets are static analysis (ADR-0013 facts 4-6), checked on one device: both build tables, except that the PST `m_visibleArea` offset was only seen as 0 (see "Verified on a device" and "Pending").
- **Date:** 2026-12-18
- **Deciders:** project maintainer (slice, scope narrowing and device-test decisions, 2026-12-18); the other decisions follow from the facts below.
- **Relates to:** [ADR-0013](0013-engine-structures.md), [ADR-0014](0014-engine-userdata-bridge.md), [ADR-0007](0007-lua-bridge.md); InfinityLoader-Android ADR-0002 (the games export their C++ symbols); ROADMAP Milestone 2 item 9; CONTRIBUTING §1.

## Context

`EEex_Area_GetVisible()` is the public API function the project specification names as its compatibility example. It needs three engine structures whose layouts **differ per game** (ADR-0013 fact 9): `CBaldurChitin`, `CInfGame` and an `Array<CGameArea*,12>`. ADR-0014 gave the userdata layer for fixed layouts; this ADR adds what a per-build layout needs (a build selector), the pieces the chain uses (a static engine variable, an embedded sub-object, an array wrapper with methods, one-byte fields) and the function itself.

## What upstream does (read from its code, not its documentation)

| # | Fact | Where it was read |
| --- | --- | --- |
| 1 | `EEex_Area_GetVisible()` is two statements: `game = EngineGlobals.g_pBaldurChitin.m_pObjectGame`, then `return game.m_gameAreas:get(game.m_visibleArea)`. **No null check anywhere.** The documentation comment says the result is nil "if the worldscreen is not initialized"; the code only gives that for an empty slot. | EEex `EEex_Area.lua` (pinned commit `a6d21abe44`) |
| 2 | `EngineGlobals` is a class table whose variables are generated getters: `g_pBaldurChitin` reads `*p_g_pBaldurChitin` **at every access** (the engine's global variable is dereferenced when Lua asks, never captured at start-up) and pushes it as type `EEex_CBaldurChitin`, a null pointer pushing nil (ADR-0014 fact 2). The variable has a setter that stores a pointer and a read-only `reference_g_pBaldurChitin` (`Pointer<EEex_CBaldurChitin>`). | generated `EEexLua_generated.cpp` of the 2.7.3.0 bindings, `tolua_get_g_pBaldurChitin` and registrations |
| 3 | `EEex_CBaldurChitin.m_pObjectGame` pushes type `EEex_CInfGame` (nil when null; a getter raises `invalid 'self' in accessing variable 'm_pObjectGame'` for a null self); its `reference_m_pObjectGame` is a `Pointer<EEex_CInfGame>`. `CBaldurChitin` has a base class `EEex_CChitin` whose fields are not needed here. | generated bindings |
| 4 | `EEex_CInfGame.m_visibleArea` is an **unsigned** byte (`unsigned __int8`; setter range `[0-255]`, a negative number is wrapped first) whose `reference_` is a `Primitive<__int8>` (whose `value` is a **signed** byte). `m_gameAreas` is read-only and pushes the **embedded** array (the address of the field) as `Array<CGameArea*,12>`; it has no `reference_`. | generated bindings, `tolua_setter_tointeger` |
| 5 | `Array<T*,N>` has the methods `get(i)`, `getReference(i)`, `set(i, v)` and the constants `sizeof`, `size` and `lastIndex`. **An index >= N is not an error**: `get` and `getReference` return a null pointer (nil in Lua) and `set` does nothing. The index argument is read as `size_t`: a missing argument and a type other than boolean/number raise (`integer argument #2 missing in function 'get'; ...`), a boolean is 0/1, a number is truncated, and a negative number becomes a huge unsigned index (so it is simply out of range). A non-userdata `self` (or a null one) raises `invalid 'self' in calling function 'get'`. | `manual_types.txt` of the binding generator, generated `tolua_function_Array_CGameArea__12__get`, `tolua_function_tointeger` |
| 6 | Calling a method with `tolua_tousertype_dynamic` takes the box content of **any** userdata (base-class offset adjustment only), as for fields (ADR-0014 fact 3). | `tolua_infinityloader_overrides.cpp` |
| 7 | `EEex_EngineGlobal_CBaldurChitin` (used by `EEex_GameObject_GetUnderCursor`) is assigned in `EEex_UserDataGlobals.lua` from a variable (`e`) that the **native** side defines; it is not in `api/eeex_api.json` and is not implemented here. | EEex `EEex_UserDataGlobals.lua` |

## Facts about the Android libraries (static analysis, arm64-v8a)

| # | Fact | Evidence |
| --- | --- | --- |
| A1 | Both libraries carry an `NT_GNU_BUILD_ID` note: IWD/BG/BG2/SoD 2.7.3.2 `91ad1cbb9a434eaeaed9bd03924ad44c6fbe91f2`, PST 3.2.2.0 `d0339bb7a150133d25ec0816a86e456ac9f9dd2d`. The four 2.7.3.2 libraries are byte-identical (sha256 `02214cb6...`, checked for all four APKs), so they share the id. | `unzip -p <apk> lib/arm64-v8a/libBaldursGate.so > lib.so; llvm-readelf -n lib.so` (the NDK's tool from `nix develop`) printed `Build ID: 91ad1cbb...` for each of the four 2.7.3.2 APKs and `Build ID: d0339bb7...` for PST 3.2.2.0; `sha256sum` of the four 2.7.3.2 libraries is identical |
| A2 | `g_pBaldurChitin` is an exported 8-byte `OBJECT` (IWD `0xc96340`, PST `0xe27c70`), so the loader's `resolve_symbol` returns the **address of the variable**, which we dereference on every access (like `g_lua`). | `analyze_lib.py symbols '^(g_pBaldurChitin\|g_lua)$'` on both builds |
| A3 | Offsets: `CBaldurChitin::m_pObjectGame` +0x10d8 (IWD) / +0x10f8 (PST); `CInfGame::m_visibleArea` +0x6590 / +0xa178; `CInfGame::m_gameAreas` +0x6598 / +0xa180 (12 pointers, 96 bytes). | ADR-0013 facts 4-6 (not re-derived here) |

## Decisions

1. **Build selector: the library's GNU build id.** Reading it costs a few memory reads at start-up (`dl_iterate_phdr`, then the note records of the game library's `PT_NOTE`); hashing a 13 MB library at every launch conflicts with the performance goal, and a package name or ABI cannot tell the 2.7.3.2 games from one another when their libraries are identical. The table `kBuilds` in `src/engine_layout.h` maps a build id to its layouts. **An unknown build registers only the build-independent types** (`CPtrList`...) and no static variable: `EngineGlobals` is then nil and nothing of another build's offsets can leak in (extends ADR-0014 decision 3; logged with the id). Pure parsing is host-tested (`tests/test_build_id.cpp`, including every truncation of a note block and overflowing lengths).
2. **`EEex_Area_GetVisible` is Lua over the userdata chain** (`lua/EEex_Area.lua`), not a C++ native: mods walk the same objects themselves (`EngineGlobals.g_pBaldurChitin.m_pObjectGame.m_gameAreas:get(...)`), so the chain is the contract and the function is two lines exactly as upstream's code. Every global is looked up at call time.
3. **Behaviour is upstream's code (fact 1), not its comment.** A missing game object raises Lua's error from indexing nil; an empty slot or an index outside 0..11 gives nil. The documentation's "nil if the worldscreen is not initialized" is **not** reproduced for a missing game object. The one deliberate difference: on an unknown build `EngineGlobals` does not exist and the call fails with Lua's `attempt to index global 'EngineGlobals'`.
4. **Scope narrowing (maintainer, 2026-12-18; supersedes ADR-0013 decision 1's "full surface" for these three types).** `CGameArea` is an opaque handle; `EEex_CBaldurChitin` exposes only `m_pObjectGame`; `EEex_CInfGame` only `m_visibleArea` and `m_gameAreas`. Every other upstream field reads nil until its offset is derived and verified. For the fields that exist, the full surface applies (getters, setters, `reference_*`, `usertype_*`, `.offsetof`); `sizeof` is defined only where established (`Array<CGameArea*,12>` = 96, `Pointer<...>` = 8, `Primitive<__int8>` = 1), never for the large classes.
5. **New userdata surface** (`src/lua_userdata.*`): field kinds `Int8`, `Uint8` and `Embedded` (a sub-object at the field's address, read-only); array methods `get`/`getReference`/`set` with upstream's index rules (fact 5); static variables (`Global`: table name, variable name, address of the engine's pointer variable, read at each access, plus `reference_<name>` and a setter with the pointer rules of ADR-0014 decision 7). Registered types and globals share one `TypeSet`.
6. **Small known differences** (all documented in code): a userdata that EEex did not create is refused as `self` of an array method and as a stored value (as ADR-0014 decision 7), and type names in argument errors are Lua's basic names, not `tolua_typename`'s.

## Not implemented (deliberately)

- `setValue`/`getValue` of the `Pointer<T>` wrappers (still pending, ADR-0014), `EEex_GameObject_Get`, `EEex_EngineGlobal_CBaldurChitin` (fact 7), every other field of `CBaldurChitin`, `CInfGame` and `CGameArea`.
- Every other member of `EngineGlobals`: it has only `g_pBaldurChitin` (and its `reference_`); upstream's other variables and functions (`bsearch`, `findMenu`, ...) read as nil.
- 32-bit ABIs (no layout established; the bridge is AArch64-only).

## Verified here (host)

- `tests/test_lua_area.cpp` (real Lua 5.2.4, the real `lua/EEex_Area.lua`, fake objects at the offsets of **both** builds written as literals independent of the table): every visible index selects its own slot; empty slot, indices 12-255, missing game object (`attempt to index local 'game'`) and missing chitin object give upstream's results; the engine variable is read at every access; a replaced `EngineGlobals` is honoured; field kinds, ranges and messages; `reference_*`; array method edge cases; unknown build exposes no chain. Changing one PST offset makes 23 checks fail.
- `tools/lua/diff_area.lua`: **0 mismatches in 1,026 runs** against upstream's function at the pinned commit (result, order of every read, error text); an off-by-one in our function produces 513.
- `tests/test_build_id.cpp`: note parsing and malformed input.
- Build with `-fno-exceptions -fno-rtti -Werror` for all four ABIs.

## Verified on a device (2026-12-18)

One device: Xiaomi 2107113SG, Android 14, arm64. PST:EE 3.2.2.0 and SoD 2.7.3.2, both patched with the maintainer's test key, were updated in place (`adb install -r`) with the build of this change (libEEex + the loader taken from the installed APK), run with the opt-in probe (`debug.eeex.lua_probe=1`), and **restored afterwards**: the installed APKs' SHA-256 (PST `681dcb34...`, SoD `bc79eeef...`) were checked equal to the ones pulled before, and the property was cleared. The maintainer loaded a game by hand on each.

| # | Observed (probe lines, `area chain: ...`) | Meaning |
| --- | --- | --- |
| D1 | `game build PST 3.2.2.0 (build id d0339bb7...)` on PST; `game build IWD/BG/BG2/SoD 2.7.3.2 (build id 91ad1cbb...)` on SoD | The build selector picked the right table from the loaded library; `registered 16 engine type(s)` on both. |
| D2 | Right after `bootstrapLua()`: `chitin=nil GetVisible=error: EEex_Area.lua:26: attempt to index field 'g_pBaldurChitin' (a nil value)` | `g_pBaldurChitin` is still null then (resolved by address, read at each access) and the function fails as upstream's code does. |
| D3 | After `LuaInit()`, frame 150 and while on the main menu: `chitin=<ptr> game=<ptr> visible=0 filledSlots= GetVisible=nil` | `CBaldurChitin::m_pObjectGame` (+0x10f8 PST, +0x10d8 SoD) read a non-null game object once the engine had created it; all 12 slots are empty before a game is loaded and the call returns nil. |
| D4 | After the maintainer loaded a game (both): `visible=0 filledSlots=0 GetVisible=<ptr>` | `m_gameAreas` (+0xa180 PST, +0x6598 SoD) has exactly slot 0 filled once a game is loaded, and `EEex_Area_GetVisible()` returns that slot. The tested builds read `m_visibleArea` as 0 in the loaded area, so **the `m_visibleArea` offsets (+0xa178, +0x6590) are not distinguished from "zero" by this run**: an area change (a nonzero index) was not observed. |

**Second run, BG:EE 2.7.3.2 (same device, same day).** BG:EE had been signed with an unknown key, so it was backed up (OBBs SHA-256-verified before and after), uninstalled and reinstalled with the test key and this build; its previous APK (SHA-256 `6df450f7...`) was kept. The build id selected the same 2.7.3.2 table (`91ad1cbb...`). The maintainer loaded a game and entered buildings; the `area watch` lines (read from the device's log buffer after adb dropped) show:

| # | Observed | Meaning |
| --- | --- | --- |
| D5 | `visible=0 filledSlots=0 GetVisible=P0` in the loaded area, then `visible=1 filledSlots=0,1 GetVisible=P1` inside a building, back to `visible=0 filledSlots=0 GetVisible=P0` (same `P0` every time) after leaving, and `visible=1 ... GetVisible=P1'` for the next building (a new area object each time) | `m_visibleArea` (+0x6590, 2.7.3.2) reads nonzero exactly while a second area slot is filled and returns to 0 afterwards, and `GetVisible` follows it: slot 0 while `visible=0`, another object while `visible=1`. The probe logs only the visible area's pointer, not each slot's, so "equals slot N" is shown by this consistency, not by an address comparison. |

The PST `m_visibleArea` offset (+0xa178) was **not** exercised with a nonzero value (PST run above); it stays unverified.

Also: the test-build processes kept logging for the whole session and a game was loaded in each. After the PST restore, one launch of the restored previous APK left an empty crash buffer (`logcat -b crash`) and the process was still alive after 25 s. That single launch does not explain or rule out the crash noted in ADR-0014.

Artefacts (test APKs, rollback APKs, logcats) are kept outside the repository.

## Pending

- A device observation with `m_visibleArea` != 0 on **PST** (the 2.7.3.2 offset was exercised, D5). Ideally also log each slot's pointer so "GetVisible equals slot `visible`" is an address comparison.
- Whether a null `m_pObjectGame` is ever observable from Lua (it was non-null from `LuaInit()` on, D3).
- IWD and BG2 on a device (same library and build id as the SoD and BG runs), other devices, 32-bit ABIs, `sizeof(CInfGame)`/`sizeof(CBaldurChitin)`.
