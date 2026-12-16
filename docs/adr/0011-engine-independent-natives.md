# ADR-0011: the engine-independent native functions (bit operations, `ToDecStr`, `SelectFromTables`, `Print`, `GetMicroseconds`)

- **Status:** Accepted. Facts 1-7 are static analysis, host tests and a differential test against upstream's compiled functions. Fact 10 was **run on one device** (Xiaomi, PST:EE 3.2.2.0); see *Pending* for what is still open.
- **Date:** 2026-12-16
- **Deciders:** project maintainer
- **Relates to:** [ADR-0007](0007-lua-bridge.md) (bridge), [ADR-0009](0009-native-surface-inventory.md) (inventory, "Pending"); ROADMAP Milestone 2 item 10; CONTRIBUTING §1.

## Context

ADR-0009 listed natives that upstream defines in C++ (InfinityLoader, `infinity_loader_dll.cpp`) and that need no engine structure. This ADR covers the nine registry names among them that are `called-only` in the registry: `EEex_BAnd`, `EEex_BOr`, `EEex_BNot`, `EEex_LShift`, `EEex_RShift`, `EEex_ToDecStr`, `EEex_SelectFromTables`, `EEex_Print` and `EEex_GetMicroseconds`. They are implemented in C++ in `src/lua_natives.cpp`, with the number rules in `src/lua_arith.h`. arm64 only (the bridge itself is arm64 only).

## Method

As in ADR-0008/0010: upstream's **code** was read (never its comments) and the behaviour written down in our own words (`tests/test_lua_natives.cpp` states every case with a hand-written expected value); the implementation is independent. Then upstream's functions were compiled from a local checkout at run time and compared with ours (`tools/lua/diff_natives.sh`; nothing of upstream is stored).

## What upstream does (read from its code)

- The five bit operations read their arguments with `lua_tointeger` (a Lua number converted by a C cast to a 64-bit integer), operate on them as **unsigned 64-bit** values and push the result with `lua_pushinteger` (which, in Lua 5.2, converts back to a double).
- `ToDecStr` formats that integer as signed decimal.
- `SelectFromTables(start, length, table, ...)`: arguments come in triples; for each, `length == -1` returns `table[start...]` up to (excluding) the first `nil`, otherwise exactly `length` raw reads. `start` and `length` must fit an `int` (an error otherwise). Upstream's check of the length's *type* tests the start twice by mistake, so a non-number length is read as 0; this is kept (decision 3).
- `Print` hands the string to the loader's log; callers (for example upstream's debug tracing) end their text with their own newline.
- `GetMicroseconds` returns the microseconds since the **loader's** initialization.

## Decisions

1. **The conversion from a Lua number to a 64-bit integer is spelled out, not inherited from the CPU.** In C, converting a double that does not fit (NaN, infinities, `|x| >= 2^63`) and shifting by 64 or more are undefined. Upstream's results come from x86-64 (`cvttsd2si`: every non-fitting value becomes `-2^63`; shifts use the low 6 bits of the count). The Arm architecture defines the same conversion differently (saturation, NaN to 0), so a plain cast would make a phone answer differently from a PC. `lua_arith.h` therefore implements the x86-64 results explicitly (`to_int64`, shift counts `& 63`), so the behaviour is identical on every CPU. This matters in practice: a tagged heap pointer such as `0xb40000755b9b9e00` (ADR-0007) is above `2^63`. Consequence: the bridge needs only `lua_tonumberx` and `lua_pushnumber` (types already proven, loader ADR-0010), never `lua_Integer`.
2. **Mirror upstream's precision** (maintainer decision): results go through a double, so values beyond `2^53` are rounded exactly as in upstream's Lua 5.2 builds.
3. **`SelectFromTables` deliberate differences** (each makes a crash or undefined result into a Lua error, so it is a superset): (a) every value is preceded by `lua_checkstack`; upstream never grows the stack, so more than about 20 values overrun it; past the stack limit (about 1,000,000 slots) the call raises an error; (b) a length below `-1` raises an error (upstream returns a negative count, undefined); (c) the type-check mistake above is kept on purpose.
4. **`EEex_Print` writes to the Android log** (tag `EEex`, priority INFO) and **nothing else**. The requested echo into the game's message area (`Infinity_DisplayString`) is **not implemented**, because it is unsafe to call at will (fact 8). A non-string, non-number argument raises an error (upstream would hand a null pointer on). `EEex_PrintErr` is not provided: it is not in the registry (decision 6).
5. **`EEex_GetMicroseconds` is the same function as `EEex_Utility_GetMicroseconds`**, but not an exact alias: its origin is the start of this module's initialization, a few milliseconds after the loader's. Mods use differences of readings (upstream's stutter detector does), which are unaffected; no loader API exposes the loader's own start.
6. **Names outside the registry are not added.** Upstream also exports `EEex_ToDecimalString` (the long name of `ToDecStr`) and `EEex_PrintErr`; neither is in `api/eeex_api.json`, and extending the registry is the open question 1 of ADR-0009. They stay unimplemented until that is decided.

## Verified facts

| # | Fact | Evidence |
| --- | --- | --- |
| 1 | The engine exports every Lua function the new natives use, in all five APKs in `apk/` (arm64): BG, BG2, IWD, SoD 2.7.3.2 and PST:EE 3.2.2.0 (the resolver fails as a whole when one name is missing, so this had to be checked everywhere): `lua_tonumberx`, `lua_pushstring`, `lua_type`, `lua_rawgeti`, `lua_checkstack`, `luaL_error` (plus the ones already used). | `analyze_lib.py symbols` on each APK (7 of 7 names found in each) |
| 2 | The new natives satisfy the executable specification against a real Lua 5.2.4 (69 new `CHECK` lines: edge values, shift counts, non-number arguments, empty and nil-holed tables, errors, 20,000-element and past-the-limit results). | `nix develop -c tools/run_host_tests.sh` |
| 3 | **Differential test against upstream's compiled functions (x86-64, `-O2`): 0 mismatches in 140,000 comparisons per seed** (seeds 1-3), covering NaN, infinities, `±2^63`, `2^64`, `2^70`, shift counts from -100 to 300, non-number operands, and random `SelectFromTables` calls including argument-count and type errors. | `tools/lua/diff_natives.sh <InfinityLoader checkout>` |
| 4 | The differential test has teeth: with the out-of-range result changed to 0 it reported 13,018 mismatches, with the shift mask changed to 5 bits 9,151. | local mutation run |
| 5 | The registry and the sources agree: 9 more names `implemented` (72 of 696 public, none `verified`); the LuaCATS declarations are accepted by the Lua Language Server (ad hoc run, no problems). | `python3 tools/check_api.py`; `tools/tests/test_api.py` |
| 6 | The library builds with `-Werror` for all four ABIs. | `tools/build_android.sh` |
| 7 | Upstream's `Print(str)` is a macro for `FilePrint(stdout, str)`: the text is written **literally** (not used as a format string) and **no newline is added** (its own callers write `\n`). A null `str` (`EEex_Print(nil)`) is passed on to the loader's file writer unchecked, which cannot be shown to be safe; our error for a non-string is therefore a superset. `PrintErr` is the same function on `stderr`. | `infinity_loader_common_types.h` (`Print`, `PrintErr` macros), `infinity_loader_common.cpp` (`FilePrint`), upstream call sites |
| 8 | **`Infinity_DisplayString` is unsafe to call blindly.** In PST:EE 3.2.2.0 arm64 it is registered by `uiLoadFunctions()` and implemented as: `lua_tolstring(L, -1)` without a type check, then `CScreenWorld::DisplayText` on the pointer stored at offset `0x1178` of the object `g_pBaldurChitin` points to, with no null check. A call before that screen exists (boot, main menu) would crash, and `pcall` cannot catch a crash. | `analyze_lib.py xrefs --string Infinity_DisplayString` and `disasm` (one build only; other builds not compared) |
| 9 | **The engine's Lua raises errors with `longjmp`**, not a C++ exception: `lua_error` leads to the engine's `luaD_throw`, which calls `longjmp` (after trying the panic handler, then `abort`). `luaL_error` in our natives therefore unwinds through libEEex frames as it does in the host tests (stock Lua built as C); the natives hold no objects that need destructors, and bionic's `longjmp` runs no unwinders. Static analysis of PST:EE 3.2.2.0; the unwinding was then observed on a device (fact 10). | `analyze_lib.py disasm` of `lua_error` and the routine it reaches |
| 10 | **On a device** (Xiaomi 2107113SG, Android 14, arm64; PST:EE 3.2.2.0 patched with the test key; 2026-12-16) the bridge registered all 10 natives (`registered 10 native function(s)`) and the opt-in probe called each one in the engine's real Lua state at all three observation points, with the expected results: `EEex_BAnd(0xFF0,0x0FF)`=240, `BOr(0xF0,0x0F)`=255, `BNot(0)`=-1, `LShift(1,10)`=1024, `RShift(-1,63)`=1, `ToDecStr(-12345)`="-12345", `SelectFromTables(2,2,{10,20,30})`=20/30, `LShift(1,64)`=1, `BOr(2^63,0)==-2^63` true (the x86-64 rule holds on the Arm phone, fact 1 of decision 1), `GetMicroseconds()>=0`. `pcall(EEex_SelectFromTables, 1, 2)` returned `false` with the message `Expected number of args to be a multiple of 3 (got 2)`, so a Lua error raised by a native unwinds cleanly through the engine's protected call (fact 9 confirmed). `EEex_Print` appeared in logcat as `I/EEex: EEex-native-print-probe`. The game stayed alive; the phone was restored to its previous APK (SHA-256 `681dcb34...` verified) and the probe property cleared. | `adb logcat -v time -s EEex:V` (kept in `/home/drizzt/eeex-test/natives-2026-12-16/`); build of this branch's `libEEex.so` (SHA-256 `395ed19c...`) with loader alpha.4 |

## Pending

- **One device, one game.** The natives ran on one phone with PST:EE only (fact 10); BG, BG2, IWD, SoD and other devices were not run. Nothing is marked `verified` (no real mod has called them).
- **In-game echo of `EEex_Print`:** needs a safe signal that the world screen exists (fact 8) before it is added; the offset is build-specific and must not be hard-coded.
- The Arm conversion behaviour in decision 1 is stated from the architecture's definition; it was not observed on a device here.
- `EEex_ToDecimalString`, `EEex_PrintErr` and the remaining natives (memory, JIT, library primitives): ADR-0009.
