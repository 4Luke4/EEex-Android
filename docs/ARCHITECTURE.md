# Architecture

```
 you (Termux)                          the patched game process
 ┌──────────────┐  patch_apk.py   ┌───────────────────────────────────────────────┐
 │ game.apk     │ ───────────────▶│ libBaldursGate.so ──DT_NEEDED──▶ libEEex.so    │
 │ libEEex-*.so │                 │                                      │          │
 │ libInfinity- │                 │            DT_NEEDED ◀───────────────┘          │
 │  Loader-*.so │                 │  libInfinityLoader.so (starts first, hooks)     │
 └──────────────┘                 │      ▲ il_register_module("EEex", eeex_init)    │
                                  └──────┴────────────────────────────────────────┘
```

| Component | Where | Status |
| --- | --- | --- |
| Patcher (verify, patch ELF, align ZIP, sign) | `tools/patch_apk.py` | implemented; host-tested; its output ran on one real arm64 device |
| Supported builds manifest | `tools/games.json` | implemented (from analysed APKs) |
| Native module entry | `src/eeex_module.cpp` | implemented; reports the first tweak/bridge problem it meets |
| Link-time import stub for the loader | `src/loader_import_stub.c` | implemented; never shipped |
| Loader C ABI header | `include/infinityloader/loader.h` | vendored copy (ABI 1) |
| Lua API registry | `api/eeex_api.json` | 1,053 entries, 95 public names implemented (`python3 tools/check_api.py` prints the live numbers) |
| Engine userdata | `src/lua_userdata.*`, `src/engine_layout.h` | implemented for arm64 (`CPtrList`, `CPtrList::CNode`, `EEex_PtrToUD`, `EEex_UDToPtr`, `EEex_NewUD`, `EEex_CastUD`, `EEex_FreeUD`, `EEex_LightUDToPtr`, `EEex_Utility_FreeCPtrList` as embedded Lua; ADR-0019 adds 16/64-bit fields, `Array<int,N>` and the party fields of `CInfGame`); host-tested; device results in ADR-0014, ADR-0016 and ADR-0019 (one device; `LightUDToPtr` and `FreeCPtrList` not run there) |
| Game build selector, area chain | `src/build_id.*`, `src/engine_layout.h` (`kBuilds`), `lua/EEex_Area.lua` | implemented for arm64 (`EEex_Area_GetVisible`; layouts per game build chosen by the library's GNU build id); host-tested; device result in ADR-0015 (one device; `m_visibleArea` followed an area change in BG:EE, only seen as 0 in PST) |
| Lua bridge | `src/lua_hooks.*`, `src/lua_natives.*`, `src/lua_arith.h`, `src/lua_api.h` | implemented for arm64 (one hook on `bootstrapLua()`, natives registered in the engine's Lua state); host-tested against a real Lua 5.2; device result in ADR-0007 |
| Lua-implemented API | `lua/EEex_Utility.lua`, `src/lua_chunks.*`, `cmake/embed_lua.cmake` | iterator helpers and `EEex_Utility_DeepCopy` (ADR-0008); embedded in the library and run after the natives; host-tested, differential-tested against upstream, run on one phone |
| 2DA tables, object finalizers | `src/lua_resource.*`, `src/lua_args.h`, `lua/EEex_Resource.lua`, `EEex_SetUDGCFunc` in `src/lua_userdata.cpp` | implemented for arm64 on known game builds (`EEex_Resource_Load2DA` and the 2DA readers, finders and iterators over the engine's `C2DArray`; per-object finalizers); host-tested, differential-tested against upstream, run on one tablet with PST 3.2.2.0 and IWD 2.7.3.2 (ADR-0023) |
| IDS tables | `src/lua_resource.*`, `lua/EEex_Resource.lua` | implemented for arm64 on known game builds (`EEex_Resource_LoadIDS` and the IDS lookups and iterators over the engine's `CAIIdList`/`CAIId`); host-tested, differential-tested against upstream, **not run on a device yet** (ADR-0024) |
| Engine bindings (sprites, areas, ...) | - | started: the area chain (`EEex_Area_GetVisible`, ADR-0015); sprites and everything else not started (needs structure layouts, ROADMAP item 9) |

## Why libEEex.so depends on the loader (and the game on libEEex.so)

The dynamic linker initialises a library's dependencies before the library itself. Making the game need
`libEEex.so`, and `libEEex.so` need `libInfinityLoader.so`, therefore guarantees the order
*loader → EEex → engine start* with one patch per game library. `patchelf --add-needed` placed the new
entry **first** in the engine library's dependency list in our host test against a real APK (verified),
so EEex also precedes the engine's other dependencies. That this ordering behaves identically on a
device is **pending** (first device test).

## First tweak: `dialog.tlk` override (implemented for AArch64; confirmed on a real arm64 device with a 2.7.3.2 build)

The 2.7.3.2 engine loads its text tables in `CBaldurChitin::LoadDialogFiles()`, which calls
`CTlkTable::AddTlkFile(slot, path)` for `install:/dialog.tlk` (slot 0) and `install:/dialogf.tlk` (slot 1).
`src/tlk_override.cpp` hooks `AddTlkFile` through the loader's service table (loader ADR-0004) and tries, in
order, `home:/override/<LANG>/<file>`, `home:/override/<file>` and finally the original path (the lookup
order PST:EE 3.2.x uses). The decision logic is engine-independent and unit-tested (`src/tlk_paths.*`,
`tools/run_host_tests.sh`). Builds that already have the feature (PST, detected by the exported
`luaSavedLocale`) are left alone. Evidence, decisions and open device questions:
[ADR-0002](adr/0002-dialog-tlk-override.md).

## Why the patcher drops ABIs

An APK may ship four architectures. A device picks the first one it supports. If an ABI had no patched
library it could be selected and EEex would silently not load. The patcher only keeps ABIs it patched.

## Desktop input (arm64-v8a; modes touch / desktop / auto, default auto)

`src/desktop_input.cpp` installs the AArch64 hooks: `CChitin::IsTouchUI()` (a constant true in the Android builds; the mode switch), `SDL_ShowCursor` and
`onNativeMouse` (hide the Android pointer, turn a drag's MOVE into pointer motion), `BGGetPrivateProfileInt` (answers 0 for the hardware-cursor option in the desktop UI)
and five gesture natives (`onNativeTap`, `LongTap`, `DoubleTap`, `Pan`, `Fling`) that are dropped while a mouse button is held. `src/android_input.cpp` makes the few
JNI calls (mouse detection, hiding the Android pointer, reading `eeex.conf` from the Data Folder through SAF); `src/input_mode.*` (property > `eeex.conf` > default, button-held state, Android constants; unit-tested) hold the pure logic.
(Hooks on functions shorter than the loader's 16-byte patch need no code here: since loader v0.1.0-alpha.4 the loader places a veneer itself, InfinityLoader-Android ADR-0007.) The patcher additionally fixes
`SDLSurface.onTouch` in the game's DEX (`tools/patch_apk.py`; two shapes: 2.7.3.2 and PST). Device-tested on IWD:EE 2.7.3.2 and PST:EE 3.2.2.0 on one tablet:
[ADR-0004](adr/0004-desktop-input.md).
