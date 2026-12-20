# EEex-Android

[![CI](https://github.com/4Luke4/EEex-Android/actions/workflows/ci.yml/badge.svg)](https://github.com/4Luke4/EEex-Android/actions/workflows/ci.yml)
[![CodeQL](https://github.com/4Luke4/EEex-Android/actions/workflows/codeql.yml/badge.svg)](https://github.com/4Luke4/EEex-Android/actions/workflows/codeql.yml)
[![Commit messages](https://github.com/4Luke4/EEex-Android/actions/workflows/commitlint.yml/badge.svg)](https://github.com/4Luke4/EEex-Android/actions/workflows/commitlint.yml)
[![Release](https://github.com/4Luke4/EEex-Android/actions/workflows/release.yml/badge.svg)](https://github.com/4Luke4/EEex-Android/actions/workflows/release.yml)
![License: source-available](https://img.shields.io/badge/license-source--available%20(proprietary)-red)
![Platform](https://img.shields.io/badge/platform-Android%205.0%2B-3DDC84?logo=android&logoColor=white)
![Installer](https://img.shields.io/badge/installer-Termux%20%2B%20Python-black?logo=termux&logoColor=white)
[![Conventional Commits](https://img.shields.io/badge/Conventional%20Commits-1.0.0-FE5196?logo=conventionalcommits&logoColor=white)](https://www.conventionalcommits.org/en/v1.0.0/)
[![Keep a Changelog](https://img.shields.io/badge/changelog-Keep%20a%20Changelog%201.1.0-E05735)](https://keepachangelog.com/en/1.1.0/)
[![SemVer](https://img.shields.io/badge/semver-2.0.0-3F4551)](https://semver.org/spec/v2.0.0.html)
[![Built with Nix](https://img.shields.io/badge/built%20with-Nix-5277C3?logo=nixos&logoColor=white)](https://nixos.org)

> **Status: early scaffold - the EEex Lua API is almost entirely unimplemented.** The Lua bridge exists and registers the natively implemented functions in the game's Lua state; so far 124 of 696 public names: `EEex_Utility_GetMicroseconds`, the bit operations and other engine-independent natives ([ADR-0011](docs/adr/0011-engine-independent-natives.md)), the memory natives `EEex_Malloc`, `EEex_Read*`, `EEex_Write*` and friends ([ADR-0012](docs/adr/0012-engine-memory-natives.md); run on one phone with PST:EE and SoD), the `EEex_Utility` iterator helpers, `EEex_Utility_DeepCopy` and the general-purpose `EEex_Utility` helpers (host-tested and run on one phone with PST:EE; see [ADR-0007](docs/adr/0007-lua-bridge.md), [ADR-0008](docs/adr/0008-lua-utility-iterators.md) and [ADR-0010](docs/adr/0010-lua-utility-helpers.md)), and the first engine-structure functions, `EEex_Utility_IterateCPtrList` ([ADR-0014](docs/adr/0014-engine-userdata-bridge.md)) and `EEex_Area_GetVisible` ([ADR-0015](docs/adr/0015-area-get-visible.md); run on one phone with PST:EE and SoD), and the userdata natives `EEex_NewUD`, `EEex_CastUD`, `EEex_FreeUD`, `EEex_LightUDToPtr` and `EEex_Utility_FreeCPtrList` ([ADR-0016](docs/adr/0016-userdata-natives.md); host-tested, the allocate/cast/free round trip also run on one phone with PST:EE and SoD). None is verified against a real mod. What exists: the APK
> patcher/re-signer, the API compatibility registry, CI and release automation, and the first tweak (the
> `dialog.tlk` override for 2.7.3.2 builds on arm64-v8a, confirmed working on a real arm64 device) and, with an external mouse attached, a desktop input mode on arm64-v8a (hover, edge scrolling, in-game cursor, working mouse buttons;
> [PATCHING.md §9c](docs/PATCHING.md), tested on IWD:EE and PST:EE on one tablet). Otherwise a patched game runs vanilla and logs
> how many Lua functions the bridge registered. Tested on one device only (arm64): with a fixed loader (the `v0.1.0-alpha.1` loader crashes the game; later releases bundle the fixed one) it starts and reaches the main menu. See [ROADMAP.md](ROADMAP.md).

EEex-Android is an **original, native Android implementation of the EEex Lua API** for Beamdog's
Enhanced Edition games, so that existing [WeiDU](https://weidu.org) mods that call `EEex_*` functions
(for example `EEex_Area_GetVisible()`) can run on the Android builds. It sits on top of
[InfinityLoader-Android](https://github.com/4Luke4/InfinityLoader-Android), which finds and hooks engine
functions.

| Game | Version | Package |
| --- | --- | --- |
| Baldur's Gate: EE | 2.7.3.2 | `com.beamdog.baldursgateenhancededition` |
| Baldur's Gate II: EE | 2.7.3.2 | `com.beamdog.baldursgateIIenhancededition` |
| Icewind Dale: EE | 2.7.3.2 | `com.beamdog.icewinddale` |
| Siege of Dragonspear | 2.7.3.2 | `com.beamdog.siegeofdragonspear` |
| Planescape: Torment: EE | 3.2.2.0 | `com.beamdog.pstee` |

## How you install it (Termux + Python, **not** WeiDU)

Unlike upstream EEex, EEex-Android is **not installed with WeiDU**. You patch your own legally purchased
APK on the phone with a Python script in [Termux](https://termux.dev), re-sign it with your own key, and
install the result. WeiDU is used *afterwards*, only to install mods on top of the patched game.

```sh
pkg install python patchelf apksigner android-tools curl   # in Termux
python eeex_install.py    # pairs with the phone's own adb, backs up, patches, signs, installs, restores
```

`eeex_install.py` needs no computer: it uses *Wireless debugging* to read the installed APK and back up the hidden
`Android/obb` folder. The lower-level `patch_apk.py --apk Game.apk --libs ~/eeex-libs` is still available.

The complete, step-by-step guide - including what to back up, why you must uninstall the original
first, and what is not yet verified - is **[docs/PATCHING.md](docs/PATCHING.md)**.

## API compatibility

[`api/eeex_api.json`](api/eeex_api.json) records the Lua function names of upstream EEex that mods can call
(names and parameter lists only) with an implementation status: 893 functions defined in Lua, 62 aliases,
10 indented (nested) Lua definitions, and 88 functions that upstream Lua calls but defines nowhere in Lua (probably native; parameters unknown;
a lower bound). 696 of the 1,053 entries are public.
`python3 tools/check_api.py` validates it and prints coverage (currently 185 of 696 public names implemented, 26.6 %, none verified). The registry
covers the engine userdata types only as far as they are implemented (`CPtrList`, the area chain, `C2DArray`; ADR-0014/0015/0023), not native functions that upstream
Lua never calls itself, or the type aliases of `EEex_Alias.lua`; see the ROADMAP.

## Building (contributors)

> **Nix needs two experimental features.** If a command fails with *experimental Nix feature 'nix-command' is disabled*, either enable them once
> (`mkdir -p ~/.config/nix && echo 'experimental-features = nix-command flakes' >> ~/.config/nix/nix.conf`) or add
> `--extra-experimental-features 'nix-command flakes'` after `nix` (for example `nix --extra-experimental-features 'nix-command flakes' develop -c hk check --all`).

```sh
nix develop                                   # pinned toolchain (first run downloads ~1 GB)
nix develop -c tools/build_android.sh         # libEEex.so for the 4 ABIs, structurally verified
nix develop -c python3 -m unittest discover -s tools/tests -t tools   # incl. patcher end-to-end test
nix develop -c hk check --all                 # all linters (same as CI)
```

| Path | Purpose |
| --- | --- |
| `src/`, `include/` | native module (`libEEex.so`) and the vendored loader C ABI header |
| `api/` | Lua API compatibility registry |
| `tools/` | `patch_apk.py` (user-facing), `games.json`, API/release/lint tooling and tests |
| `docs/` | patching guide, architecture, decision records |

Found a vulnerability? Report it privately as described in [SECURITY.md](SECURITY.md).

AI-assisted contributors: start at [CLAUDE.md](CLAUDE.md).

## Legal

**Source-available, not open source** - see [LICENSE.md](LICENSE.md). No game files are distributed; you
patch your own copy. Releases contain only this project's libraries, the patcher and checksums. Not
affiliated with Beamdog. This is an independent implementation; no upstream EEex code is used
([CONTRIBUTING.md](CONTRIBUTING.md) §1).
