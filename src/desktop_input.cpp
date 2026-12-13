// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// desktop_input.cpp - the three hooks behind external mouse/keyboard support (AArch64 only).
//
// 1. CChitin::IsTouchUI()                      -> the mode switch (touch UI vs. desktop UI)
//    The Android builds hard-code `return 1` (InfinityLoader-Android ADR-0006 fact 14). About 39
//    places ask it: with 1, CScreenWorld::OnMouseMove returns before any hover/edge-scroll code
//    runs (fact 15). Our replacement answers 0 when the effective mode says so. The mode is
//    resolved lazily on the first call (input_mode.h explains why) and then frozen for the rest of
//    the launch.
//
// 2. SDL_ShowCursor(int)                       -> remember whether the engine wants the pointer
// hidden
//    The engine hides the system pointer with SDL_ShowCursor(0) when its own in-game cursor is
//    drawn. The SDL of these games has no Android implementation of that (ADR-0004 fact 4), so the
//    Android arrow stays on screen next to the in-game cursor. We only *record* the request here
//    (this runs on the engine's render thread) and always call the original.
//
// 3. Java_org_libsdl_app_SDLActivity_onNativeMouse(env, cls, button, action, x, y)
//    Called by the game's Java code on the Android UI thread for every mouse event. We use it
//    (a) to turn "right button held + ACTION_MOVE" into a pointer-motion event (the game's native
//    code
//        ignores ACTION_MOVE; ADR-0004 fact 3), which together with the patcher's DEX fix makes the
//        right-button drag work, and
//    (b) as a safe place on the UI thread to apply the recorded hide/show request to the Android
//    pointer
//        (android_input.cpp). The system picks the new icon up at the next pointer event.
//
// THREADING
//   The mode is stored in one std::atomic<int>; the hide request in another. Replacement functions
//   never take locks, never allocate and never throw, because they run inside engine threads
//   (render thread, UI thread) in the middle of frames and input dispatch.
#include "desktop_input.h"

#include <android/log.h>
#include <fcntl.h>
#include <jni.h>
#include <sched.h>
#include <sys/system_properties.h>
#include <unistd.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "android_input.h"
#include "input_mode.h"
#include "near_island.h"

namespace eeex::input {

namespace {

constexpr const char* kTag = "EEex";

#if defined(__aarch64__)

constexpr const char* kEngineLib = "libBaldursGate.so";

// Exact names, all exported by the engine library in every supported build (ADR-0006 facts 2, 10,
// 14): C++ member function (Itanium-mangled), and two C functions that keep their plain names.
constexpr const char* kSymIsTouchUI = "_ZN7CChitin9IsTouchUIEv";  // CChitin::IsTouchUI()
constexpr const char* kSymShowCursor = "SDL_ShowCursor";
constexpr const char* kSymOnNativeMouse = "Java_org_libsdl_app_SDLActivity_onNativeMouse";
// Gesture callbacks of the game's Java code (SDLSurface$ScrollListener etc.). In PST 3.2.2.0 the
// Java `onTouch` feeds mouse events to the gesture detectors before it looks at the source, so a
// mouse press can also be reported as a tap, long tap, pan or fling (ADR-0004 fact 11). While a
// mouse button is held these natives are dropped.
constexpr const char* kSymTap = "Java_org_libsdl_app_SDLActivity_onNativeTap";
constexpr const char* kSymLongTap = "Java_org_libsdl_app_SDLActivity_onNativeLongTap";
constexpr const char* kSymDoubleTap = "Java_org_libsdl_app_SDLActivity_onNativeDoubleTap";
constexpr const char* kSymPan = "Java_org_libsdl_app_SDLActivity_onNativePan";
constexpr const char* kSymFling = "Java_org_libsdl_app_SDLActivity_onNativeFling";
constexpr const char* kSymGetJniEnv = "SDL_AndroidGetJNIEnv";
constexpr const char* kSymGetActivity = "SDL_AndroidGetActivity";
constexpr const char* kSymGetStoragePath = "SDL_AndroidGetExternalStoragePath";
constexpr const char* kSymGetProfileInt =
    "_Z22BGGetPrivateProfileIntPKcS0_i";  // BGGetPrivateProfileInt(char const*, char const*, int)
constexpr const char* kSymResolveFileName =
    "_Z19dimmResolveFileNamePKc";  // dimmResolveFileName(char const*)

// Engine helper functions, resolved during install.
using GetJniEnvFn = void* (*)();
using GetStoragePathFn = const char* (*)();
using GetActivityFn = void* (*)();
using ResolveFileNameFn = const char* (*)(const char*);
using GetProfileIntFn = int (*)(const char*, const char*, int);
using TapFn = void (*)(JNIEnv*, jclass, jint, jint);  // onNativeTap / LongTap / DoubleTap (x, y)
using PanFn = void (*)(JNIEnv*, jclass, jfloat, jfloat, jfloat,
                       jfloat);  // onNativePan / onNativeFling
GetJniEnvFn g_get_jni_env = nullptr;
GetStoragePathFn g_get_storage_path = nullptr;
GetActivityFn g_get_activity = nullptr;
ResolveFileNameFn g_resolve_file_name = nullptr;

// Originals (trampolines filled in by the loader before a patch becomes active).
using ShowCursorFn = int (*)(int);
using OnNativeMouseFn = void (*)(JNIEnv*, jclass, jint, jint, jfloat, jfloat);
void* g_unused_original = nullptr;  // the IsTouchUI replacement never calls the original
ShowCursorFn g_show_cursor_original = nullptr;
GetProfileIntFn g_get_profile_int_original = nullptr;
TapFn g_tap_original = nullptr;
TapFn g_long_tap_original = nullptr;
TapFn g_double_tap_original = nullptr;
PanFn g_pan_original = nullptr;
PanFn g_fling_original = nullptr;

// True from a mouse button press to its release (set and cleared in the onNativeMouse replacement).
std::atomic<bool> g_mouse_button_down{false};
OnNativeMouseFn g_on_native_mouse_original = nullptr;

// Mode state: kUnresolved until the first IsTouchUI() call; then 1 = keep the touch UI, 0 = desktop
// UI.
constexpr int kUnresolved = -1;
constexpr int kResolving = -2;  // one thread is deciding; others wait for its answer
constexpr int kNotReady =
    -3;  // decide_touch_ui_answer(): SDL's JNI is not available yet; ask again later
std::atomic<int> g_touch_ui_answer{kUnresolved};

// Pointer hiding: what the engine last asked for, and what we last applied to the Android pointer.
std::atomic<bool> g_hide_wanted{false};
std::atomic<bool> g_hide_applied{false};
std::atomic<int> g_hide_failures{0};
constexpr int kMaxHideFailuresLogged = 3;

// Diagnostics: with the property debug.eeex.trace_mouse set to 1 (read once, at install) the first
// calls of onNativeMouse are logged as "button action x y", which shows what the game's Java code
// really forwards. Off by default.
constexpr const char* kTraceProperty = "debug.eeex.trace_mouse";
constexpr int kTraceLimit = 300;
std::atomic<bool> g_trace_mouse{false};
std::atomic<int> g_trace_count{0};

// The option the engine reads with BGGetPrivateProfileInt (CChitin::InitVideo,
// CInfGame::LoadOptions; ADR-0004 fact 9).
constexpr const char* kGraphicsSection = "Graphics";
constexpr const char* kHardwareCursorKey = "Hardware Mouse Cursor";

/// Size of the loader's absolute-jump entry patch (`ldr x16,#8; br x16; .quad`;
/// InfinityLoader-Android ADR-0003). A function at least this long can always be hooked; a shorter
/// one needs the 4-byte branch and therefore a replacement within +-128 MiB, which a veneer near
/// the target guarantees (near_island.h).
constexpr std::size_t kAbsoluteJumpBytes = 16;

/// The address to hand to install_hook as the replacement for `target` (of `size` bytes), or
/// nullptr if a short target cannot get a reachable veneer.
void* reachable_replacement(const void* target, std::size_t size, void* replacement) noexcept {
    if (size >= kAbsoluteJumpBytes) return replacement;
    void* veneer = island::create_veneer_near(target, replacement);
    if (veneer != nullptr) {
        __android_log_print(ANDROID_LOG_INFO, kTag,
                            "target %p is only %zu bytes: using the veneer at %p", target, size,
                            veneer);
    }
    return veneer;
}

/// Read up to `capacity - 1` bytes of a small file into `buffer`; returns the length (0 if it
/// cannot be read).
std::size_t read_small_file(const char* path, char* buffer, std::size_t capacity) noexcept {
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    std::size_t total = 0;
    while (total + 1 < capacity) {
        const ssize_t n = read(fd, buffer + total, capacity - 1 - total);
        if (n <= 0) break;
        total += static_cast<std::size_t>(n);
    }
    close(fd);
    buffer[total] = '\0';
    return total;
}

// One-line summary of the decision, logged now and AGAIN at the first mouse event: some Android
// builds throttle the log of a process during start-up ("LOGS OVER PROC QUOTA ... DROPPED",
// observed on the test device), which would otherwise swallow the single most useful line.
char g_summary[768] = {};
std::atomic<bool> g_summary_pending{false};

/// Decide the answer for IsTouchUI(): 1 = touch UI, 0 = desktop UI. Runs once, on the engine thread
/// that makes the first call (SDL's JNI environment is ready by then, which it is not while the
/// loader initialises).
int decide_touch_ui_answer() noexcept {
    // 1. Property (developer override) and configuration file.
    char property[PROP_VALUE_MAX] = {};
    __system_property_get(kModeProperty, property);
    // Large enough for the commented template (about 2.2 KB) with plenty of room; a bigger file is
    // cut off and reported.
    char config[16384] = {};
    std::size_t config_length = 0;
    char origin[640] = {};  // where the configuration text came from, for the log

    // JNI is needed for the Data Folder and for `auto`. Too early (SDL's JNI not up yet) -> ask
    // again later, unless the property already fixed the mode.
    Mode property_mode = kDefaultMode;
    const bool property_valid = parse_property(property, &property_mode) == Lookup::Valid;
    auto* env = static_cast<JNIEnv*>(g_get_jni_env != nullptr ? g_get_jni_env() : nullptr);
    if (env == nullptr && !property_valid) return kNotReady;

    // 1. The Data Folder the player chose under Options -> Data Folder (a Storage Access Framework
    // tree, read through
    //    the game's own Java objects; android_input.h). This is where a player can put eeex.conf
    //    without a computer.
    android::FolderRead folder = android::FolderRead::Failed;
    if (!property_valid && env != nullptr && g_get_activity != nullptr) {
        auto* activity = static_cast<jobject>(g_get_activity());
        if (activity != nullptr) {
            folder = android::read_data_folder_file(env, activity, kConfigFileName, config,
                                                    sizeof config, &config_length);
            env->DeleteLocalRef(activity);  // SDL_AndroidGetActivity returns a new local reference
        }
    }
    if (folder == android::FolderRead::Ok) {
        std::snprintf(origin, sizeof origin, "%s in the Data Folder", kConfigFileName);
    } else if (folder == android::FolderRead::NotFound) {
        // A Data Folder is chosen and readable but has no eeex.conf: the default applies. The app
        // files folder is deliberately NOT consulted here, because the game's Reload copies the
        // Data Folder into it, so an old copy could silently keep an outdated mode after the player
        // deleted the file from the Data Folder.
        config_length = 0;
        std::snprintf(origin, sizeof origin, "no %s in the Data Folder (default applies)",
                      kConfigFileName);
    } else {
        config_length = 0;
        // No Data Folder chosen, or it could not be read: the same file in the app's own files
        // folder, `home:/` as the ENGINE resolves it (`adb push` can put it there; the game also
        // copies the Data Folder there on Reload).
        char home_request[64] = {};
        std::snprintf(home_request, sizeof home_request, "home:/%s", kConfigFileName);
        const char* engine_path =
            g_resolve_file_name != nullptr ? g_resolve_file_name(home_request) : nullptr;
        char path[512] = {};
        if (engine_path != nullptr && engine_path[0] == '/' &&
            std::strlen(engine_path) < sizeof path) {
            std::memcpy(path, engine_path,
                        std::strlen(engine_path) + 1);  // copy now: the engine's buffer is reused
        } else {
            const char* storage = g_get_storage_path != nullptr ? g_get_storage_path() : nullptr;
            join_path(storage, kConfigFileName, path, sizeof path);
        }
        if (path[0] != '\0') config_length = read_small_file(path, config, sizeof config);
        const char* folder_note = folder == android::FolderRead::NoFolder
                                      ? "no Data Folder chosen"
                                      : "Data Folder not readable";
        std::snprintf(origin, sizeof origin, "%s (%s); app files folder %s: %s", kConfigFileName,
                      folder_note, path[0] != '\0' ? path : "<unknown>",
                      config_length != 0 ? "read" : "not found or empty");
    }
    if (config_length + 1 >= sizeof config) {
        __android_log_print(ANDROID_LOG_WARN, kTag,
                            "input mode: %s is larger than %zu bytes; only the beginning is read",
                            kConfigFileName, sizeof config - 1);
    }
    const Resolved resolved =
        resolve(property, config_length != 0 ? config : nullptr, config_length);
    if (resolved.property_invalid) {
        __android_log_print(
            ANDROID_LOG_WARN, kTag,
            "input mode: %s has an unknown value '%s' (use touch, desktop or auto); ignored",
            kModeProperty, property);
    }
    if (resolved.file_invalid) {
        __android_log_print(
            ANDROID_LOG_WARN, kTag,
            "input mode: the %s value in %s is unknown (use touch, desktop or auto); ignored",
            kConfigKey, origin);
    }

    // 2. Turn `auto` into a yes/no by asking Android whether a mouse is attached right now.
    bool desktop = resolved.mode == Mode::Desktop;
    if (resolved.mode == Mode::Auto) {
        if (env == nullptr)
            return kNotReady;  // too early (before SDL's JNI is up): do not freeze a wrong answer
        const android::MouseScan scan = android::scan_for_mouse(env);
        if (scan.ok) {
            desktop = scan.mouse_present;
            __android_log_print(ANDROID_LOG_INFO, kTag,
                                "input mode: auto scanned %d input device(s); mouse %s%s%s",
                                scan.device_count, scan.mouse_present ? "present: " : "absent",
                                scan.mouse_present ? scan.first_name : "", "");
        } else {
            __android_log_print(
                ANDROID_LOG_WARN, kTag,
                "input mode: auto could not scan the input devices; keeping the touch UI");
        }
    }
    std::snprintf(g_summary, sizeof g_summary, "input mode: %s (from %s) -> %s UI; config: %s",
                  mode_name(resolved.mode), source_name(resolved.source),
                  desktop ? "desktop" : "touch", origin);
    __android_log_print(ANDROID_LOG_INFO, kTag, "%s", g_summary);
    g_summary_pending.store(true, std::memory_order_release);
    return desktop ? 0 : 1;
}

/// Replacement for CChitin::IsTouchUI(): `this` in x0 (ignored), the answer in w0 (1 = touch UI).
int touch_ui_answer() noexcept {
    int answer = g_touch_ui_answer.load(std::memory_order_acquire);
    if (answer == kUnresolved &&
        g_touch_ui_answer.compare_exchange_strong(answer, kResolving, std::memory_order_acq_rel)) {
        answer = decide_touch_ui_answer();  // exactly one thread decides (and logs) ...
        if (answer == kNotReady) {
            static std::atomic<int> not_ready_calls{
                0};  // log the first occurrence only (it may repeat many times)
            if (not_ready_calls.fetch_add(1) == 0) {
                __android_log_print(ANDROID_LOG_WARN, kTag,
                                    "input mode: SDL's JNI is not ready at this IsTouchUI call; "
                                    "answering touch UI and asking again");
            }
            g_touch_ui_answer.store(kUnresolved,
                                    std::memory_order_release);  // ... and asks again later
            return 1;                                            // touch UI meanwhile
        }
        g_touch_ui_answer.store(answer, std::memory_order_release);
        return answer;
    }
    while (answer ==
           kResolving) {  // the others wait the few milliseconds it takes, so all see one answer
        sched_yield();
        answer = g_touch_ui_answer.load(std::memory_order_acquire);
    }
    return answer == kUnresolved ? 1 : answer;
}

/// Replacement for CChitin::IsTouchUI(): `this` in x0 (ignored), the answer in w0 (1 = touch UI).
int is_touch_ui_replacement(void* /*self*/) {
    return touch_ui_answer();
}

/// Replacement for BGGetPrivateProfileInt(section, key, default): the engine reads every option
/// through it. In the desktop UI the option "Graphics / Hardware Mouse Cursor" is answered with 0:
/// the game's own cursor art can only be shown by the engine itself (a "hardware" cursor needs an
/// SDL cursor, which the Android SDL cannot display), so the software cursor is always used, and
/// the Android pointer is hidden whenever the engine hides the system cursor (ADR-0004 fact 4).
/// Every other key, and the touch UI, get the original answer. Note: the options screen then shows
/// the option off, and saving the options stores it off.
int get_profile_int_replacement(const char* section, const char* key, int default_value) {
    if (key != nullptr && section != nullptr && std::strcmp(key, kHardwareCursorKey) == 0 &&
        std::strcmp(section, kGraphicsSection) == 0 && touch_ui_answer() == 0) {
        return 0;
    }
    return g_get_profile_int_original(section, key, default_value);
}

/// Replacement for SDL_ShowCursor(int toggle): 1 = show, 0 = hide, -1 = query. Returns the previous
/// state.
int show_cursor_replacement(int toggle) {
    const int previous = g_show_cursor_original(toggle);
    if (toggle == 0 || toggle == 1) {
        const bool hide = toggle == 0;
        if (g_hide_wanted.exchange(hide) != hide) {
            __android_log_print(ANDROID_LOG_INFO, kTag,
                                "engine asked SDL_ShowCursor(%d): Android pointer %s requested",
                                toggle, hide ? "hide" : "show");
        }
    }
    return previous;
}

/// True (and a trace line, when tracing) if a gesture callback must be dropped because a mouse
/// button is held in desktop UI.
bool drop_gesture(const char* name) noexcept {
    // Every mode: the DEX edit that sends mouse events down the mouse path applies in every mode,
    // and these gestures are what a mouse press additionally produces in PST (ADR-0004 fact 11); a
    // finger is unaffected (no button is held).
    if (!g_mouse_button_down.load(std::memory_order_acquire)) return false;
    if (g_trace_mouse.load(std::memory_order_relaxed) && g_trace_count.fetch_add(1) < kTraceLimit) {
        __android_log_print(ANDROID_LOG_INFO, kTag, "trace gesture %s dropped (mouse button held)",
                            name);
    }
    return true;
}

void on_native_tap_replacement(JNIEnv* env, jclass cls, jint x, jint y) {
    if (!drop_gesture("tap")) g_tap_original(env, cls, x, y);
}
void on_native_long_tap_replacement(JNIEnv* env, jclass cls, jint x, jint y) {
    if (!drop_gesture("long-tap")) g_long_tap_original(env, cls, x, y);
}
void on_native_double_tap_replacement(JNIEnv* env, jclass cls, jint x, jint y) {
    if (!drop_gesture("double-tap")) g_double_tap_original(env, cls, x, y);
}
void on_native_pan_replacement(JNIEnv* env, jclass cls, jfloat a, jfloat b, jfloat c, jfloat d) {
    if (!drop_gesture("pan")) g_pan_original(env, cls, a, b, c, d);
}
void on_native_fling_replacement(JNIEnv* env, jclass cls, jfloat a, jfloat b, jfloat c, jfloat d) {
    if (!drop_gesture("fling")) g_fling_original(env, cls, a, b, c, d);
}

/// Replacement for the JNI function onNativeMouse (see the file header, item 3).
void on_native_mouse_replacement(JNIEnv* env, jclass cls, jint button, jint action, jfloat x,
                                 jfloat y) {
    if (g_trace_mouse.load(std::memory_order_relaxed) && action != kActionHoverMove &&
        g_trace_count.fetch_add(1) < kTraceLimit) {  // plain hovering would flood the log
        __android_log_print(ANDROID_LOG_INFO, kTag,
                            "trace onNativeMouse(button=%d, action=%d, x=%.0f, y=%.0f)", button,
                            action, static_cast<double>(x), static_cast<double>(y));
    }
    action = remap_mouse_action(button, action);
    if (g_summary_pending.load(std::memory_order_acquire) &&
        g_summary_pending.exchange(false, std::memory_order_acq_rel)) {
        __android_log_print(ANDROID_LOG_INFO, kTag, "%s (repeated after start-up)", g_summary);
    }
    // Only in desktop UI: bring the Android pointer in line with what the engine asked for.
    if (g_touch_ui_answer.load(std::memory_order_acquire) == 0) {
        const bool wanted = g_hide_wanted.load();
        if (wanted != g_hide_applied.load()) {
            if (android::set_pointer_hidden(env, cls, wanted)) {
                g_hide_applied.store(wanted);
                __android_log_print(ANDROID_LOG_INFO, kTag, "Android pointer %s",
                                    wanted ? "hidden" : "restored");
            } else if (g_hide_failures.fetch_add(1) < kMaxHideFailuresLogged) {
                __android_log_print(ANDROID_LOG_WARN, kTag,
                                    "could not %s the Android pointer (will retry)",
                                    wanted ? "hide" : "restore");
            }
        }
    }
    // Track "a mouse button is held" for the gesture suppression (a press sets it, a release or a
    // cancel clears it).
    g_mouse_button_down.store(
        update_button_held(g_mouse_button_down.load(std::memory_order_acquire), button, action),
        std::memory_order_release);  // press -> held; release or cancel -> not held (input_mode.h)
    g_on_native_mouse_original(env, cls, button, action, x, y);
}

#endif  // __aarch64__

}  // namespace

InstallResult install_desktop_input(const il_host_info* host) noexcept {
    // 1. The loader must give us the service table we were built against.
    if (host == nullptr || host->abi_version != IL_ABI_VERSION || host->api == nullptr ||
        host->api->size < sizeof(il_api) || host->api->resolve_symbol == nullptr ||
        host->api->install_hook == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
                            "desktop input: loader does not offer the required API");
        return InstallResult::IncompatibleLoader;
    }
#if !defined(__aarch64__)
    __android_log_print(ANDROID_LOG_WARN, kTag,
                        "desktop input: not supported on this CPU architecture yet");
    return InstallResult::Unsupported;
#else
    const il_api* api = host->api;
    char trace[PROP_VALUE_MAX] = {};
    __system_property_get(kTraceProperty, trace);
    g_trace_mouse.store(trace[0] == '1');

    // 2. Resolve everything BEFORE changing any code, so a missing symbol leaves the game
    // untouched.
    struct Target {
        const char* name;
        void* address = nullptr;
        std::size_t size = 0;
    };
    Target is_touch_ui{kSymIsTouchUI};
    Target show_cursor{kSymShowCursor};
    Target on_native_mouse{kSymOnNativeMouse};
    Target get_env{kSymGetJniEnv};
    Target get_path{kSymGetStoragePath};
    Target resolve_name{kSymResolveFileName};
    Target get_profile_int{kSymGetProfileInt};
    for (Target* t : {&is_touch_ui, &show_cursor, &on_native_mouse, &get_env, &get_path,
                      &resolve_name, &get_profile_int}) {
        const int32_t rc = api->resolve_symbol(kEngineLib, t->name, &t->address, &t->size);
        if (rc != 0) {
            __android_log_print(ANDROID_LOG_ERROR, kTag,
                                "desktop input: cannot resolve %s in %s (status %d)", t->name,
                                kEngineLib, rc);
            return InstallResult::Failed;
        }
    }
    g_get_jni_env = reinterpret_cast<GetJniEnvFn>(get_env.address);
    g_get_storage_path = reinterpret_cast<GetStoragePathFn>(get_path.address);
    g_resolve_file_name = reinterpret_cast<ResolveFileNameFn>(resolve_name.address);
    // The Data Folder reader needs the activity object; it is optional (without it the files-folder
    // copy is used).
    void* activity_address = nullptr;
    if (api->resolve_symbol(kEngineLib, kSymGetActivity, &activity_address, nullptr) == 0) {
        g_get_activity = reinterpret_cast<GetActivityFn>(activity_address);
    }

    // 3. The mode switch is essential: without it nothing else makes sense.
    uint32_t handle = 0;
    void* touch_ui_replacement = reachable_replacement(
        is_touch_ui.address, is_touch_ui.size, reinterpret_cast<void*>(&is_touch_ui_replacement));
    constexpr int32_t kSystemError =
        6;  // il::Status::SystemError (InfinityLoader-Android status.h)
    int32_t rc =
        touch_ui_replacement == nullptr
            ? kSystemError  // a short target and no veneer could be placed
            : api->install_hook("CChitin::IsTouchUI", is_touch_ui.address, is_touch_ui.size,
                                touch_ui_replacement, &g_unused_original, &handle);
    if (rc != 0) {
        __android_log_print(
            ANDROID_LOG_ERROR, kTag,
            "desktop input: hooking IsTouchUI failed (status %d); the engine keeps its touch UI",
            rc);
        return InstallResult::Failed;
    }
    __android_log_print(
        ANDROID_LOG_INFO, kTag,
        "desktop input: IsTouchUI hooked (hook %u); the mode is decided at its first call", handle);

    // 4. The pointer and right-button helpers are best effort: if one cannot be installed the rest
    // still works.
    rc = api->install_hook("SDL_ShowCursor", show_cursor.address, show_cursor.size,
                           reinterpret_cast<void*>(&show_cursor_replacement),
                           reinterpret_cast<void**>(&g_show_cursor_original), &handle);
    if (rc != 0) {
        g_show_cursor_original = nullptr;
        __android_log_print(ANDROID_LOG_WARN, kTag,
                            "desktop input: hooking SDL_ShowCursor failed (status %d); the Android "
                            "pointer stays visible",
                            rc);
    }
    rc = api->install_hook("BGGetPrivateProfileInt", get_profile_int.address, get_profile_int.size,
                           reinterpret_cast<void*>(&get_profile_int_replacement),
                           reinterpret_cast<void**>(&g_get_profile_int_original), &handle);
    if (rc != 0) {
        g_get_profile_int_original = nullptr;
        __android_log_print(ANDROID_LOG_WARN, kTag,
                            "desktop input: hooking BGGetPrivateProfileInt failed (status %d); the "
                            "hardware-cursor option is not overridden",
                            rc);
    }
    // Gesture suppression: each hook is independent and best effort (its symbols are resolved here,
    // not above, so a missing one never stops the essential hooks).
    struct GestureHook {
        const char* name;
        void* replacement;
        void** original;
    };
    const GestureHook gestures[] = {
        {kSymTap, reinterpret_cast<void*>(&on_native_tap_replacement),
         reinterpret_cast<void**>(&g_tap_original)},
        {kSymLongTap, reinterpret_cast<void*>(&on_native_long_tap_replacement),
         reinterpret_cast<void**>(&g_long_tap_original)},
        {kSymDoubleTap, reinterpret_cast<void*>(&on_native_double_tap_replacement),
         reinterpret_cast<void**>(&g_double_tap_original)},
        {kSymPan, reinterpret_cast<void*>(&on_native_pan_replacement),
         reinterpret_cast<void**>(&g_pan_original)},
        {kSymFling, reinterpret_cast<void*>(&on_native_fling_replacement),
         reinterpret_cast<void**>(&g_fling_original)},
    };
    for (const GestureHook& g : gestures) {
        void* address = nullptr;
        std::size_t size = 0;
        int32_t grc = api->resolve_symbol(kEngineLib, g.name, &address, &size);
        if (grc == 0) {
            void* replacement = reachable_replacement(address, size, g.replacement);
            grc = replacement == nullptr
                      ? kSystemError
                      : api->install_hook(g.name, address, size, replacement, g.original, &handle);
        }
        if (grc != 0) {
            *g.original = nullptr;
            __android_log_print(ANDROID_LOG_WARN, kTag,
                                "desktop input: hooking %s failed (status %d); mouse-generated "
                                "gestures are not suppressed",
                                g.name, grc);
        }
    }
    void* mouse_replacement =
        reachable_replacement(on_native_mouse.address, on_native_mouse.size,
                              reinterpret_cast<void*>(&on_native_mouse_replacement));
    rc = mouse_replacement == nullptr
             ? kSystemError
             : api->install_hook("onNativeMouse", on_native_mouse.address, on_native_mouse.size,
                                 mouse_replacement,
                                 reinterpret_cast<void**>(&g_on_native_mouse_original), &handle);
    if (rc != 0) {
        g_on_native_mouse_original = nullptr;
        __android_log_print(ANDROID_LOG_WARN, kTag,
                            "desktop input: hooking onNativeMouse failed (status %d); no pointer "
                            "hiding, no right-button drag",
                            rc);
    }
    return InstallResult::Installed;
#endif
}

}  // namespace eeex::input
