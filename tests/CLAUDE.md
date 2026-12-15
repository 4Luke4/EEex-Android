# tests/ - host unit tests

- Tiny dependency-free harness in `check.h` (`CHECK`, `TEST_MAIN_RETURN`); one executable per file,
  registered in the root `CMakeLists.txt` under `EEEX_BUILD_TESTS`. Run with `tools/run_host_tests.sh`.
- `test_lua_natives.cpp` links a REAL Lua 5.2 (`lua5_2` from the dev shell, found through `EEEX_LUA52_ROOT`) and drives the shipped bridge code through the same function-pointer table the device uses; only the test links Lua, never the module.
- Only engine-independent logic belongs here (`src/tlk_paths.*`, `src/input_mode.*`, `src/lua_natives.*`): no engine types, no NDK, no game files.
- Code that needs the real engine or a device cannot be tested here; record it as *pending* in the ADR.
