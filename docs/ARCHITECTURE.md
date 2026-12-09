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
| Patcher (verify, patch ELF, align ZIP, sign) | `tools/patch_apk.py` | implemented; host-tested, not device-tested |
| Supported builds manifest | `tools/games.json` | implemented (from analysed APKs) |
| Native module entry | `src/eeex_module.cpp` | implemented; reports `NotImplemented` |
| Link-time import stub for the loader | `src/loader_import_stub.c` | implemented; never shipped |
| Loader C ABI header | `include/infinityloader/loader.h` | vendored copy (ABI 1) |
| Lua API registry | `api/eeex_api.json` | 1,053 entries, 0 implemented |
| Engine bindings, Lua bridge | - | not started (blocked on the loader's hook backends) |

## Why libEEex.so depends on the loader (and the game on libEEex.so)

The dynamic linker initialises a library's dependencies before the library itself. Making the game need
`libEEex.so`, and `libEEex.so` need `libInfinityLoader.so`, therefore guarantees the order
*loader → EEex → engine start* with one patch per game library. `patchelf --add-needed` placed the new
entry **first** in the engine library's dependency list in our host test against a real APK (verified),
so EEex also precedes the engine's other dependencies. That this ordering behaves identically on a
device is **pending** (first device test).

## First tweak: `dialog.tlk` override (design, not yet implemented)

Static analysis (InfinityLoader-Android [ADR-0002](https://github.com/4Luke4/InfinityLoader-Android/blob/main/docs/adr/0002-dialog-tlk-hook-target.md)) shows the 2.7.3.2 engine loads its text
tables in `CBaldurChitin::LoadDialogFiles()`, which calls `CTlkTable::AddTlkFile(slot, path)` for
`install:/dialog.tlk` (slot 0) and `install:/dialogf.tlk` (slot 1). The tweak will hook `AddTlkFile` and
try, in order, `home:/override/<LANG>/<file>`, `home:/override/<file>` and finally the original path,
which is the lookup order PST:EE 3.2.x uses. The four 2.7.3.2 games share one library per ABI, so one
target covers all of them. Open points (device paths, source of `<LANG>`) are listed in the ADR.

## Why the patcher drops ABIs

An APK may ship four architectures. A device picks the first one it supports. If an ABI had no patched
library it could be selected and EEex would silently not load. The patcher only keeps ABIs it patched.
