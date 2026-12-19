# ADR-0022: the EEex_Key functions and the hook on `SDL_PollEvent`

- **Status:** Proposed. Host-tested, compared with upstream's code by a differential test and built for all four ABIs; **the device run is pending** (see "Verified on a device").
- **Date:** 2026-12-19
- **Deciders:** project maintainer (chose `EEex_Key_*` as the next step and the OnePlus Pad 3 with PST:EE 3.2.2.0 and IWD:EE 2.7.3.2 as the test device, 2026-12-19). The implementer's choices are marked "named difference" or "decision" below and are open to the maintainer's veto.
- **Relates to:** [ADR-0014](0014-engine-userdata-bridge.md) (typed userdata, evidenced fields only), [ADR-0015](0015-area-get-visible.md), [ADR-0020](0020-game-state.md) decision 9 (non-registry globals), [ADR-0021](0021-game-state-engine-hooks.md) ("not covered": `EEex_Key_*`; the pattern of best-effort hooks), [ADR-0008](0008-lua-utility-iterators.md) fact 5 (`EEex_Utility_DeepCopy`), [ADR-0004](0004-desktop-input.md) (external keyboard and mouse); loader ADR-0007 (hooks on functions shorter than 16 bytes) and ADR-0010 fact 6 (one hook per function); ROADMAP Milestone 2 item 9; CONTRIBUTING §1.

## Context

Upstream's `EEex_Key.lua` lets scripts ask which keys are down, listen for key presses and releases (and swallow them), capture the next key, and translate between key codes and names. It is also the base of `EEex_Keybinds_*`, so mods with hotkeys need it. The Lua part is plain Lua; what needs the engine is **seeing every SDL event before the game does and being able to hide it**, and the two SDL name functions.

## What upstream does (read from its code, not its documentation)

| # | Fact | Where it was read |
| --- | --- | --- |
| U1 | The Lua function `EEex_Key_Hook_AfterEventsPoll(event)` is called from a hook placed **after each of the two `SDL_PollEvent()` calls** in `CChitin::ProcessEvents()`, only when the poll returned an event (non-zero). A **true** answer makes the poll report **0** (the engine sees no event, and its loop ends); a **false/nil** answer leaves the result; a **Lua error** leaves it too (the event passes). | `EEex_Key_Patch.lua` |
| U2 | The hook's argument is the engine's event buffer as an `SDL_Event`. It reads `event.type`, `event.key.keysym.sym`, `event.key["repeat"]` and `event.button.button`, and compares the type with `SDL_EventType.SDL_KEYDOWN`, `SDL_KEYUP` and `SDL_MOUSEBUTTONUP`. | `EEex_Key.lua` |
| U3 | Key down: **capture mode** takes the key first (the capture function runs once per press, never for an auto-repeat, errors ignored; the key is swallowed and **not recorded**). Otherwise the key is marked down; the first press (not a repeat) is appended to the list of held keys; then the pressed listeners run **in registration order**, each only when the event is not a repeat or the listener asked for repeats, each through `EEex_Utility_TryIgnore`; the **first true answer swallows** the event and stops the dispatch. | `EEex_Key.lua` |
| U4 | Key up: the key is marked **false** (not nil), its first occurrence leaves the list of held keys (nothing happens when absent) — **also in capture mode** — then capture mode swallows the event; otherwise the released listeners run in order, first true answer swallows. | `EEex_Key.lua` |
| U5 | A left-button release (`button == 1`) is swallowed once when the global `EEex_Fix_Private_IgnoreLButtonUp` is true; the flag is then reset. | `EEex_Key.lua` |
| U6 | `GetFromName` / `GetName` forward to the engine bindings `EngineGlobals.SDL_GetKeyFromName` (text to integer) and `SDL_GetKeyName` (integer to text); `GetPressedStack` returns `EEex.DeepCopy` of the list; `IsDown` reads the map (true, false, or nil when never seen). | `EEex_Key.lua`, InfinityLoader `LuaBindings` generated code |

## What the Android libraries show (arm64-v8a; `tools/analyze_lib.py` of InfinityLoader-Android; IWD 2.7.3.2 and PST 3.2.2.0)

| # | Fact | Evidence (IWD / PST) |
| --- | --- | --- |
| A1 | `SDL_PollEvent` is exported and is **8 bytes**: `mov w1, wzr; b SDL_WaitEventTimeout` (IWD `0x55f408`, PST `0x607fe4`). It has **exactly two callers**, the two polls of `CChitin::ProcessEvents()` (`+0x3c` and `+0xa8`: IWD `0x935090`, `0x9350fc`; PST `0xa5770c`, `0xa57778`), both through the PLT. `SDL_WaitEvent` is a separate 8-byte branch to the same target; nothing else branches to `SDL_PollEvent`. So a hook on the function sees exactly what upstream's two call-site hooks see. | `symbols`, `callers --symbol SDL_PollEvent`, `disasm --symbol SDL_PollEvent` |
| A2 | The games link **SDL 2.0.4** statically: `SDL_GetVersion` stores major 2, minor 0, patch 4 (`mov w8,#2; mov w9,#4; strh w8,[x0]; strb w9,[x0,#2]`), in both libraries. | `disasm --symbol SDL_GetVersion` |
| A3 | `ProcessEvents` keeps the event on its stack at `sp+0x40` and passes it in `x0` to both polls (IWD `0x935084`/`0x935088`, PST `0xa57700`/`0xa57704`); after each poll `cbz w0` **leaves the loop** (IWD `0x935094`, `0x935100`; PST `0xa57710`). It reads: the **type** as a 32-bit value at `+0x0` (IWD `0x935104`); for types `0x300`/`0x301` (`sub w9,w8,#0x300; cmp w9,#2`) the **key code** as a 32-bit value at `+0x14` (`ldr w8,[sp,#0x54]`, IWD `0x93511c`, `0x935240`); for `0x401`/`0x402` (`sub w9,w8,#0x401; cmp w9,#2`) the pointer position at `+0x14`/`+0x18` (`ldp w1,w2,[sp,#0x54]`, IWD `0x9354e4`, PST `0xa57e50`) and the **button** as a byte at `+0x10` (`ldrb w8,[sp,#0x50]`, compared with 1, 2 and 3; IWD `0x9354ec`, PST `0xa57e58`). Both libraries use the same offsets. The byte at `+0xc` is read only for type `0x200` (a window event; IWD `0x935530`, PST `0xa57bc4`). **Nothing in the engine reads `repeat`** (`+0xd`): see decision 4. | `disasm --symbol "CChitin::ProcessEvents()"` |
| A4 | `SDL_GetKeyName(int)` and `SDL_GetKeyFromName(const char*)` are exported on both builds (IWD `0x5958f8`/`0x5959fc`, PST `0x63ea50`/`0x63eb54`). `SDL_GetKeyName` **never returns null**: every path ends in the pointer of a table entry, of a static buffer (for a code point) or of a constant empty string (`csel x19, x9, x8, eq` when the entry is null), so the text may be **overwritten by the next call**. `SDL_GetKeyFromName` returns 0 for a null pointer and decodes UTF-8 sequences of up to four bytes. | `disasm` of both |
| A5 | `ProcessEvents` has one caller, `CChitin::WinMain()` (IWD `0x936298`, PST `0xa588b4`). Which thread runs it, relative to the thread that created the Lua state, is **not established statically**: the first event logs both thread ids (`first SDL event on thread ... (bootstrapLua ran on thread ...)`). | `callers --symbol "CChitin::ProcessEvents()"` |
| A6 | `SDL_PollEvent` is hooked nowhere else in this repository (existing hooks: `bootstrapLua`, `CLUAConsole::LuaInit`, `CInfGame::DestroyGame`, `CChitin::ShutDown`, `uiDoFile`, `CChitin::Update` (probe only), `CChitin::IsTouchUI`, `SDL_ShowCursor`, `BGGetPrivateProfileInt`, `onNativeMouse`, `CTlkTable::AddTlkFile`), so the loader's one-hook-per-function rule holds. | `grep install_hook src/` |

## Decisions

1. **Hook `SDL_PollEvent` itself, not the two call sites (N1).** By A1 the function has exactly the two callers upstream patches, so the observable behaviour is the same, no call-site address or per-build pattern is needed, and the loader already builds the veneer for functions shorter than 16 bytes. The replacement calls the original and returns its value untouched unless Lua swallows the event (then 0).
2. **Performance: no Lua call unless there is an event.** The poll that ends every frame returns 0 and is passed straight through (one compare). An event costs one protected call; **every** event is offered to Lua (as upstream does: a mod can replace `EEex_Key_Hook_AfterEventsPoll` and watch mouse events too), so there is no filter by type in C++. The probe times the hook on the device (decision 9).
3. **A failure never swallows input.** No Lua state, a missing hook function, an error (including an unregistered `SDL_Event` type) and a stack that cannot grow all return SDL's own result. The call is protected, the stack height is restored on every path, and errors are logged (the first five, then every thousandth: a hook failing on every event must not flood the log).
4. **SDL types: only evidenced fields, in the shared table.** `SDL_Event` (`type` +0x0, `key` and `button` embedded at +0x0: it is a union), `SDL_KeyboardEvent` (`type`, `repeat` +0xd, `keysym` +0x10), `SDL_Keysym` (`sym` +0x4, i.e. +0x14 of the event), `SDL_MouseButtonEvent` (`type`, `button` +0x10). Offsets are identical in both libraries (A3), so the types live in `kArm64Types` and need no known build. Sizes are not established (0). **`repeat` is the one field without engine evidence** (A3): its offset is the one of SDL 2.0.4's public `SDL_KeyboardEvent` layout (`state` at +0xc, `repeat` at +0xd), and it is **confirmed only by the device run** (a held key must report `repeat=1`); until then the claim is marked pending. Every other field reads nil.
5. **`SDL_EventType` is a global table defined in `lua/EEex_Key.lua`**, with the four constants the engine's own loop tests (`0x300`, `0x301`, `0x401`, `0x402`; A3). Values that already exist are kept. It is not a registry name (upstream's engine bindings define it), so ADR-0020 decision 9 applies: it is listed in the file header and allowed explicitly in `tests/test_lua_utility.cpp`.
6. **State tables stay global, as upstream's:** `EEex_Key_IsDownMap` (kept across a reload of the file), `EEex_Key_PressedListeners`, `EEex_Key_ReleasedListeners`, `EEex_Key_Private_CaptureFunc`, `EEex_Key_Private_PressedStack`, `EEex_Key_Private_PressedStackSize`. Scripts written for EEex read or replace them.
7. **The two SDL helpers are natives registered into `EngineGlobals`** (`SDL_GetKeyFromName`, `SDL_GetKeyName`), both or none, resolved by name before anything is patched. `GetKeyName` copies the text into Lua at once (A4). They need no game build. A table `EngineGlobals` that is missing (no chitin pointer resolved) is created, as for `popupActive` (ADR-0020).
8. **Registry:** the 10 public names and the three private functions the registry lists for the file (`EEex_Key_Private_OnPressed`, `OnReleased`, `RemoveFromPressedStack`) are `implemented`; none is `verified`.
9. **Probe (opt-in `debug.eeex.lua_probe`).** It registers a pressed and a released listener that log each event (`lua probe key ...`: key, name, down flag, count, stack), counts events by type, times every hook call (average and maximum microseconds), and repeats the counters in the periodic `key watch` line (the tested devices drop log lines over a quota). `debug.eeex.key_swallow=<SDL key name>` makes the pressed listener swallow that one key so a run can show the game no longer sees it. The probe wraps the global hook only in probe mode.

### Named differences from upstream

- **N1 (same behaviour, different mechanism):** a hook on `SDL_PollEvent` instead of two call sites (decision 1).
- **N2:** `GetPressedStack` calls `EEex_Utility_DeepCopy`; upstream calls `EEex.DeepCopy`, the same function (ADR-0008 fact 5), and no `EEex` table exists here (ADR-0009 open question). A mod that replaces `EEex.DeepCopy` would not affect us.
- **N3:** the event userdata exposes only the evidenced fields (decision 4); upstream's generated binding exposes every SDL field.
- **N4:** argument checks of the two SDL natives use our own messages (a string or number for a name, a number or boolean that fits 32 bits for a key); upstream's tolua helpers raise their own texts.
- **N5:** when Lua swallows an event the engine's loop ends for that frame; events still queued are polled on the next frame, exactly as with upstream's hook (U1). A mod that swallows many events per frame therefore delays the rest by a frame each.

## Clean-room note

`EEex_Key.lua` and `EEex_Key_Patch.lua` were read (behaviour only: U1-U6 above) and the Lua file was then written from this table with its own structure, names and comments (`ipairs` on the live listener tables is kept on purpose: a listener registered by a listener is visited in the same dispatch, which the differential test observes). A comment-stripped, whitespace-normalised comparison with upstream's file shows **65 identical lines out of 91**; they are the ones that the public function names and parameter lists (a contract), the observable global-call table in the file header, the one-expression bodies (`return EEex_Key_IsDownMap[key]`) and the closing `end`s dictate. The x86 assembly of the patch file has no use here and was not carried over. The native code (`src/lua_key.*`) is written from A1-A6.

## Verification so far

| # | Check | Result |
| --- | --- | --- |
| V1 | `tests/test_lua_key.cpp` (host, real Lua 5.2, fake events at literal offsets): names and the copy of SDL's buffer, refusal of incomplete input, an existing `EngineGlobals` kept, no Lua call for a poll result of 0, no state / missing hook / non-function hook, every answer type, hook errors (long messages cut, stack restored), an unregistered `SDL_Event` type contained, field offsets and signedness, press/release bookkeeping, repeats, listener order and consumption, errors ignored, a listener added during dispatch, released listeners, capture mode (not recorded on press, bookkeeping on release), the left-button flag, replaced globals, reload. | 20 tests pass |
| V2 | Mutation check: seven deliberately broken variants (release forgets the list, repeats reach every listener, a repeat grows the list, capture records the key, a swallowed event keeps SDL's result, a failure swallows the event, the stack is not restored). | 7 of 7 caught |
| V3 | `tools/lua/diff_key.lua` against upstream's file as a read-only oracle, over logging stubs (return values, order and arguments of listener calls, calls of `TryIgnore`/`Find`/the name functions/the deep copy): 400 random scripts of 45 steps. | `runs=400 mismatches=0`; of five mutations of our file, four are caught (the fifth, `ipairs` to `pairs`, is equivalent on arrays) |
| V4 | `tools/build_android.sh`: all four ABIs build with `-Werror`; `hk check --all` and the Python tests pass. | pass |

## Verified on a device

**Pending.** To be filled from the OnePlus Pad 3 run (PST:EE 3.2.2.0 and IWD:EE 2.7.3.2). What the run must show: the hook installs on both builds; the first-event line gives the two thread ids (A5); key presses reach the pressed listener with the right key code and name (`adb shell input keyevent`), a held key reports `repeat=1` (decision 4), releases balance the list; `debug.eeex.key_swallow=Space` makes the game ignore that key; the per-event cost (`avgUs`, `maxUs`); no `failed` or `not defined` line; both games restored with equal SHA-256.

## Pending / not covered

`EEex_Keybinds_*` (they build on these functions), `EEex_Fix_Private_IgnoreLButtonUp`'s setter (the `EEex_Fix` module does not exist yet; the flag reads nil), the thread question (A5), the other 2.7.3.2 games (BG, BG2 and SoD share IWD's library, ADR-0015, but were not run), other devices, 32-bit ABIs (no hook backend yet), a physical keyboard (the device run injects key events with `adb`; whether Android's own input path delivers the same SDL events for a Bluetooth keyboard is not shown).

## Consequences

- Scripts can use `EEex_Key_*` and `SDL_EventType`; the registry's 13 `EEex_Key` names are `implemented`, not `verified`.
- `SDL_PollEvent` is now taken: a later feature that needs to see SDL events must go through `EEex_Key_Hook_AfterEventsPoll` or the same replacement, never a second hook on the function.
