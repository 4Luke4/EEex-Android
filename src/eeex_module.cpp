// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// eeex_module.cpp - entry point of the EEex-Android native module.
//
// HOW THIS GETS RUN
//   1. The patched game library lists libEEex.so as a dependency (DT_NEEDED).
//   2. The dynamic linker loads libEEex.so, and first its own dependency
//      libInfinityLoader.so, whose constructor starts the loader.
//   3. Our constructor below runs next and registers `eeex_init` with the loader.
//      Because the loader is already started, it calls eeex_init immediately.
//
// CURRENT STATUS: SCAFFOLD. Engine bindings and the Lua API are not implemented, so
// eeex_init deliberately returns a NON-ZERO code. The loader logs that and carries on
// without the module, i.e. the game starts exactly as the unmodified game would.
// Returning 0 here before the bindings exist would claim a capability we do not have.
#include <android/log.h>

#include <cstdint>

#include "infinityloader/loader.h"
#include "version.h"

namespace {

constexpr const char* kTag = "EEex";

/// Value reported when the module cannot do its job yet. Mirrors
/// il::Status::NotImplemented (= 1) from InfinityLoader-Android's status.h.
constexpr int32_t kNotImplemented = 1;

int32_t eeex_init(const il_host_info* host) {
    __android_log_print(ANDROID_LOG_INFO, kTag, "EEex-Android %s: loader %s (ABI %u)",
                        EEEX_VERSION_STRING, host->loader_version, host->abi_version);
    // The C ABI is versioned; refuse to run against an incompatible loader instead
    // of calling functions whose meaning may have changed.
    if (host->abi_version != IL_ABI_VERSION) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
                            "loader ABI %u does not match expected %d; EEex disabled",
                            host->abi_version, IL_ABI_VERSION);
        return kNotImplemented;
    }
    __android_log_print(ANDROID_LOG_WARN, kTag, "EEex API is not implemented yet; running vanilla");
    return kNotImplemented;
}

// Runs when the library is loaded (see .init_array; explained in
// InfinityLoader-Android/src/entry.cpp).
__attribute__((constructor)) void eeex_entry() {
    const int32_t rc = il_register_module("EEex", eeex_init);
    if (rc != 0) {
        __android_log_print(ANDROID_LOG_ERROR, kTag, "il_register_module failed (%d)", rc);
    }
}

}  // namespace
