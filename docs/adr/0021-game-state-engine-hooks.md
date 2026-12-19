# ADR-0021: engine hooks that fire the destroyed, shutdown and includes listeners

- **Status:** Accepted. Host-tested, and run on one device (OnePlus Pad 3, Android 16, arm64) with PST:EE 3.2.2.0 and IWD:EE 2.7.3.2: see "Verified on a device".
- **Date:** 2026-12-19
- **Deciders:** project maintainer (chose this step on 2026-12-19: close the gap left by ADR-0020, where the destroyed, shutdown, before-includes and after-includes listeners could be registered but nothing fired them). The implementer's choices are marked "named difference".
- **Relates to:** [ADR-0020](0020-game-state.md) (decision 3 and decision 4: the listener functions and the shared `LuaInit` hook), [ADR-0007](0007-lua-bridge.md), InfinityLoader-Android ADR-0010 fact 6 (one hook per function); ROADMAP Milestone 2 item 9; CONTRIBUTING §1.

## Context

ADR-0020 added `EEex_GameState_Add{Destroyed,Shutdown,BeforeIncludes,AfterIncludes}Listener` and the Lua functions that run those listeners (`EEex_GameState_Hook_OnDestroyed`, `..._OnBeforeShutdown`, `..._OnBeforeIncludes`, `..._OnAfterIncludes`). Nothing called them, so a mod that registered such a listener silently never ran. This ADR records the engine call points that fix that, the evidence for them in both Android libraries, and the decisions.

## What upstream does (read from its code, not its documentation)

| # | Fact | Where it was read |
| --- | --- | --- |
| U1 | `EEex_GameState_Hook_OnDestroyed` is called by a hook placed **after the last call** of `CInfGame::DestroyGame()`. | `EEex_GameState_Patch.lua` |
| U2 | `EEex_GameState_Hook_OnBeforeIncludes` and `..._OnAfterIncludes` are called by one hook placed **before and after** the call of `uiDoFile()` inside `dimmInit()` (the call that runs the engine's `includes` script). | `EEex_GameState_Patch.lua` |
| U3 | `EEex_GameState_Hook_OnBeforeShutdown` is called by a hook on the **first instruction** of `CChitin::ShutDown()`. | `EEex_GameState_Patch.lua` |
| U4 | Each `Hook_*` function runs its listeners one by one through `EEex_Utility_TryIgnore`; a failing listener does not stop the others. (Already implemented, ADR-0020.) | `EEex_GameState.lua` |

Out of scope (not part of these listeners): upstream's fourth hook in the same file, `GameState_Hook_OnAfterGlobalVariablesUnmarshalled`, which is a native reader of a save-game variable.

## What the Android libraries show (arm64-v8a, `tools/analyze_lib.py` of InfinityLoader-Android; IWD 2.7.3.2 and PST 3.2.2.0)

Addresses are IWD / PST. The four 2.7.3.2 games share one library per ABI (ROADMAP), so IWD stands for all of them.

| # | Fact | Evidence |
| --- | --- | --- |
| A1 | The three targets are **exported**, so no byte pattern is needed: `_ZN8CInfGame11DestroyGameEhh` (`0x777554`, 2880 bytes / `0x867dfc`, 2928), `_Z8uiDoFilePKc` (`0x910e08`, 476 / `0xa1f274`, 568), `_ZN7CChitin8ShutDownEiPKcS1_` (`0x93360c`, 276 / `0xa55e38`, 276). All are far above the 16-byte minimum of a plain hook. | `symbols --mangled` on both libraries |
| A2 | `CInfGame::DestroyGame` has **exactly one `ret`** in both builds (`0x778050` / `0x868928`), after the last call (`dimmReleaseResObject`, conditional). So "after the function returned" is the same moment as upstream's "after the last call"; there is no early-return path that one of them would skip. Its callers include `~CInfGame`, `LoadGame`, `NewGame`, `CScreenLoad::LoadGame`, `CScreenOptions::QuitGame`, `CScreenSave::SaveGame`, the death screens: 27 call sites (IWD), 26 (PST). `this` is `x0`, the two `unsigned char` arguments `w1`, `w2`. | `disasm --symbol`, `callers` |
| A3 | `uiDoFile` has three call sites in IWD (`0x900738`, `0x902ea8`, `0x92e5f8`) and four in PST (`0xa0b41c`, `0xa0b428`, `0xa0de74`, `0xa50b44`). IWD: `0x92e5f8` is inside `dimmInit()` (+0x1510) and passes the string literal `"includes"` (`0x383051`; `adrp`/`add` at `0x92e5f0`); `0x900738` passes the result of `va()`; **`0x902ea8` is the body of the Lua function `Infinity_DoFile`**, which passes the first Lua argument (`lua_tolstring`) to `uiDoFile` (`uiLoadFunctions()+0xe54` registers it; the name string is at `0x38f72d`). PST: the `dimmInit()` call is `0xa50b44` (+0x134c), literal `"includes"` at `0x3fa790`; its other three call sites were **not examined**. | `callers`, `xrefs --string includes`, `disasm` |
| A4 | The string `"includes"` has **one** code reference in each library (IWD `dimmInit()+0x150c`, PST `dimmInit()+0x1348`). | `xrefs --string includes` |
| A5 | **Start-up order** in `SDL_main` (IWD / PST): `bootstrapLua()` (`0x5c15e0` / `0x66a770`) -> `CBaldurChitin::Init()` (`0x5c1624` / `0x66a7b4`) -> `CLUAConsole::LuaInit()` (`0x5c1654` / `0x66a7e4`). `dimmInit()` has one caller, a tail branch in `CChitin::InitResources()` (`0x932b5c` / `0xa552d8`), whose one caller is `CBaldurChitin::Init()+0x2c`. So the `includes` script runs **after `bootstrapLua()` (our embedded Lua exists) and before `LuaInit()` returns**: the before/after-includes listeners run before the initialized listeners. This **contradicts the wording of ADR-0020 A10** ("`LuaInit()` returns before the engine's first Lua `includes`"); the device run (D1) confirms this order, so A10 is corrected in this change. | `callers` on all three, `disasm --symbol SDL_main` |
| A6 | In `dimmInit()` the call `uiLoadFunctions()` (IWD `0x92e5ec`, PST `0xa50b38`) comes immediately before `uiDoFile("includes")`, and `uiLoadFunctions` is what registers `Infinity_DoFile` (A3). So **no script can call `Infinity_DoFile` before the first `uiDoFile("includes")`**; the first call with that name in a process is the engine's own. | `disasm` |
| A7 | `CChitin::ShutDown` takes `this` (`x0`), an `int` (`w1`) and two `char const*` (`x2`, `x3`); its only caller is the **tail call** `b` at the end of `CBaldurChitin::ShutDown` (`0x5c30e4` / `0x66bee4`). It ends in `exit(0)` (`0x933704` / `0xa55f30`): **it never returns normally**, so a hook before the original is the only place to run listeners. | `disasm`, `callers` |
| A8 | The engine's Lua state is **never closed**: `g_lua` is stored once, in `bootstrapLua()` (`+0x14`), `lua_close` has **no caller**, and `CLUAConsole::LuaUninit()` (`0x6ccc18` / `0x789b2c`) only loads and runs a script with `lua_pcallk`. So the state stays valid for `~CInfGame()` (a `DestroyGame` caller that runs after `LuaUninit`) and for `ShutDown`. | `gotrefs --symbol g_lua`, `callers --symbol lua_close`, `disasm` |
| A9 | The return value of `DestroyGame` and `uiDoFile` is **not established** (neither epilogue sets `x0` on the normal path). The replacements therefore return what the original returned, as a 64-bit value, which is exact for a `void`, an integer or a pointer result; a floating-point or multi-register result would not be covered (nothing in the epilogues suggests one). | `disasm` of both epilogues |
| A10 | None of the three functions is hooked elsewhere in this repository (existing hooks: `bootstrapLua`, `CLUAConsole::LuaInit`, `CChitin::Update`, `CChitin::IsTouchUI`, `SDL_ShowCursor`, `BGGetPrivateProfileInt`, `onNativeMouse`, `CTlkTable::AddTlkFile`), so the loader's one-hook-per-function rule is not violated. | `grep install_hook src/` |

## Decisions

1. **Hook the whole functions, observe at the call boundary.** `DestroyGame` is hooked and the destroyed listeners run after the original returned (A2: the same moment as upstream). `CChitin::ShutDown` is hooked and the shutdown listeners run before the original (A7: the same moment as upstream's first instruction). Arguments and the return value pass through unchanged (A9).
2. **Includes: hook `uiDoFile`, fire only for the engine's own `includes` call.** The replacement fires before/after only when the argument is the text `includes` **and** no earlier call fired (a one-shot latch). By A3/A6 the first call with that text is the engine's call from `dimmInit`; the latch stops a later `Infinity_DoFile("includes")` from a script from firing the listeners again. The literal is not an address, so it is not tied to a build.
3. **Every Lua call is protected and never reaches the game.** A missing function, an error or a null state is logged and the engine goes on (the pattern of ADR-0020's initialized hook, now one shared helper). The stack height is restored in every case.
4. **Best effort per hook.** All symbols are resolved before any code is changed (as before). A hook that cannot be resolved or installed is logged and the other listeners still work; the bridge itself does not depend on them.
5. **The probe** (opt-in `debug.eeex.lua_probe`) registers one listener of each kind that logs one line, so a device run shows each firing without a mod.

### Named differences from upstream

- **N1 (same behaviour, different mechanism):** upstream hooks the **call site** of `uiDoFile` inside `dimmInit` (U2), so a script's `Infinity_DoFile("includes")`, which reaches `uiDoFile` from another call site (A3), never fires its listeners. Ours hooks the **function** and uses the name plus the one-shot latch to get the same effect (decision 2); the first matching call is the engine's own (A6).
- **N2:** the destroyed listeners run after the function returned, not inside it before the epilogue (A2). Not observable to Lua.

## Clean-room note

Upstream's `EEex_GameState_Patch.lua` was read for **where** its four hooks sit (U1-U3), nothing else; it contains x86 assembly that has no use here. The native code is written from A1-A10 with our own names, and the Lua functions it calls are unchanged from ADR-0020 (written then, with the comparison recorded there).

## Verified on a device

OnePlus Pad 3 (`OPD2415`, Android 16, arm64), PST:EE 3.2.2.0 and IWD:EE 2.7.3.2, both patched with the test key and updated **in place** with the branch build and the probe on (`debug.eeex.lua_probe=1`), then **restored** from the base APK pulled before (SHA-256 equal: PST `657b27ea...`, IWD `914868ef...`); the property was cleared. The player did, by hand: load a saved game, return to the main menu, quit with the game's own button. The probe's listeners print `lua probe listener <kind> seq=<n>` (the sequence number counts every firing of every kind). Logcats: `eeex-test/logs/tablet/{pst,iwd}/logcat-2026-12-19-listeners.txt`.

| # | Result | What it shows |
| --- | --- | --- |
| D1 | **PST**: `before-includes` seq 1 at 19:40:27.917, `after-includes` seq 2 at 19:40:27.924 (7 ms later), `initialized` seq 3 at 19:40:27.972. **IWD** (the final build): `before-includes`, `after-includes`, `initialized` once each, in that order (`listenerCounts{before-includes=1 after-includes=1 initialized=1 ...} firstFirings=before-includes>after-includes>initialized`; the first two lines are in the log, the third only through the counters). | The `includes` hooks fire once, **before the initialized listeners**: A5's order is right and the sentence of ADR-0020 A10 that said the opposite is corrected. |
| D2 | **PST** and **IWD**: **one** `destroyed` line per process (PST seq 4 at 19:41:48.782; IWD seq 4 at 19:44:39.441), then `shutdown` (seq 5) when the player quit (PST 19:41:55.325, IWD 19:44:43.445), after which the process ended (`pidof` empty). The sequence numbers are consecutive, so no firing was lost to the log quota. IWD was launched a second time (a new process) and again showed `destroyed` seq 4, `shutdown` seq 5. **The load itself did not fire it:** in PST the probe's `party watch` showed the loaded party (`numCharacters=2`) at 19:41:44.981 and in IWD's second process a party of 6 at 19:45:17.756, both several seconds **before** `destroyed` (19:41:48.782 / 19:45:23.595) with no firing in between. | `DestroyGame` fires the destroyed listeners and `ShutDown` the shutdown listeners on both games; the destroyed firing came after a game was loaded and before the quit, consistent with leaving it for the main menu (the return was not timed separately, so that attribution is likely, not shown); the shutdown listeners run before the process exits (A7). No `destroyed` line follows the `shutdown` one, so the destructor path (`~CInfGame`) was not seen to fire. |
| D3 | No bridge error line (`failed`, `not defined`, `cannot resolve`, `hook on ... failed`) in either run; both games reached their menu and played normally. | The three hooks install on both builds and the game goes on. |

**Pending / not shown:** the exact action that fires `destroyed` (only "after a game was loaded and before the quit" is shown; a new game, a load while another game is running, and the death screens were not tried); a second discard in one process; **which thread** calls `DestroyGame` and `uiDoFile` (not established: the hooks assume the thread that owns the Lua state, as upstream's do, and the log format carries no thread id); the failure path of a Lua stack that cannot grow (host-tested only, with a fake `checkstack`); the other 2.7.3.2 games (BG, BG2, SoD share IWD's library, ADR-0015, but were not run); other devices; 32-bit ABIs. The PST run used the build of this PR's feature commit, before the probe counters were added (the hook code is identical); IWD ran the final build.

## Consequences

- The listener registrations of ADR-0020 now do what upstream's do; the registry status of the four `Add*Listener` names is unchanged (`implemented`, never `verified`).
- Not covered: `EEex_Key_*`, `EEex_Keybinds_*`, `EEex_Options_*` and the options notification after the initialized listeners (ADR-0020 decision 5), and 32-bit ABIs (no hook backend yet).
