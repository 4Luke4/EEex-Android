# CLAUDE.md - EEex-Android (index)

Native Android implementation of the EEex Lua API for Beamdog's Enhanced Edition games, installed by a
Termux/Python patcher (**not WeiDU**; WeiDU is only for mods on top). Read this index first, then the
nested `CLAUDE.md` of the directory you touch.

## Non-negotiable rules

1. **Never guess, speculate or hard-code.** Facts about the game come from inspecting it and are recorded
   with evidence in `docs/adr/`; unverified claims are marked *pending/unverified*.
2. **No copying; read the code for behaviour.** Never copy, translate or paraphrase upstream EEex/InfinityLoader code or
   comments (no license). The Lua API *names and parameter lists* are reproduced, and the *behaviour* of a function you
   reimplement must be taken from what upstream's **code** actually does (comments can lie): read it, specify it in
   your own words (ADR + tests), then implement independently (CONTRIBUTING §1).
3. **Preserve the public Lua API exactly** (e.g. `EEex_Area_GetVisible()`); `api/eeex_api.json` is the
   contract. Never rename a function or reorder parameters.
4. **No game files in git or releases** (APK/AAB/OBB/keys). Read APKs in memory or work in the scratchpad.
5. Stubs fail loudly (`NotImplemented`), never fake success.
6. Educational comments in every source file (what + why).
7. Conventional Commits; run `nix develop -c hk check --all` before committing. Tools come from
   `flake.nix`; ask the user before adding anything else.

## Index

| Path | Read when | Nested guide |
| --- | --- | --- |
| `src/`, `include/` | native module, loader ABI | [src/CLAUDE.md](src/CLAUDE.md) |
| `tests/` | host unit tests for engine-independent logic | [tests/CLAUDE.md](tests/CLAUDE.md) |
| `api/` | Lua API registry | [api/CLAUDE.md](api/CLAUDE.md) |
| `lua/` | the EEex Lua functions written in Lua (embedded in the library) | [lua/CLAUDE.md](lua/CLAUDE.md) |
| `tools/` | patcher, API/release/lint tooling, tests | [tools/CLAUDE.md](tools/CLAUDE.md) |
| `docs/` | patching guide, ADRs | [docs/CLAUDE.md](docs/CLAUDE.md) |
| `.github/` | workflows, Dependabot | [.github/CLAUDE.md](.github/CLAUDE.md) |

Related repo: [InfinityLoader-Android](https://github.com/4Luke4/InfinityLoader-Android) (hook engine).
Other key files: `README.md`, `SECURITY.md`, `ROADMAP.md`, `CHANGELOG.md`, `VERSION`, `flake.nix`, `hk.pkl`.

## Quick commands

(If `nix` says the `nix-command` feature is disabled, add `--extra-experimental-features 'nix-command flakes'` after `nix`; see README "Building".)

```sh
nix develop -c hk check --all
nix develop -c python3 -m unittest discover -s tools/tests -t tools
nix develop -c tools/build_android.sh
nix develop -c tools/run_host_tests.sh   # host unit tests (tests/)
python3 tools/check_api.py
```
