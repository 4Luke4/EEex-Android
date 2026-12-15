# ADR-0008: EEex_Utility iterator helpers and EEex_Utility_DeepCopy, implemented in embedded Lua

- **Status:** Accepted. Facts 1-5 are host tests and a differential test against upstream's code; fact 6 was **run on one device** (Xiaomi 2107113SG, Android 14, arm64, PST:EE 3.2.2.0 patched with the test key, 2026-12-15, probe on). Anything not covered is under *Pending*.
- **Date:** 2026-12-15
- **Deciders:** project maintainer
- **Relates to:** [ADR-0007](0007-lua-bridge.md) (the bridge and the policy update that allows reading upstream's code); ROADMAP Milestone 2 item 8; CONTRIBUTING §1.

## Context

ADR-0007 limited the first slice to one natively implemented, documented function. The maintainer then ruled that behaviour must be taken from upstream's **code** (comments can lie), which unblocks the rest of `EEex_Utility.lua`. This ADR covers the 39 iterator names (including aliases) plus `EEex_Utility_DeepCopy`: 40 registry names. They need no engine structure, so they are plain Lua, compiled into `libEEex.so` (`lua/EEex_Utility.lua`, embedded by `cmake/embed_lua.cmake`) and run in the engine's own Lua state right after the natives are registered.

## Method

1. Read upstream's `EEex_Utility.lua` at the registry's pinned commit (`a6d21abe44e2`), outside this repository.
2. Write the behaviour in our own words: `tests/lua/utility_spec.lua` is the executable specification, one check per observable behaviour.
3. Implement from that specification (`lua/EEex_Utility.lua`), without copying or paraphrasing upstream code or comments.
4. Verify against the code again with `tools/lua/diff_utility.lua`, a differential test that loads upstream's file as a read-only oracle (nothing of upstream is stored here) and compares results and the calls made to the inputs on random iterators.

## Decisions

1. **Protocol.** An iterator is finished when its **first** returned value is `nil` (`false` does not end it). A multi-value element is carried as a table and handed on with `table.unpack`, so trailing `nil`s of an element are lost, exactly as with a plain table of the values.
2. **Calling the globals.** Helpers that upstream builds from other helpers (`ChainIterators` from `ChainIteratorsTable`, `CollectIteratorValue` from `SelectIterator`) call them through the global name, so a mod that replaces the base function still affects the derived one.
3. **Deliberate differences from upstream (all supersets, no behaviour a mod can depend on):** calling a chained iterator (`ChainIteratorsTable`, `ChainIteratorGeneratorsTable`) again after it finished returns `nil` again; upstream raises "attempt to call upvalue 'curItr' (a nil value)" (confirmed by running upstream's code); everything else observable matched in the differential test.
4. **`EEex_Utility_AugmentIterator` and `EEex_Utility_AugmentItr` are not implemented, on purpose.** In upstream they sit inside a `--[[ ... --]]` block comment, i.e. they are dead code: calling them in real EEex raises "attempt to call a nil value". The registry extractor listed them anyway, and they also depend on the native `EEex_SelectFromTables`. They stay `unimplemented`.
5. **`EEex_Utility_DeepCopy`** is a one-line forwarder to the native `EEex.DeepCopy` in `EEex.dll`, whose source is **not** part of the upstream repository, so only its callers could be read: key lists, option values and style tables, i.e. plain data (`EEex_Key.lua`, `EEex_Keybinds.lua`, `EEex_Options.lua`). Our version copies tables recursively through values, shares everything that is not a table, preserves shared structure and cycles, does not copy keys, and gives the copy no metatable. Those four choices are **not verified against the native** (Pending); they were made because no caller can tell the difference.

## Verified facts

| # | Fact | Evidence |
| --- | --- | --- |
| 1 | The embedded chunks run in a Lua 5.2.4 state with the engine's library set (no `io`/`os`/`package`), add only `EEex_*` globals, and satisfy the executable specification (103 `check` calls, several inside loops, covering protocol edge cases, laziness, multi-value elements, `nil`/`false` handling, negative and zero `select` indexes, generators, aliases and compositions). | `nix develop -c tools/run_host_tests.sh` (`test_lua_utility`) |
| 2 | The specification has teeth: of 12 deliberately broken variants of `lua/EEex_Utility.lua` (for example `select` returning only the first value, an exclusive range bound, a `DeepCopy` without sharing, a generator called only once, a broken alias), 12 are caught; the first run had one survivor (`false` values in `CollectIteratorValue`), which led to one more check. | mutation run, local |
| 3 | **Differential test against upstream's code: 0 mismatches in 380,000 comparisons** (5 seeds x 4,000 random rounds x 19 comparisons), covering `TableIterator`, `ValuesIterator`, `RangeIterator` (bounds, steps, `startI`), the two chain helpers including generators that decline or supply several iterators, `SelectIterator` (index -3..4), `ApplyIterator`, `MutateIterator`, `FilterIterator`, `ProcessIteratorValues`, `CollectIteratorValues`, `CollectIteratorValue`, `MapIteratorValues`, and the order and number of calls made to the input iterators and generators. | `tools/lua/diff_utility.lua`, seeds 1-5 and 99 |
| 4 | **Reading comments alone would have been wrong in two places.** (a) `SelectIterator(i, it)` is documented as yielding "the i-th value"; the code returns the i-th value **and everything after it** (Lua's `select`). (b) The first draft of the generator chain called each generator once; the code, and the differential test that exposed this, show that **each generator is called repeatedly until it returns nil**, so one generator supplies a sequence of iterators. Both are now in the specification. | specification lines for `SelectIterator` and `ChainIteratorGeneratorsTable`; the failing differential run before the fix |
| 5 | The registry and the Lua file agree on names, parameter lists and aliases (40 names now `implemented`, 41 with `EEex_Utility_GetMicroseconds`; none `verified`). `AugmentIterator`/`AugmentItr` remain `unimplemented` (decision 4). | `python3 tools/check_api.py`; `tools/tests/test_api.py` (`LuaSourceRegistryTests`) |
| 6 | **On a device** the embedded chunk runs inside the engine's real Lua state, right after the natives are registered and before any engine start-up script: log `Lua bridge: ran 1 embedded Lua chunk(s)`; the probe's read-only computation `table.concat(CollectIteratorValue(1, FilterIterator(RangeIterator(1,9), odd)))` and a `DeepCopy` of `{a={b=7}}` returned `true:1,3,5,7,9;b=7;shared=false` at all three observation points (after `bootstrapLua()`, after `LuaInit()`, after the 150th frame); the game stayed alive and the phone was restored to its previous APK (SHA-256 verified). | `adb logcat -s EEex:V` (kept in `/home/drizzt/eeex-test/lua-bridge-2026-12-15/logcat-pst-utility.txt`); build of the same commit's `libEEex.so` |

## Pending

- **`verified`:** no real mod has called these functions yet; nothing is marked `verified`.
- **`EEex_Utility_DeepCopy` against the native:** metatables (upstream may copy or keep them), table-valued keys, userdata, the argument being a non-table, and recursion depth are unverified because the native's source is unavailable. If a mod depends on one of them, the symptom is a copy that differs from real EEex.
- The other `EEex_Utility_*` functions (`Switch`, `TryCatch`, `Split`, `Merge`, ...) and everything outside `EEex_Utility.lua`.
- The registry lists the two commented-out `Augment*` names as callable; `tools/extract_api.py` should skip block comments. Removing them from the registry is a contract change and is left to the maintainer.
- Other devices, the BG-family games, 32-bit ABIs (no hook backend), the probe-off configuration for these chunks (only the probe prints their result; without it the log line `ran 1 embedded Lua chunk(s)` is the only evidence).
