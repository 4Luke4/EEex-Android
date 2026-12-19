# tests/ - host unit tests

- Tiny dependency-free harness in `check.h` (`CHECK`, `TEST_MAIN_RETURN`); one executable per file,
  registered in the root `CMakeLists.txt` under `EEEX_BUILD_TESTS`. Run with `tools/run_host_tests.sh`.
- `test_lua_natives.cpp` links a REAL Lua 5.2 (`lua5_2` from the dev shell, found through `EEEX_LUA52_ROOT`) and drives the shipped bridge code through the same function-pointer table the device uses; only the test links Lua, never the module.
- `tools/tests/test_api.py` also guards the LuaCATS documentation of `lua/` (`LuaCatsStyleTests`).
- `test_lua_userdata.cpp` (ADR-0014) drives the userdata layer with a fake engine object (a struct placed at the layout table's offsets, `static_assert`ed); `real_api.h` is the one Api table filled from the real Lua that every Lua test shares (add new Api members there).
- `test_lua_area.cpp` (ADR-0015) runs the real `lua/EEex_Area.lua` over fake objects built at **literal** per-build offsets (independent of `engine_layout.h`, so editing a table number fails a test); `test_build_id.cpp` covers the ELF note parser including truncated and overflowing input.
- `test_lua_gameobject.cpp` (ADR-0017) runs the real `lua/EEex_Support.lua` and `lua/EEex_GameObject.lua` with a fake engine `GetShare` over fake objects whose type byte and `m_iPicked` sit at **literal** offsets. It also covers the cursor functions and the alias (ADR-0018). It is also the executable spec of `EEex_RunWithStack` (in `lua/EEex_Support.lua`), which needs the real memory natives; its mutation check (drop the `EEex_Free` call, or the `xpcall`) fails it.
- `test_lua_sprite.cpp` (ADR-0019) runs the real `lua/EEex_Sprite.lua` over a fake game object whose party group, list nodes (64-bit payloads), portrait array and 16-bit count sit at **literal** per-build offsets; it also covers the new userdata kinds. Pair it with `tools/lua/diff_sprite_selection.lua` for the call graph.
- `test_lua_utility.cpp` runs the embedded chunks and the executable specification `tests/lua/utility_spec.lua` (one check per observable behaviour; it returns the failures as text); give every new Lua function a spec entry and run the mutation check described in ADR-0008 fact 2 before trusting it.
- Only engine-independent logic belongs here (`src/tlk_paths.*`, `src/input_mode.*`, `src/lua_natives.*`, `src/lua_ptr.h`): no engine types, no NDK, no game files.
- Code that needs the real engine or a device cannot be tested here; record it as *pending* in the ADR.
