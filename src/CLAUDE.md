# src/ and include/ - native module

- `eeex_module.cpp` registers with the loader from a constructor. Its init returns 0 only when tweak 1 is active or not
  needed and the Lua bridge is installed. Never claim Lua capability before bindings really work: log counts, not promises.
- `tlk_paths.*` is pure logic (host-tested, no engine/NDK/heap); `tlk_override.*` is the AArch64-only engine hook.
  Engine symbol names must come from `analyze_lib.py symbols --mangled` and be recorded in the ADR of the feature (`docs/adr/0002-*`, `docs/adr/0004-*`).
  Add host tests (`tools/run_host_tests.sh`) for any new pure logic.
- Lua bridge (ADR-0007): `lua_api.h` is the table of Lua 5.2 C-API pointers (the engine's exports on a device, a real Lua in host tests; libEEex must NEVER link its own Lua), `lua_natives.*` is pure logic (the native functions and their protected registration; host-tested), `lua_hooks.*` is the AArch64-only single hook on `bootstrapLua()` with subscribers (the loader refuses a second hook on one function). A function may be added as a native only when it needs no engine structure and its behaviour was specified from upstream's code (CONTRIBUTING §1); numeric C-API functions need the number types proven for the ABI (loader ADR-0010: arm64 only so far). Add the name to `kNatives`, mark it `implemented` in `api/eeex_api.json` (`tools/tests/test_api.py` checks the two agree) and test it in `tests/test_lua_natives.cpp`.
- `lua_chunks.*` (ADR-0007/0008) runs the Lua sources of `lua/` (embedded by `cmake/embed_lua.cmake`): text only, protected call, stops at the first failing chunk and names it, restores the stack; no allocation (it is `noexcept`, built without exceptions). The embedded array and `kEmbeddedChunks` are generated into the build directory, never committed.
- `lua_probe.*` (ADR-0005; subscribes to the bridge's `bootstrapLua()` hook instead of owning one): opt-in (`debug.eeex.lua_probe=1`) AArch64-only hooks on `bootstrapLua()`, `CLUAConsole::LuaInit()` and (a frame-150 observation) `CChitin::Update()` that log the Lua state's creation and which standard libraries exist. Off by default (second switch `debug.eeex.cucumber_root` sets `CUCUMBER_TEST_ROOT` for the engine's test mode); never changes the module's return value; the chunk is read-only and restores the stack.
- `loader_import_stub.c` is link-time only (gives `libEEex.so` its `DT_NEEDED libInfinityLoader.so`);
  it must never be installed or shipped (`tools/verify_android_lib.sh` checks the dependency list).
- `include/infinityloader/loader.h` is a vendored copy of the loader's C ABI. Change it only in step
  with InfinityLoader-Android and bump `IL_ABI_VERSION` there (`feat!`).
- Build with `-fno-exceptions -fno-rtti -Werror`, all four ABIs (`tools/build_android.sh`); 32-bit ABIs
  expose sign/width warnings that 64-bit hides.
- Desktop input (`docs/adr/0004-*`): `input_mode.*` (pure, host-tested: modes, property/file resolution, Android constants and decisions),
  `android_input.*` (JNI: mouse scan, pointer icon, reading a file from the player's Data Folder through SAF;
  every Java call is followed by an exception check) and `desktop_input.cpp` (the AArch64-only hooks: `IsTouchUI`, `SDL_ShowCursor`, `BGGetPrivateProfileInt`, `onNativeMouse` and five gesture natives; all independent except `IsTouchUI`). Hooks on functions shorter than 16 bytes are passed to the loader as they are: it builds the veneer when needed (loader ADR-0007, needs the pinned loader >= v0.1.0-alpha.4). In `touch` mode every hook must behave
  exactly like the original, except that gestures are dropped while a mouse button is held (that compensates for the DEX edit, which applies in every mode); the module's return value never depends on this feature.
