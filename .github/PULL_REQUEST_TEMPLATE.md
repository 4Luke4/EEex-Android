<!-- The PR title becomes the squash-commit subject: it MUST be a Conventional Commit,
     e.g. `feat(hook): ...`, `fix(tools): ...`, `docs: ...` (CONTRIBUTING.md). -->

## What and why

<!-- What does this change, and why? Link issues with "Closes #123". -->

## Type of change

- [ ] `fix` (bug fix)
- [ ] `feat` (new capability)
- [ ] `perf` / `refactor`
- [ ] `docs` / `ci` / `build` / `chore` / `test`
- [ ] Breaking change (`!` in the title or a `BREAKING CHANGE:` footer)

## How it was verified

<!-- Commands you ran and results, e.g. hk check --all, unit tests, device test (model, Android, game, ABI).
     Say plainly what you did NOT verify; mark unverified claims as such in docs. -->

## Checklist

- [ ] `nix develop -c hk check --all` passes
- [ ] Tests added or updated; unit tests pass
- [ ] No copied, translated or paraphrased upstream InfinityLoader/EEex code or comments (behaviour was taken from reading the upstream code, specified in my own words), no game data
- [ ] No game files, keys or secrets committed (APK/AAB/OBB, keystores)
- [ ] Lua API names/parameters unchanged (`api/eeex_api.json` is the contract); `python3 tools/check_api.py` passes
- [ ] Docs updated (`docs/`, ADRs with *Verified*/*Pending* sections) and unverified claims labelled
- [ ] Changelog: entries are generated from commit subjects; if I edited `CHANGELOG.md` by hand in this PR (squash-merged = one commit), my bullets cover everything user-facing, because the generated entry is then skipped
- [ ] New or changed source files carry educational comments (what and why)
