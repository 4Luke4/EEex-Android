# ADR-0010: the general-purpose EEex_Utility helpers (and two support functions), implemented in embedded Lua

- **Status:** Accepted. Facts 1-5 are host tests and differential tests against upstream's code. Fact 7 was **run on one device** (Xiaomi 2107113SG, Android 14, arm64, PST:EE 3.2.2.0 patched with the test key, 2026-12-16); everything else is host-side; see *Pending*.
- **Date:** 2026-12-16
- **Deciders:** project maintainer
- **Relates to:** [ADR-0008](0008-lua-utility-iterators.md) (method, iterator helpers); [ADR-0007](0007-lua-bridge.md); ROADMAP Milestone 2 item 8; CONTRIBUTING §1.

## Context

ADR-0008 left "the rest of `EEex_Utility`" open. This ADR covers **22 registry names**: the 20 remaining engine-independent `EEex_Utility_*` functions, plus two functions that upstream keeps in its x86 assembly file but that are plain Lua and that the first group calls by their global names: `EEex_ErrorMessageHandler` and `EEex_Split`. They need no engine structure, so they are Lua, embedded like the others (`lua/EEex_Utility.lua`; the two support functions in `lua/EEex_Support.lua`).

Not covered, and still `unimplemented`: `EEex_Utility_IterateCPtrList` and `EEex_Utility_FreeCPtrList` (they read engine list structures and call the native `EEex_FreeUD`), and the two dead `Augment*` names (ADR-0008 decision 4).

## Method

The same as ADR-0008: read upstream's **code** at the registry's pinned commit (`a6d21abe44e2`) outside this repository; write the behaviour in our own words (`tests/lua/utility_spec.lua`, which also states the sorting rules in plain language); implement from that; then compare with upstream's code on random inputs (`tools/lua/diff_helpers.lua`). Nothing of upstream is stored: its `EEex_Utility.lua` is loaded as a read-only oracle, and the two functions needed from its `EEex_Assembly.lua` (which runs x86 set-up code when loaded) are cut out of the file in memory.

## Decisions

1. **Which global is called is observable.** Mods replace globals, so each helper calls exactly the globals upstream's code calls, looked up at call time and never cached in a local. The pairs, each pinned by the specification and by the differential test (a replacement is installed and both implementations must react identically):

   | Helper | Calls the global |
   | --- | --- |
   | `TryCatch` | `EEex_ErrorMessageHandler`, `xpcall` |
   | `TryFinally`, `TryIgnore` | `EEex_Utility_TryCatch` (not the handler directly) |
   | `TryIgnore` | `print` |
   | `Eval` | `load`, `xpcall`, `EEex_ErrorMessageHandler`, `print` |
   | `Split` | `EEex_Split` |
   | `RemoveValue` | `EEex_Utility_Find` |
   | `IterateMapAsSorted` | `EEex_Utility_MapToSortedTable` |
   | `AlphanumericSortTable` | `EEex_Utility_AlphanumericCompare` |
   | `AlphanumericCompare` | `tostring` |
   | `CallSuper` | `getmetatable` |

2. **Result shapes are kept exactly.** `TryCatch` returns a plain constructor table (`{ ok, ... }`, no `n` field); `TryFinally`/`TryIgnore` unpack it with `table.unpack(result)`, so a result list with holes is measured with `#` as in any constructor-built table. `Switch`, `RemoveValue` and `IterateMapAsSorted` return nothing; `Merge` flattens one level; `GetOrCreateTable` stores the new table only after `fillFunc` ran; `CallSuper` does not pass the object. `ipairs` (honours `__ipairs`) and `pairs` (honours `__pairs`) are used where upstream uses them.
3. **`AlphanumericCompare`** (the highest clean-room risk, because upstream's version is a compact key encoder). The rules were written in words first (specification, rules 1-6). Our version cuts the text into tokens (number, fraction after a decimal point, single other character) with an explicit scan and writes one key piece per token; the first draft followed upstream's step structure too closely and was rewritten this way. The key BYTES are the same as upstream's on purpose: the final comparison is a plain string `<`, so any other byte layout could order some texts differently, and sorted lists in existing mods depend on that order; the format is therefore fixed by observable behaviour, not a free design choice (the maintainer may still want to review this judgment call). The differential test, including number-heavy, fraction-heavy and NUL-heavy strings and digit runs that straddle the 3-digit length prefix, found no difference. Properties worth knowing: the comparison ends in Lua's `<` on two strings, which uses the C library's `strcoll`; a host run under the C locale proves the same order under the engine's locale only if that locale is bytewise too, which fact 7 confirmed on one device (`'a' < 'B'` false, `'Z' < 'a'` true). Digit runs of 1000 or more digits overflow the 3-digit prefix, as upstream's do (same behaviour on purpose; compared directly with runs of 99, 100, 999, 1000 and 1001 digits).
4. **Deliberate difference: `EEex_Split` with a separator that matches the empty string.** Upstream's loop never advances in that case (`""`, or a pattern such as `"%s*"` at a position where it matches nothing) and never returns, which freezes the game. Ours raises "EEex_Split: the separator matches an empty string". Every input that terminates upstream behaves identically. This is a superset: no mod can depend on a call that never returns. It is checked on our side only (the oracle would hang).
5. **Error texts are not part of the contract** except where a mod can read them: tracebacks, positions and variable names differ by construction. The differential test normalises them (and compares the non-traceback part, and the exact text of `Eval`'s compile errors, which come from `load`). A non-string error value (a table, `nil`) passes through the handler unchanged; a number is turned into text with a traceback by `debug.traceback`, the same as upstream.
6. **No new runtime dependency.** The functions use only `print`, `xpcall`, `load`, `error`, `select`, `ipairs`, `pairs`, `getmetatable`, `tostring`, `type` and the `string`, `table`, `debug` libraries, all confirmed in the engine's state (InfinityLoader-Android ADR-0009 fact 2: base library; ADR-0008: `string`, `table`, `debug`).

## Verified facts

| # | Fact | Evidence |
| --- | --- | --- |
| 1 | The embedded chunks (now two) run in a Lua 5.2.4 state with the engine's library set and satisfy the executable specification (202 `check` calls in `tests/lua/utility_spec.lua`, 130 of them new: they cover the 22 names, including every global listed in decision 1) and add only `EEex_*` globals. | `nix develop -c tools/run_host_tests.sh` (`test_lua_utility`) |
| 2 | **Differential test against upstream's code: 0 mismatches in 582,504 comparisons** (seeds 1-5 and 99, 4,000 rounds each), covering every one of the 22 names, results, printed lines, calls made to caller-supplied functions (call order, argument counts), `__index`/`__newindex`/`__pairs`/`__ipairs`/`__metatable` cases, holes and `nil`/`false` values, and 20 global-replacement probes (replacing a global in one sandbox and running a helper in both). | `tools/lua/diff_helpers.lua <upstream EEex_scripts> <seed> 4000` (upstream commit `a6d21abe44e2`) |
| 3 | The differential test has teeth. Of 13 deliberately broken variants (for example `Default` using `not value`, a length prefix of two digits instead of three, zeros dropped from a fraction, a forgotten held decimal point, an inverted comparison, `error(message)` without level 0, a default comparator in `MapToSortedTable`, a changed `Merge` precedence, a `GetOrCreateTable` that does not call `fillFunc`, two `Split` empty-piece mistakes, `IterateMapAsSorted` bypassing the global), 10 were caught at once. Three survived the first generators (`Default` with `false`, the two-digit prefix, zeros in fractions) and led to targeted generators (`false` candidates; digit runs of 8-11 and 98-101 digits; two fractions on one integer part), after which all three are caught. Two more variants are equivalent mutants (`CallSuper` with `or {}`; a pattern `find` for a literal separator) and cannot be caught. | local mutation run |
| 4 | **The executable specification has teeth** (the specification, not only the differential test, is what CI runs). Of 23 deliberately broken variants run through `tools/run_host_tests.sh` (an inverted comparison, `Default` using `not value`, a changed fraction rule, a skipped `fillFunc`, a bypassed global, a changed `Merge` precedence, `Split` empty-piece mistakes, a handler that no longer detects an existing traceback, ...), 20 were caught at once. Three survived (a length prefix of two digits, `error(message)` without level 0, and `Merge` keeping the first value of a clash) and led to three more checks (a 99-digit against a 100-digit number, an exact `^fail` message, and a clash between array-held sources); all three are caught now. | local mutation run through the host test |
| 5 | The registry and the Lua files agree on names and parameter lists: 22 more names are `implemented` (63 of 696 public names; none `verified`). | `python3 tools/check_api.py`; `tools/tests/test_api.py` |
| 6 | The LuaCATS annotations of the new functions are accepted by the Lua Language Server (`lua-language-server --check`, run ad hoc, "no problems found"). | local run |
| 7 | **On a device** the two embedded chunks run in the engine's real Lua state: log `Lua bridge: ran 2 embedded Lua chunk(s)`; the probe's read-only computation (`AlphanumericCompare('item2','item10')`, `EEex_Split('a,b,,c', ',')`, a failing `EEex_Utility_TryCatch`) returned `helpers=true:true;split=a|b|c;caught=false` at all three observation points (after `bootstrapLua()`, after `LuaInit()`, after the 150th frame). **`print` output is visible**: the engine's `print` writes to logcat, tag `SDL/APP`, prefix `LPRINT: ` (the probe printed `EEex-print-probe` once per observation point), so the messages of `TryIgnore` and `Eval` can be read there. **The string collation is bytewise (C locale)**: `'a' < 'B'` was false and `'Z' < 'a'` true, so `AlphanumericCompare` orders like the host test did. The game stayed alive; the phone was restored to its previous APK (SHA-256 `681dcb34...` verified) and the probe property cleared. | `adb logcat -v time -s EEex:V` and `adb logcat -d \| grep LPRINT` (kept in `/home/drizzt/eeex-test/utility-helpers-2026-12-16/`); build of this branch's `libEEex.so` (SHA-256 `2fbb5508...`) with loader alpha.4 |

## Pending

- **Other devices and games** (BG, BG2, IWD, SoD; other phones) were not run; the 32-bit ABIs have no hook backend yet.
- **`verified`:** no real mod has called these functions yet; nothing is marked `verified`.
- `IterateCPtrList` and `FreeCPtrList` need engine structure layouts (ROADMAP item 9); `EEex_Utility_*` natives outside this list are tracked in ADR-0009.
