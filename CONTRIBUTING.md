# Contributing

Thank you for helping. This is a **source-available, proprietary** project (see
[LICENSE.md](LICENSE.md)); contributions are accepted under section 6 of that license. The same rules
as [InfinityLoader-Android](https://github.com/4Luke4/InfinityLoader-Android/blob/main/CONTRIBUTING.md)
apply; the essentials are repeated here.

## 1. Clean-room rule (most important)

Upstream [EEex](https://github.com/Bubb13/EEex) and
[InfinityLoader](https://github.com/Bubb13/InfinityLoader) carry **no license**: all rights are reserved
by their author. Therefore:

- **Never copy, translate or paraphrase upstream code or comments** - not a helper, not a comment. Do not
  paste upstream code into issues, PRs or AI prompts.
- What **is** allowed, and required for mod compatibility, is the **public interface**: Lua function
  *names* and *parameter lists* (`tools/extract_api.py` records exactly that, and nothing else, into
  `api/eeex_api.json`) and the **behaviour** of each function.
- **Behaviour comes from reading the upstream code, not from its comments or names** (maintainer rule,
  2026-12-15: comments can lie, code does not). When you reimplement a public function, read what upstream
  actually does (edge cases, return values, errors, side effects, ordering), write that down **in your own
  words** as a specification (the ADR and the tests), and then write the implementation and its comments
  yourself from that specification. Reading is required; copying, translating or paraphrasing the code or
  its comments is still forbidden. Upstream stays outside this repository (a local checkout, never pasted
  into issues, PRs or AI prompts).
- **Where the code is.** The EEex Lua files are in the EEex repository. The **native** side (the C++ behind the
  `EEex.*` functions, and behind the `EEex_*` functions that upstream Lua only calls, the registry's `called-only`
  names) is in the **InfinityLoader** repository: `EEex-Core-Shared-Files/` (EEex.dll) and `InfinityLoaderDLL/`
  (`exposeToLua(L, prefixed("Name"), ...)` with the prefix `EEex_`). Read those for the behaviour of a native.
- Implementation comes from your own analysis of the game libraries, recorded with evidence in `docs/adr/`.
  **Never guess, speculate or hard-code**; mark unverified facts as pending.
- Never commit game files (APK, AAB, OBB, game libraries) or signing keys. Hooks, CI and the release
  workflow all reject them.

## 2. Set-up and commands

```sh
git clone git@github.com:4Luke4/EEex-Android.git && cd EEex-Android
nix develop            # pinned toolchain, hk git hooks, commit template
```

| Task | Command |
| --- | --- |
| All lint hooks (same as CI) | `nix develop -c hk check --all` |
| Auto-fix formatting | `nix develop -c hk fix --all` |
| Python tests (patcher end-to-end, API registry, release tooling) | `nix develop -c python3 -m unittest discover -s tools/tests -t tools` |
| API registry validation / coverage | `python3 tools/check_api.py` |
| Android build, all ABIs | `nix develop -c tools/build_android.sh` |

> **Nix needs two experimental features.** If a command fails with *experimental Nix feature 'nix-command' is disabled*, either enable them once
> (`mkdir -p ~/.config/nix && echo 'experimental-features = nix-command flakes' >> ~/.config/nix/nix.conf`) or add
> `--extra-experimental-features 'nix-command flakes'` after `nix` (for example `nix --extra-experimental-features 'nix-command flakes' develop -c hk check --all`).

Tools are never installed globally: add anything new to `flake.nix` in its own PR.

## 3. Implementing an EEex function

1. Pick an entry: `python3 tools/check_api.py --list unimplemented --public --documented`.
2. Implement it with the **same name and parameters** as the registry entry.
3. Set its `status` in `api/eeex_api.json` to `implemented`; to `verified` only after it was checked on a
   device against a real mod. `python3 tools/check_api.py` must pass.
4. Never rename functions or change parameter order: mods depend on them.

## 4. Commit messages (Conventional Commits 1.0.0)

`<type>(<scope>)[!]: <imperative summary>`; the template `.gitmessage` is installed by the dev shell and CI
(`commitlint.yml`) checks the PR title and every commit (Dependabot is exempt).

| Type | Version effect |
| --- | --- |
| `feat` | minor |
| `fix`, `perf`, `revert` | patch |
| `refactor`, `docs`, `style`, `test`, `build`, `ci`, `chore` | none |
| `!` or `BREAKING CHANGE:` | major (minor while `0.y.z`) |

Scopes: `patcher`, `api`, `lua`, `module`, `ci`, `nix`, `release`, `docs`, `deps`.

## 5. Code standards

- Comment for the next reverse engineer: every source file explains what it does and *why*.
- C++20, no exceptions/RTTI in native code; stubs fail loudly (`NotImplemented`), never fake success.
- Python: stdlib only in `tools/patch_apk.py` (it must run in plain Termux); everything has tests.
- `include/infinityloader/loader.h` is a vendored copy of the loader's C ABI; change it only together
  with InfinityLoader-Android, in a `feat!` commit.

## 6. Pull requests, versions, releases

1. Keep CI green, request review from CODEOWNERS, use a Conventional PR title.
2. Releases are automated and maintainer-only: *Actions → Release* with `mode=prepare` (optionally a
   pre-release series `alpha|beta|rc`) computes the next [SemVer](https://semver.org/spec/v2.0.0.html)
   from the commits, updates `VERSION` + `CHANGELOG.md` and opens a PR; after merging it, run the
   workflow with `mode=publish`. `tools/release.py check` fails CI if `VERSION` and the changelog drift.
3. Changelog entries are generated from Conventional Commit subjects
   (`feat`, `fix`, `perf`, `refactor`, `revert`, breaking changes; a trailing `(#N)` becomes a PR link). If you want
   different wording, add a bullet under `## [Unreleased]` in the **same pull request**. Pull requests are
   squash-merged, so the PR becomes one commit, and a commit that edits `CHANGELOG.md` is treated as already
   documented: it gets **no** generated entry. Hand-written bullets must therefore cover everything user-facing in
   that PR, otherwise it is missing from the release notes.
4. Release assets: `libEEex-<abi>.so`, `libInfinityLoader-<abi>.so` (built from the commit pinned in
   `tools/loader.lock.json`; bump it with `python3 tools/loader_pin.py pin --tag <loader tag>` in a reviewed PR; the weekly `Loader release watch` workflow opens an issue when a newer loader release exists), `patch_apk.py`,
   `games.json`, `SHA256SUMS`. **Never** APK/AAB/OBB.

## 7. Dependencies and Dependabot

Dependabot proposes GitHub Actions and Nix flake updates weekly, waiting 3 days after each release.
`dependabot-automerge.yml` merges a PR automatically **only if** every check is green **and** the
Dependabot commit message carries `update-type: version-update:semver-patch` or `semver-minor` for every
dependency. Majors, PRs without that metadata (we have not verified that `flake.lock` bumps carry it, so
assume they do not and expect to merge them by hand), and PRs labelled `no-automerge` wait for a human.
hk and its schema are pinned together: when a flake bump changes hk, update both package URLs in
`hk.pkl` (CI's *hk binary matches the schema* step says so).

To pin a dependency add an `ignore:` entry with a comment in
`.github/dependabot.yml`; to keep one PR out of auto-merge add the `no-automerge` label. The NDK /
build-tools versions are pinned in `flake.nix` and bumped by hand.

## 8. Reporting problems

Use the issue forms (*Issues → New issue*), which ask for: game + version, device + Android version + ABI, `adb logcat -s EEex InfinityLoader`
output. Do not attach game files or your signing key.

**Security problems are different:** never report them in a public issue. Follow [SECURITY.md](SECURITY.md).
