# .github/

- Same CI design as InfinityLoader-Android: change detection, timeouts, cancel-in-progress, cached Nix
  toolchain via `actions/setup-nix`, single required check `CI passed`, actionable `::error` annotations.
- `release.yml`: two-step (prepare PR → publish). Assets are `libEEex-<abi>.so`, `patch_apk.py`, `eeex_install.py`, `VERSION` (the installer derives its tag `v<VERSION>` from it),
  `games.json`, `libInfinityLoader-<abi>.so` (built from the commit pinned in `tools/loader.lock.json`, verified by
  `tools/loader_pin.py verify`, never downloaded as a binary), `SHA256SUMS`; the asset guard rejects APK/AAB/OBB. Never upload binaries as CI artifacts.
- `loader-watch.yml`: weekly, report only. Runs `loader_pin.py latest` (no Nix: python3 + git are enough) and opens/updates/closes ONE issue (hidden marker `<!-- loader-watch -->`, label `dependencies`); the pin is never changed automatically. The `pull_request` trigger (path-filtered, not a required check) only runs the detection; issue management is skipped there. Pass step outputs to scripts through `env:`, never `${{ }}` inside `run:`.
- Dependabot: only ecosystems on GitHub's supported list; pinned deps go in `ignore:` with a reason; actions are SHA-pinned with a `# vX.Y.Z` comment (CodeQL `actions/unpinned-tag`), Dependabot still updates them.
- Run `actionlint` (via `hk check --all`) after any workflow change.
- `codeql.yml`: advanced CodeQL setup (actions + python without a build, c-cpp via the real arm64-v8a NDK build under
  Nix). Code-scanning *default setup* must stay off or uploads are rejected. When CI is green but CodeQL c-cpp reports
  "no source code seen", the compiler was not traced: fix the build step, do not weaken the analysis.
  The ruleset requires the `Analyze (c-cpp)` check, so the `pull_request` trigger must never have a path filter
  (a filtered-out workflow never reports the check and the PR stays BLOCKED).
  `dependabot-automerge.yml` lists `CodeQL` in its `workflow_run` trigger so the last workflow to finish merges; it also lists `Loader release watch`, which runs on Dependabot PRs that touch `loader-watch.yml` (any workflow that can run on a PR must be listed there).
- `ISSUE_TEMPLATE/` (bug report + feature request forms, `config.yml` disables blank issues and routes security reports to the private form) and
  `PULL_REQUEST_TEMPLATE.md` (Conventional-title reminder, verification, clean-room checklist). Keep the dropdown of game builds in
  sync with `README.md` / `tools/games.json`.
