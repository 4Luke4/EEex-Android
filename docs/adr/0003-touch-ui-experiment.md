# ADR-0003: Experiment - turn the engine's touch UI off for external mouse use

- **Status:** Superseded in part by [ADR-0004](0004-desktop-input.md): the opt-in property `debug.eeex.touch_ui` described below became `debug.eeex.input_mode` (touch/desktop/auto, default `auto`), and the 4-byte-branch reach assumption proved unreliable (ADR-0004 fact 1). The device results below stand. Originally: experimental, **off by default**. Device-tested once: IWD:EE 2.7.3.2, arm64-v8a, OnePlus Pad 3 (Android 16),
  Logitech MX Master 3S over Bluetooth. Other games, devices and ABIs are untested.
- **Date:** 2026-12-13
- **Deciders:** project maintainer
- **Relates to:** InfinityLoader-Android ADR-0006 (the analysis behind it), ADR-0002 of this repo (same hook mechanism).

## Context

InfinityLoader-Android ADR-0006 found that `CChitin::IsTouchUI()` is a constant `return 1` in the Android builds and that
`CScreenWorld::OnMouseMove` returns early when it is true, so hover and edge scrolling never run with an external mouse.
This experiment answers: *what happens if that function returns 0?*

## Decision

1. `src/touch_ui_override.cpp` hooks the exported `_ZN7CChitin9IsTouchUIEv` (8 bytes) and replaces it with a function that
   returns 0. The loader patches it with a single 4-byte `b` (the replacement is within +-128 MiB), so the hook works on this
   device.
2. **Opt-in.** The hook is installed only when the Android system property `debug.eeex.touch_ui` is `off` when the game
   starts (`auto`, empty or unset: nothing is touched, not even a symbol lookup; any other value is logged and ignored).
   The pure decision lives in `src/touch_ui_mode.*` and is host-tested (`tests/test_touch_ui_mode.cpp`).
   Why opt-in: the function also steers option loading, panel setup, the Lua UI loader and menu drawing, and only one
   game on one device was tried. Making touch users get the desktop UI would be a regression for them.
3. The property is a **developer switch**, not the final user interface (`adb shell setprop` needs a computer, and
   `debug.*` properties are reset by a reboot). A user-facing switch (a file in the Data Folder, or automatic detection of an
   attached mouse) is a follow-up that needs its own decision.

## Device results (IWD:EE 2.7.3.2; baseline = property unset, experiment = `off`)

| # | Result | Evidence |
| --- | --- | --- |
| 1 | The patched, re-signed game starts and reaches the title screen with the property unset; logcat shows the loader, EEex, `touch-UI experiment: not requested` and `dialog.tlk override installed`. | `adb logcat -s EEex InfinityLoader`, screenshot |
| 2 | With `off`: `hook 'CChitin::IsTouchUI' installed ... (4-byte patch ...)`, `touch-UI experiment installed`, no crash. The title screen changes to the desktop layout (a **Quit Game** button appears), which confirms the flag reaches the UI code. | logcat, screenshot |
| 3 | **Edge scrolling works** (no button held). **Hover and tooltips work.** | reported by the maintainer while using the mouse |
| 4 | **Right click opens character info but the formation drag does not work.** Before the experiment the maintainer saw right-click behave like left-click, so right-click *changed*; the drag is still broken. | reported by the maintainer |
| 5 | The **Android arrow is still drawn**. With the in-game option *show hardware cursor* disabled, the in-game cursor appears **together with** the arrow; the pointer shape does not follow the hovered object because the arrow is what is visible. | reported by the maintainer |
| 6 | Nothing else looked broken in the screens the maintainer opened (menus, options, inventory) - not a systematic check. | reported by the maintainer |

## Interpretation (not yet proven; marked as such)

- Result 5 fits InfinityLoader-Android ADR-0006 fact 16: the engine hides the system cursor with `SDL_ShowCursor(0)`, and the
  embedded SDL's Android backend has no Java-side way to hide the Android pointer (no `setPointerIcon` call in the SDL
  classes). *Pending:* confirm that `SDL_ShowCursor` is a no-op in this SDL revision.
- Result 4 fits ADR-0006 fact 17: while the right button is held Android sends `MOVE` events, and the Java layer answers the
  first of them with a right-button release, so a drag ends immediately. *Pending:* confirm with a native trace of
  `onNativeMouse` calls.
- Neither gap can be fixed from native code alone without either a Java change (the patcher already rewrites the APK, so a
  small dex edit is possible but is a new mechanism outside InfinityLoader-Android ADR-0001 and needs its own decision) or a
  JNI trick (calling `View.setPointerIcon` or clearing `SDLSurface.mouseRightClick`) whose threading is unverified.

## Build provenance (the device test)

EEex-Android `48f3e79` (working tree identical when built) with a loader built from InfinityLoader-Android `3a97b0e`, whose
`src/` and `include/` equal tag `v0.1.0-alpha.2`. `libEEex.so` sha256 `b094b62e5318a9aa6673f6c4c91503e6f6f53d958d05748f9474ff807e2f6c3d`,
`libInfinityLoader.so` sha256 `7cfe35a721b89d55dd30ee63c234139d69d896e106d8e6717d422e70173df619`, patched APK sha256
`95d03e9622bc8b73594be10faf098ee337bc334bf4dce19f4f532ab904e5e31f` (original APK `46271ab7e75f...`, identical to the installed one). Built locally, not by CI.

## Pending

- PST 3.2.2.0, the other 2.7.3.2 games, other devices and ROMs, a systematic pass through every screen with the flag on.
- A user-facing switch and a decision between "always desktop UI", "desktop UI while a mouse is attached" and "ask".
- Hiding the Android pointer and keeping the right button held (see Interpretation).
- Other ABIs (the hook backend exists for arm64 only).
- **Saves and options under the flag:** `CInfGame::SaveGame`, `CInfGame::LoadOptions` and `CBaldurChitin::LoadOptions` also read
  `IsTouchUI()`; saving in one mode and loading in the other, and `Baldur.lua` written by each mode, were not tested.
- **Reach of the 4-byte patch:** it needs `libEEex.so` within +-128 MiB of the engine library. True on this device and launch;
  library placement can differ elsewhere. If it does not hold the loader logs the refusal and the game runs untouched.
