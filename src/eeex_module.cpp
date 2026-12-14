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
// CURRENT STATUS
//   * Tweak 1 (dialog.tlk override, tlk_override.cpp) is implemented for AArch64.
//   * The EEex Lua API is NOT implemented yet (ROADMAP Milestone 2). The log says so explicitly.
// RETURN VALUE of eeex_init: 0 when the tweak is active or deliberately not needed (the engine
// already has the feature); non-zero when it could not be installed, so the loader logs that the
// module is not fully functional and the game runs with whatever was (not) installed.
#include <android/log.h>

#include <cstdint>

#include "desktop_input.h"
#include "infinityloader/loader.h"
#include "lua_probe.h"
#include "tlk_override.h"
#include "version.h"

namespace {

constexpr const char* kTag = "EEex";

/// Value reported when the module cannot do its job yet. Mirrors
/// il::Status::NotImplemented (= 1) from InfinityLoader-Android's status.h.
constexpr int32_t kNotImplemented = 1;
/// Reported when the tweak could not be installed although the architecture is supported.
constexpr int32_t kFailed = 6;  // il::Status::SystemError (InfinityLoader-Android status.h)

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
    __android_log_print(ANDROID_LOG_WARN, kTag, "EEex Lua API is not implemented yet");

    // External mouse/keyboard support (mode touch/desktop/auto, see input_mode.h). Its outcome
    // never changes the module's result, because the dialog.tlk tweak below is the module's
    // established job; every outcome is logged.
    (void)eeex::input::install_desktop_input(host);

    // Opt-in diagnostic (debug.eeex.lua_probe=1): observes the creation of the engine's Lua state.
    // Disabled by default; like the input feature it never changes the module's result.
    (void)eeex::luaprobe::install_lua_probe(host);

    switch (eeex::tlk::install_tlk_override(host)) {
        case eeex::tlk::InstallResult::Installed:
        case eeex::tlk::InstallResult::NotNeeded:
            return 0;
        case eeex::tlk::InstallResult::Unsupported:
            return kNotImplemented;
        case eeex::tlk::InstallResult::Failed:
        case eeex::tlk::InstallResult::IncompatibleLoader:
            break;
    }
    return kFailed;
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
