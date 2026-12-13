// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// touch_ui_override.cpp - experiment: make CChitin::IsTouchUI() return 0 on request.
//
// WHAT THE ENGINE DOES (verified by static analysis; evidence in InfinityLoader-Android ADR-0006)
//   The exported member function `CChitin::IsTouchUI()` is, in 2.7.3.2 and in PST 3.2.2.0, just
//       mov w0, #1
//       ret
//   i.e. a compile-time "yes". About 39 places ask it, among them CScreenWorld::OnMouseMove (which
//   returns early when the answer is yes, so there is no hover and no edge scrolling) and
//   CVidMode::RenderPointer (which then draws the in-game pointer for one cursor resource only).
//
// WHAT WE DO
//   When the person sets `debug.eeex.touch_ui` to "off" (touch_ui_mode.h) we replace the function
//   with one that returns 0. The original is never needed, so the trampoline is not used.
//
// WHAT WE DO NOT KNOW (so this stays an experiment, off by default)
//   The same function also steers option loading, panel setup, the Lua UI loader and menu drawing.
//   Whether the desktop branches of those work with the Android data files is exactly what the
//   device test has to show.
//
// HOOK SIZE
//   The target is only 8 bytes long. The AArch64 backend of the loader can patch such a function
//   only with its 4-byte `b <replacement>` form, which needs the replacement to be within +-128 MiB
//   of the target; otherwise install_hook refuses (status logged) and the game runs untouched.
#include "touch_ui_override.h"

#include <android/log.h>
#include <sys/system_properties.h>

#include <cstddef>
#include <cstdint>

#include "touch_ui_mode.h"

namespace eeex::touchui {

namespace {

constexpr const char* kTag = "EEex";

#if defined(__aarch64__)

constexpr const char* kEngineLib = "libBaldursGate.so";

// Exact Itanium-mangled name: it appears in the engine's own PLT as `_ZN7CChitin9IsTouchUIEv`
// (CChitin::IsTouchUI()) and is exported in both 2.7.3.2 and 3.2.2.0 (ADR-0006 fact 14).
constexpr const char* kSymIsTouchUI = "_ZN7CChitin9IsTouchUIEv";

/// Replacement. Same calling convention as the original: `this` in x0 (ignored), result in w0.
int is_touch_ui_replacement(void* /*self*/) {
    return 0;
}

// The loader requires an `original` out-pointer; we never call it.
void* g_unused_original = nullptr;

#endif  // __aarch64__

}  // namespace

InstallResult install_touch_ui_override(const il_host_info* host) noexcept {
    // 1. Did the person ask for it? Checked first so that, by default, this tweak touches nothing
    //    (not even a symbol lookup).
    char value[PROP_VALUE_MAX] = {};
    __system_property_get(kTouchUiProperty, value);  // leaves "" if the property is unset
    const Mode mode = parse_mode(value);
    if (mode == Mode::Invalid) {
        __android_log_print(ANDROID_LOG_WARN, kTag,
                            "touch-UI experiment: %s has the unknown value '%s' (use 'off' or "
                            "'auto'); leaving the engine alone",
                            kTouchUiProperty, value);
        return InstallResult::NotRequested;
    }
    if (mode == Mode::LeaveEngine) {
        __android_log_print(ANDROID_LOG_INFO, kTag,
                            "touch-UI experiment: not requested (%s unset or 'auto')",
                            kTouchUiProperty);
        return InstallResult::NotRequested;
    }

    // 2. The loader must give us the service table we were built against.
    if (host == nullptr || host->abi_version != IL_ABI_VERSION || host->api == nullptr ||
        host->api->size < sizeof(il_api) || host->api->resolve_symbol == nullptr ||
        host->api->install_hook == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
                            "touch-UI experiment: loader does not offer the required API");
        return InstallResult::IncompatibleLoader;
    }
#if !defined(__aarch64__)
    __android_log_print(ANDROID_LOG_WARN, kTag,
                        "touch-UI experiment: not supported on this CPU architecture yet");
    return InstallResult::Unsupported;
#else
    const il_api* api = host->api;

    // 3. Resolve the target BEFORE changing any code.
    void* target = nullptr;
    std::size_t target_size = 0;
    const int32_t resolve_rc =
        api->resolve_symbol(kEngineLib, kSymIsTouchUI, &target, &target_size);
    if (resolve_rc != 0) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
                            "touch-UI experiment: cannot resolve %s in %s (status %d)",
                            kSymIsTouchUI, kEngineLib, resolve_rc);
        return InstallResult::Failed;
    }
    __android_log_print(ANDROID_LOG_INFO, kTag,
                        "touch-UI experiment: %s found at %p (%zu bytes); installing",
                        kSymIsTouchUI, target, target_size);

    // 4. Install.
    uint32_t handle = 0;
    const int32_t rc = api->install_hook("CChitin::IsTouchUI", target, target_size,
                                         reinterpret_cast<void*>(&is_touch_ui_replacement),
                                         &g_unused_original, &handle);
    if (rc != 0) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
                            "touch-UI experiment: hook failed (status %d); the engine keeps its "
                            "touch UI",
                            rc);
        return InstallResult::Failed;
    }
    __android_log_print(ANDROID_LOG_INFO, kTag,
                        "touch-UI experiment installed (hook %u): IsTouchUI() now returns 0",
                        handle);
    return InstallResult::Installed;
#endif
}

}  // namespace eeex::touchui
