# ADR-0002: The `dialog.tlk` override tweak (first tweak, 2.7.3.2 builds)

- **Status:** Accepted for arm64-v8a 2.7.3.2. Static analysis, host unit tests and 4-ABI builds, plus device runs: the hook installs (BG:EE 2.7.3.2, logcat `dialog.tlk override installed`) and a modified `override/dialog.tlk` placed in the game's Data Folder (Options -> Data Folder, see below) is **loaded** on a real arm64 device with a 2.7.3.2 build. Other games, `dialogf.tlk` and other ABIs are still unconfirmed.
- **Date:** 2026-12-09
- **Deciders:** project maintainer
- **Relates to:** InfinityLoader-Android ADR-0002 (hook target), ADR-0003 (AArch64 backend), ADR-0004
  (client service table); this repo's ROADMAP Milestone 0 item 3.

## Context

PST:EE 3.2.x reads `home:/override/<LANG>/dialog.tlk` and falls back to `home:/override/dialog.tlk`;
the 2.7.3.2 builds do not. The tweak backports that lookup by hooking `CTlkTable::AddTlkFile`.

## Method (reproducible)

From InfinityLoader-Android, inside `nix develop`, with the APKs in the shared APK folder next to both repositories (`../apk`, or `--apk-dir` / `$GAME_APK_DIR`):

```sh
python3 -I tools/analyze_lib.py --abi arm64-v8a --game Gate_2.7 symbols --mangled "<regex>"
python3 -I tools/analyze_lib.py --abi arm64-v8a --game Gate_2.7 disasm --symbol "<demangled name>"
```

`--mangled` prints the raw names that `resolve_symbol` must be given.

## Verified facts

| # | Fact | Evidence |
| --- | --- | --- |
| 1 | The exact exported names are `_ZN9CTlkTable10AddTlkFileEiRK7CString`, `_ZN7CStringC1EPKc`, `_ZN7CStringD1Ev` and `_Z15dimmGetLanguagev` on all four ABIs of the 2.7.3.2 library. | `symbols --mangled` for arm64-v8a, armeabi-v7a, x86, x86_64 (Gate_2.7) |
| 2 | `luaSavedLocale` is an exported `OBJECT` in PST 3.2.2.0 (arm64) and absent from the 2.7.3.2 library (arm64). It is the variable PST's own override reads, so its presence marks "feature already native". | `symbols --mangled "luaSavedLocale"` on `Planescape` and `Gate_2.7` |
| 3 | `AddTlkFile` returns 1 on success and 0 on failure (`mov w0,#1` / `mov w0,wzr`), takes `this` in x0, the slot in w1 and `CString const&` in x2. | `disasm` of `CTlkTable::AddTlkFile(int, CString const&)` (arm64, Gate_2.7) |
| 4 | A `CString` is one pointer to the characters: `AddTlkFile` loads `[x2]` and passes it as the `const char*` of `CFileView::Open`; `CString::CString(char const*)` stores the data pointer at `[x0]`; `~CString` releases through a reference count. | `disasm` of `AddTlkFile`, `CString::CString(char const*)`, `CString::~CString()` |
| 5 | `AddTlkFile` itself does not store the path: it passes it to `CFileView::Open` and keeps only the `CFileView`. On failure it destroys and frees the view; for slot 1 it first aliases slot 1 to slot 0. | same `disasm` |
| 6 | `CFileView::Open` (172 bytes, exported) is a thin wrapper that calls a helper with the path and the view; it stores only the returned mapping and integers in the view. | `disasm --symbol "CFileView::Open(char const*)"` |
| 7 | `dimmGetLanguage()` returns the address of a global buffer (`adrp`/`add`/`ret`), i.e. a `char*` usable directly. | `disasm --symbol "dimmGetLanguage()"` |

## Decision

1. Hook `AddTlkFile`; for a request starting with `install:/` (case-insensitive) try, via the *original*
   function, `home:/override/<LANG>/<rest>`, `home:/override/<rest>`, then the unchanged request.
   The original's `"TLK "` validation makes a corrupt override fall through (no crash).
2. `<LANG>` is the string at `dimmGetLanguage()` **read at call time**, and is used only if it is a
   single plain path component (non-empty, no `/`, `\`, `..`). Its value on a device is **pending**.
3. **Game gate:** the hook is installed only if `luaSavedLocale` cannot be resolved in `libBaldursGate.so`
   (status NotFound). If it resolves, the engine already has the feature (PST) and nothing is hooked; any
   other lookup error also leaves the game vanilla. This is derived from fact 2, not from a game list.
4. **AArch64 only.** Other ABIs report `Unsupported` and run vanilla: their prologues and `CString`
   layout were not analysed, and the loader's other backends return NotImplemented (ADR-0003).
5. All lookups happen before any code is changed; a missing symbol leaves the game untouched.
6. The `CString` of a *successful* override path is intentionally never destroyed (fact 6 does not prove
   the helper behind `Open` keeps no reference to the path): at most two small allocations per `LoadDialogFiles` run (whether it can run more than once, e.g. on a language change, is **unverified**).
   Failed attempts are destroyed (the engine already freed their `CFileView`).
7. The replacement writes no heap memory of its own: candidates live in fixed 512-byte buffers and a
   result that would not fit is rejected, never truncated.

## Known gaps

- The replacement's control flow (try order, first success wins, destructor only on failures, original
  called last with the unchanged path) has no automated test yet; it needs fake engine function pointers
  behind a seam. Follow-up (ROADMAP). The gate and path logic it relies on are tested.
- If `libBaldursGate.so` cannot be found while loading, the first log line says so (the hook target is
  resolved before the gate probe, because NotFound is ambiguous between a missing module and a missing symbol).

## Verified on a device

Procedure (Beamdog's own mechanism for replacing the text, which this tweak makes effective on 2.7.3.2):
start menu -> **Options -> Data Folder** -> **Select Folder** (the folder used for future exports/imports),
put the modified file there as `override/dialog.tlk`, press **Reload** (the game quits and restarts). After
the reload the new or edited strings are displayed. Result: works on one real arm64 Android device with a
2.7.3.2 build. Not recorded (so not claimed): device model, Android version, which of the four 2.7.3.2 games.

## Pending (needs a device)

- Value/format of the `dimmGetLanguage()` string (and so whether `override/<LANG>/dialog.tlk` is hit; the
  plain `override/dialog.tlk` fallback is what was exercised); the exact absolute path `home:/` maps to.
- That `install:/dialog.tlk` is requested only through `AddTlkFile` at the time we hook (the hook installs
  during library load, before `LoadDialogFiles` runs - unobserved).
- Interaction with the slot-1 alias (fact 5): a failed first candidate sets `slot1 = slot0`; a later
  success overwrites it and a final failure leaves what the original would have left. Reasoned, not run.
- Whether the loader's module lookup works while `libBaldursGate.so` is still loading (loader ADR-0004).
- Behaviour on 32-bit and x86 ABIs (not implemented).
