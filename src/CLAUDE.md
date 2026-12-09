# src/ and include/ - native module

- `eeex_module.cpp` registers with the loader from a constructor; its init returns non-zero while the
  API is unimplemented so the loader skips the module and the game runs vanilla. Do not return 0 until
  engine bindings really work.
- `loader_import_stub.c` is link-time only (gives `libEEex.so` its `DT_NEEDED libInfinityLoader.so`);
  it must never be installed or shipped (`tools/verify_android_lib.sh` checks the dependency list).
- `include/infinityloader/loader.h` is a vendored copy of the loader's C ABI. Change it only in step
  with InfinityLoader-Android and bump `IL_ABI_VERSION` there (`feat!`).
- Build with `-fno-exceptions -fno-rtti -Werror`, all four ABIs (`tools/build_android.sh`); 32-bit ABIs
  expose sign/width warnings that 64-bit hides.
