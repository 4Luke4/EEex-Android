# Patching your game with EEex-Android (Termux + Python)

> **Honest status.** The patcher is tested on a Linux host: it produces an APK that `apksigner`
> verifies (v1, v2 and v3 signatures) and whose engine library lists `libEEex.so` as a dependency. A patched
> Baldur's Gate: EE 2.7.3.2 was installed on **one** arm64 phone (Android 14) and reaches its main menu with
> the loader and EEex running ([ADR-0005 in InfinityLoader-Android](https://github.com/4Luke4/InfinityLoader-Android/blob/main/docs/adr/0005-keep-exec-while-patching.md)).
> **This needs an InfinityLoader-Android build newer than `v0.1.0-alpha.1`: the released `v0.1.0-alpha.1`
> loader crashes the game at start-up** (fixed in InfinityLoader-Android ADR-0005). The other four games and
> other devices are untested, and the EEex API itself is not implemented, so a
> patched game currently runs vanilla. Items marked **(unverified)** below have not been confirmed.

## 1. What this does

You own an Enhanced Edition APK. `patch_apk.py` copies it, changes the game's native library so that it
also loads `libEEex.so` (which loads `libInfinityLoader.so` first), adds those libraries, removes Beamdog's
signature and signs the result with **your own key**. Nothing is uploaded; nothing is downloaded by the
script. WeiDU plays no part in this - it is only used *after* patching, to install mods.

Supported builds (exact files, identified by SHA-256 in [`tools/games.json`](../tools/games.json)):

| Game | Version |
| --- | --- |
| Baldur's Gate: EE, Baldur's Gate II: EE, Icewind Dale: EE, Siege of Dragonspear | 2.7.3.2 |
| Planescape: Torment: EE | 3.2.2.0 |

Any other build is refused unless you pass `--allow-unverified` (at your own risk).

## 2. Before you start - read this

1. **The patched app is signed by you, not Beamdog.** Android will not install it over the original.
   You must **uninstall the original first**, which deletes the game's app data.
   **Uninstalling also deletes the game's expansion files** `Android/obb/<package>/main.<versionCode>.<package>.obb`
   and `patch.<versionCode>.<package>.obb` (about 3 GB for BG:EE; verified). Copy that folder somewhere
   safe first (e.g. `cp` into `/sdcard/Download`) and copy it back after installing the patched APK; the game
   then reports the files as found and does not re-download them.
2. **Back up your saves first.** Where the games keep saves on Android **(unverified)**: most likely
   `Android/data/<package>/files` in shared storage (packages are in the table in the README). Copy that
   folder somewhere safe *before* uninstalling. On Android 11+ regular file managers and Termux cannot
   read `Android/data`; use a file manager that supports it or a computer over USB.
3. **Keep your signing key.** It is created once at `~/.eeex/eeex.keystore` (+ `.pass`). Updating the
   patched game later requires the *same key*; if you lose it, you must uninstall again.
4. **Play licensing.** The APKs contain Google Play billing/licensing code. On the one phone tested
   (BG:EE 2.7.3.2) the licence check still answered and the re-signed game started normally; other
   games and devices are **(unverified)**.
5. This modifies a copy of a game you bought. Do not share the patched APK. See [LICENSE.md](../LICENSE.md).

## 3. Prepare Termux

Install [Termux](https://termux.dev) (see its site for the currently recommended source), then:

```sh
pkg update
pkg install python patchelf apksigner     # apksigner pulls in the JDK (keytool)
termux-setup-storage                       # lets Termux read /sdcard (Downloads)
```

These package names exist in `termux/termux-packages`. `apksigner` depends on `openjdk-21`, which
provides `keytool`.

## 4. Get the game APK

Use the single APK of a supported build. Ways to obtain it from your own device **(unverified in
Termux)**: `pm path <package>` prints the installed APK path (the package names are in the README);
copy that file to `~/game.apk`. If your game is installed as split APKs (a list of several paths), this
patcher cannot use it yet; use an APK exporter that merges them or the standalone APK you purchased.

## 5. Get the libraries

You need **two** sets of release assets (one library per CPU architecture each):

| From | Files |
| --- | --- |
| EEex-Android release | `libEEex-<abi>.so`, `patch_apk.py`, `games.json`, `SHA256SUMS` |
| InfinityLoader-Android release | `libInfinityLoader-<abi>.so`, `SHA256SUMS` |

Put them in one directory, e.g. `~/eeex-libs`, and keep `patch_apk.py` and `games.json` together:

```sh
mkdir -p ~/eeex && cd ~/eeex          # patch_apk.py + games.json here
mkdir -p ~/eeex-libs                  # the .so files here
sha256sum -c SHA256SUMS               # run next to each downloaded SHA256SUMS; every line must say OK
```

> While the repositories are private, release assets need an authenticated download (for example the
> `gh` CLI, `pkg install gh`, then `gh release download`).

## 6. Patch and sign

```sh
cd ~/eeex
python patch_apk.py --dry-run --apk ~/game.apk --libs ~/eeex-libs   # check everything first
python patch_apk.py           --apk ~/game.apk --libs ~/eeex-libs --out ~/patched.apk
```

What you should see: `recognised: <game> <version>`, the list of patched ABIs, the new `DT_NEEDED` list
(starting with `libEEex.so`), `Verified using v1/v2/v3 scheme ... true`, and `DONE`. Any failure prints
what went wrong and how to fix it (unknown APK, wrong-architecture library, missing tool, ...).

Useful options: `--abis arm64-v8a` (patch only the ABIs your phone uses; other ABIs are removed),
`--keystore PATH`, `--skip-sign`, `--allow-unverified`. Run with `--help` for all.

## 7. Install

1. Back up saves (section 2), then uninstall the original game.
2. Open `~/patched.apk` from a file manager (copy it to `/sdcard/Download` first) and allow
   "install unknown apps" for that file manager when asked.
3. Start the game. Right now you should get the **vanilla** game; that means the patch is harmless.

## 8. Check that EEex loaded (needs a computer with `adb`)

```sh
adb logcat -s EEex InfinityLoader
```

Expected today: `InfinityLoader <version> starting`, then `EEex-Android <version>: loader ...` and
`EEex Lua API is not implemented yet`, followed on supported arm64-v8a builds by `dialog.tlk override installed`
(or a line naming why it was not installed). The Lua API itself is not implemented yet. No such lines mean the libraries were not loaded:
open an issue with the full log.

If the game closes at start-up, capture `adb logcat -b all -d` right after the crash and look for
`Fatal signal` and the `DEBUG` backtrace. With the Nix dev shell no global install is needed:
`nix develop -c adb pair <ip>:<pairing-port>`, then `nix develop -c adb connect <ip>:<port>`.

## 9. Installing mods

After the patched APK is installed, install mods with WeiDU as usual. A native Android WeiDU build for
Termux: <https://github.com/4Luke4/weidu/blob/android/.github/workflows/android-aarch64-termux.yml>.
Mods that call EEex functions will only work once the corresponding function is implemented; check
[`api/eeex_api.json`](../api/eeex_api.json) or run `python3 tools/check_api.py`.

## 9b. Replacing game text (`dialog.tlk` override, 2.7.3.2 builds, arm64-v8a)

Once the first tweak is active, the game looks for `override/<LANG>/dialog.tlk` and then
`override/dialog.tlk` inside the game's writable data directory (the engine's `home:/`) before it falls
back to its own file; `dialogf.tlk` works the same way. When an override is used, `adb logcat -s EEex` shows
`dialog.tlk override loaded: <path>`. The exact directory `home:/` maps to on Android, and the value of
`<LANG>`, are **(unverified)** until the first device test; check the log line for the path actually used.
The file must be a valid `TLK ` file, otherwise the game silently uses the next candidate.

## 10. Troubleshooting

| Symptom | Cause / fix |
| --- | --- |
| `required tool 'patchelf' was not found` | `pkg install patchelf` (similarly `apksigner`) |
| `this APK is not a known supported build` | different version/source; use a supported build |
| `<lib> is not a arm64-v8a library` | you mixed libraries of different architectures |
| Android: "App not installed" | the original is still installed (uninstall it), or a split APK was used |
| `INSTALL_FAILED_USER_RESTRICTED` from `adb install` (Xiaomi/MIUI) | enable Developer options > *Install via USB* and accept the prompt on the phone, then retry |
| Game closes on start with a `libBaldursGate.so (CTlkTable::CTlkTable()+0)` SIGSEGV backtrace | you used the `v0.1.0-alpha.1` `libInfinityLoader`; use a newer build |
| Game closes on start | capture `adb logcat`; report it - this is exactly what the first device test must reveal |
