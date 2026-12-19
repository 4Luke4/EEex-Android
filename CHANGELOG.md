# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog 1.1.0](https://keepachangelog.com/en/1.1.0/), and this
project adheres to [Semantic Versioning 2.0.0](https://semver.org/spec/v2.0.0.html).

`VERSION` and the newest release section below are kept in sync by `tools/release.py` (CI fails if
they drift). While the version is `0.y.z` the public API is not stable.

## [Unreleased]

### Added

- **lua:** the `EEex_GameState` global-variable, input-mode, pause and listener functions (`EEex_GameState_GetGlobalInt`, `GetGlobalString`, `SetGlobalInt`, `SetGlobalString`, `GetInputMode`, `SetInputMode`, `TogglePause`, `WouldWorldScreenProcessInput`, `AddInitializedListener`, `AddDestroyedListener`, the shutdown and includes listeners and their `Hook_*` functions), the six `EEex_Variable_*` accessors and `EEex_Flags` (25 more registry names `implemented`, 149 of 696 public, none `verified`). Variables are read and written through the engine's own `CVariableHash` (names ignore case and spaces, text values are cut to 32 characters), the pause and input mode through the engine's own functions. The initialized listeners run after `CLUAConsole::LuaInit()` returns (a new hook shared with the opt-in probe); the destroyed, shutdown and includes listeners can be registered but **nothing fires them yet**, and upstream's trailing options notification is skipped because `EEex_Options` does not exist. New userdata types `CVariable`, `CVariableHash`, `CGameSave` (read-only unsigned `m_inputMode`), `EEex_CScreenWorld` and `LCharString<32>`, with offsets derived from both arm64 libraries. Host-tested for both builds; differential test against upstream 0 mismatches in 63 runs (`tools/lua/diff_gamestate.lua`, not part of CI). Run twice (before and after a rewrite of the Lua) on one tablet (OnePlus Pad 3, Android 16): IWD:EE 2.7.3.2 and PST:EE 3.2.2.0 wrote, read back and reset a global (also by a differently written name), cut a text value to 32 characters, toggled the pause (the combat log showed it), fired the initialized listener exactly once after `LuaInit`, and IWD's input mode read 0x502 during a dialogue; `popupActive()` true, `SetInputMode`, BG/BG2/SoD and other devices were not observed ([ADR-0020](docs/adr/0020-game-state.md))
- **tools:** `tools/lua/diff_gamestate.lua`, the differential test above (not part of CI: needs an upstream checkout)

- **lua:** the `EEex_Sprite` fetching functions `EEex_Sprite_GetSelectedID`, `GetSelected`, `IterateSelectedIDs`, `IterateSelected`, `GetAllSelectedIDs`, `GetAllSelected`, `GetNumCharacters`, `GetInPortrait` and `GetInPortraitID`, and the deprecated aliases `EEex_GameObject_GetSelectedID`, `GetSelected`, `IterateSelectedIDs`, `IterateSelected` and `GetAllSelectedIDs` (14 more registry names `implemented`, 124 of 696 public, none `verified`). Behaviour is upstream's code: the functions call each other through global names, the deprecated names are load-time copies, `GetNumCharacters` reads `EngineGlobals` while the others use the alias, and an out-of-range portrait index gives `0`. The userdata layer gains signed 16-bit and 64-bit fields and `Array<int,N>`, and `EEex_CInfGame` exposes `m_group` (`CAIGroup.m_memberList`, a list of 64-bit ids), `m_charactersPortrait` and `m_nCharacters`, with offsets derived from both arm64 libraries. 64-bit field writes and `set` on an integer array raise "not implemented". Host-tested for both builds; differential test against upstream 0 mismatches in 131 runs (`tools/lua/diff_sprite_selection.lua`, not part of CI). Run on one tablet (OnePlus Pad 3, Android 16): PST:EE 3.2.2.0 with a party of 2 (single and double selection) and IWD:EE 2.7.3.2 with a party of 6 (single selections) read the expected ids; a loaded party with nothing selected, BG/BG2/SoD and other devices were not observed ([ADR-0019](docs/adr/0019-sprite-selection.md))
- **tools:** `tools/lua/diff_sprite_selection.lua`, the differential test above (not part of CI: needs an upstream checkout)
- **diag:** the opt-in Lua probe logs a `party` line (selection, party size, the engine's list count, the six portrait ids) at every observation point
- **lua:** `EEex_GameObject_GetUnderCursor` and `EEex_GameObject_GetUnderCursorID` (embedded Lua; two more registry names `implemented`, 110 of 696 public, none `verified`) and the global `EEex_EngineGlobal_CBaldurChitin`, a lazy proxy that forwards to `EngineGlobals.g_pBaldurChitin` because the engine's `e` (upstream's source for it) does not exist yet when our chunks load. Behaviour is upstream's code (no null checks; the two functions walk the chain separately). Host-tested for both builds; differential test against upstream 0 mismatches in 16 runs (`tools/lua/diff_gameobject_cursor.lua`, not part of CI). Run on one tablet (OnePlus Pad 3, Android 16) with IWD 2.7.3.2 and PST 3.2.2.0: both returned a real `CGameTrigger`; no sprite/door observed, other games and devices untested. `EEex_GameObject_IsSprite`/`IsSpriteID` stay planned ([ADR-0018](docs/adr/0018-game-object-under-cursor.md))
- **tools:** `tools/lua/diff_gameobject_cursor.lua`, the differential test above (not part of CI: needs an upstream checkout; error scenarios must fail on both sides)
- **lua:** `EEex_GameObject_Get`, `EEex_GameObject_CastUserType` (alias `EEex_GameObject_CastUT`) and `EEex_RunWithStack`, with the engine binding `CGameObjectArray.GetShare`, the `CGameObjectType` table and the constant `EEex_PointerSize`, plus the object classes (`CGameObject` and 14 subclasses, only the inherited `m_objectType` field) and `CGameArea.m_iPicked`, for both arm64 builds ([ADR-0017](docs/adr/0017-game-object-get.md); host-tested, differential test against upstream 0 mismatches; run on one phone: PST:EE 3.2.2.0 read a real object, SoD 2.7.3.2 read a real `CGameSprite` through `CGameArea.m_iPicked`). Differences from upstream: no global `ptr`, objects without a class are returned uncast (vtable fallback deferred), `GetShare` refuses a non-pointer second argument instead of crashing, `RunWithStack` uses a heap block, `EEex_GameObject_Get` raises on a build without the engine bindings
- **tools:** `tools/lua/diff_gameobject.lua`, the differential test above (not part of CI: needs an upstream checkout)
- **lua:** the userdata natives `EEex_NewUD` (allocates the registered type's `sizeof` bytes with `malloc`; unregistered types and types without an established size raise a Lua error where upstream would index nil or allocate 0 bytes), `EEex_CastUD`, `EEex_FreeUD` and `EEex_LightUDToPtr`, and `EEex_Utility_FreeCPtrList` as embedded Lua. `CastUD`/`FreeUD` accept userdata created by EEex and the engine's own tolua objects (the global `e`, the active engine) and refuse light userdata and unregistered full userdata (upstream reads through any; no upstream caller passes those). `EEex_UDToPtr` and pointer-field writes accept the engine's objects too and a full userdata is refused by `LightUDToPtr`. Five more registry names `implemented` (104 of 696 public, none `verified`). Host-tested; differential test of `FreeCPtrList` against upstream's function, 0 mismatches over 20,000 random lists with two seeds (`tools/lua/diff_freecptrlist.lua`). The probe round trip of the natives, including `EEex_CastUD(e, ...)` on the engine's own object `e` (equal to `EngineGlobals.g_pBaldurChitin`), ran on one phone (PST:EE 3.2.2.0 and SoD 2.7.3.2); `LightUDToPtr` and `FreeCPtrList` have no device run. `RemoveHead`/`Destruct` exist only on upstream's typed lists and `getValue`/`setValue` of the pointer wrappers copy whole structures, so both stay planned ([ADR-0016](docs/adr/0016-userdata-natives.md))
- **tools:** `tools/lua/diff_freecptrlist.lua`, the differential test above (not part of CI: needs an upstream checkout)
- **lua:** `EEex_Area_GetVisible`, as embedded Lua over a typed userdata chain: `EngineGlobals.g_pBaldurChitin` (the engine's variable, read at every access) -> `EEex_CBaldurChitin.m_pObjectGame` -> `EEex_CInfGame.m_visibleArea` / `m_gameAreas` (an `Array<CGameArea*,12>` with `get`, `getReference`, `set`, `size`, `lastIndex`) -> opaque `CGameArea`. Behaviour is upstream's code (no null checks: a missing game object is a Lua error, an empty slot or an index outside 0..11 is nil), not its documentation comment. One more registry name `implemented` (99 of 696 public, none `verified`). Per-build layouts (IWD/BG/BG2/SoD 2.7.3.2 and PST 3.2.2.0; the offsets differ) are chosen at start-up from the game library's GNU build id (`src/build_id.*`, a few memory reads, no hashing); an unknown build registers only the build-independent types and no `EngineGlobals`. Host-tested for both builds with fake objects at the offsets (`tests/test_lua_area.cpp`, `tests/test_build_id.cpp`) and by a differential test against upstream's function (`tools/lua/diff_area.lua`: 0 mismatches in 1,026 runs). Run on one phone (Xiaomi, Android 14) with PST:EE 3.2.2.0, SoD 2.7.3.2 and BG:EE 2.7.3.2: the build was recognised, the game object and the loaded game's area slot read back and `EEex_Area_GetVisible()` returned it; `m_visibleArea` followed an area change in BG:EE 2.7.3.2 but was only seen as 0 in PST ([ADR-0015](docs/adr/0015-area-get-visible.md))
- **lua:** typed engine userdata (`src/lua_userdata.*`, offsets as data in `src/engine_layout.h`, arm64 only): `CPtrList` and `CPtrList::CNode` with getters, setters, `reference_<field>`, `usertype_<field>`, `sizeof` and `.offsetof`, a null pointer reading as `nil` and an unknown field as `nil` (as upstream); the natives `EEex_PtrToUD` and `EEex_UDToPtr`; and `EEex_Utility_IterateCPtrList` as embedded Lua. Three more registry names `implemented` (98 of 696 public, none `verified`). Host-tested against a real Lua 5.2; differential test against upstream's function: 0 mismatches (20,000 random lists, two seeds) (`tools/lua/diff_cptrlist.lua`). Run on one device (PST:EE 3.2.2.0, see the `diag` entry below) ([ADR-0014](docs/adr/0014-engine-userdata-bridge.md))
- **docs:** ADR-0013 records the arm64 engine layouts needed by the first object-bound APIs (`CPtrList`, `CInfGame` visible-area fields, `CBaldurChitin::m_pObjectGame`, the exported `CGameObjectArray::GetShare`), derived by static analysis of IWD:EE 2.7.3.2 and PST:EE 3.2.2.0, with the open decisions and pending checks ([ADR-0013](docs/adr/0013-engine-structures.md))
- **lua:** the memory natives, in C++: `EEex_Malloc`, `EEex_Free`, `EEex_Memcpy`, `EEex_Memset`, `EEex_Read8/16/32/64`, `EEex_ReadU8/U16/U32/U64`, `EEex_ReadPtr`, `EEex_ReadString`, `EEex_Write8/32`, `EEex_WriteU8/U16/U32`, `EEex_WritePtr`, `EEex_WriteString`, `EEex_WriteLString` and `EEex_WriteStringAuto`; 23 more registry names `implemented` (95 of 696 public, none `verified`) ([ADR-0012](docs/adr/0012-engine-memory-natives.md)). A pointer travels through a Lua number with a reversible codec (`src/lua_ptr.h`): the heap tag in the top byte of a 64-bit Android pointer is kept as a small index above bit 48 so the number stays exact, `WritePtr(a, ReadPtr(a))` leaves memory unchanged and `EEex_Free` gets the tag the allocator gave. Tags are learned only from real allocations, never from data read out of memory, so a mod scanning engine structures cannot exhaust the table. Upstream's range checks and messages are kept; null/invalid addresses, numbers that are not pointers and absurd sizes raise Lua errors where upstream faults. Host-tested and compared with upstream's compiled functions (`tools/lua/diff_memory.sh`: 0 mismatches in about 30,000 comparisons per seed). Run on one phone (Xiaomi, Android 14) with PST:EE 3.2.2.0 and SoD 2.7.3.2: the heap tag is `0xb4`, bits 48-55 are empty, every native ran in the engine's Lua state and `EEex_Free` of the rebuilt pointers did not crash
- **tools:** `tools/lua/diff_memory.sh` compares the memory natives with upstream's compiled functions (x86-64, a local InfinityLoader checkout, nothing of upstream stored)

### Changed

- **diag:** the opt-in Lua probe's `game objects:` line also reports the alias, `GetUnderCursorID` and `GetUnderCursor` (ADR-0018)
- **diag:** the opt-in Lua probe also logs the game-object functions (`game objects: ...`: pointer size, enum, invalid ids, a scan of small ids, `m_iPicked`) at each observation point and every third area-watch tick
- **diag:** the opt-in Lua probe also runs a `NewUD`/`CastUD`/`FreeUD` round trip and logs it (`userdata natives: ...`), plus what the engine's own objects are (`engineUD=...`: the global `e`, `e:GetActiveEngine()`, whether `EEex_CastUD(e, ...)` equals `EngineGlobals.g_pBaldurChitin`)
- **diag:** the opt-in Lua probe logs the area chain (`area chain: ... GetVisible=...`) at each observation point and every 600 frames afterwards (`area watch`)
- **diag:** the opt-in Lua probe builds a `CPtrList` with the engine's own `CPtrList::CPtrList` and `AddTail` and reads it back through the `CPtrList`/`CPtrList::CNode` userdata and `EEex_Utility_IterateCPtrList`, logging every value ([ADR-0014](docs/adr/0014-engine-userdata-bridge.md))
- **diag:** the Lua state probe also logs the pointer facts the codec relies on (top byte of `malloc` results, bits 48-55, `PR_GET_TAGGED_ADDR_CTRL`) and exercises the memory natives once ([ADR-0012](docs/adr/0012-engine-memory-natives.md))

## [0.1.0-alpha.5] - 2026-12-16

### Added

- **ci:** the weekly `Loader release watch` workflow (`.github/workflows/loader-watch.yml`) opens, updates and closes one tracking issue when InfinityLoader-Android publishes a release newer than the one pinned in `tools/loader.lock.json`, which Dependabot cannot see; it only reports, the pin is bumped by a reviewed pull request. New read-only sub-command `python3 tools/loader_pin.py latest` (SemVer precedence; stable releases only unless the pin is a pre-release), unit-tested without network and run against the real loader repository (pinned `v0.1.0-alpha.4` is the newest)
- **lua:** the engine-independent native functions, in C++: `EEex_BAnd`, `EEex_BOr`, `EEex_BNot`, `EEex_LShift`, `EEex_RShift`, `EEex_ToDecStr`, `EEex_SelectFromTables`, `EEex_Print` (Android log, tag `EEex`) and `EEex_GetMicroseconds` (same clock as `EEex_Utility_GetMicroseconds`); 9 more registry names `implemented` (72 of 696 public, none `verified`) ([ADR-0011](docs/adr/0011-engine-independent-natives.md)). The number conversion that upstream leaves to the CPU (values that do not fit 64 bits, shift counts of 64 or more) is spelled out in `src/lua_arith.h` so a phone gives the PC's results; compared with upstream's compiled functions by `tools/lua/diff_natives.sh` (0 mismatches in 140,000 comparisons per seed). Deliberate differences: `EEex_SelectFromTables` checks the Lua stack and rejects a length below -1 (upstream overruns the stack / returns an undefined count), `EEex_Print` raises an error for a non-string argument. Host-tested and run on one phone (PST:EE 3.2.2.0: every native returned the expected value in the engine's Lua state, a failing call unwound cleanly, and `EEex_Print` appeared in logcat). The in-game echo of `EEex_Print` is not implemented because the engine's `Infinity_DisplayString` would crash before the world screen exists
- **lua:** the remaining engine-independent `EEex_Utility` helpers as embedded Lua: `CallIfExists`, `CallSuper`, `Default`, `Eval`, `Find`, `GetOrCreate`, `GetOrCreateTable`, `Merge`, `NewScope`, `RemoveValue`, `Split`, `Switch`, `Ternary`, `TryCatch`, `TryFinally`, `TryIgnore`, `MapToSortedTable`, `IterateMapAsSorted`, `AlphanumericCompare` and `AlphanumericSortTable`, plus the two plain-Lua functions they call by name, `EEex_ErrorMessageHandler` and `EEex_Split` (new `lua/EEex_Support.lua`); 22 more registry names `implemented` (63 of 696 public, none `verified`) ([ADR-0010](docs/adr/0010-lua-utility-helpers.md)). Behaviour taken from upstream's code and checked with a differential test (`tools/lua/diff_helpers.lua`: 0 mismatches in 582,504 comparisons, including which global each helper calls). One deliberate difference: `EEex_Split` raises an error for a separator that matches the empty string, where upstream never returns. Host-tested, and run on one phone (PST:EE 3.2.2.0): the chunks load (`ran 2 embedded Lua chunk(s)`), the helpers return the expected values in the engine's state, `print` output appears in logcat (tag `SDL/APP`, prefix `LPRINT:`) and string comparison is bytewise. `IterateCPtrList` and `FreeCPtrList` stay unimplemented (they need engine structures)
- **lua:** the public Lua functions are documented in LuaCATS (`---` description, `---@param`, `---@return`, `---@alias` types for iterators and generators, `---@see` on aliases); `lua/meta/EEex_Natives.lua` declares the functions implemented in C++ (`---@meta`, not embedded) and `.luarc.json` selects Lua 5.2 for the Lua Language Server (validated ad hoc with `lua-language-server --check`: no problems); `tools/tests/test_api.py` guards the style
- **lua:** the `EEex_Utility` iterator helpers (`TableIterator`, `ValuesIterator`, `RangeIterator`, the chain, select, apply, mutate, filter, process, collect and map helpers, and all their short aliases) and `EEex_Utility_DeepCopy`, written in Lua and embedded in `libEEex.so` (`lua/EEex_Utility.lua`, `cmake/embed_lua.cmake`), run in the engine's state right after `bootstrapLua()` returns and the natives are registered ([ADR-0008](docs/adr/0008-lua-utility-iterators.md)). Behaviour taken from upstream's code and checked with a differential test (0 mismatches in 380,000 comparisons, `tools/lua/diff_utility.lua`); `DeepCopy` follows upstream's native code (compared with a compiled copy, 0 mismatches; `tools/lua/diff_deepcopy.sh`); the two `Augment*` names are dead code upstream and stay unimplemented. Run on one phone (PST:EE); registry status `implemented`, not `verified`
- **tools:** `tools/native_surface.py` inventories the EEex surface that the registry does not describe (native `EEex_*` functions, the `EEex` tolua module, script keywords) from two local upstream checkouts, names and counts only; the result is in [ADR-0009](docs/adr/0009-native-surface-inventory.md)
- **lua:** the Lua bridge ([ADR-0007](docs/adr/0007-lua-bridge.md)): a single hook on the engine's `bootstrapLua()` registers the natively implemented EEex functions in the engine's own Lua 5.2 state as soon as `bootstrapLua()` returns (after the engine's own three built-in chunks, before `CLUAConsole::LuaInit()` returns); the first one is `EEex_Utility_GetMicroseconds` (microseconds since EEex's initialization, as upstream documents it). It calls the engine's exported Lua C API through a table of function pointers, so the same code is host-tested against a real Lua 5.2.4 (`lua5_2` joins the dev shell); libEEex never links a Lua of its own. arm64 only; run on one phone (PST:EE 3.2.2.0); the registry marks the function `implemented`, not `verified`
- **tools:** `eeex_install.py` automates the whole patching procedure inside Termux: wireless-debugging `adb pair`/`connect`, extraction of the installed APK, SHA-256-verified backup of the vanilla APK, OBB and game files on the device, patch, sign, typed-confirmation uninstall, install and restore; it resumes after a failed install or restore, upgrades in place when the installed game carries the same signing key (`--vanilla-apk` for games patched by hand), downloads the libraries over HTTPS against `SHA256SUMS` (`--tag TAG|latest`), and ships with every release together with `VERSION`; `patch_apk.py` prints its manual next-steps hint only when run standalone. Verified on one phone (a fresh install of PST:EE 3.2.2.0); not yet run inside Termux itself nor the in-place upgrade ([ADR-0006](docs/adr/0006-termux-automated-install.md))
- **diag:** opt-in Lua state probe (`debug.eeex.lua_probe=1`): logs when the engine creates its Lua state relative to the loader and which standard libraries exist (at three points: after `bootstrapLua()`, after `LuaInit()`, after the 150th frame); a second property `debug.eeex.cucumber_root` sets `CUCUMBER_TEST_ROOT` for the engine's test mode; confirmed on IWD 2.7.3.2 and PST 3.2.2.0 on one tablet ([ADR-0005](docs/adr/0005-lua-state-probe.md))

### Changed

- **diag:** the Lua state probe also calls each engine-independent native once, including a failing `pcall(EEex_SelectFromTables, 1, 2)` and one `EEex_Print` ([ADR-0011](docs/adr/0011-engine-independent-natives.md) fact 10)
- **diag:** the Lua state probe also exercises the general-purpose helpers (a natural-sort comparison, a split, a failing protected call), calls `print` once and reports the string collation (`'a' < 'B'`, `'Z' < 'a'`), so a device log shows these facts ([ADR-0010](docs/adr/0010-lua-utility-helpers.md) fact 7)
- **diag:** the Lua state probe no longer hooks `bootstrapLua()` itself but subscribes to the bridge's shared hook (the loader refuses a second hook on one function, loader ADR-0010); its output is unchanged
- `eeex_init` also reports a failed bridge installation (the dialog.tlk tweak and the input feature still install)

### Security

- **ci:** every GitHub Action is pinned to a full commit SHA (CodeQL `actions/unpinned-tag`); Dependabot keeps the pins current

## [0.1.0-alpha.4] - 2026-12-14

### Changed

- Bundled loader pinned to `v0.1.0-alpha.4`, which places the veneer for hooks on functions shorter than 16 bytes itself; the module's own copy of that code was removed

## [0.1.0-alpha.3] - 2026-12-13

### Added

- **tweak:** desktop input for external mouse and keyboard on IWD and PST (touch/desktop/auto) ([#9](https://github.com/4Luke4/EEex-Android/pull/9))

## [0.1.0-alpha.2] - 2026-12-11

### Added

- `docs/PATCHING.md`: the Google Play version of Termux is accepted, App Manager (F-Droid) is suggested for exporting the game APKs, and an example Termux file layout is shown; the `dialog.tlk` override procedure (Options -> Data Folder ->
  `override/dialog.tlk` -> Reload), confirmed working on a real arm64 device with a 2.7.3.2 build.
- `tools/loader_pin.py` and `tools/loader.lock.json`: the InfinityLoader-Android source is pinned by git commit,
  currently `v0.1.0-alpha.2`. Starting with the next release the workflow builds that loader from source and bundles it,
  so EEex-Android is the single download for users; publishing is refused if the lock is `pending`, its tag moved, or the
  loader's C ABI header differs from the vendored `include/infinityloader/loader.h`.
- `SECURITY.md` (private vulnerability reporting policy), CodeQL code scanning (`actions`, `python`, `c-cpp`) and issue
  forms plus a pull request template.

### Changed

- The repositories are public: release downloads no longer need authentication, and the patching guide says so.

### Fixed

- Release tooling: pull-request references in generated changelog entries are now clickable links, and a commit
  that already edited `CHANGELOG.md` no longer gets a second, auto-generated entry (the `[0.1.0-alpha.1]` section
  of this file had such duplicates, now removed).

## [0.1.0-alpha.1] - 2026-12-09

### Added

- `tools/patch_apk.py`: Termux/Python patcher that verifies a supported game APK, adds `libEEex.so`
  to the engine library, aligns and re-signs the APK with a locally generated key.
- `tools/games.json`: the five supported game builds (package, version code, APK SHA-256).
- `api/eeex_api.json` and `tools/check_api.py`: registry of 1,053 upstream EEex Lua names (893 Lua definitions,
  62 aliases, 10 nested, 88 called-only/probably-native; 696 public) with implementation status and coverage reporting.
- Native module skeleton `libEEex.so` that registers with InfinityLoader-Android and reports
  `NotImplemented` (the game runs vanilla) until the engine bindings exist.
- Nix development shell with `hk` hooks, CI, Conventional Commits enforcement, Dependabot with safe
  auto-merge, and a two-step SemVer release workflow that refuses to publish APK/AAB/OBB files.
- Patching guide, architecture notes and ADR-0001.
- Documented the hook target and lookup order of the first tweak (`dialog.tlk` override), based on
  InfinityLoader-Android ADR-0002.
- First tweak: `dialog.tlk` override for the 2.7.3.2 builds on arm64-v8a (hooks `CTlkTable::AddTlkFile`; tries
  `home:/override/<LANG>/` then `home:/override/` before the original path). Not installed on builds that already
  implement it (PST). Engine-independent logic with host unit tests (`tools/run_host_tests.sh`); ADR-0002.

### Changed

- **BREAKING** Vendored loader C ABI is now version 2 (service table `il_api`); requires an InfinityLoader-Android
  build with ABI 2.

[Unreleased]: https://github.com/4Luke4/EEex-Android/compare/v0.1.0-alpha.5...HEAD
[0.1.0-alpha.5]: https://github.com/4Luke4/EEex-Android/compare/v0.1.0-alpha.4...v0.1.0-alpha.5
[0.1.0-alpha.4]: https://github.com/4Luke4/EEex-Android/compare/v0.1.0-alpha.3...v0.1.0-alpha.4
[0.1.0-alpha.3]: https://github.com/4Luke4/EEex-Android/compare/v0.1.0-alpha.2...v0.1.0-alpha.3
[0.1.0-alpha.2]: https://github.com/4Luke4/EEex-Android/compare/v0.1.0-alpha.1...v0.1.0-alpha.2
[0.1.0-alpha.1]: https://github.com/4Luke4/EEex-Android/releases/tag/v0.1.0-alpha.1
