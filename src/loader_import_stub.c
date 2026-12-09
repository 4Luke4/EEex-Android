// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// loader_import_stub.c - LINK-TIME ONLY stand-in for libInfinityLoader.so.
//
// WHY THIS EXISTS
//   libEEex.so needs the symbols declared in infinityloader/loader.h. The real
//   implementation is built in the InfinityLoader-Android repository and is supplied
//   at run time. To link against it we need *some* shared library named
//   libInfinityLoader.so that defines the same symbols; the linker then records that
//   name as a DT_NEEDED entry in libEEex.so.
//
//   This stub is compiled only to be linked against. It is never copied into the APK
//   (see tools/build_android.sh, which installs libEEex.so only). If it were ever
//   loaded by mistake, every function reports "unsupported" instead of pretending to
//   work.
#include "infinityloader/loader.h"

IL_API int32_t il_register_module(const char* name, il_module_init_fn init) {
    (void)name;
    (void)init;
    return 5; /* il::Status::Unsupported, see InfinityLoader-Android status.h */
}

IL_API int32_t il_loader_start(void) {
    return 5; /* il::Status::Unsupported */
}
