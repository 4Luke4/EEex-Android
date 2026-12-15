# ADR-0006: Automated install from Termux over the phone's own adb

- **Status:** Accepted; device behaviour **pending** (see Pending).
- **Date:** 2026-12-15
- **Deciders:** project maintainer
- **Relates to:** [ADR-0001](0001-install-via-termux-python.md)

## Context

PATCHING.md was a manual procedure. Two steps normally need a computer: copying the vanilla APK out of the
system and backing up `Android/obb/<package>` (hidden from file managers and from Termux on Android 11+).

## Decision

`tools/eeex_install.py` runs in Termux and uses `adb` (`pkg install android-tools`) connected to the same phone
through *Wireless debugging* (`adb pair`, `adb connect`; the maintainer confirmed both work from Termux). A shell started
by adb can read the installed APK and the hidden folders.

- **Backups stay on the device** (`--backup-dir`, default `/sdcard/EEex-Backup`): `cp` on the device is faster than pulling gigabytes
  into Termux and survives clearing Termux. Every copy is compared file by file with SHA-256 (`sha256sum` on the device).
- **Invariant:** the uninstall happens only after all backups are verified and the user typed the package name.
- The vanilla APK is kept in the backup so later releases can re-patch; an already patched game is detected by `libEEex.so`
  in the engine library's `DT_NEEDED`. If the installed signer equals the new signer the update is `adb install -r` (no
  data loss); otherwise the script stops.
- **Bootstrap with plain `curl`** against public release URLs. `gh release download` is only an optional alternative: it worked without login
  with gh 2.106 on a PC but **asked for `gh auth login` in the maintainer's Termux (gh 2.95; cause not established)**, so it cannot be the documented path.
- **Tag resolution:** the docs resolve the tag with the public releases API (newest stable release, otherwise the newest release; `/releases/latest`
  is not usable because it ignores pre-releases and returns 404 while there are only pre-releases). Inside the installer `--tag TAG` selects a release and
  `--tag latest` applies the same rule. **The default stays the release the script came from (`v<VERSION>`)**, because the libraries must match the patcher and
  `games.json` next to it; `latest` is opt-in for that reason. The libraries are fetched with stdlib `urllib`, so the script needs nothing beyond Python.

## Verified

- 2026-12-15, same phone: a complete fresh install of PST:EE 3.2.2.0 (backup of vanilla APK + 1.8 GB OBB verified, uninstall, install, OBB restore verified, marker cleared; the patched game starts and logs `module 'EEex' initialised`). `Android/data/<pkg>/files` did not exist, so its restore is untested.
- On one Xiaomi phone (model 2107113SG, Android 14) from a host: pairing/connect, `pm path` + pull, `--dry-run` for IWD 2.7.3.2 and PST 3.2.2.0, `df -k`/`du -sk`, `getprop ro.product.cpu.abilist`, and `cp -r src/. dst/` + `find -exec sha256sum {} +` (21 files; 1.8 GB OBB) with reuse of an identical copy.
- Logic and failure paths with a scripted adb (`tools/tests/test_eeex_install.py`); tag selection rules (unit tests) and the unauthenticated releases API returning the newest release (observed from a PC). `gh release download` login behaviour in Termux was reported by the maintainer, not reproduced here.

## Pending

- Run inside Termux itself; the in-place upgrade and the different-key refusal inside the script; restore of `Android/data/<pkg>/files`;
  ownership/visibility of restored `Android/data/<pkg>/files`; loss of the Data Folder grant after a fresh install.
