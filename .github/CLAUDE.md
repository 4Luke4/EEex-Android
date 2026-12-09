# .github/

- Same CI design as InfinityLoader-Android: change detection, timeouts, cancel-in-progress, cached Nix
  toolchain via `actions/setup-nix`, single required check `CI passed`, actionable `::error` annotations.
- `release.yml`: two-step (prepare PR → publish). Assets are `libEEex-<abi>.so`, `patch_apk.py`,
  `games.json`, `SHA256SUMS`; the asset guard rejects APK/AAB/OBB. Never upload binaries as CI artifacts.
- Dependabot: only ecosystems on GitHub's supported list; pinned deps go in `ignore:` with a reason.
- Run `actionlint` (via `hk check --all`) after any workflow change.
