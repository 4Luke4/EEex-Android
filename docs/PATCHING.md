# Patching your game with EEex-Android (Termux + Python)

> **Honest status.** The patcher is tested on a Linux host: it produces an APK that `apksigner`
> verifies (v1, v2 and v3 signatures) and whose engine library lists `libEEex.so` as a dependency. A patched
> Baldur's Gate: EE 2.7.3.2 was installed on **one** arm64 phone (Android 14) and reaches its main menu with
> the loader and EEex running ([ADR-0005 in InfinityLoader-Android](https://github.com/4Luke4/InfinityLoader-Android/blob/main/docs/adr/0005-keep-exec-while-patching.md)).
> **The loader of `v0.1.0-alpha.1` crashes the game at start-up** (fixed in InfinityLoader-Android ADR-0005);
> use an EEex-Android release newer than `v0.1.0-alpha.1`, which bundles a fixed loader. The other four games and
> other devices are untested, and the EEex API itself is not implemented, so a
> patched game only gains the first tweak (the `dialog.tlk` override, section 9b, confirmed working on a
> real arm64 device) and the desktop mouse/keyboard mode of section 9c (tested on IWD:EE and PST:EE on one tablet), and otherwise runs vanilla. Items marked **(unverified)** below have not been confirmed.

## 0. Quick path: one script does everything (Termux only, no computer)

**Status:** the logic is unit-tested with a scripted `adb`. On one Xiaomi phone (model 2107113SG, Android 14; `adb` from a host over Wireless debugging) these
device steps are verified: `pm path` and `adb pull` of the installed IWD and PST APKs (recognised as vanilla), `--dry-run` of both,
`df`/`du`, and the verified copy (`cp -r` + `find -exec sha256sum`) of `Android/data/<pkg>/files` (21 files) and of a 1.8 GB OBB into a scratch
folder. A **complete fresh install** was also run on PST:EE 3.2.2.0 on that phone (host `adb`, test key): vanilla APK and the 1.8 GB OBB backed up and verified, uninstall, install, OBB restored (identical SHA-256, owner `shell`), resume marker cleared, and the game process started with `InfinityLoader ... module 'EEex' initialised` in the log. That PST had no `Android/data/<pkg>/files` folder, so restoring game files was not exercised.
**Not yet verified:** running it inside Termux itself, the in-place upgrade (same key), the refusal with a different key inside the script, restoring `Android/data/<pkg>/files`, and the points marked **(unverified)** below.

`eeex_install.py` automates sections 4-7 below: it talks to the phone's own `adb` daemon through Android's
*Wireless debugging*, pulls the installed vanilla APK, backs up `Android/obb/<package>` and `Android/data/<package>/files`
**on the device** (the adb shell may read them; Termux cannot), patches and signs, installs, and restores.

```sh
pkg update
pkg install python patchelf apksigner android-tools curl
termux-setup-storage            # optional; not needed by the script
```

Pick the release. The first command asks GitHub's public API (no login) for the **newest stable release, or the newest
release if there is no stable one** (all releases so far are pre-releases); to use another release set `TAG` yourself,
for example `TAG=v0.1.0-alpha.5`. Then download the installer files with plain `curl` and check them.
`eeex_install.py` exists only in releases **after** `v0.1.0-alpha.4`; for older tags the download fails with 404.

```sh
TAG=$(curl -fsSL https://api.github.com/repos/4Luke4/EEex-Android/releases | python -c 'import json,sys; r=[x for x in json.load(sys.stdin) if not x["draft"]]; print(([x for x in r if not x["prerelease"]] or r)[0]["tag_name"])')
echo "$TAG"
mkdir -p ~/eeex && cd ~/eeex
for f in SHA256SUMS eeex_install.py patch_apk.py games.json VERSION; do
  curl -fsSLO "https://github.com/4Luke4/EEex-Android/releases/download/$TAG/$f"   # or: wget "<same URL>"
done
sha256sum -c SHA256SUMS --ignore-missing      # the files above must say OK
```

`gh release download "$TAG" -R 4Luke4/EEex-Android -p ...` is an alternative, but **it asked for `gh auth login` in the
maintainer's Termux (gh 2.95, unverified cause)**, although it worked without login with gh 2.106 on a PC. Prefer `curl`,
or run `gh auth login` once.

Open **Settings > Developer options > Wireless debugging** and enable it, with Termux and Settings in split-screen so
you can read the numbers while typing. Then:

```sh
python eeex_install.py --dry-run     # connects, inspects, validates; changes nothing
python eeex_install.py               # the real run
```

It asks for the pairing address and six-digit code (*Pair device with pairing code*) once, then for the
IP:PORT shown on the main Wireless debugging screen. Options: `--game iwd|bg1|bg2|sod|pst`, `--backup-dir` (a folder
**on the device**, default `/sdcard/EEex-Backup`), `--keystore`, `--tag TAG|latest`, `--libs DIR` (skip the download), `--vanilla-apk PATH` (see below), `--verify-log`.

What it guarantees:

- Libraries are downloaded from the release and checked against its `SHA256SUMS`; the game APK against `games.json`.
- The vanilla APK, OBB and game files are copied to `--backup-dir` and compared file by file (SHA-256). Backups are never
  overwritten or deleted. The vanilla APK stays there for later updates.
- The **only** destructive step (uninstalling the original) happens after that and needs you to type the package name.
- Running it again on an already patched game compares the signing certificates: with the same key it updates in place
  (`adb install -r`; data and OBB stay), with a different key it stops before touching anything.
- If the install fails after the uninstall (for example `INSTALL_FAILED_USER_RESTRICTED`), nothing is lost: run the same command again; with a complete backup it finishes the job (install if the game is missing, then restore the OBB and game files, replacing a half-restored copy).
- A game you patched by hand earlier has no saved vanilla APK: pass your original with `--vanilla-apk "Icewind Dale_2.7.3.2.apk"` (checked against `games.json`) to upgrade it in place with the same `--keystore`.
- After a fresh install, select *Options -> Data Folder* in the game again: the folder grant belonged to the old installation **(unverified)**.
- Restoring `Android/data/<package>/files` through the adb shell may leave files owned by the shell user instead of the game **(unverified)**.

If a step fails, the message says what to fix; the manual procedure below (sections 3-8) remains valid and uses the same files.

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
   read `Android/data`. Section 0's `eeex_install.py` copies it for you through Wireless-debugging `adb`; by hand, use a file manager that supports it or a computer over USB.
3. **Keep your signing key.** It is created once at `~/.eeex/eeex.keystore` (+ `.pass`). Updating the
   patched game later requires the *same key*; if you lose it, you must uninstall again.
4. **Play licensing.** The APKs contain Google Play billing/licensing code. On the one phone tested
   (BG:EE 2.7.3.2) the licence check still answered and the re-signed game started normally; other
   games and devices are **(unverified)**.
5. This modifies a copy of a game you bought. Do not share the patched APK. See [LICENSE.md](../LICENSE.md).

## 3. Prepare Termux

Install Termux from either source (both work for this task):

- the [official Google Play Store version](https://play.google.com/store/apps/details?id=com.termux&hl=en), or
- the builds listed on the [Termux site](https://termux.dev).

Then:

```sh
pkg update
pkg install python patchelf apksigner     # apksigner pulls in the JDK (keytool)
termux-setup-storage                       # lets Termux read /sdcard (Downloads)
```

These package names exist in `termux/termux-packages`. `apksigner` depends on `openjdk-21`, which
provides `keytool`.

## 4. Get the game APK

Use the single APK of a supported build. The easiest way to get the APK files of the games you own is
[App Manager](https://f-droid.org/en/packages/io.github.muntashirakon.AppManager/) (F-Droid): install it,
open the game's entry in its app list and use its APK export/share function and save the APK somewhere
Termux can read, such as your Download folder (exact menu names **(unverified)**; they depend on the App Manager version). Then, in
Termux, copy it to `~/game.apk` (for example `cp ~/storage/downloads/<file>.apk ~/game.apk`, after
`termux-setup-storage`; the `storage/downloads` link name is **(unverified)**).

Alternative **(unverified in Termux)**: `pm path <package>` prints the installed APK path (the package
names are in the README); copy that file to `~/game.apk`. If your game is installed as split APKs (a list
of several paths), this patcher cannot use it yet; use the standalone APK you purchased. Check that the
file is a supported build: `python patch_apk.py --dry-run` (section 6) reports `recognised: <game> <version>`
or refuses it.

## 5. Get the libraries

The patcher needs, per CPU architecture (ABI), one `libEEex-<abi>.so` and one matching
`libInfinityLoader-<abi>.so`, plus `patch_apk.py` and `games.json` from the same release.

**Everything comes from one place: the [EEex-Android releases page](https://github.com/4Luke4/EEex-Android/releases).**
Each release after `v0.1.0-alpha.1` contains the loader library, built by the release workflow from the
InfinityLoader-Android commit recorded in the release notes (and in `tools/loader.lock.json`).
[InfinityLoader-Android](https://github.com/4Luke4/InfinityLoader-Android) is the engine layer of this project
and is **not** meant to be installed on its own; its releases carry no downloadable files.

> `v0.1.0-alpha.1` does not bundle the loader and is superseded: the loader that was published for it crashes
> the game at start-up. Use a newer EEex-Android release.

Download the files of the release for your phone's ABI (`arm64-v8a` for virtually every current phone) into
the layout below and verify them. `$TAG` is the release you chose (section 0 shows how to look it up):

```sh
mkdir -p ~/eeex ~/eeex-libs
cd ~/eeex-libs
# TAG as in section 0 (newest stable release, else the newest release); plain curl needs no GitHub login
for f in SHA256SUMS libEEex-arm64-v8a.so libInfinityLoader-arm64-v8a.so patch_apk.py games.json; do
  curl -fsSLO "https://github.com/4Luke4/EEex-Android/releases/download/$TAG/$f"
done
sha256sum -c SHA256SUMS --ignore-missing    # every line must say OK
mv patch_apk.py games.json ~/eeex/
```

### Example layout in Termux

After sections 4 and 5 your home directory (`$HOME`, i.e. `/data/data/com.termux/files/home`) looks like
this. The names are exactly what `patch_apk.py` looks for (`libEEex-<abi>.so` and
`libInfinityLoader-<abi>.so` in `--libs`); only the parent directories are your choice.

```text
~                                         # /data/data/com.termux/files/home
├── game.apk                              # your own Beamdog APK (section 4)            [input]
├── patched.apk                           # written by patch_apk.py (section 6)          [output]
├── eeex/                                 # the patcher; the two files must stay together
│   ├── patch_apk.py
│   └── games.json
├── eeex-libs/                            # --libs points here
│   ├── SHA256SUMS
│   ├── libEEex-arm64-v8a.so
│   ├── libInfinityLoader-arm64-v8a.so
│   └── ...                               # same two files per other ABI (armeabi-v7a, x86, x86_64)
├── .eeex/                                # created on the first patch; KEEP IT (section 2)
│   ├── eeex.keystore                     # your signing key
│   └── eeex.keystore.pass                # its password
└── storage/                              # created by termux-setup-storage
    └── downloads -> /storage/emulated/0/Download    # copy patched.apk here to install it (link name (unverified))
```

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

## 8. Check that EEex loaded (`adb`)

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

From Termux itself, `python eeex_install.py --verify-log` starts the game and prints the `EEex`/`InfinityLoader` log lines, and plain
`adb logcat -s EEex InfinityLoader` works there after the pairing of section 0 **(unverified: both were only run from a host `adb`)**.

## 9. Installing mods

After the patched APK is installed, install mods with WeiDU as usual. A native Android WeiDU build for
Termux: <https://github.com/4Luke4/weidu/blob/android/.github/workflows/android-aarch64-termux.yml>.
Mods that call EEex functions will only work once the corresponding function is implemented; check
[`api/eeex_api.json`](../api/eeex_api.json) or run `python3 tools/check_api.py`.

## 9b. Replacing game text (`dialog.tlk` override, 2.7.3.2 builds, arm64-v8a)

**Status: works** on a real arm64 Android device with a 2.7.3.2 build ([ADR-0002](adr/0002-dialog-tlk-override.md)).
Other games, `dialogf.tlk` and other ABIs are not confirmed yet.

The first tweak backports to the 2.7.3.2 games the `dialog.tlk` override that is exclusive to Planescape:
Torment: EE (which already has it, so the tweak is not installed there). Steps, as documented by Beamdog
and confirmed on a 2.7.3.2 build:

1. Start the patched game and, in the start menu after boot, open **Options -> Data Folder**.
2. Press **Select Folder** and pick the folder to use for future exports/imports.
3. Put your modified text file in that folder as **`override/dialog.tlk`** (a `override` sub-folder
   containing `dialog.tlk`). It must be a valid `TLK ` file, otherwise the game silently uses the next
   candidate.
4. Press **Reload**: the game quits and reboots.
5. After the reload the new or edited strings are displayed.

Per-language files in `override/<LANG>/dialog.tlk` are tried first; whether the `<LANG>` value matches your
language folder is **(unverified)** (only the plain `override/dialog.tlk` is confirmed). With `adb`,
`adb logcat -s EEex` shows `dialog.tlk override loaded: <path>` and the exact path used.

## 9c. Mouse and keyboard (arm64-v8a)

Out of the box the Android games run their *touch* UI, so an external mouse has no hover, no edge scrolling and a wrong pointer. A patched
game can switch to the engine's *desktop* UI (details, evidence and limits: [ADR-0004](adr/0004-desktop-input.md)). **Tested on IWD:EE 2.7.3.2 and PST:EE 3.2.2.0 on one tablet with a Bluetooth mouse**; BG, BG2 and SoD share IWD's library but were not run. **PST** (3.2.2.0) was tested the same way on the same tablet: hover, edge scrolling, the in-game cursor and both mouse buttons work. PST also has its own option *Use Touch Actionbar* (a mobile action bar, on by default on Android); switch it off in PST's options for the classic action bar, the module does not change it. It gives: hover and tooltips, edge scrolling, the in-game cursor (the Android arrow is hidden), a working right-button drag (formation) and a
left-button selection box. The patcher also changes two instructions in the game's Java code for this; `--skip-java-fixes` leaves them out.

Modes (`input_mode`): `auto` (**default**: desktop UI if a mouse is attached **when the game starts**), `desktop` (always) and `touch` (never, like the
unpatched game). To choose explicitly, copy the commented settings file **`eeex.conf`** into the **Data Folder** you chose in the game under *Options -> Data Folder*
(the folder that holds your `save` folder) and edit the `input_mode` line. The patcher writes a ready-to-copy `eeex.conf` next to the patched APK (it never overwrites
an existing one); the same text is [`docs/eeex.conf`](eeex.conf). The game reads it each time it **starts** straight from that folder (no *Reload* needed); verified on both
tested games. Copying it with an ordinary file manager (no computer) was verified on IWD; PST was only tested with `adb push`. Only if **no** Data Folder is chosen (or it cannot be read) is
the file read from `Android/data/<package>/files` instead (needs `adb` on Android 11+); a chosen Data Folder without an `eeex.conf` means the default, so a stale copy that the game's *Reload*
may have made in that folder is ignored. The file contains:

```
# eeex.conf - settings for EEex-Android ...   (the real file explains every line)
input_mode = auto
```

`input_mode` is `touch`, `desktop` or `auto`; a comment must be on its own line (text after a value is part of the value).

Notes:
- The mode is read once per start; attach the mouse before starting the game. A keyboard cover's touchpad counts as a mouse.
- In desktop mode the game always uses its own cursor, whatever the saved *hardware mouse cursor* option says (it appears as off, and saving the options stores it off); switching it on again in the options screen brings back the Android arrow. The game's cursor is drawn once per frame and can feel less smooth than the Android arrow.
- A wrong value in `eeex.conf` is ignored (the default applies) and reported in `adb logcat -s EEex`.
- Developers can override the file with `adb shell setprop debug.eeex.input_mode desktop|touch|auto` (resets at reboot), and log the game's mouse events with `adb shell setprop debug.eeex.trace_mouse 1` (button presses only, `adb logcat -s EEex`).
- **(unverified)** Saves and options written in one mode and loaded in the other: back up your saves first.

## 10. Troubleshooting

| Symptom | Cause / fix |
| --- | --- |
| `required tool 'patchelf' was not found` | `pkg install patchelf` (similarly `apksigner`) |
| `this APK is not a known supported build` | different version/source; use a supported build |
| `<lib> is not a arm64-v8a library` | you mixed libraries of different architectures |
| Android: "App not installed" | the original is still installed (uninstall it), or a split APK was used |
| `INSTALL_FAILED_USER_RESTRICTED` from `adb install` (Xiaomi/MIUI) | enable Developer options > *Install via USB* and accept the prompt on the phone, then retry |
| Game closes on start with a `libBaldursGate.so (CTlkTable::CTlkTable()+0)` SIGSEGV backtrace | you used the loader of `v0.1.0-alpha.1`; use a newer EEex-Android release |
| Game closes on start | capture `adb logcat`; report it - this is exactly what the first device test must reveal |
