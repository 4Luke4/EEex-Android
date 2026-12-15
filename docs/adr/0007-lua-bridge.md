# ADR-0007: The Lua bridge - native EEex functions registered in the engine's own Lua state

- **Status:** Accepted. Facts 1-3 are host tests against a real Lua 5.2.4; facts 4-9 were **run on one device** (Xiaomi 2107113SG, Android 14, arm64, PST:EE 3.2.2.0 patched with the test key, 2026-12-15): facts 4-8 with the opt-in probe on (`debug.eeex.lua_probe=1`), fact 9 with it off (what users get). The phone was returned to the APK it had before (SHA-256 verified) and the logs are kept in `/home/drizzt/eeex-test/lua-bridge-2026-12-15/` (outside the repository). BG, BG2, IWD, SoD, other devices and the 32-bit ABIs were not run. Anything not covered is under *Pending*.
- **Date:** 2026-12-15
- **Deciders:** project maintainer
- **Relates to:** [ADR-0005](0005-lua-state-probe.md) (when the state is created); InfinityLoader-Android [ADR-0008](https://github.com/4Luke4/InfinityLoader-Android/blob/main/docs/adr/0008-engine-embedded-lua.md) (Lua 5.2.4 and its exported API) and [ADR-0010](https://github.com/4Luke4/InfinityLoader-Android/blob/main/docs/adr/0010-lua-number-types-and-hook-collision.md) (number types, hook collision); ROADMAP Milestone 2 items 7-8. ADR-0010 lives in the loader repository: merge InfinityLoader-Android#21 first or the links to it do not resolve yet.

## Context

Mods call EEex through Lua globals such as `EEex_Utility_GetMicroseconds()`. The engine embeds its own Lua 5.2.4 and exports its C API, so the natural bridge is to register EEex's native functions in **the engine's** Lua state rather than to ship a second VM (a second VM could not run the engine's scripts or share its globals). Three questions had to be answered before writing it: when the state exists (ADR-0005), what the engine's numeric C types are (loader ADR-0010), and what two consumers of `bootstrapLua()` do to each other (loader ADR-0010 fact 6).

## Decision

1. **One hook, many subscribers.** `src/lua_hooks.cpp` installs the only hook on `bootstrapLua()`. After the engine's function returns it registers the natives (always first), then calls subscribers (the opt-in probe). The loader refuses a second hook on one function, so consumers inside libEEex share this one.
2. **The Lua C API is reached through a table of pointers** (`src/lua_api.h`). On a device the pointers are the engine's exports (resolved by name before any code is patched); in host tests they are a real Lua 5.2.4's. libEEex never links a Lua.
3. **Registration is protected and leaves no trace.** It runs inside `lua_pcallk`, so a Lua error becomes a logged status instead of a `longjmp` through the game, and the stack height is restored (checked and logged).
4. **Which functions may be native.** Only functions that upstream *documents* (`documented` in `api/eeex_api.json`) and that need no engine structure. Of the 40 functions and 25 aliases in upstream's `EEex_Utility.lua`, exactly two are documented: `EEex_Utility_GetMicroseconds` (implemented here) and `EEex_Utility_DeepCopy` (its upstream doc says only "deprecated, use `EEex.DeepCopy` instead", i.e. it specifies no behaviour, so it is **not** implemented: copy depth, metatable and cycle handling would be guessed). The others have no documented behaviour; implementing them needs a maintainer decision (ROADMAP item 8). The documentation text was read from a local checkout of upstream at the registry's pinned commit `a6d21abe44e2` (names, parameters and `@bubb_doc` comments only; no upstream code was copied or paraphrased).
5. **`EEex_Utility_GetMicroseconds`** returns the microseconds elapsed since "EEex's initialization" (upstream's wording). We take that to be the start of the module's `eeex_init`, measured with `CLOCK_MONOTONIC`: it never jumps with the wall clock but does not advance while the device is suspended. Upstream does not say which clock is meant; this is a recorded choice, not a claim about upstream.
6. **Failure policy.** A bridge that cannot install makes `eeex_init` return non-zero (the module must not claim Lua capability it lacks), but the dialog.tlk tweak and the input feature still install; the tweak's status is reported first.
7. The registry marks the function `implemented`, **not** `verified` (that needs a run against a real mod).

## Verified facts

| # | Fact | Evidence |
| --- | --- | --- |
| 1 | Against a genuine Lua 5.2.4 the registration succeeds, registers exactly the declared natives, leaves the Lua stack unchanged, and the function returns **one** number result that is non-negative, integral, monotonic over 100,000 calls and advances in real time (a 2 ms spin terminates). | `nix develop -c tools/run_host_tests.sh` (`test_lua_natives`); also checked by breaking the function (returning 0 results) and seeing 6 checks fail |
| 2 | A Lua error raised during registration (injected into `lua_setglobal`) is caught: `ok=false`, status != 0, the message names the failing global, nothing registered is miscounted, and the stack is restored. A null state or an incomplete table is refused without touching Lua. | `test_error_is_contained`, `test_refuses_unusable_input` |
| 3 | `tools/tests/test_api.py` fails if a native is not marked implemented in the registry, or is not a documented public function. | `nix develop -c python3 -m unittest discover -s tools/tests -t tools` |
| 4 | **The hook installs and the bridge registers the function before anything else in the engine can see the state.** Log order: `Lua bridge installed (hook 12, 1 subscriber(s))` -> `bootstrapLua() entered ... g_lua before = 0x0` -> `Lua bridge: registered 1 native function(s) in the engine's Lua state 0xb40000755b9b9e00` -> `bootstrapLua() returned; g_lua after = 0xb40000755b9b9e00`. | `adb logcat -v time -s EEex:V`, PST 3.2.2.0, Xiaomi 2107113SG |
| 5 | **The function is visible and callable at all three observation points** (right after `bootstrapLua()`, after `CLUAConsole::LuaInit()`, after the 150th frame): `bridge=function:139413`, `bridge=function:296316`, `bridge=function:5631257`. The readings grow monotonically and match the wall-clock log times (module init 18:12:57.737, readings at +0.139 s, +0.296 s, +5.63 s). | probe lines `lua probe [after bootstrapLua\|after LuaInit\|after 150 updates]` |
| 6 | The Lua stack height is 0 before and after the probe's chunk at every point (the bridge left nothing behind); the state pointer logged at `bootstrapLua()` and after `LuaInit()` is the same, `0xb40000755b9b9e00`. | probe lines `stack height 0 before, 0 after`; `LuaInit() returned; g_lua = 0xb40000755b9b9e00` |
| 7 | The game kept running after the 150th frame (the process was alive, no entry in the crash log buffer). The probe subscribes to the shared hook (the loader would have refused a second hook on `bootstrapLua`): `lua probe installed (bootstrapLua subscription, hooks 10, 11)`, bridge hook 12. | `pidof com.beamdog.pstee`, `adb logcat -b crash`, startup log |
| 8 | PST 3.2.2.0 keeps its own dialog.tlk override: `dialog.tlk override: engine implements it natively; not hooking`, so the tweak status in `eeex_init` is unchanged. | startup log |
| 9 | **Default configuration (probe off):** `Lua bridge installed (hook 10, 0 subscriber(s))`, then `Lua bridge: registered 1 native function(s) in the engine's Lua state 0xb4000075487c6300`; the process stayed alive and a screenshot after ~25 s shows the game rendering PST's intro movie. The main menu was **not** reached/observed in this run, and the function was not called from Lua in this configuration (only the probe calls it, fact 5). | startup log and `screencap`, same phone |

## Pending

- **`verified`:** no real mod has called the function yet; nothing is marked `verified`.
- BG, BG2, IWD, SoD (the 2.7.3.2 library is shared by the four games, so a pass is expected but was run on none of them), other devices/ROMs, and Android versions other than 14.
- 32-bit ABIs: no hook backend (the bridge reports Unsupported), and `lua_Integer` is unproven there (loader ADR-0010).
- Whether the engine re-creates its Lua state later (for example on a language change through `uiLoadFunctions`): the bridge would register again on every `bootstrapLua()` return, but only the two start-up observations of an unchanged pointer were made.
- Whether the natives are visible to imported `override/M_*.lua` files (loader ADR-0009 fact 16 says those run before `LuaInit()` returns, and the natives exist from the end of `bootstrapLua()`, so they should be; not run).
- How the clock should behave across device suspend (decision 5).
- Behaviour of `EEex_Utility_DeepCopy` and the undocumented utility functions (decision 4).
