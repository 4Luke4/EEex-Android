# Roadmap

Status legend: ✅ done · 🚧 in progress · ⬜ planned · ❓ needs verification first.
No dates are promised. Every ❓ item is a fact to confirm on a device or in the game libraries before
dependent work starts; this project does not guess.

## Foundation

- ✅ Nix shell, hooks, CI, release automation, Dependabot.
- ✅ Patcher: verify → patch → align → sign → verify (tested on a host with a synthetic APK and once
  against a real 2.7.3.2 APK; installed on one device, see Milestone 1).
- ✅ API registry (1,053 names: 893 Lua, 62 aliases, 10 nested, 88 called-only; 696 public) with coverage reporting.

## Milestone 0 - the very first tweak: Planescape-style `dialog.tlk` override on 2.7.3.2

PST:EE 3.2.1/3.2.2 added a mod-friendly text override (announced by the Beamdog developers in the
[3.2 update thread](https://forums.beamdog.com/discussion/comment/1226325/), and stated to be coming
to IE 2.8): the game reads `home:/override/<LANG>/dialog.tlk` for the selected language and falls back
to `home:/override/dialog.tlk` for any language without its own file. The 2.7.3.2 builds (BG, BG2, IWD,
SoD) lack it. Backporting it is the first planned hook because it gives mods a clean, supported way
to replace strings without touching game data.

1. ✅ Locate in `libBaldursGate.so` the code that opens `dialog.tlk`: `CTlkTable::AddTlkFile(int, CString const&)`,
   exported on all four ABIs (no byte pattern needed). Static analysis only; evidence in
   [InfinityLoader-Android ADR-0002](https://github.com/4Luke4/InfinityLoader-Android/blob/main/docs/adr/0002-dialog-tlk-hook-target.md).
2. 🚧 Confirm what `home:/` maps to on Android in these builds. Device result: a file placed in the folder chosen under *Options -> Data Folder* as `override/dialog.tlk` is loaded (PATCHING.md §9b); the absolute path is still not recorded. Statically, `CFileView::Open`
   opens `home:/X` with a plain `open(2)` on `<GetWriteableDirectory()>X` (ADR-0002 fact 6-7); the concrete
   path needs a device. `install:/` requests go through a separate, not yet analysed helper first (ADR-0002 fact 6).
3. 🚧 Hook the lookup so that the two override paths are tried first: implemented for arm64-v8a with host unit tests
   ([ADR-0002](docs/adr/0002-dialog-tlk-override.md)). ✅ The hook installs on a device (BG:EE 2.7.3.2, logcat `dialog.tlk override installed`) and ✅ **a modified `override/dialog.tlk` in the game's Data Folder is loaded** (tested on a real arm64 device, 2.7.3.2 build; procedure in [PATCHING.md §9](docs/PATCHING.md)); other ABIs wait for their hook backends.
4. 🚧 Repeat the device test of the modified `dialog.tlk` for the other 2.7.3.2 games (only one build is confirmed; if the game ships `dialogf.tlk`, override
   that too). Also add a host test of the replacement's control flow with fake engine function pointers
   (ADR-0002 "Known gaps").

## Milestone 1 - first code in the game

5. 🚧 Confirm a patched APK installs and starts on a device (Play licensing/billing classes exist in the
   APKs) and that `libEEex.so` and `libInfinityLoader.so` are loaded (logcat shows `EEex` and
   `InfinityLoader` lines). ✅ BG:EE 2.7.3.2, one arm64 phone, Android 14: installs, starts, both libraries
   load, main menu reached. ❓ BG2, IWD, SoD, PST and other devices.
6. 🚧 Confirm where the games keep saves/config, and document the exact backup procedure. Verified so far: the OBB files live in `Android/obb/<package>/` and are deleted on uninstall (BG:EE); `Android/data/<package>/files` held only `bgLog.txt`; saves are still unlocated.

- 🚧 External mouse/keyboard ([ADR-0004](docs/adr/0004-desktop-input.md)): modes touch/desktop/auto (default auto), `eeex.conf` switch, Java
  mouse-button fix in the patcher, hidden Android pointer, commented `eeex.conf` read from the Data Folder (docs/eeex.conf). ✅ Device-tested on IWD:EE 2.7.3.2 (one tablet, Bluetooth mouse): hover, edge scroll,
  in-game cursor, left selection box and right-button drag work. ✅ PST (same tablet): hover, edge scroll, cursor, both buttons (PST's Java also fed mouse events to the gesture detectors; the module drops those gestures while a button is held). ❓ BG/BG2/SoD, other devices, save/option
  compatibility between modes. ✅ The short-function veneer moved into InfinityLoader-Android (loader v0.1.0-alpha.4, its ADR-0007; this repo pins that release and no longer has its own copy). ⬜ Attach-a-mouse-later without a restart.

## Milestone 2 - Lua API

7. 🚧 Lua bridge on top of the engine's own Lua ([ADR-0007](docs/adr/0007-lua-bridge.md)): one shared hook on `bootstrapLua()` registers the native functions in the engine's state (arm64; loader ADR-0010 proved `lua_Number` is a double there); host-tested against Lua 5.2.4, and ✅ device-run on one phone (PST 3.2.2.0, Android 14: registered before `LuaInit()`, callable at three points). ❓ the 2.7.3.2 games, other devices, 32-bit ABIs. Groundwork ✅: the engine's Lua is 5.2.4, its state is created by `bootstrapLua()` after the loader is initialised, and the default state has only `_G`, `table`, `string`, `bit32`, `math`, `debug` (no `io`/`os`/`coroutine`/`package`); device-confirmed with the opt-in probe ([ADR-0005](docs/adr/0005-lua-state-probe.md)). Also found (loader repo ADR-0009): the stock engine runs imported `override/M_*.lua` files at start-up, a Lua-only channel that needs no repackaging (observed on patched builds, not yet on an unmodified APK); the EEex native API still needs the patched APK.
8. 🚧 Implement the registry bottom-up, starting with the upstream-documented functions
   (`python3 tools/check_api.py --list unimplemented --public --documented`). ✅ `EEex_Utility_GetMicroseconds` and, as Lua embedded in the library, the `EEex_Utility` iterator helpers and `EEex_Utility_DeepCopy` ([ADR-0008](docs/adr/0008-lua-utility-iterators.md); the two `Augment*` names are commented-out dead code upstream and stay unimplemented; `DeepCopy` follows upstream's native code, read in the InfinityLoader repository and compared with a compiled copy). ✅ the general-purpose `EEex_Utility` helpers (`Switch`, `TryCatch`, `Split`, `AlphanumericCompare`, ... 20 names) and the two support functions they call, `EEex_ErrorMessageHandler` and `EEex_Split`, as embedded Lua ([ADR-0010](docs/adr/0010-lua-utility-helpers.md); differential test against upstream's code, 0 mismatches; device-run on one phone, PST:EE 3.2.2.0). ⬜ `EEex_Utility_IterateCPtrList` and `EEex_Utility_FreeCPtrList` (need engine structures, item 9). Most `EEex_Utility_*` names are undocumented upstream. Decided 2026-12-15: behaviour is taken from reading upstream's code (never its comments), specified in our own words and implemented independently (CONTRIBUTING §1).
9. 🚧 Engine userdata types/fields exposed to Lua. ✅ The typed-userdata layer, `CPtrList` and `CPtrList::CNode`, `EEex_PtrToUD`, `EEex_UDToPtr` and `EEex_Utility_IterateCPtrList` ([ADR-0014](docs/adr/0014-engine-userdata-bridge.md); host-tested, differential test against upstream, 0 mismatches; ✅ run on one device (PST:EE 3.2.2.0, Xiaomi 2107113SG, Android 14: a list built by the engine's own `CPtrList` code reads back correctly, ADR-0014); ❓ other games and devices; arm64 only; most real callers of `IterateCPtrList` still need the types of their lists). ✅ `EEex_Area_GetVisible` and the chain behind it (`EngineGlobals.g_pBaldurChitin`, `m_pObjectGame`, `m_visibleArea`, `m_gameAreas:get`, opaque `CGameArea`), with per-build layouts chosen by the game library's build id ([ADR-0015](docs/adr/0015-area-get-visible.md); host-tested for both builds, differential test against upstream, 0 mismatches; ✅ run on one phone (Xiaomi 2107113SG, Android 14: PST:EE 3.2.2.0, SoD 2.7.3.2 and BG:EE 2.7.3.2; the build is recognised, `m_pObjectGame` and the `m_gameAreas` slot of a loaded game read back and `GetVisible` returns it; ✅ BG:EE: `m_visibleArea` changes to 1 inside a building and `GetVisible` follows it; ❓ PST's `m_visibleArea` only seen as 0, IWD/BG2 and other devices); other `CGameArea`/`CInfGame`/`CBaldurChitin` fields are not exposed yet). ✅ `EEex_NewUD`/`CastUD`/`FreeUD`/`LightUDToPtr` and `EEex_Utility_FreeCPtrList` ([ADR-0016](docs/adr/0016-userdata-natives.md); host-tested, differential test of `FreeCPtrList` against upstream 0 mismatches; ✅ the probe round trip of the natives, including `EEex_CastUD` on the engine's own global `e`, ran on one phone, PST:EE 3.2.2.0 and SoD 2.7.3.2 (Xiaomi 2107113SG, Android 14); ❓ `LightUDToPtr`, the refusals and `FreeCPtrList` have no device run, nor have other games and devices). ✅ `EEex_GameObject_Get`, `EEex_GameObject_CastUserType`/`CastUT` and `EEex_RunWithStack` with `CGameObjectArray.GetShare`, `CGameObjectType`, `EEex_PointerSize`, the 14 object classes (inherited `m_objectType` only) and `CGameArea.m_iPicked` ([ADR-0017](docs/adr/0017-game-object-get.md); host-tested, differential test against upstream 0 mismatches; ✅ run on one phone: PST:EE 3.2.2.0 read a real `CGameAIGame` object through the whole path; ✅ SoD 2.7.3.2: `CGameArea.m_iPicked` read a real id and `Get` returned a `CGameSprite`; ✅ PST non-negative `m_iPicked` (ADR-0018 D5); ❓ PST sprite, BG/BG2/IWD, vtable-based cast deferred). ✅ host-tested and ✅ run on one tablet (OnePlus Pad 3, Android 16: IWD 2.7.3.2 and PST 3.2.2.0 returned a real `CGameTrigger` under the cursor; ❓ sprite/door, BG/BG2/SoD, other devices): `EEex_GameObject_GetUnderCursor`/`GetUnderCursorID` and the alias `EEex_EngineGlobal_CBaldurChitin`, a lazy proxy to `EngineGlobals.g_pBaldurChitin` ([ADR-0018](docs/adr/0018-game-object-under-cursor.md); differential test against upstream 0 mismatches); ⬜ `EEex_GameObject_IsSprite`/`IsSpriteID` (need `CGameSprite` stat offsets from both libraries). ✅ host-tested and ✅ run on one tablet (OnePlus Pad 3, Android 16): the `EEex_Sprite` selection, party-size and portrait functions with the five deprecated `EEex_GameObject_*Selected*` names (`m_group`/`m_memberList`, `m_charactersPortrait`, `m_nCharacters`; [ADR-0019](docs/adr/0019-sprite-selection.md); differential test against upstream 0 mismatches in 131 runs; PST 3.2.2.0 with 2 members and IWD 2.7.3.2 with 6 read the expected ids; ❓ a loaded party with nothing selected, a multi-selection on a 2.7.3.2 game, BG/BG2/SoD, other devices). ⬜ `getValue`/`setValue` of the pointer wrappers (the wrappers our `reference_*` fields return copy whole structures by value: needs struct sizes and an ownership rule), the typed lists whose `RemoveHead`/`Destruct` `FreeCPtrList` calls (ADR-0016 fact 6; bind the complete destructor, never the deleting one). Facts: [ADR-0013](docs/adr/0013-engine-structures.md), proposed: arm64 offsets of `CPtrList`, `CInfGame::m_visibleArea`/`m_gameAreas` and `CBaldurChitin::m_pObjectGame` derived by static analysis of IWD 2.7.3.2 and PST 3.2.2.0, and the exported `CGameObjectArray::GetShare`; three maintainer decisions open; ❓ object-type cast; the device check of the area chain is in [ADR-0015](docs/adr/0015-area-get-visible.md)) (e.g. sprite members, the type aliases in upstream's
   `EEex_Alias.lua`): needs structure layouts derived from the game libraries; not covered by the
   registry yet.
10. ❓ The 88 `called-only` registry names (e.g. `EEex_Malloc`, `EEex_BAnd`) are natives defined outside upstream's
    Lua: their code is in the InfinityLoader repository (`InfinityLoaderDLL/source/InfinityLoaderDLL/infinity_loader_dll.cpp`,
    registered with the prefix `EEex_`), so their behaviour can be read (CONTRIBUTING §1) and specified. Mods may
    also call natives that upstream Lua never calls (the list is a lower bound). Many are Windows memory and JIT
    primitives that need an Android design first: Lua 5.2 numbers are doubles, and a heap pointer on this platform can
    carry a tag in its top byte (the engine's Lua state logged in ADR-0007 is `0xb40000755b9b9e00`), which a double
    cannot hold exactly. The engine-independent ones (bit operations, string and table helpers) are ✅ implemented in C++ ([ADR-0011](docs/adr/0011-engine-independent-natives.md): `EEex_BAnd`, `BOr`, `BNot`, `LShift`, `RShift`, `ToDecStr`, `SelectFromTables`, `Print` to logcat, `GetMicroseconds`; compared with upstream's compiled functions, 0 mismatches; device-run on one phone, PST:EE 3.2.2.0). ✅ the memory natives (`EEex_Malloc`, `Free`, `Memcpy`, `Memset`, `Read*`, `Write*`, string functions: [ADR-0012](docs/adr/0012-engine-memory-natives.md); a reversible pointer codec keeps the heap tag, 0 mismatches against upstream's compiled functions; ✅ run on one phone with PST:EE and SoD 2.7.3.2: tag `0xb4`, Malloc/WritePtr/ReadPtr/Free round trip; ❓ other games and devices). ⬜ the in-game echo of `EEex_Print` (the engine's `Infinity_DisplayString` is unsafe before the world screen exists, ADR-0011 fact 8), `EEex_ToDecimalString`/`EEex_PrintErr` (not in the registry, ADR-0009 question 1).
    Inventory and open questions (extend the registry to the native `EEex.*` module and the script keywords? provide
    an `EEex` global table?): [ADR-0009](docs/adr/0009-native-surface-inventory.md), reproducible with
    `tools/native_surface.py`.
11. ❓ **Assembly-level hooks.** Upstream `EEex_HookBeforeCall` & co. take x86 assembly. That cannot run
    on ARM. Decide, with mod authors, on an architecture-neutral replacement and document which
    mods are affected.

## Later

- 🚧 `eeex_install.py` downloads the libraries from the public release and verifies them against `SHA256SUMS`; a fresh install was verified on one phone (PST:EE 3.2.2.0, host `adb`); the run inside Termux itself and the same-key in-place upgrade are still pending ([ADR-0006](docs/adr/0006-termux-automated-install.md)).
- ✅ Report newer InfinityLoader-Android releases than the one pinned in `tools/loader.lock.json` (Dependabot cannot see it): the weekly `loader-watch.yml` workflow keeps one issue open while the pin is behind (`loader_pin.py latest`); bumping stays a reviewed PR. The issue open/update/close shell is tested with a stubbed `gh` (6 scenarios); its first run with the real token happens from `main` (pull requests only run the detection).
- ⬜ One-line bootstrap that fetches and verifies `eeex_install.py` itself.
- ⬜ Release provenance/attestation, performance budget tests.
