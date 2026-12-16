# ADR-0013: Engine structures needed by the first object-bound APIs (arm64): what the game libraries show, and what is still open

- **Status:** Proposed (decision 1 taken, see below). Facts 1-9 are **static analysis** of the arm64-v8a `libBaldursGate.so` of two builds (IWD:EE 2.7.3.2 and PST:EE 3.2.2.0); nothing was run on a device for this ADR. Decisions 1-3 are for the maintainer.
- **Date:** 2026-12-16
- **Deciders:** project maintainer (open decisions below)
- **Relates to:** [ADR-0007](0007-lua-bridge.md), [ADR-0009](0009-native-surface-inventory.md), [ADR-0012](0012-engine-memory-natives.md); InfinityLoader-Android ADR-0002 (the games export their C++ symbols); ROADMAP Milestone 2 item 9; CONTRIBUTING §1.

## Context

Most of the remaining public Lua API (`EEex_Area_GetVisible`, `EEex_GameObject_Get`, `EEex_Utility_IterateCPtrList`, sprites, ...) reads or calls engine structures. Before any such function is implemented, the layouts it touches must be known **for the Android builds**. Upstream's generated headers describe the Windows x86-64 build of another game version (a different compiler and ABI; for example `long` is 4 bytes there and 8 on Android arm64). They are used here **only for field names and declaration order, never for offsets**: every number below comes from the Android library.

## Method (reproducible)

All commands run in the loader repository's dev shell (`nix develop`), with the APKs in the workspace `apk/` folder (`--apk-dir` or `$GAME_APK_DIR` otherwise). `<G>` is `--game Icewind --apk-version 2.7.3.2` or `--game Planescape --apk-version 3.2.2.0`; `--abi arm64-v8a` throughout.

```sh
python3 tools/analyze_lib.py <G> --abi arm64-v8a symbols '<regex>'
python3 tools/analyze_lib.py <G> --abi arm64-v8a disasm --symbol '<demangled name>'
python3 tools/analyze_lib.py <G> --abi arm64-v8a callers --symbol '<demangled name>'
python3 tools/analyze_lib.py <G> --abi arm64-v8a fieldrefs --offset <hex> --size 8
python3 tools/analyze_lib.py <G> --abi arm64-v8a relocs '<regex>'
```

Libraries examined (sha256 as printed by the tool): IWD 2.7.3.2 `02214cb66196e124d716bec9f78cc7ed2dca40c6b71a3f1e1ba9d9e12677eeea`; PST 3.2.2.0 `60fc835de553bc2ab04e2691cd70069e04b7303690fa379fe0a3b2bd55dc84e1`. The arm64 `libBaldursGate.so` of BG, BG2 and SoD 2.7.3.2 has the **same sha256** as IWD's (`unzip -p <apk> lib/arm64-v8a/libBaldursGate.so | sha256sum`, checked for all four), so facts 1-6 hold for all four 2.7.3.2 games.

## Verified facts

| # | Fact | Evidence (both builds unless stated) |
| --- | --- | --- |
| 1 | The engine exports its globals and C++ methods by demangled name, so **no byte pattern is needed** for the symbols below: `g_pBaldurChitin` (IWD `0xc96340`, PST `0xe27c70`), `CGameObjectArray::GetShare(int, CGameObject**)` (IWD `0x77260c`, PST `0x8627bc`), `CGameObjectArray::GetDeny`, `CInfGame::SetVisibleArea(unsigned char)`, `CPtrList::RemoveHead()`, `CPtrList::FindIndex(int) const` and the other `CPtrList::*` methods. | `symbols`; `relocs g_pBaldurChitin` shows the global is reached through a GOT slot (`R_AARCH64_GLOB_DAT`). |
| 2 | `CGameObjectArray::GetShare(id, out)` is a **static** function (no `this`): it clears `*out`, returns 3 when `id == -1` or when the id fails its range checks against two global counters, returns 2 on a key mismatch against the global table (16-byte entries, object pointer at +8) and 0 on success with `*out` set. Identical code in both builds apart from the GOT slots. So `EEex_GameObject_Get(id)` can **call the exported function** and needs no table layout. | `disasm --symbol 'CGameObjectArray::GetShare(int, CGameObject**)'` |
| 3 | `CPtrList` layout (the vtable pointer is stored at +0x0 by the constructor `CPtrList::CPtrList(int)`, which also zeroes +0x08..+0x28 and stores its argument at +0x30): `m_pNodeHead` +0x08, `m_pNodeTail` +0x10, `m_nCount` (32-bit) +0x18, `m_pNodeFree` +0x20, `m_pBlocks` +0x28, `m_nBlockSize` (32-bit) +0x30. A node is 0x18 bytes: `pNext` +0x00, `pPrev` +0x08, `data` +0x10. Same in both builds. | `disasm --symbol 'CPtrList::CPtrList(int)'` and `disasm` of `CPtrList::AddTail(void*)` (stores the new node's `pNext`=0 and `pPrev`=old tail with `stp xzr, x21, [x0]`, `data` at `[x0,#0x10]`, count at `+0x18`, block size at `+0x30`, node size `0x18` passed to `CPlex::Create`), `RemoveHead()` (head at +0x08, count at +0x18, `data` read at node+0x10), `FindIndex(int) const` (count at +0x18, head at +0x08, `pNext` at node+0x0). |
| 4 | `CInfGame::m_visibleArea` (1 byte) is at **+0x6590 in IWD 2.7.3.2 and +0xa178 in PST 3.2.2.0**: the body of `SetVisibleArea` is a single `strb w1, [x0, <that offset>]`. The offsets **differ per game**, so they must live in a per-game table. | `disasm --symbol 'CInfGame::SetVisibleArea(unsigned char)'` |
| 5 | `CInfGame::m_gameAreas` is an array of **12** 8-byte `CGameArea*` at **+0x6598 (IWD) / +0xa180 (PST)**, that is `m_visibleArea + 8` in both. `FindAreaID` null-checks each of the 12 entries and compares the 32-bit value at area+0x504 (IWD) / area+0x510 (PST) with its argument. | `disasm --symbol 'CInfGame::FindAreaID(unsigned int)'` (IWD: 12 loads at +0x6598..+0x65f0; PST: base `+0xa180` then +0x0..+0x58) |
| 6 | `CBaldurChitin::m_pObjectGame` (a `CInfGame*`) is at **+0x10d8 (IWD) / +0x10f8 (PST)**. It is loaded from `*g_pBaldurChitin` and passed as `this` to `CInfGame` methods (`CScreenWorld::DeleteArea` calls `SetVisibleArea` with it; in PST `ldr x0,[x9,#0x10f8]` right before the call), and the same offset is **stored in `CBaldurChitin::Init()`** and **loaded then overwritten with null in `~CBaldurChitin()`**, and loaded in `SaveOptions`/`LoadOptions`. | `callers --symbol 'CInfGame::SetVisibleArea(unsigned char)'`, `disasm --symbol 'CScreenWorld::DeleteArea(CGameArea*)'`, `relocs` (the GOT slot used is `g_pBaldurChitin`), `fieldrefs --offset 0x10d8 --size 8` (IWD) / `--offset 0x10f8 --size 8` (PST) |
| 7 | `vtable for CInfGame` and `vtable for CGameArea` are **not exported** (only `vtable for CBaldurChitin` is: IWD `0xc12838`, PST `0xd92870`), and neither is `typeinfo for CInfGame`/`CGameArea`; `typeinfo for CGameObject`, `CGameSprite` and `CPtrList` **are** exported (IWD `0xc209d0`, `0xc2e8b0`, `0xc30208`; PST `0xda16a0`, `0xdb6dd0`, `0xdb97f0`). Whether `CInfGame`/`CGameArea` have a vtable pointer at all is **not established**. | `symbols '^(vtable\|typeinfo) for (CInfGame\|CGameArea\|CBaldurChitin\|CGameObject\|CGameSprite\|CPtrList)$'` |
| 8 | Upstream's `EEex_Area_GetVisible` takes `m_pObjectGame` from `g_pBaldurChitin`, then returns the `m_gameAreas` element selected by `m_visibleArea`, with no null check in the Lua (read from its code, not copied); facts 4-6 provide all three offsets. What a null `m_pObjectGame` does there (an error or a nil result) depends on the binding layer and is **not verified** (see fact 10). | upstream `EEex_Area.lua`; facts 4-6 |
| 9 | The two builds differ in the three offsets of facts 4-6 (and in the offset of the area id field of fact 5), so **an offset table keyed by game build is required**; one shared constant would be wrong for one of the games. | facts 4-6 |
| 10 | Upstream's Lua-visible surface for an engine type is **larger than its field names**: the generated binding code for `CPtrList::CNode` exposes `pNext`, `pPrev`, `data` as getters and setters, plus a read-only `reference_<field>` for each, a `usertype_<field>` constant naming the field's type (`data` is `"UnmappedUserType"`), a `sizeof` constant and an `.offsetof` table; a getter raises `invalid 'self' ...` for a null self and pushes the field through `tolua_pushusertype` with the declared type name. Mods written against it (for example `EEex_GameObject_Get` using `Pointer<CGameObject>`.`reference`) use these. How a null field value is pushed was not read. | read-only reading of `LuaBindings-v2.7.3.0/.../EEexLua_generated.cpp` (`tolua_get_CPtrList__CNode_pNext`, the `tolua_variable` registrations) |

## Open decisions (maintainer)

1. **Decided 2026-12-16 (maintainer): full surface per type.** Each engine type touched gets upstream's whole binding shape from the start: getters and setters, `reference_<field>`, `usertype_<field>`, `sizeof` and `.offsetof`. The text below is the question as asked.
   **How faithfully must Lua see an engine object?** Upstream returns a typed userdata: mods read `area.m_...` fields and call methods (`game.m_gameAreas:get(i)`, `list:RemoveHead()`). An opaque handle would let `EEex_Area_GetVisible` be marked `implemented` while any mod touching a field breaks. Recommendation: accessors keyed by **upstream's field names** (data table per game and type), growing by need; a name not in the table raises a Lua error naming the type and field (never `nil`). Fact 10 shows the surface also includes `reference_<field>`, `usertype_<field>`, `sizeof` and `.offsetof`; what an unknown field returns in upstream's bindings (error or nil) has **not been verified** (the tolua runtime's index code must be read first).
2. **How to guard a stale or null pointer (fact 7).** Candidates: null checks only; for `CGameObject`/`CGameSprite`, compare the type information the object's vtable points to (Itanium ABI: the word before the vtable's first entry) with the exported `typeinfo for ...` symbols, no hard-coded address; readable-range probing (rejected for hot paths in ADR-0012 decision 4). `CInfGame`/`CGameArea` need a different guard (fact 7). To be decided with measurements.
3. **Scope of the next PR.** Recommended order: `EEex_Utility_IterateCPtrList` (only field reads: facts 3), then `EEex_GameObject_Get` (call the exported `GetShare`, fact 2; needs the object-type cast, **not yet analysed**), then `EEex_Area_GetVisible` (facts 4-6, needs decision 1). `EEex_Utility_FreeCPtrList` calls engine methods (`RemoveHead`, `Destruct`) and `EEex_FreeUD`, so it needs method-call binding and is a separate step.

## Pending

- Offsets for the 32-bit ABIs.
- Whether a null `m_pObjectGame` can be observed from Lua (it is stored by `CBaldurChitin::Init()`, fact 6) and what the binding layer does with it.
- The object-type field of `CGameObject` (for `EEex_GameObject_CastUT`) and the area/sprite field layouts mods read.
- A device check of facts 4-6 (read the three values from a running game and compare with `m_visibleArea` behaviour).
- How upstream's userdata handles unknown fields (decision 1).
