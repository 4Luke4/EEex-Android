# ADR-0019: the `EEex_Sprite` selection and portrait functions

- **Status:** Accepted. Host-tested and run on one device (OnePlus Pad 3, Android 16, arm64) with PST:EE 3.2.2.0 and IWD:EE 2.7.3.2: see "Verified on a device" for what was and was not observed.
- **Date:** 2026-12-19
- **Deciders:** project maintainer (scope: the nine `EEex_Sprite_*` fetching functions plus the five deprecated `EEex_GameObject_*Selected*` aliases, 2026-12-19). The implementer's choices, open to the maintainer's veto: the loud "not implemented" stubs for 64-bit writes and for `set` on an integer array (decision 2), and registering `CAIGroup`, `CTypedPtrList<CPtrList,long>` and `Array<int,6>` among the shared arm64 types (decision 3), so they exist on an unknown build too, as `CPtrList` does (their layouts were derived from two libraries only: the IWD/BG/BG2/SoD one and PST's). The other decisions follow from the facts.
- **Relates to:** [ADR-0013](0013-engine-structures.md) (fact 3: `CPtrList`), [ADR-0014](0014-engine-userdata-bridge.md), [ADR-0015](0015-area-get-visible.md), [ADR-0017](0017-game-object-get.md), [ADR-0018](0018-game-object-under-cursor.md); ROADMAP Milestone 2 item 9; CONTRIBUTING §1.

## Context

Mods ask which creatures the player controls (`EEex_Sprite_GetSelected*`, `IterateSelected*`, `GetAllSelected*`), how many party members exist (`GetNumCharacters`) and who sits in a portrait slot (`GetInPortrait*`). ADR-0017 listed "an evidenced source of party ids" as pending. All of these walk engine structures that the userdata layer does not expose yet: the party group's member list, the portrait id array and the character count.

## What upstream does (read from its code, not its documentation)

| # | Fact | Where it was read |
| --- | --- | --- |
| 1 | `GetSelectedID()` reads `EEex_EngineGlobal_CBaldurChitin.m_pObjectGame.m_group.m_memberList.m_pNodeHead`; a null head gives `-1`, otherwise it returns that node's `data`. | `EEex_Sprite.lua` |
| 2 | `GetSelected()` returns the **global** `EEex_GameObject_Get(` the **global** `EEex_Sprite_GetSelectedID()` `)`. For no selection that is `EEex_GameObject_Get(-1)`. | `EEex_Sprite.lua` |
| 3 | `IterateSelectedIDs(func)` walks the list from the head through `pNext` and calls `func(node.data)`; a truthy result stops the walk, and nothing is returned. | `EEex_Sprite.lua` |
| 4 | `IterateSelected(func)` calls the **global** `EEex_Sprite_IterateSelectedIDs` with a closure that calls `func(EEex_GameObject_Get(id))` (global lookup per call) and returns the literal `true` when `func`'s result is truthy. | `EEex_Sprite.lua` |
| 5 | `GetAllSelectedIDs()` / `GetAllSelected()` build a table with the **global** `table.insert` through the **global** `IterateSelectedIDs` / `IterateSelected`; the callback returns nothing, so the walk is never stopped. | `EEex_Sprite.lua` |
| 6 | `GetNumCharacters()` reads `EngineGlobals.g_pBaldurChitin.m_pObjectGame.m_nCharacters` (the **engine global**, not the alias). | `EEex_Sprite.lua` |
| 7 | `GetInPortrait(i)` is `EEex_GameObject_Get(<alias chain>.m_charactersPortrait:get(i))`; `GetInPortraitID(i)` returns the `:get(i)` value itself. | `EEex_Sprite.lua` |
| 8 | The five deprecated names (`EEex_GameObject_GetSelectedID`, `GetSelected`, `IterateSelectedIDs`, `IterateSelected`, `GetAllSelectedIDs`) are assignments executed when the file loads: they hold the function **as it was then**, so a later replacement of the `EEex_Sprite_*` name does not change them. (No `EEex_GameObject_GetAllSelected` exists upstream.) | `EEex_Sprite.lua` |
| 9 | The member list is a `CTypedPtrList<CPtrList,long>`: the node's `data` is a C `long`, read by the binding as an integer and pushed with `lua_pushinteger`. | generated bindings of the InfinityLoader repository |
| 10 | `m_charactersPortrait` is an `Array<int,6>`. Its `get(i)` converts `i` with the `size_t` integer rule (a missing argument, or a type other than number/boolean, raises; a negative number becomes a huge index), returns **`0`** for an index `>= 6` (not nil, not `-1`) and the element otherwise; `getReference` returns null (nil) out of range; `set` ignores it. `m_nCharacters` is a signed 16-bit integer. | generated bindings and the `Array` template in the InfinityLoader repository |

## What the Android libraries show (arm64-v8a, `tools/analyze_lib.py` of InfinityLoader-Android; IWD 2.7.3.2 and PST 3.2.2.0)

| # | Fact | Evidence |
| --- | --- | --- |
| A1 | `CAIGroup::GetGroupLeader()` (IWD `0x62a64c`, PST `0x6d74a0`) is identical in both builds: `ldr w8,[x0,#0x20]; cmp w8,#1; b.lt -> -1; ldr x8,[x0,#0x10]; ldr w0,[x8,#0x10]`. So inside a `CAIGroup` the list's head pointer is at **+0x10** and its count at **+0x20**: the `CPtrList` (ADR-0013 fact 3: head at list+0x8, count at list+0x18) starts at **group +0x8**, and a node's payload is at **node +0x10**. | `disasm --symbol 'CAIGroup::GetGroupLeader()'` |
| A2 | `CAIGroup::Add(int)` (IWD `0x62a70c`, PST `0x6d7568`) stores the id with `sxtw x1, w19` and then `b CPtrList::AddTail(void*)` (or `InsertBefore`): the payload is the id **sign-extended to 64 bits**. `CAIGroup::GetGroupList()` copies each node with `ldr x9,[x9,#0x10]; str w9,[x8],#4`. | `disasm --symbol 'CAIGroup::Add(int)'`, `'CAIGroup::GetGroupList()'` |
| A3 | `CInfGame::m_group` is at **+0x66b0 (IWD)** and **+0xa290 (PST)**: `CInfButtonArray::GetSelectedModalMode()` (IWD `0x76a12c`, PST `0x859bec`) loads the `CInfGame` from `[chitin + 0x10d8 / 0x10f8]` (ADR-0013 fact 6) and calls `GetGroupLeader` on `game + 0x66b0 / 0xa290`; `CGameSprite::Select()` calls `CAIGroup::Add(CGameSprite*)` on the same offset. | `disasm --symbol` of both functions |
| A4 | `CInfGame::m_charactersPortrait` is six consecutive 32-bit ids at **+0x6618 (IWD)** / **+0xa200 (PST)**: `CInfGame::GetCharacterPortraitNum(int)` (IWD `0x77bbb0`, PST `0x86c66c`) compares its argument with `[base + 0x0..0x14]` in turn and returns the matching index 0-5, `0xffff` for id `-1`, `-1` otherwise. | `disasm --symbol 'CInfGame::GetCharacterPortraitNum(int)'` |
| A5 | `CInfGame::m_nCharacters` is a **signed 16-bit** integer at **+0x6630 (IWD)** / **+0xa218 (PST)**: `CInfGame::SetupPortraits()` (IWD `0x79945c`, PST `0x88c5c8`) loops `ldrsh w8,[game + 0x6630 / 0xa218]` times. | `disasm --symbol 'CInfGame::SetupPortraits()'` |
| A6 | An empty portrait slot holds `-1` (`CInfGame::ClearCharacterSlot(int)` stores `-1` into the sibling array `m_characters`, IWD `+0x6600`, with `mov w9,#-1; str w9,[x8]`, and `SetCharacterSlot` only fills a slot that holds `-1`). For `m_charactersPortrait` itself the statically derived reading was only confirmed on a device (D2). | `disasm --symbol 'CInfGame::ClearCharacterSlot(int)'`, `'CInfGame::SetCharacterSlot(int, int)'` |

The two builds differ only in the three `CInfGame` offsets; the `CAIGroup` and node layouts are equal.

## Decisions

1. **Scope.** The nine canonical functions and the five aliases (facts 1-8). The registry's 14 names move to `implemented`.
2. **Userdata layer additions** (the layer had no 16/64-bit integers and no integer arrays):
   - `Kind::Int16` (signed) and `Kind::Int64` (signed; a C `long` on this ABI). Reading a 64-bit value goes through a Lua number (exact up to 2^53, like upstream's `lua_pushinteger` on a double build). **Writing an `Int64` field raises "not implemented" (loud stub)**; writing an `Int16` is implemented with the existing range check.
   - `ArrayInfo` gains an element kind: `Int32` arrays (upstream `Array<int,N>`) return the number from `get` and **`0`** out of range (fact 10), `getReference` returns a `Primitive<int>` reference or nil, and **`set` on an integer array raises "not implemented"** (nothing here needs it, and its error text would have to be derived separately).
3. **Types.** `EEex_CInfGame` gains `m_group` (embedded `CAIGroup`), `m_charactersPortrait` (embedded `Array<int,6>`) and `m_nCharacters`; `CAIGroup` exposes only `m_memberList` (embedded, +0x8); `CTypedPtrList<CPtrList,long>` has the `CPtrList` fields (ADR-0013 fact 3) with a `CTypedPtrList<CPtrList,long>::CNode` whose `data` is an `Int64` (A2). `sizeof` stays undefined for all new types. Evidenced fields only (ADR-0013 decision 1): `m_groupId`, `m_groupChanged` and every other upstream field read nil.
4. **The Lua file mirrors the call graph of facts 2-8**: functions that call each other do so through the global names, so a mod's replacement is honoured; the deprecated names are load-time assignments. `GetNumCharacters` uses `EngineGlobals`, the others the alias. No null checks where upstream has none (a missing game object is a Lua error on both sides).
5. **Clean-room note.** Upstream's bodies are one to six statements whose shape is forced by the data they walk and by the API names. The implementation is written from this ADR's table, then compared; shared text is limited to API names, field names and that forced order.

## Verified here (host)

- `tests/test_lua_sprite.cpp` (real Lua 5.2.4; a fake engine at the **literal** offsets of facts A1-A5, both builds): empty, one and several members; negative ids (the 64-bit payload is read sign-extended); early stop with `true`, `1`, `'x'` and `{}` (and `false` does not stop); the call graph through the global names (`GetSelectedID`, `EEex_GameObject_Get`, `IterateSelectedIDs`, `IterateSelected`, `table.insert`); the load-time deprecated names, including that replacing the new name leaves the old one untouched while a global the old function calls is still honoured; `m_nCharacters` as a signed 16-bit value; the six portrait ids; `0` for an out-of-range index (6, 7, 255, -1, -6, 1e10), truncation of 1.9, booleans, and the three argument-error messages; `GetNumCharacters` working without the alias while the others fail; missing game object and chitin; the userdata surface (`.offsetof`, `usertype_*`, sizes, the list and node fields, `reference_data`, 64-bit write stub, 16-bit write and its range check, `getReference`, `set` stub). Mutating the PST `m_group` offset crashes the test, and changing the `IterateSelected` stop value from `true` to `1` fails two checks of `test_early_stop` (the differential test cannot see that one: its replaced iterator stub ignores the callback's result).
- `tools/lua/diff_sprite_selection.lua` against upstream's `EEex_Sprite.lua` as a read-only oracle: **0 mismatches in 131 runs** (every function over four list shapes, four stop values, seven portrait indexes, a replaced global per call edge, the deprecated names after replacing the new ones, missing game object / alias / `EngineGlobals`). Three mutations of our file (a live alias instead of a load-time one, `GetNumCharacters` through the alias, a stop test `== true`) give 1, 5 and 2 mismatches.
- The build for all four ABIs with `-fno-exceptions -fno-rtti -Werror` (`tools/build_android.sh`); the opt-in probe gained a `party` line (selection, count, the engine's own list count, six portrait ids) at every observation point.

## Verified on a device

One device: OnePlus Pad 3 (`OPD2415`), Android 16, arm64, adb over Wi-Fi. The patched PST:EE 3.2.2.0 and IWD:EE 2.7.3.2 already installed (signed with the throw-away test key, signer hash `f312b7a6`) were updated **in place** with a build of this branch (`adb install -r`; saves and OBBs untouched) and afterwards **restored**: the installed `base.apk` of each game was pulled first, reinstalled at the end, and its SHA-256 compared equal (PST `657b27ea...`, IWD `914868ef...`); `debug.eeex.lua_probe` was cleared. Test APK hashes: PST `dc4283db...`, IWD `2865ba6a...`. The build was recognised in both (IWD/BG/BG2/SoD `91ad1cbb...`, PST `d0339bb7...`); neither log contains `fatal` or `SIG`. The user loaded a saved game and changed the selection by hand; the probe sampled at intervals (about 10 s).

| # | Observed | Meaning |
| --- | --- | --- |
| D1 | both games, right after `bootstrapLua()`: every function fails with `attempt to index field 'g_pBaldurChitin' (a nil value)`; from `LuaInit` on they read the game object | the proxy and `EngineGlobals` behave as in ADR-0018 D2 |
| D2 | both games, no game loaded: `numCharacters=0`, `selectedID=-1`, no selected ids, `selected=nil`, the engine's own list count 0, portrait slots 0-5 all `-1`, **slot 6 `0`**, `GetInPortrait(0)=nil` | the empty state and the `0` out-of-range result (fact 10) on the real engine; an empty portrait slot holds `-1` (resolves the portrait half of A6) |
| D3 | **PST**, party of 2: both selected: `selectedID=8781958`, `allSelectedIDs=8781958,8847495`, `allSelected=2`, list count 2; only the second portrait: `8847495` (list count 1); only the first: `8781958`; `numCharacters=2`; portraits `[0:8781958 1:8847495 2:-1 ...]`; `selected` and `portrait0` are `CGameSprite` | the offsets of `m_group`, `m_memberList`, the node payload, `m_charactersPortrait` and `m_nCharacters` are right on PST; ids come in list order; the leader is the first element |
| D4 | **IWD 2.7.3.2**, party of 6: `numCharacters=6`; portraits `[0:137627699 1:137693236 2:137758773 3:137824310 4:137889847 5:137955384]`; with only the 3rd portrait selected `selectedID=137758773`, with the 6th `137955384`, with the 4th `137824310`, each with one selected id and list count 1; `selected=CGameSprite` | the same on the 2.7.3.2 library, 6-slot portrait array fully populated |

**Not shown:** a party that is loaded while **nothing** is selected (the list was empty only with no game loaded); more than one selected member on IWD (only PST showed two); the leader rule under a different selection order (what the engine does is "first in the list", which is all this ADR asserts); BG, BG2, SoD, other devices, 32-bit ABIs; `GetInPortrait` for a slot other than 0; any write.

## Pending

- The device checks listed under "Not shown" above (nothing selected with a party loaded, a multi-selection on a v2.7 game, the other games).
- `m_group`'s other fields, the writers (`set`, `Int64` writes) and 32-bit ABIs (arm64 only, as everywhere).
