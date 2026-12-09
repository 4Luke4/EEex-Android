# tools/ - patcher and automation

- `patch_apk.py`: user-facing and **stdlib-only** (must run in plain Termux). Errors are `PatchError`
  with a fix hint. Its ELF reader exists to verify patchelf's result without `readelf`.
  Changing behaviour requires updating `docs/PATCHING.md` and `tests/test_patch_apk.py`.
- `games.json`: supported builds; hashes/package names/version codes come from analysed APKs. Add a
  build only after analysing the real APK (never copy values from memory).
- `extract_api.py` / `check_api.py`: registry generation and validation (see `api/CLAUDE.md`).
- `release.py`, `commitlint.py`: identical copies of the InfinityLoader-Android tools; keep both repos in
  sync. `build_android.sh`, `verify_android_lib.sh`: 4-ABI build + structural checks.
- Python must pass `ruff` (`ruff.toml`), shell must pass `shellcheck`.
- `check_hk_version.sh`: CI guard that `hk.pkl`'s pinned schema equals the hk binary.
- `run_host_tests.sh`: builds and runs the engine-independent unit tests (`tests/`) with the host compiler.
