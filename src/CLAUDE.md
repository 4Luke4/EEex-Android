# src/ and include/ - native module

- `eeex_module.cpp` registers with the loader from a constructor. Its init returns 0 only when tweak 1 is active or not
  needed; it logs that the Lua API is not implemented. Never claim Lua capability before bindings really work.
- `tlk_paths.*` is pure logic (host-tested, no engine/NDK/heap); `tlk_override.*` is the AArch64-only engine hook.
  Engine symbol names must come from `analyze_lib.py symbols --mangled` and be recorded in `docs/adr/0002-*`.
  Add host tests (`tools/run_host_tests.sh`) for any new pure logic.
- `loader_import_stub.c` is link-time only (gives `libEEex.so` its `DT_NEEDED libInfinityLoader.so`);
  it must never be installed or shipped (`tools/verify_android_lib.sh` checks the dependency list).
- `include/infinityloader/loader.h` is a vendored copy of the loader's C ABI. Change it only in step
  with InfinityLoader-Android and bump `IL_ABI_VERSION` there (`feat!`).
- Build with `-fno-exceptions -fno-rtti -Werror`, all four ABIs (`tools/build_android.sh`); 32-bit ABIs
  expose sign/width warnings that 64-bit hides.
- `touch_ui_mode.*` (pure, host-tested) and `touch_ui_override.*` (AArch64 hook) are the opt-in `IsTouchUI()` experiment
  (`docs/adr/0003-*`). It must stay off unless the property `debug.eeex.touch_ui` is `off`; its result never changes the module's return value.
