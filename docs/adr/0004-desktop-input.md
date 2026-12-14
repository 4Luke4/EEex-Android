# ADR-0004: Desktop input - modes, mouse-button fix, hidden Android pointer

- **Status:** Accepted for IWD:EE 2.7.3.2 and PST:EE 3.2.2.0 on arm64-v8a, each device-tested on one tablet with a Bluetooth mouse (hover, edge scrolling,
  in-game cursor, left selection/drag, right button). BG, BG2 and SoD share IWD's library and get the same patch and hooks but were not run; other devices and
  ABIs are untested, see *Pending*.
- **Date:** 2026-12-13
- **Deciders:** project maintainer (approved the Java edit, the `auto` default and the mouse rule on 2026-12-13)
- **Supersedes in part:** [ADR-0003](0003-touch-ui-experiment.md) (the experiment's opt-in property and its 4-byte-branch assumption).
- **Relates to:** InfinityLoader-Android ADR-0006 (analysis), ADR-0001 (hooking), ADR-0004 (client API), EEex-Android ADR-0001 (patcher).

## Context

With an external mouse the Android builds of the games run the engine's touch UI (`CChitin::IsTouchUI()` is a constant true), the Android arrow
is drawn instead of the in-game cursor, a right-button drag ends at the first movement and a left-button drag pans the map instead of drawing a
selection box. ADR-0003 showed that returning 0 from `IsTouchUI()` fixes hover and edge scrolling; this ADR finishes the job and adds a switch.

## Verified facts

| # | Fact | Evidence |
| --- | --- | --- |
| 1 | **A 4-byte-branch hook on a short function is not reliable.** `IsTouchUI` is 8 bytes and `onNativeMouse` 12 bytes, shorter than the loader's 16-byte absolute-jump patch, so only `b <replacement>` (reach +-128 MiB) can hook them. `libEEex.so` was within reach on one launch (`4-byte patch`) and out of reach on the next (`hook 'CChitin::IsTouchUI': target size 8 is unknown or smaller than the 16-byte patch`, game ran untouched). With a veneer page placed near the target (`src/near_island.*` (removed since loader v0.1.0-alpha.4, see item 6)) all three consecutive launches installed all hooks (`target ... is only 8 bytes: using the veneer at ...`, `4-byte patch`). | logcat `EEex`, `InfinityLoader` on the test device |
| 2 | **Java, `SDLSurface.onTouch` (2.7.3.2):** for a mouse source it forwards `onNativeMouse(buttonState, action, x, y)` only when `getButtonState() == 2` (right) **and** the action is DOWN/UP. A left click (state 1) falls through to the finger/gesture code (a left drag therefore pans), and any other action while the right button is held jumps to code that sends a right-button release and clears `mouseRightClick`. The patcher changes two 16-bit code units: `if-ne vS, v2` -> `if-eqz vS` and the `goto` -> `nop`, so every pressed button and its MOVE events take the mouse path. Verified by `dexdump -d` on the patched file: exactly `0032: if-ne v1, v4, 0047` -> `if-eqz v1, 0047` and `0038: goto 0047` -> `nop`, and `dexdump -c` reports the checksum valid. | `dexdump -d classes3.dex` before/after; `tools/patch_apk.py`, `tools/tests/test_patch_apk.py` |
| 3 | **Native `Android_OnMouse`** (reached from the exported `Java_org_libsdl_app_SDLActivity_onNativeMouse`, 2.7.3.2 `0x5bf510`): actions 2-6 (including ACTION_MOVE) jump to a bare `ret` - they are ignored; action 7 (HOVER_MOVE) updates the pointer position; action 0 (DOWN) presses SDL button 1, or 3 for Android button 2, or 2 for button 4, and remembers it in a global; action 1 (UP) releases the **remembered** button, not the argument. So a MOVE with a button held must be sent as action 7, and the release is correct whichever button was pressed. | `disasm --start 0x5bf510 --stop 0x5bf630`; action->case table at `0x3b88e0` read from the library bytes |
| 4 | **`SDL_ShowCursor`** (2.7.3.2 `0x594b74`) only stores the requested state and calls an optional per-backend callback; with the stock library the Android arrow stayed visible next to the in-game cursor (ADR-0003 result 5). With the hooks of this ADR, and the in-game option *Options -> Graphics -> hardware mouse cursor* off, the maintainer saw only the in-game cursor; with the option on the arrow is shown (the engine then asks `SDL_ShowCursor(1)`). The log shows the chain `engine asked SDL_ShowCursor(0)` -> `Android pointer hidden`, and `SDL_ShowCursor(1)` -> `Android pointer restored`. | `disasm --symbol SDL_ShowCursor`; `session.log` of the device run; maintainer's observation |
| 5 | **Mode resolution works as specified** (property > `eeex.conf` in the app's files folder > default `auto`), seen on screen (the desktop UI adds a *Quit Game* button and the in-game cursor): `input_mode = touch` in `eeex.conf` with the mouse attached -> touch UI; property `desktop` + file `touch` -> desktop UI; no file, `auto`, mouse attached -> desktop UI. The app's files folder is `SDL_AndroidGetExternalStoragePath()`, which is what the engine's own `CPlatform::GetWriteableDirectory()` returns (it calls exactly that function, 2.7.3.2 `0x5c1004`). | screenshots; `disasm --symbol "CPlatform::GetWriteableDirectory()"` |
| 6 | This device's Android build throttles a process's log during start-up (`LOG_FLOWCTRL: ==LOGS OVER PROC QUOTA(300) ... DROPPED==`), which dropped the single "input mode" line. The module therefore repeats its decision at the first mouse event (`(repeated after start-up)`). | logcat of the device |
| 7 | **Final device result** (IWD:EE 2.7.3.2, auto mode, Bluetooth mouse): left-button drag draws the selection box and no longer pans; right-button drag (formation) works; edge scrolling and hover work (ADR-0003); the Android arrow is hidden when the in-game hardware cursor option is off. No new regressions were reported. | maintainer's report; `session.log` |
| 9 | **The hardware-cursor option.** The engine reads `BGGetPrivateProfileInt("Graphics", "Hardware Mouse Cursor", 1)` (exported, 52 bytes) in `CChitin::InitVideo` (2.7.3.2 `0x932e20`) and `CInfGame::LoadOptions` (`0x779de0`) and writes it back in `SaveOptions`. With the option on, the engine relies on an OS cursor, which on Android is the arrow; with it off it draws its own cursor and calls `SDL_ShowCursor(0)`. In desktop mode the module answers 0 for that one key, so the in-game cursor is used whatever is saved. Device: with the saved option ON, right after start only the in-game cursor showed and the log has `Android pointer hidden`. Switching the option inside the game's options screen uses another path (`CGameOptions::SetOption`) and still behaves as before (maintainer's choice: saved setting only). The options screen shows the option off in desktop mode, and saving options stores it off. | `xrefs --string "Hardware Mouse Cursor"`; `disasm`; `session4.log`; maintainer's report |
| 10 | **Where `home:/` points.** `CPlatform::GetWriteableDirectory()` returns `SDL_AndroidGetExternalStoragePath()` and the engine's `dimmResolveFileName("home:/eeex.conf")` (exported; used by the module) resolves to `/storage/emulated/0/Android/data/<package>/files/eeex.conf` at the first `IsTouchUI()` call (0.1 s after the library loads), also after the maintainer re-selected *Options -> Data Folder*. The Data Folder is **not** `home:/`: it is a Storage Access Framework (SAF) tree handled by the game's Java class `com.beamdog.infinity.InfinityFileHelper` (field `userSaveFolderUri`, persisted URI permission), used to export saves and to **import** files: `importFiles()` copies the whole tree into `getExternalFilesDir` (the app's files folder) when the engine requests an import (Reload). On the device a file placed in the Data Folder was **not** copied at game start. | `dexdump -d` (`InfinityFileHelper.importFiles`, `SDLActivity.RequestImportFiles`, `onNativeUpdatedUserDataFolder` = SDL user event 0x4001); `ls` of both folders before/after a start; log `input mode: ... config: ...` |
| 12 | **Reading `eeex.conf` from the Data Folder works.** Through JNI the module takes `SDLActivity.mInfinityFileHelper` (SDL_AndroidGetActivity), its `userSaveFolderUri` and `contentResolver` (the same fields exist in 2.7.3.2 and 3.2.2.0), lists the tree's root with `DocumentsContract.buildChildDocumentsUriUsingTree`, and opens `eeex.conf` with `ContentResolver.openInputStream`; no Reload and no `adb` are needed. Device (both games, file pushed into the Data Folder, game restarted): `input mode: touch (from file) -> touch UI; config: eeex.conf in the Data Folder`, and the title screen has no *Quit Game* button. The file was also placed in the Data Folder **with a file manager, no computer** (IWD), and was honoured the same way (`touch (from file)`); PST was only tested with `adb push`. With the shipped template (`input_mode = auto`) the same run gives the desktop UI. The first attempt used a 1 KiB buffer, the 2.2 KB template's only active line is at its end, and the log said `from default` instead of `from file` - the buffer is now 16 KiB and a larger file is reported (`input mode: eeex.conf is larger than ... bytes`). | logs of the device runs; `src/android_input.cpp` |
| 8 | **PST 3.2.2.0 Java** (`SDLSurface.onTouch`): it already has a separate mouse path (`getButtonState` by reflection, then `onNativeMouse(buttonState, action, x, y)` for every action), but only when the static flag `SDLActivity.mSeparateMouseAndTouch` is true, and nothing sets it. The patcher recognises this shape (B) and replaces the `if-eqz` on the flag by two `nop`s (verified with `dexdump -d`: `002a: if-eqz v1, 0050` -> two `nop`, `dexdump -c` checksum valid); touch-screen events never reach that code. Setting the SDL hint `SDL_ANDROID_SEPARATE_MOUSE_AND_TOUCH` instead was not tried: what that hint does inside this SDL fork was not analysed (InfinityLoader-Android ADR-0006 pending). | `dexdump -d` of PST's `onTouch` before/after; `patch_apk.py --dry-run` |
| 11 | **PST 3.2.2.0 on the device, and why its buttons needed a native fix.** `auto` chose the desktop UI (log `input mode: auto ... -> desktop UI`); hover, edge scrolling, the in-game cursor and finger taps worked. With only the Java edit of fact 8, a left drag still panned and the right button still acted like the left. (The maintainer also saw PST's *mobile* action bar and called it a regression. It is PST's own option `Use Touch Actionbar` (saved as 1, read by `CInfGame::LoadOptions` through `BGGetPrivateProfileInt` and by `CGameAIBase::ExecuteAction`), not the module: the log says desktop UI, and with the option set to 0 in the saved `Baldur.lua` the maintainer saw the classic desktop action bar on the final build. The option does not change the buttons.) The opt-in trace (`debug.eeex.trace_mouse=1`) showed PST's Java forwards the buttons correctly (`button=1 action=0`, `button=1 action=2` ..., `button=0 action=1`; `button=2 action=0`, `button=0 action=1`) and PST's native `Android_OnMouse` is the same code as 2.7.3.2's (identical action table bytes `[0,20,9,9,9,9,9,12,32]`, at `0x435380` / `0x3b88e0`). The cause is ordering in PST's Java: its `onTouch` hands **every** event, mouse included, to the scale and scroll gesture detectors (code units `0000-000f`) before it looks at the source, while 2.7.3.2 runs them only after the mouse branch has returned. A held mouse button therefore also produced `onNativeTap`, `onNativeLongTap`, `onNativePan` and `onNativeFling` calls (real functions in PST's library). With the module dropping those five natives while a mouse button is held (in every mode since `d2d2299`; at the time of this trace: desktop UI only), the trace shows what was dropped during one test drag sequence - 119 pans, 13 taps, 1 long tap - and the maintainer confirmed both buttons then work like the desktop game (left drag = selection, right button as on desktop). The Java edit and the gesture suppression were tested together, not separately. | `session-pst2.log`, `session-pst3.log`; `disasm` of the five natives; `dexdump -d` of PST's `onTouch`; table bytes read from both libraries; maintainer's reports |


## Decision

1. **Three modes**: `touch` (the unpatched behaviour), `desktop`, `auto` (desktop UI if a mouse is attached while the game starts). **Default `auto`**
   (maintainer's choice). The mode is decided once, at the first `IsTouchUI()` call (SDL's JNI is not ready earlier), and then
   frozen for that launch; a mouse attached later needs a restart. In touch mode every replacement behaves exactly like the original.
2. **Where the person chooses** (first match wins): the Android property `debug.eeex.input_mode` (developer override, needs `adb`), then the line
   `input_mode = touch|desktop|auto` in **`eeex.conf` in the Data Folder the player chose under Options -> Data Folder** (read directly through the Storage
   Access Framework, fact 12), then, **only if no Data Folder is chosen or it cannot be read**, the same file in the app's own files folder (`Android/data/<package>/files`; `adb push` can put it
   there), then the default. A chosen Data Folder without `eeex.conf` means the default, because the game's Reload copies the Data Folder into the files folder and a stale copy there
   would keep an old mode alive after the player deleted the file (the copying itself was not verified). Unknown values are ignored and logged, never guessed. Parsing is pure and host-tested (`src/input_mode.*`).
   A commented template with every value explained ships as `docs/eeex.conf`; the patcher writes a copy next to the patched APK. The host test parses the
   template itself, and a Python test keeps the patcher's embedded copy identical to it.
3. **What "a mouse is attached" means for `auto`** (the maintainer chose "external only"): an Android `InputDevice` with the mouse source
   (`SOURCE_MOUSE`, 0x2002) that is **not virtual and is external** (`InputDevice.isExternal()`, public since Android 10 / API 29, per the
   [Android reference](https://developer.android.com/reference/android/view/InputDevice); on older Android the method is missing and every
   non-virtual device counts). It is queried through JNI at the first call. Touchscreens and styluses do not have that source and built-in
   pointers are not external. A keyboard cover's touchpad is reported by Android as an *external* mouse-source device, so it counts (it produces a pointer);
   on the test tablet the log reads `auto scanned 11 input device(s); mouse present: pogo_touchpad`. Choose `touch` in `eeex.conf` if that is unwanted.
4. **Java edit (approved):** the patcher applies the two-code-unit change of fact 2, located by structure (names and branch targets, not fixed
   offsets), verified before writing, with the DEX checksum and SHA-1 recomputed, and refuses loudly if the shape is not found (`--skip-java-fixes`
   opts out). It handles two shapes of the method: the 2.7.3.2 builds (fact 2) and PST (fact 8). It applies in every mode: a mouse always acts as a mouse.
5. **Native hooks** (`src/desktop_input.cpp`): `CChitin::IsTouchUI` (mode), `SDL_ShowCursor` (records the engine's hide/show request) and
   `onNativeMouse` (turns MOVE-with-button into HOVER_MOVE, remembers that a button is held, and applies the pointer request on the Android UI
   thread through JNI `View.setPointerIcon(PointerIcon.getSystemIcon(TYPE_NULL))`, `src/android_input.cpp`). The pointer is hidden exactly when the engine asks for it.
   Five gesture natives (`onNativeTap`, `LongTap`, `DoubleTap`, `Pan`, `Fling`) are dropped while a mouse button is held, **in every mode** (the DEX edit applies in every mode; fact 11); a finger is
   unaffected because no button is held. `BGGetPrivateProfileInt` is hooked for the hardware-cursor option (fact 9).
6. **Short functions get a veneer** (fact 1): a 16-byte `ldr x16,#8; br x16; .quad` page placed within 112 MiB of the target by reading
   `/proc/self/maps`. *Superseded:* this module no longer contains that code. The loader does it itself since v0.1.0-alpha.4
   (InfinityLoader-Android [ADR-0007](https://github.com/4Luke4/InfinityLoader-Android/blob/main/docs/adr/0007-short-function-veneer.md)), and this
   repository pins that release; `src/near_island*` and its tests were removed.
   *Device check of the removal (2026-12-14, the same tablet):* a loader built from the `v0.1.0-alpha.4` source (commit `0f73a1ae...`, no instrumentation)
   plus this module without its own veneer, signed with the test key. IWD:EE 2.7.3.2, 6 launches: all 10 hooks installed every time, and on 2 launches
   the replacement was out of reach of a 4-byte branch and the loader built 7 veneers (`... installed ... via veneer`); 0 `not installed`, 0 loader warnings or errors,
   0 crashes, the module's desktop-UI decision logged each time. PST:EE 3.2.2.0, 5 launches: all 9 hooks installed, the replacement was in reach every time
   (no veneer needed), 0 problems. A second PST session with the same APK: on its first launch the module's replacement was naturally out of reach (no forcing, no instrumentation)
   and the loader built 7 veneers (`CChitin::IsTouchUI` 8 B, `onNativeTap`/`LongTap`/`DoubleTap` 12 B, `onNativePan`/`Fling` 4 B, `onNativeMouse` 12 B) - 9 hooks installed, 0 `not installed`,
   0 loader warnings or errors, the desktop-UI decision logged, the process still running afterwards; the 10 following launches were in reach (9 hooks, 0 veneers, no crash), i.e. 1 natural veneer launch in 16 PST launches with this module. Libraries: `libEEex.so` sha256 `cec73113...e7b07`, `libInfinityLoader.so` sha256 `dfd8d2cd...4993`; IWD APK `2fafa83e...9f00`, PST APK `36771eb5...f7a363a1`.

## Final verification (one tree, both games; the buttons and finger input)

Both games were rebuilt from commit `d2d2299` and installed in place: `libEEex.so` sha256 `b7336801894716a77f251fe078ad6320f385bfbb82d56e9b3f77081105beff80`, IWD APK `f8772d98975c800d1a92ae907a16986d27fb416501f29768760871ecdd51ffcb`, PST APK `8f60b05f07a8954e67c75769c32673caa72174632c8d675f9b2bf979abd1753d` (loader as above). On that build the maintainer confirmed, with the mouse attached and `auto`: **IWD** - finger tap and swipe, mouse left drag, right-button drag and the cursor all work; **PST** - finger tap and swipe, mouse left drag and right-click work, and the classic action bar shows with `Use Touch Actionbar` = 0. Later commits (`be2327e`, the Data Folder read) only change the one-time mode decision; the buttons and finger input were not re-run after them, the mode decision was re-verified in fact 12. The maintainer chose to leave that option to the player (it is **not** forced in desktop mode, unlike the hardware-cursor option).

## Data Folder verification

Built from the tree of commit `be2327e` (the template and the patcher were committed after it; they do not change the module): IWD APK sha256 `c6b16408df4ce3c579cc25ea7dcd8dc0ebfbb8bbdf89bf2093909594fc447cf7`, PST APK sha256 `40f3cb402d101adc266c075cac38abb1b1b8dc750198aa8404d5fb6238543a39`. Results are in fact 12. The test files were removed from the maintainer's folders afterwards.

## Consequences

- With `touch` mode explicitly chosen and a mouse attached, the mouse now clicks (a left drag no longer pans, because the Java fix is global); use
  the touchscreen to pan. Without a mouse nothing changes.
- A mouse event sequence interrupted by `ACTION_CANCEL` with a button down leaves SDL's button logically pressed until the next click (the old
  code released it on any other action). The module's own "button held" state, which drives the gesture suppression, is cleared on a cancel (unit-tested);
  the SDL button state is not. Unverified in practice (a mouse unplugged mid-drag was not tried).
- The in-game (software) cursor is drawn once per frame, while the Android pointer is composed by the system with lower latency; the maintainer finds the
  Android arrow smoother. This is an expectation from how the two are drawn, **not measured**. A smoother alternative would be to give the system the game's cursor
  art as a custom `PointerIcon` (not done).
- Saves written in one mode and loaded in the other, and `Baldur.lua` written by each mode, are untested (`IsTouchUI()` is also read by the save
  and option code).

## Build provenance

Loader: InfinityLoader-Android `3a97b0e` (its `src/` and `include/` equal tag `v0.1.0-alpha.2`), `libInfinityLoader.so` sha256 `7cfe35a721b89d55dd30ee63c234139d69d896e106d8e6717d422e70173df619`.
The auditable build is the one in *Final verification* above (commit `d2d2299`, hashes there and in `/home/drizzt/eeex-test/FINAL-HASHES.txt`). Earlier iterations of the same
day used earlier trees; their results are the facts above, and the final build re-checked buttons and finger input on both games. All builds were made locally, not by CI,
and signed with a throw-away test key kept outside the repository.

## Pending

- `auto` with no pointing device attached (not tested: the tablet's keyboard cover counts as a mouse; `touch` was tested through `eeex.conf`).
- Whether the game's Reload really copies `eeex.conf` into the files folder (assumed from `importFiles()`, not run).
- The Data Folder is only read if the game has restored its URI by the first `IsTouchUI()` call (true on the device); if not, the module falls back to the app files folder and logs why (`no Data Folder chosen` / `not in the Data Folder` / `Data Folder not readable`). A player who changes the file must restart the game.
- BG, BG2, SoD (same library as IWD but not run), other devices, ROMs and ABIs (the hook backend exists for arm64 only).
- PST: the default stays `auto` (the maintainer asked for a test first; it passed). Not tested separately: the Java edit without the gesture suppression and vice versa; a finger touching while a mouse button is held; PST with its mobile action bar (the option `Use Touch Actionbar`) - only the buttons were checked with it on.
- Gesture suppression is on in every mode while a mouse button is held. With `input_mode = touch` and a mouse attached on PST this was not tried.
- Attaching a mouse after the game started (needs a restart); a runtime switch would have to re-run the UI loaders.
- A systematic pass through every screen in desktop mode; save/option compatibility between modes.
- ~~Move the short-function veneer into InfinityLoader-Android's AArch64 backend~~ done (loader v0.1.0-alpha.4, ADR-0007). Still open: a loader service to patch code in place.
