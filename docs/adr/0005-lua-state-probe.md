# ADR-0005: Opt-in probe that observes the engine's Lua state

- **Status:** Accepted. Device-tested on one tablet (OnePlus Pad 3, Android 16, arm64) with IWD:EE 2.7.3.2 and PST:EE 3.2.2.0 on 2026-12-14; BG, BG2, SoD, other devices and 32-bit ABIs were not run (the device is one tablet).
- **Date:** 2026-12-14
- **Deciders:** project maintainer
- **Relates to:** InfinityLoader-Android [ADR-0008](https://github.com/4Luke4/InfinityLoader-Android/blob/main/docs/adr/0008-engine-embedded-lua.md) and [ADR-0009](https://github.com/4Luke4/InfinityLoader-Android/blob/main/docs/adr/0009-stock-lua-surface.md) (the analysis this probe confirms and extends); ROADMAP Milestone 2 item 7. Both ADRs live in the loader repository: merge InfinityLoader-Android#18 first or the two links do not resolve yet.

## Context

Before a Lua bridge is written, three things about the engine's own Lua state had to be known from a running game,
not guessed: when it is created relative to the loader, whether it can be captured, and which standard libraries a mod
would find. Static analysis gave strong answers (ADR-0008 facts 14-16); only a run can confirm them.

## Decision

Add `src/lua_probe.{h,cpp}`: a diagnostic that does **nothing** unless the system property `debug.eeex.lua_probe` is `1`
when the module initialises (same convention as `debug.eeex.trace_mouse`, ADR-0004). When enabled it:

1. resolves `bootstrapLua()`, `CLUAConsole::LuaInit()`, `g_lua` and five Lua 5.2 C-API functions by exported name
   *before* patching anything, and logs `g_lua` at install time;
2. hooks `bootstrapLua()` and `CLUAConsole::LuaInit()` (both `void()`; the loader logged a `4-byte patch` or `16-byte patch` for each, never a `veneer` line);
3. after each returns, and once more when the 150th `CChitin::Update()` (the per-frame function, hooked best effort; the replacement hands back whatever the original left in `x0`) has returned, runs one read-only Lua chunk that reports `_VERSION`, `type(_G[name])` for the standard
   libraries, the key names stored inside `io`, `os` and `package.preload`, and the global `eeex_probe_marker` (so a test file can prove it ran), then restores the Lua stack height, and logs the result under the tag `EEex`.

A second property, `debug.eeex.cucumber_root`, is read only when the probe is on: if non-empty the module calls `setenv("CUCUMBER_TEST_ROOT", value, 1)` during init, i.e. before the engine's `SDL_main` reads it. (An app cannot be given an environment variable from `adb shell`: the `wrap.<package>` property is refused on the test device.) The module's return value never depends on the probe. Use:

```sh
adb shell setprop debug.eeex.lua_probe 1      # then (re)start the game; clear with: setprop debug.eeex.lua_probe ''
adb logcat -v time -s EEex:V                  # lines starting with "lua probe"
```

## Verified facts (device run, 2026-12-14)

| # | Fact | Evidence |
| --- | --- | --- |
| 1 | `g_lua` is null at install time and on entry to `bootstrapLua()`, and non-null on return; the replacement ran 35-63 ms after the hook was installed (several runs, both games). | log lines `g_lua at install time = 0x0`, `entered ... g_lua before = 0x0`, `returned; g_lua after = 0xb400...` (IWD and PST) |
| 2 | In both games, at the first two observation points (and at the frame-150 one in the later runs): `_VERSION` is `Lua 5.2`; `_G`, `table`, `string`, `bit32`, `math`, `debug` are tables; `io`, `os`, `coroutine`, `package`, `require`, `lpeg`, `socket`, `mime` are `nil`. | log line `lua probe [after LuaInit]: Lua 5.2 _G=table ... io=nil os=nil coroutine=nil package=nil ...` |
| 3 | The probe leaves the Lua stack as found (height 0 before and after) and both games keep running (IWD alive after 30 s; PST played its intro cinematic). | `stack height 0 before, 0 after`; `pidof`; screenshot |
| 4 | With the property cleared, IWD runs with **no** `lua probe` log line and **no** hook on `bootstrapLua` or `LuaInit` (the other hooks are installed as before). With it set to `1`, the final build reproduces facts 1-3 on IWD and PST (PST: entered 36 ms after the hook). | `grep -c 'lua probe'` = 0 and `grep -c "hook 'bootstrapLua'\|LuaInit'"` = 0 on the IWD log with the property empty; `[after LuaInit]` line present on IWD and PST with `1` |
| 5 | **Cucumber mode** (the engine's own test mode; InfinityLoader-Android ADR-0008 facts 16 and 20). With `SetPrivateProfileString('Program Options','Cucumber','1')` added to the game's `Baldur.lua` (in `/sdcard/Android/data/<package>/files/`) and a one-line `tests/cucumber.lua` in that folder, the state after `LuaInit` on IWD and PST was `package=table require=function io{output} os{getenv} preload{lpeg,mime.core,socket.core}` and `marker=cucumber.lua ran` (the engine executed the file); `coroutine` is a table on IWD and `nil` on PST. A baseline run without the key showed everything `nil`/empty. The original `Baldur.lua` files were restored byte for byte (SHA-256 against backups) and the `tests/` folders removed. | logcat line `lua probe [after LuaInit]: ... io{output} os{getenv} preload{lpeg,mime.core,socket.core} marker=cucumber.lua ran` |
| 6 | **Cucumber flag and loaders** (InfinityLoader-Android ADR-0008 facts 21-22), with a throw-away `tests/cucumber.lua` on IWD and PST: `require` of `lpeg`, `mime.core` and `socket.core` succeeds and the modules work (`lpeg.match` returns `ccc`, `lpeg.version` is `0.12.1`, `mime.b64('abc')` is `YWJj`, LuaSocket reports `3.0-rc1`, `gettime()` is a number; no socket opened). The file's global `tick_cucumber` had run 150 times at the 150th `Update()`, and one `Infinity_Log` call reached the file's global `log` (`logs=1`). Files restored byte for byte afterwards. | logcat line `lua probe [after 150 updates]: ... ticks=150 logs=1 last=eeex test message` |
| 7 | **`CUCUMBER_TEST_ROOT`** (InfinityLoader-Android ADR-0008 facts 16 and 23), IWD and PST, `Cucumber=1` in `Baldur.lua`, `debug.eeex.cucumber_root=<files>/testroot`: with a `cucumber.lua` in the root **and** one in `<files>/tests/`, only the root file ran (`marker=ROOT file ran; contentPath=<root>/`); with the root file missing the engine logged `Error [cannot open <root>/cucumber.lua: No such file or directory]`, did not fall back to `tests/`, and the game kept running. Files and properties restored afterwards (SHA-256 checked). | logcat lines `lua probe: set CUCUMBER_TEST_ROOT=...`, `lua probe [after LuaInit]: ... marker=ROOT file ran ...`, `Error [cannot open ...]` |
| 8 | **Imported `override/M_*.lua` files** (InfinityLoader-Android ADR-0009 facts 15-19): the probe's chunk reads `tostring(rawget(_G, 'eeex_probe_marker'))`, so a test file may make the marker a table with `__tostring` and have it report live counters at the frame-150 observation. Used on IWD and PST to show which imported files ran, in which order, with which globals present, and that wrapped engine natives are called by the engine's own Lua. | probe lines `lua probe [after 150 updates]: ... marker=A ran env: ... || calls: FetchString=...` |

## Pending

- Socket networking beyond loopback (only loopback binds and a `localhost` lookup were done, InfinityLoader-Android ADR-0008 fact 26), and the engine's `No External Storage Device.` exit branch (read in the disassembly, not run).
- BG/BG2/SoD, other devices, 32-bit ABIs.

## Consequences

- The state-capture point for the future Lua bridge (ROADMAP Milestone 2 item 7) is confirmed; the bridge must not assume `io`, `os`, `coroutine` or `package` exist.
- The probe stays in the tree as a regression check for new game builds and ROMs; it is off by default and costs nothing when off.
