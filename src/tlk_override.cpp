// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// tlk_override.cpp - the dialog.tlk override: hook CTlkTable::AddTlkFile and try the mod
// override paths first.
//
// HOW THE ENGINE LOADS dialog.tlk (verified by static analysis; evidence in docs/adr/0002)
//   CBaldurChitin::LoadDialogFiles() calls CTlkTable::AddTlkFile(slot, path) for
//   `install:/dialog.tlk` (slot 0) and `install:/dialogf.tlk` (slot 1). AddTlkFile opens the file,
//   accepts it only if it starts with "TLK ", and returns 1 (success) or 0 (failure).
//
// WHAT WE DO
//   The replacement calls the ORIGINAL AddTlkFile (through the trampoline) with up to three paths
//   in order and returns the first success:
//       home:/override/<LANG>/<file>,  home:/override/<file>,  and finally the request unchanged.
//   Reusing the original for each attempt reuses its "TLK " check, so a corrupt override file falls
//   through to the next candidate instead of crashing the game.
//
// ENGINE TYPES
//   CString is the engine's reference-counted string. Disassembly of CString::CString(char const*)
//   and AddTlkFile (ADR-0002) shows that a CString object is exactly one pointer to the characters
//   (AddTlkFile does `ldr x1,[x22]` and passes it as the `const char*` of CFileView::Open). We
//   therefore only READ that first pointer and let the ENGINE'S OWN constructor/destructor create
//   and release strings; we never assume anything else about its layout.
#include "tlk_override.h"

#include <android/log.h>

#include <cstddef>
#include <cstdint>

#include "tlk_paths.h"

namespace eeex::tlk {

namespace {

constexpr const char* kTag = "EEex";

// Everything that touches engine internals is compiled for AArch64 only: the hook backend, the
// function prologues and the CString layout are verified for that architecture alone.
#if defined(__aarch64__)

constexpr const char* kEngineLib = "libBaldursGate.so";

// Exact Itanium-mangled names, read with `tools/analyze_lib.py symbols --mangled` from
// the 2.7.3.2 libraries (all four ABIs) - see docs/adr/0002-dialog-tlk-override.md.
constexpr const char* kSymAddTlkFile = "_ZN9CTlkTable10AddTlkFileEiRK7CString";
constexpr const char* kSymCStringCtor = "_ZN7CStringC1EPKc";     // CString::CString(char const*)
constexpr const char* kSymCStringDtor = "_ZN7CStringD1Ev";       // CString::~CString()
constexpr const char* kSymGetLanguage = "_Z15dimmGetLanguagev";  // dimmGetLanguage()
// Present only in builds that already implement the override (PST 3.2.x); see decide_gate().
constexpr const char* kSymNativeMarker = "luaSavedLocale";

/// Opaque engine string: one pointer to the characters (see file header). Only ever initialised by
/// the engine's own constructor.
struct CString {
    const char* data;
};

// C++ view of the engine functions. On AArch64 `this`/the reference are plain pointers and an int
// result comes back in w0; AddTlkFile's w0 is 1 on success and 0 on failure.
using AddTlkFileFn = int (*)(void* self, int slot, const CString* path);
using CStringCtorFn = void (*)(CString* self, const char* text);
using CStringDtorFn = void (*)(CString* self);
using GetLanguageFn = const char* (*)();

// Filled once during install (loader init phase, before the game uses these) and then only read.
AddTlkFileFn g_original = nullptr;
CStringCtorFn g_cstring_ctor = nullptr;
CStringDtorFn g_cstring_dtor = nullptr;
GetLanguageFn g_get_language = nullptr;

/// Replacement for CTlkTable::AddTlkFile. Same signature and calling convention as the original.
int add_tlk_file_replacement(void* self, int slot, const CString* path) {
    const char* requested = path != nullptr ? path->data : nullptr;
    Path candidates[kMaxCandidates];
    const std::size_t count = build_override_candidates(
        requested, g_get_language != nullptr ? g_get_language() : nullptr, candidates);

    for (std::size_t i = 0; i < count; ++i) {
        CString attempt;
        g_cstring_ctor(&attempt, candidates[i].text);
        if (g_original(self, slot, &attempt) != 0) {
            __android_log_print(ANDROID_LOG_INFO, kTag, "dialog.tlk override loaded: %s (slot %d)",
                                candidates[i].text, slot);
            // Deliberately NOT destroyed: we have not proven that the engine does not keep the path
            // after a successful open (the deeper open helper was not fully traced). The cost is
            // one small allocation per successful override, at most two per LoadDialogFiles run
            // (whether it can run more than once is unverified).
            return 1;
        }
        // A failed attempt: the engine destroyed its CFileView, so nothing refers to the string.
        g_cstring_dtor(&attempt);
    }
    return g_original(self, slot, path);  // no override present: original behaviour
}

#endif  // __aarch64__

}  // namespace

InstallResult install_tlk_override(const il_host_info* host) noexcept {
    // 1. The loader must give us the service table we were built against.
    if (host == nullptr || host->abi_version != IL_ABI_VERSION || host->api == nullptr ||
        host->api->size < sizeof(il_api) || host->api->resolve_symbol == nullptr ||
        host->api->install_hook == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
                            "dialog.tlk override: loader does not offer the required API");
        return InstallResult::IncompatibleLoader;
    }
    // 2. Only AArch64 is supported (other ABIs: ROADMAP).
#if !defined(__aarch64__)
    __android_log_print(ANDROID_LOG_WARN, kTag,
                        "dialog.tlk override: not supported on this CPU architecture yet");
    return InstallResult::Unsupported;
#else
    const il_api* api = host->api;

    // 3. Prove the engine library is findable by resolving the hook target FIRST. NotFound is
    //    ambiguous (module missing vs symbol missing); the gate below reads NotFound as "not PST",
    //    so it must only run once the module is known to be present.
    void* target = nullptr;
    std::size_t target_size = 0;
    const int32_t target_rc =
        api->resolve_symbol(kEngineLib, kSymAddTlkFile, &target, &target_size);
    if (target_rc != 0) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
                            "dialog.tlk override: engine library %s or symbol %s not found (status "
                            "%d); see InfinityLoader-Android ADR-0004 (lookup during load)",
                            kEngineLib, kSymAddTlkFile, target_rc);
        return InstallResult::Failed;
    }

    // 3b. Is the feature already native? (PST) Then hooking would apply it twice.
    void* marker = nullptr;
    const GateDecision gate =
        decide_gate(api->resolve_symbol(kEngineLib, kSymNativeMarker, &marker, nullptr));
    if (gate == GateDecision::AlreadyNative) {
        __android_log_print(ANDROID_LOG_INFO, kTag,
                            "dialog.tlk override: engine implements it natively; not hooking");
        return InstallResult::NotNeeded;
    }
    if (gate == GateDecision::Undecidable) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
                            "dialog.tlk override: cannot probe %s; not hooking", kEngineLib);
        return InstallResult::Failed;
    }

    // 4. Resolve the rest BEFORE changing any code, so a missing symbol leaves the game
    // untouched.
    void* ctor = nullptr;
    void* dtor = nullptr;
    void* get_language = nullptr;
    const struct {
        const char* name;
        void** out;
        std::size_t* size;
    } wanted[] = {
        {kSymCStringCtor, &ctor, nullptr},
        {kSymCStringDtor, &dtor, nullptr},
        {kSymGetLanguage, &get_language, nullptr},
    };
    for (const auto& w : wanted) {
        const int32_t rc = api->resolve_symbol(kEngineLib, w.name, w.out, w.size);
        if (rc != 0) {
            __android_log_print(ANDROID_LOG_ERROR, kTag,
                                "dialog.tlk override: cannot resolve %s (status %d)", w.name, rc);
            return InstallResult::Failed;
        }
    }
    g_cstring_ctor = reinterpret_cast<CStringCtorFn>(ctor);
    g_cstring_dtor = reinterpret_cast<CStringDtorFn>(dtor);
    g_get_language = reinterpret_cast<GetLanguageFn>(get_language);

    // 5. Install. The loader stores the trampoline in `g_original` BEFORE the entry patch becomes
    //    active (hook_backend_aarch64.cpp), so the replacement can never run with a null original.
    uint32_t handle = 0;
    const int32_t rc = api->install_hook("CTlkTable::AddTlkFile", target, target_size,
                                         reinterpret_cast<void*>(&add_tlk_file_replacement),
                                         reinterpret_cast<void**>(&g_original), &handle);
    if (rc != 0) {
        __android_log_print(ANDROID_LOG_ERROR, kTag, "dialog.tlk override: hook failed (status %d)",
                            rc);
        return InstallResult::Failed;
    }
    __android_log_print(ANDROID_LOG_INFO, kTag, "dialog.tlk override installed (hook %u)", handle);
    return InstallResult::Installed;
#endif
}

}  // namespace eeex::tlk
