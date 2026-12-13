# tests/ - host unit tests

- Tiny dependency-free harness in `check.h` (`CHECK`, `TEST_MAIN_RETURN`); one executable per file,
  registered in the root `CMakeLists.txt` under `EEEX_BUILD_TESTS`. Run with `tools/run_host_tests.sh`.
- Only engine-independent logic belongs here (`src/tlk_paths.*`, `src/input_mode.*`, `src/near_island.*`): no engine types, no NDK, no game files.
- Code that needs the real engine or a device cannot be tested here; record it as *pending* in the ADR.
