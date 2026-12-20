# tools/ - patcher and automation

- `native_surface.py`: inventory of the native/module/script surface that the registry misses, from local EEex and InfinityLoader checkouts (names and counts only; ADR-0009).
- `lua/diff_deepcopy.sh` + `diff_deepcopy.lua`: builds upstream's NATIVE `EEex.DeepCopy` from a local InfinityLoader checkout as a read-only oracle (extracted at run time, never stored) and compares our `EEex_Utility_DeepCopy` with it; a template for oracles of other native functions.
- `lua/diff_natives.sh` + `diff_natives.lua`: compiles upstream's bit-operation, `ToDecStr` and `SelectFromTables` natives from a local InfinityLoader checkout (x86-64 only, `-O2`, extracted at run time, never stored; not part of CI) together with our `src/lua_natives.cpp` and compares them on edge-case and random inputs (ADR-0011).
- `lua/diff_memory.sh` + `diff_memory.lua`: the same for the memory natives (buffer owned by the harness; the pointer-codec domain of ADR-0012 decision 2 is excluded; x86-64 only, not part of CI).
- `lua/diff_utility.lua`: differential test of `lua/EEex_Utility.lua` against an upstream checkout used as a read-only oracle (usage in its header; not part of CI; stores nothing of upstream).
- `lua/diff_cptrlist.lua`: the same for `EEex_Utility_IterateCPtrList` on random plain-table lists (also compares the ORDER of field reads and callback-side list edits; ADR-0014).
- `lua/diff_freecptrlist.lua`: the same for `EEex_Utility_FreeCPtrList` over a recording mock list and a recording `EEex_FreeUD` (ADR-0016).
- `lua/diff_sprite_selection.lua`: the same for the `EEex_Sprite` selection/portrait functions and the load-time deprecated names over logging stubs (result, order of reads, which globals are called; 131 runs; ADR-0019; not part of CI).
- `lua/diff_gamestate.lua`: the same for the `EEex_GameState` functions and the Lua-level `EEex_Variable` accessors over logging stubs (63 runs; the two named differences are excluded, ADR-0020; not part of CI).
- `lua/diff_key.lua`: the same for the `EEex_Key` functions over logging stubs (random scripts of key events, listeners that return true/false/nothing/raise, capture mode, queries; compares return values and the order and arguments of every listener and global call; 400 scripts; the deep-copy global is the one named difference, ADR-0022; not part of CI).
- `lua/diff_resource.lua`: the same for the 2DA functions over a logging stub `C2DArray` (every field read, native call, global call and iterator result; 1098 runs over three tables; `Load2DA` is excluded by design, ADR-0023 decision 3; a deliberately wrong stub must change results or the run fails; not part of CI).
- `lua/diff_resource_ids.lua`: the same for the IDS functions over a logging stub `CAIIdList` (418 runs over five lists; `LoadIDS` and negative ids on a list with the array are excluded by design, ADR-0024; a wrong stub must change results or the run fails; not part of CI).
- `lua/diff_area.lua`: the same for `EEex_Area_GetVisible` over a recording fake object graph (result, order of reads, error text; ADR-0015). It pins the Lua side only; offsets are covered by `tests/test_lua_area.cpp` and a device.
- `lua/diff_helpers.lua`: the same for the general-purpose helpers and the two support functions (`EEex_ErrorMessageHandler`, `EEex_Split`); upstream's `EEex_Assembly.lua` runs x86 set-up code when loaded, so only those two functions are cut out of it in memory at run time (usage in its header; not part of CI; stores nothing of upstream).
- `patch_apk.py`: user-facing and **stdlib-only** (must run in plain Termux). Errors are `PatchError`
  with a fix hint. Its ELF reader exists to verify patchelf's result without `readelf`.
  It also patches `SDLSurface.onTouch` in the DEX (two code units, found by structure, checksum + SHA-1 recomputed; ADR-0004): the
  synthetic-DEX tests are in `tests/test_patch_apk.py`; the real-APK tests skip when `../apk` is absent. Verify with `dexdump -d`/`-c`.
  Changing behaviour requires updating `docs/PATCHING.md` and `tests/test_patch_apk.py`.
- `eeex_install.py`: Termux orchestrator (adb pair/connect, pull APK, verified backup, patch via `patch_apk.build_parser()`, install,
  restore, resume after a failed install via the `COMPLETE` backup marker, `--vanilla-apk` for hand-patched games). **Invariant: nothing is uninstalled before every backup is SHA-256 verified and the user typed the package name.**
  Stdlib-only; libraries via `urllib`; the PATCHING.md bootstrap uses `curl` (`gh release download` asked for a login in Termux); `--tag TAG|latest`, default = the script's own release. Shipped in releases with `VERSION`. Tests: `tests/test_eeex_install.py` (scripted fake adb).
- `games.json`: supported builds; hashes/package names/version codes come from analysed APKs. Add a
  build only after analysing the real APK (never copy values from memory).
- `loader_pin.py` + `loader.lock.json`: pin (tag + full commit SHA) of the InfinityLoader-Android source that the EEex
  release builds and bundles. `pin` resolves a tag to its commit, `verify` is the release gate (pinned, tag not moved),
  `abi` compares the vendored C ABI header with the loader's (also done by `pin`/`verify`), `check` is a CI step. The lock is `pending` until pinned; the release workflow refuses to publish while pending.
  Output hashes cannot be pinned: builds embed absolute paths, so the same commit differs per machine.
  `latest` (read-only) reports whether the loader repository has a newer release than the pin (stable tags only unless the pin is a pre-release; SemVer precedence from `release.py`, which therefore must stay importable next to it: never run the script with `python3 -I`).
  Tests: `tests/test_loader_pin.py` (no network).
- `extract_api.py` / `check_api.py`: registry generation and validation (see `api/CLAUDE.md`).
- `release.py`, `commitlint.py`: identical copies of the InfinityLoader-Android tools; keep both repos in
  sync. `build_android.sh`, `verify_android_lib.sh`: 4-ABI build + structural checks.
- Python must pass `ruff` (`ruff.toml`), shell must pass `shellcheck`.
- `check_hk_version.sh`: CI guard that `hk.pkl`'s pinned schema equals the hk binary.
- `run_host_tests.sh`: builds and runs the engine-independent unit tests (`tests/`) with the host compiler.
