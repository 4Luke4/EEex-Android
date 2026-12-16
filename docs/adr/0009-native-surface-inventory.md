# ADR-0009: The EEex compatibility surface that the registry does not describe

- **Status:** Accepted. Every fact is **static analysis** of two local upstream checkouts (EEex `a6d21abe44e2`, InfinityLoader `817925caab3e`) with `tools/native_surface.py`; nothing was run. Whether to extend the registry is **open** (see *Decision*).
- **Date:** 2026-12-15
- **Deciders:** project maintainer
- **Relates to:** [ADR-0007](0007-lua-bridge.md) and [ADR-0008](0008-lua-utility-iterators.md) and [ADR-0010](0010-lua-utility-helpers.md); ROADMAP Milestone 2 items 7-11; CONTRIBUTING §1.

## Context

The brief is that existing WeiDU mods keep working, and `api/eeex_api.json` is the contract for that. It is generated from the **Lua files** of upstream EEex (names and parameter lists). While reading the native code of `EEex_Utility_DeepCopy` and `EEex_Utility_GetMicroseconds` (the maintainer had cloned the InfinityLoader repository, where EEex's C++ lives) it became clear that a mod can depend on more than those Lua names. This ADR counts what else there is, so that the open work is measured, not guessed.

## Method (reproducible)

```sh
nix develop -c python3 tools/native_surface.py --eeex /path/to/EEex --infinityloader /path/to/InfinityLoader [--json]
```

It prints names and counts only. A *definition* is one of: `exposeToLua(L, prefixed("Name"), fn)` anywhere in the InfinityLoader tree (publishes the Lua global `EEex_Name`); `tolua_function(L, "Name", &tolua_function_EEex_Name)` in a generated `EEexLua_generated.cpp` (the `EEex` module, `EEex.Name(...)`); an `EEex_*` word in `EEex/patch/*.IDS` (a script keyword). The tool has unit tests on a synthetic tree (`tools/tests/test_native_surface.py`). The first version of this inventory looked only in `InfinityLoaderDLL/` and missed 22 natives that live in `LuaBindingsCore/`; the numbers below use the whole tree.

## Verified facts

| # | Fact | Evidence |
| --- | --- | --- |
| 1 | The registry has 1,053 names; **0 of them start with `EEex.`** (the module functions). 88 are `called-only` (Lua calls them, upstream Lua does not define them). | `native_surface.py` (`registry_names`, `registry_names_starting_with_EEex_dot`) |
| 2 | **92 native `EEex_*` functions** are published to Lua: 70 by `InfinityLoaderDLL/`, 22 by `LuaBindingsCore/` (the userdata helpers, e.g. `EEex_NewUD`, `EEex_PtrToUD`). **26 of the 92 are not in the registry at all** (mostly alternative spellings, such as `EEex_NewUserData` next to `EEex_NewUD`, plus `EEex_JIT`, `EEex_LoadLibrary`, `EEex_Write64`, ...). | `native_eeex_functions`, `native_eeex_functions_by_directory`, `native_eeex_functions_not_in_registry` |
| 3 | The 88 `called-only` names are: **66 native** (fact 2), **17 script keywords** (they occur in `patch/ACTION.IDS`, `TRIGGER.IDS`, `OBJECT.IDS`: game-script actions, triggers and objects, not Lua functions), **3 that occur only in Lua comments** (so the extractor listed names that no code calls), and **2 unresolved** (`EEex_Sprite_Hook_CheckBlockWeaponHit`, `EEex_Sprite_Hook_ReadExtraEffectListUnmarshal`, which appear only in patch documentation tables). | `called_only_classes`, `called_only_unresolved` |
| 4 | The `EEex` **module** (tolua): **37 functions** are bound in each of the two EEex builds (`EEex-v2.6.6.0`, `EEex-v2.7.3.0`), and upstream's own Lua calls **32 distinct** ones (`DeepCopy` 13 times, then `RegisterSlicedRect`, `DrawSlicedRect`, `GetINIString`, `MatchObject`, `SetVSyncEnabled`, `GetMicroseconds`, ...). Every function the Lua calls is bound. Upstream's deprecation note for `EEex_Utility_DeepCopy` tells mod authors to call `EEex.DeepCopy`, so mods that follow it call a name this project does not provide. | `module_functions_called_by_upstream_lua`, `tolua_trees` |
| 5 | **This InfinityLoader checkout has no `EEex` module build for PST:EE.** `LuaBindings-PSTEE` registers `tolua_module(L, NULL, 0)` and has 0 module functions (194 `tolua_usertype` registrations); only the `LuaBindings-*` trees (engine structure bindings: 2,339 / 2,297 usertypes for the 2.6.6.0 / 2.7.3.0 builds) exist beside it. The EEex builds in the checkout are 2.6.6.0 and 2.7.3.0 only. | `tolua_trees` (`LuaBindings-PSTEE`: `module_functions` 0) |
| 6 | The script keyword set is small (18 `EEex_*` words in the three IDS patches) but it is a **third contract**: game scripts (BCS) use these actions, triggers and objects. The IDS entries themselves are game data (patched in by WeiDU); what implements them is engine code, which was not analysed here. | `ids_keywords`; `EEex/patch/*.IDS` |
| 7 | Many natives are Windows memory, JIT and library primitives (`EEex_Malloc`, `Read*`/`Write*`, `Memcpy`, `JIT`, `LoadLibrary`, `RtlAddFunctionTable`, ...). Lua 5.2 numbers are doubles, and the engine's own Lua state pointer logged in ADR-0007 is `0xb40000755b9b9e00` (a tag in the top byte): such a value cannot be held exactly by a double. This is an observation that makes an Android design necessary before these are implemented; it is not a design. | ADR-0007 fact 4 (log); the ABI facts in InfinityLoader-Android ADR-0010 |

## Decision

Nothing is decided here; the numbers are the input for two questions that belong to the maintainer:

1. **Should the extractor and the registry grow to the native surface?** (module functions `EEex.*`, the 26 missing native `EEex_*` names, and the script keywords as their own category), and should `tools/extract_api.py` stop listing names that occur only in comments (fact 3, and the commented-out `EEex_Utility_AugmentIterator`/`AugmentItr`, [ADR-0008](0008-lua-utility-iterators.md))? This is an additive change to the contract.
2. **Should EEex-Android provide the `EEex` global table**, starting with `EEex.DeepCopy` and `EEex.GetMicroseconds` (both already implemented under their `EEex_Utility_*` names)? Without it a mod that follows upstream's own advice fails. This checkout has no such table for PST (fact 5), so for PST the question is whether the project wants to go beyond what the checkout shows.

Until then the registry stays as it is.

## Pending

- (Done in [ADR-0012](0012-engine-memory-natives.md): the memory natives and the pointer design that fact 7 asked for. JIT, library and code-page natives remain open.)
- Which of the 92 natives are used by real mods (the list is a lower bound for what mods may call).
- (Done in [ADR-0011](0011-engine-independent-natives.md) for `EEex_BAnd`, `BOr`, `BNot`, `LShift`, `RShift`, `ToDecStr`, `Print`, `SelectFromTables` and `GetMicroseconds`; `ToDecimalString` and `PrintErr` wait for question 1.) Which natives have an engine-independent meaning that can be implemented now (bit operations, string helpers: for example `EEex_BAnd`, `EEex_BOr`, `EEex_BNot`, `EEex_LShift`, `EEex_RShift`, `EEex_ToDecimalString`, `EEex_Print`, `EEex_PrintErr`, `EEex_SelectFromTables`, and `EEex_GetMicroseconds`, whose origin is the loader's initialization and not EEex's). Their behaviour must be read from the C++ (CONTRIBUTING §1) before implementing.
- The two unresolved hook names, and the userdata types and fields of the engine (ROADMAP item 9).
- BG, BG2, IWD and SoD builds other than the two EEex trees (2.6.6.0, 2.7.3.0) were not compared with the 2.7.3.2 Android builds.
