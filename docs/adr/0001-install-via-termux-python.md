# ADR-0001: Install through a Termux/Python patcher instead of WeiDU

- **Status:** Accepted (requirement from the project owner), implementation host-tested only.
- **Date:** 2026-12-09

## Context

Upstream EEex is installed by a WeiDU mod. On Android the engine is a native library inside an APK, so
EEex cannot be dropped into a game directory: the APK itself has to be modified and re-signed.
WeiDU on Android (a native build for Termux exists) edits the game's *data*; it cannot change the
signed APK.

## Decision

- Installation is a one-time, user-run Python script (`tools/patch_apk.py`) executed in Termux. WeiDU is
  used only afterwards, for mods on top of the patched game.
- The script is **standard-library only**, delegating three jobs to tools that exist in Termux (verified
  in `termux/termux-packages`): `patchelf` (add a dependency to the engine library), `apksigner`
  (sign/verify; depends on `openjdk-21`, which provides `keytool`).
- The script refuses unknown APKs by SHA-256 (`tools/games.json`), validates our libraries' CPU
  architecture before patching, verifies its own ELF edit, and drops ABIs it could not patch.
- `zipalign` is not packaged as a standalone Termux package (**not found** in termux-packages), so the
  script aligns stored ZIP entries itself (4 bytes, the requirement for `resources.arsc`).

## Verified

On a Linux host, against a real BG 2.7.3.2 APK (arm64 libraries): the output is accepted by
`apksigner verify` (v1, v2, v3), has no misaligned stored entries, and the engine library's
`DT_NEEDED` starts with `libEEex.so`. Unit tests cover the same on a synthetic APK.

## Pending (needs a device)

- The patched APK installs and starts (Play licensing/billing code is present).
- Libraries placed under `lib/<abi>/` are found by the linker for `DT_NEEDED` (expected, because the
  manifests set `extractNativeLibs=true`).
- Data/save locations and the exact backup procedure.
