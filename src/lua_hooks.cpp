// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_hooks.cpp - hook on `bootstrapLua()` and the registration of the EEex natives. See
// lua_hooks.h for the sequence and the reasons.
//
// FACTS THIS RELIES ON (all recorded with evidence in the loader repository, not assumed)
//   * `bootstrapLua()` is exported as `_Z12bootstrapLuav` in the 2.7.3.2 and 3.2.2.0 libraries,
//   takes
//     no arguments, and returns after storing the new state in the exported global `g_lua`
//     (ADR-0008; device-confirmed by EEex-Android ADR-0005: null on entry, non-null on return).
//   * The engine exports the Lua C API it needs under the stock names (ADR-0008 fact 10).
//   * On arm64 `lua_Number` is a double (loader ADR-0010 facts 1-2), which is what lua_api.h
//   declares.
//
// ARCHITECTURE SUPPORT
//   Only AArch64 has a hook backend (and verified number types). Elsewhere install() reports
//   Unsupported and changes nothing.
#include "lua_hooks.h"

#include <android/log.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "build_id.h"
#include "engine_layout.h"
#include "lua_chunks.h"
#include "lua_engine_hooks.h"
#include "lua_gamestate.h"
#include "lua_key.h"
#include "lua_natives.h"
#include "lua_resource.h"
#include "lua_userdata.h"

namespace eeex::luahooks {

namespace {

constexpr const char* kTag = "EEex";

constexpr std::size_t kMaxSubscribers = 4;
struct Subscriber {
    BeforeFn before;
    AfterFn after;
    AfterLuaInitFn after_lua_init;
};
// Written during module init only (single-threaded, before the hook exists); read afterwards.
Subscriber g_subscribers[kMaxSubscribers] = {};
std::size_t g_subscriber_count = 0;
bool g_installed = false;

#if defined(__aarch64__)

constexpr const char* kEngineLib = "libBaldursGate.so";
constexpr const char* kSymBootstrapLua = "_Z12bootstrapLuav";
constexpr const char* kSymChitin = "g_pBaldurChitin";  // CBaldurChitin* (8-byte object)
constexpr const char* kSymGlobalState = "g_lua";       // lua_State* g_lua (8-byte object)
// `static byte CGameObjectArray::GetShare(int, CGameObject**)` (ADR-0013 fact 1/2, ADR-0017).
constexpr const char* kSymGetShare = "_ZN16CGameObjectArray8GetShareEiPP11CGameObject";
// `static void CLUAConsole::LuaInit()` (called once by SDL_main, ADR-0005 / ADR-0007 fact 4).
constexpr const char* kSymLuaInit = "_ZN11CLUAConsole7LuaInitEv";
// The three engine functions whose calls fire the destroyed, shutdown and includes listeners
// (ADR-0021 A1): `CInfGame::DestroyGame(unsigned char, unsigned char)`,
// `CChitin::ShutDown(int, char const*, char const*)` and `uiDoFile(char const*)`.
constexpr const char* kSymDestroyGame = "_ZN8CInfGame11DestroyGameEhh";
constexpr const char* kSymShutDown = "_ZN7CChitin8ShutDownEiPKcS1_";
constexpr const char* kSymUiDoFile = "_Z8uiDoFilePKc";
// The engine functions behind the GameState/Variable natives (ADR-0020 fact A9).
// The 2DA natives (ADR-0023 fact A6): the destructor is exported under its base-object name `D2`;
// `_afxPchNil` is the engine's variable holding the shared empty-string data.
constexpr const char* kSymC2DArrayDtor = "_ZN8C2DArrayD2Ev";
constexpr const char* kSymC2DArrayLoad = "_ZN8C2DArray4LoadERK7CResRef";
// ADR-0024 fact A5: exported by name on both known builds (the `C1`/`D1` names are the
// complete-object constructor and destructor; the engine also exports `C2`/`D2` at the same
// addresses and the deleting `D0`, which is never used here).
constexpr const char* kSymIdListCtor = "_ZN9CAIIdListC1Ev";
constexpr const char* kSymIdListDtor = "_ZN9CAIIdListD1Ev";
constexpr const char* kSymIdListLoad = "_ZN9CAIIdList8LoadListE7CResRefi";
constexpr const char* kSymResRefAssign = "_ZN7CResRefaSEPKc";
constexpr const char* kSymCStringMakeUpper = "_ZN7CString9MakeUpperEv";
constexpr const char* kSymAfxPchNil = "_afxPchNil";
constexpr const char* kSymCStringCtor = "_ZN7CStringC1EPKc";
constexpr const char* kSymCStringDtor = "_ZN7CStringD1Ev";
constexpr const char* kSymFindKey = "_ZN13CVariableHash7FindKeyE7CString";
constexpr const char* kSymAddKey = "_ZN13CVariableHash6AddKeyER9CVariable";
constexpr const char* kSymSetInputMode = "_ZN9CGameSave12SetInputModeEj";
constexpr const char* kSymTogglePause = "_ZN12CScreenWorld15TogglePauseGameEhhihh";
constexpr const char* kSymPopupActive = "_Z11popupActivev";
// The SDL functions behind the EEex_Key functions (ADR-0022 A1, A4): `int
// SDL_PollEvent(SDL_Event*)`, `SDL_Keycode SDL_GetKeyFromName(const char*)` and `const char*
// SDL_GetKeyName(SDL_Keycode)`. SDL is plain C, so the names are not mangled.
constexpr const char* kSymPollEvent = "SDL_PollEvent";
constexpr const char* kSymGetKeyFromName = "SDL_GetKeyFromName";
constexpr const char* kSymGetKeyName = "SDL_GetKeyName";

using BootstrapFn = void (*)();
BootstrapFn g_original = nullptr;
void** g_state_slot = nullptr;  // address of the engine's global `g_lua`
lua::Api g_api;  // the engine's exports; must outlive the state (natives keep a pointer)

// The game build this process runs (ADR-0015): chosen at install() from the library's build id;
// null when the id is unknown, in which case only the build-independent types are registered.
const layout::Build* g_build = nullptr;
// The engine's `g_pBaldurChitin` variable (its ADDRESS; the content is read at every access).
void** g_chitin_slot = nullptr;
// The engine's `CGameObjectArray::GetShare`; null when it could not be resolved (ADR-0017).
userdata::GetShareFn g_get_share = nullptr;
// The engine functions of the GameState natives; filled in install() (all or nothing).
gamestate::Engine g_engine;
bool g_engine_ready = false;
// The engine pieces of the 2DA natives; filled in install() (all or none).
resource::Engine g_resource_engine;
bool g_resource_ready = false;
// The SDL functions of the key natives; filled in install() (both or none).
key::Engine g_key_engine;
bool g_key_ready = false;
using LuaInitFn = void (*)();
LuaInitFn g_original_lua_init = nullptr;
// Static variables handed to the userdata layer; `slot` is filled in install().
userdata::Global g_globals[] = {
    {"EngineGlobals", "g_pBaldurChitin", nullptr, "EEex_CBaldurChitin",
     "Pointer<EEex_CBaldurChitin>"},
};

// The thread that created the Lua state, and how many SDL events the key hook has seen. The key
// hook calls Lua from whichever thread polls SDL; ADR-0022 could not establish statically that this
// is the thread that owns the state, so the first and the 100th event log both thread ids
// (diagnostics only, nothing depends on them).
std::atomic<long> g_bootstrap_thread{0};
std::atomic<unsigned> g_poll_events{0};

/// Replacement for bootstrapLua(): same signature (no arguments).
void bootstrap_lua_replacement() {
    g_bootstrap_thread.store(syscall(SYS_gettid), std::memory_order_relaxed);
    for (std::size_t i = 0; i < g_subscriber_count; ++i) {
        if (g_subscribers[i].before != nullptr) g_subscribers[i].before();
    }
    g_original();  // creates the state and opens the standard libraries
    auto* L = static_cast<lua_State*>(*g_state_slot);
    if (L == nullptr) {
        __android_log_print(
            ANDROID_LOG_ERROR, kTag,
            "Lua bridge: bootstrapLua() returned but g_lua is null; nothing registered");
        return;
    }
    const lua::RegisterResult result = lua::register_natives(g_api, L);
    if (result.ok) {
        __android_log_print(
            ANDROID_LOG_INFO, kTag,
            "Lua bridge: registered %zu native function(s) in the engine's Lua state %p",
            result.count, static_cast<void*>(L));
    } else {
        __android_log_print(
            ANDROID_LOG_ERROR, kTag,
            "Lua bridge: registration failed (status %d, %zu registered, stack %s): %s",
            result.status, result.count, result.stack_restored ? "restored" : "NOT restored",
            result.message);
    }
    // The engine types (arm64 only: it is the one ABI whose offsets are established, and this
    // whole block is compiled for AArch64 alone). Failure is logged and the game goes on; the
    // embedded Lua below only calls them when a mod does.
    // A known build gets its own layouts and the static variables; an unknown one only the
    // layouts every build shares (never another build's offsets, ADR-0015 decision 1).
    userdata::TypeSet type_set = layout::kArm64;
    if (g_build != nullptr) {
        type_set = g_build->types;
        if (g_chitin_slot != nullptr) {
            type_set.globals = g_globals;
            type_set.global_count = sizeof g_globals / sizeof g_globals[0];
        }
    }
    const lua::RegisterResult types = userdata::register_types(g_api, L, type_set);
    if (types.ok) {
        __android_log_print(ANDROID_LOG_INFO, kTag, "Lua bridge: registered %zu engine type(s)",
                            types.count);
    } else {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
                            "Lua bridge: engine type registration failed (status %d, stack %s): %s",
                            types.status, types.stack_restored ? "restored" : "NOT restored",
                            types.message);
    }
    // The game-object bindings need the engine's GetShare and a known build (the object types
    // they hand out are build-dependent), so an unknown build gets neither (ADR-0017).
    if (g_build != nullptr && g_get_share != nullptr) {
        const lua::RegisterResult objects = userdata::register_game_objects(g_api, L, g_get_share);
        if (objects.ok) {
            __android_log_print(ANDROID_LOG_INFO, kTag,
                                "Lua bridge: registered CGameObjectArray and CGameObjectType");
        } else {
            __android_log_print(
                ANDROID_LOG_ERROR, kTag,
                "Lua bridge: game-object registration failed (status %d, stack %s): %s",
                objects.status, objects.stack_restored ? "restored" : "NOT restored",
                objects.message);
        }
    }
    // The GameState/Variable natives need a known build (they add methods to build-dependent
    // types) and every engine function they call (ADR-0020).
    if (g_build != nullptr && g_engine_ready) {
        const lua::RegisterResult state = gamestate::register_gamestate(g_api, L, g_engine);
        if (state.ok) {
            __android_log_print(ANDROID_LOG_INFO, kTag,
                                "Lua bridge: registered %zu game-state native(s)", state.count);
        } else {
            __android_log_print(
                ANDROID_LOG_ERROR, kTag,
                "Lua bridge: game-state registration failed (status %d, stack %s): %s",
                state.status, state.stack_restored ? "restored" : "NOT restored", state.message);
        }
    }
    // The 2DA natives (ADR-0023): like the GameState natives they need a known build (the layout
    // of C2DArray is evidenced for the known builds only) and every engine piece they call.
    if (g_build != nullptr && g_resource_ready) {
        const lua::RegisterResult tables = resource::register_resource(g_api, L, g_resource_engine);
        if (tables.ok) {
            __android_log_print(ANDROID_LOG_INFO, kTag,
                                "Lua bridge: registered %zu 2DA/IDS native(s)", tables.count);
        } else {
            __android_log_print(
                ANDROID_LOG_ERROR, kTag,
                "Lua bridge: 2DA native registration failed (status %d, stack %s): %s",
                tables.status, tables.stack_restored ? "restored" : "NOT restored", tables.message);
        }
    }
    // The two SDL helpers of EEex_Key (EngineGlobals.SDL_GetKeyName / SDL_GetKeyFromName). They
    // need no game build: SDL's own functions, called by name (ADR-0022 A4).
    if (g_key_ready) {
        const lua::RegisterResult keys = key::register_key_natives(g_api, L, g_key_engine);
        if (keys.ok) {
            __android_log_print(ANDROID_LOG_INFO, kTag, "Lua bridge: registered %zu key native(s)",
                                keys.count);
        } else {
            __android_log_print(
                ANDROID_LOG_ERROR, kTag,
                "Lua bridge: key native registration failed (status %d, stack %s): %s", keys.status,
                keys.stack_restored ? "restored" : "NOT restored", keys.message);
        }
    }
    // The natives exist; now run the embedded Lua sources (EEex_Utility.lua, ...), which may call
    // them. A failing chunk is logged with its name and Lua's message; the game goes on.
    const lua::RunResult chunks = lua::run_embedded_chunks(g_api, L);
    if (chunks.ok) {
        __android_log_print(ANDROID_LOG_INFO, kTag, "Lua bridge: ran %zu embedded Lua chunk(s)",
                            chunks.executed);
    } else {
        __android_log_print(
            ANDROID_LOG_ERROR, kTag,
            "Lua bridge: embedded chunk %s failed after %zu chunk(s) (status %d, stack %s): %s",
            chunks.failed != nullptr ? chunks.failed : "(none)", chunks.executed, chunks.status,
            chunks.stack_restored ? "restored" : "NOT restored", chunks.message);
    }
    for (std::size_t i = 0; i < g_subscriber_count; ++i) {
        if (g_subscribers[i].after != nullptr) g_subscribers[i].after(L);
    }
}

/// Calls the global Lua function `name` through the shared protected call (lua_engine_hooks.h) and
/// logs the outcome; `what` names the listeners for the log ("initialized", "destroyed", ...). A
/// missing function, an error or a null state is logged and never reaches the game.
void run_lua_hook(const char* name, const char* what) {
    const enginehooks::CallOutcome outcome =
        enginehooks::call_lua_global(g_api, static_cast<lua_State*>(*g_state_slot), name);
    switch (outcome.status) {
        case enginehooks::CallStatus::Called:
            __android_log_print(ANDROID_LOG_INFO, kTag, "Lua bridge: %s listeners ran", what);
            break;
        case enginehooks::CallStatus::NoState:
            __android_log_print(ANDROID_LOG_WARN, kTag,
                                "Lua bridge: %s listeners not run: no Lua state", what);
            break;
        case enginehooks::CallStatus::Missing:
            __android_log_print(ANDROID_LOG_WARN, kTag, "Lua bridge: %s is not defined", name);
            break;
        case enginehooks::CallStatus::Failed:
            __android_log_print(ANDROID_LOG_ERROR, kTag, "Lua bridge: %s failed (status %d): %s",
                                name, outcome.lua_status, outcome.message);
            break;
    }
}

/// Replacement for CLUAConsole::LuaInit(): let the engine finish its Lua set-up, then tell the
/// listeners (ADR-0020 decision 4).
void lua_init_replacement() {
    g_original_lua_init();
    auto* L = static_cast<lua_State*>(*g_state_slot);
    if (L == nullptr) return;
    run_lua_hook("EEex_GameState_LuaHook_OnInitialized", "initialized");
    for (std::size_t i = 0; i < g_subscriber_count; ++i) {
        if (g_subscribers[i].after_lua_init != nullptr) g_subscribers[i].after_lua_init(L);
    }
}

// ---- The listener hooks (ADR-0021) ------------------------------------------------------------
// Each replacement hands its arguments to the original UNCHANGED and returns what the original
// returned, as a 64-bit value: ADR-0021 A9 could not establish whether DestroyGame/uiDoFile return
// anything, and forwarding x0 is correct for a void, an integer or a pointer result (a floating-
// point or multi-register result is not covered; A9's evidence makes it unlikely).

using DestroyGameFn = std::uintptr_t (*)(void* self, unsigned char a, unsigned char b);
using ShutDownFn = std::uintptr_t (*)(void* self, int code, const char* a, const char* b);
using UiDoFileFn = std::uintptr_t (*)(const char* script);
DestroyGameFn g_original_destroy_game = nullptr;
ShutDownFn g_original_shut_down = nullptr;
UiDoFileFn g_original_ui_do_file = nullptr;
enginehooks::IncludesGate g_includes_gate;

/// Replacement for CInfGame::DestroyGame(): the destroyed listeners run AFTER it returned (it has
/// one exit, ADR-0021 A2). It has many callers, so it fires for each of them; which user actions
/// reach it was checked on a device only for leaving a loaded game for the main menu (ADR-0021 D2).
std::uintptr_t destroy_game_replacement(void* self, unsigned char a, unsigned char b) {
    const std::uintptr_t result = g_original_destroy_game(self, a, b);
    run_lua_hook("EEex_GameState_Hook_OnDestroyed", "destroyed");
    return result;
}

/// Replacement for CChitin::ShutDown(): the shutdown listeners run BEFORE it, because it ends in
/// `exit(0)` and never returns (ADR-0021 A7).
std::uintptr_t shut_down_replacement(void* self, int code, const char* a, const char* b) {
    run_lua_hook("EEex_GameState_Hook_OnBeforeShutdown", "shutdown");
    return g_original_shut_down(self, code, a, b);
}

/// Replacement for uiDoFile(): only the engine's own load of the script `includes` is surrounded
/// by the before/after-includes listeners; every other call is passed straight through
/// (ADR-0021 decision 2).
std::uintptr_t ui_do_file_replacement(const char* script) {
    if (!g_includes_gate.enter(script)) return g_original_ui_do_file(script);
    run_lua_hook("EEex_GameState_Hook_OnBeforeIncludes", "before-includes");
    const std::uintptr_t result = g_original_ui_do_file(script);
    run_lua_hook("EEex_GameState_Hook_OnAfterIncludes", "after-includes");
    return result;
}

// ---- The key hook (ADR-0022) ------------------------------------------------------------------

using PollEventFn = int (*)(void* event);
PollEventFn g_original_poll_event = nullptr;
// Failures of the Lua hook are logged, but an input hook that fails on every event must not flood
// the log (nor slow the frame down with logging): the first few are logged, then every 1000th.
std::atomic<unsigned> g_poll_failures{0};
std::atomic<bool> g_poll_missing_logged{false};
constexpr unsigned kPollLogFirst = 5;
constexpr unsigned kPollLogEvery = 1000;

/// Replacement for SDL_PollEvent(): the original fills the event buffer, then Lua may swallow the
/// event (it is then reported as "no event"). The only callers are the two polls of
/// `CChitin::ProcessEvents()` (ADR-0022 A1), so every event the engine sees passes through here.
int poll_event_replacement(void* event) {
    const int result = g_original_poll_event(event);
    if (result == 0) return 0;  // the end of the frame's queue: nothing to offer, no Lua call
    // Logged at the first event and again at the 100th: the tested devices drop log lines over a
    // per-process quota at start-up, so the first line may never reach logcat.
    const unsigned event_number = g_poll_events.fetch_add(1, std::memory_order_relaxed) + 1;
    if (event_number == 1 || event_number == 100) {
        __android_log_print(
            ANDROID_LOG_INFO, kTag,
            "Lua bridge: SDL event #%u on thread %ld (bootstrapLua ran on thread %ld)",
            event_number, static_cast<long>(syscall(SYS_gettid)),
            g_bootstrap_thread.load(std::memory_order_relaxed));
    }
    const key::PollOutcome outcome =
        key::after_poll(g_api, static_cast<lua_State*>(*g_state_slot), event, result);
    if (outcome.status == key::PollStatus::Failed) {
        const unsigned n = g_poll_failures.fetch_add(1, std::memory_order_relaxed);
        if (n < kPollLogFirst || n % kPollLogEvery == 0) {
            __android_log_print(ANDROID_LOG_ERROR, kTag,
                                "Lua bridge: %s failed (status %d, failure #%u): %s",
                                key::kHookName, outcome.lua_status, n + 1, outcome.message);
        }
    } else if (outcome.status == key::PollStatus::Missing &&
               !g_poll_missing_logged.exchange(true)) {
        __android_log_print(ANDROID_LOG_WARN, kTag, "Lua bridge: %s is not defined",
                            key::kHookName);
    }
    return outcome.result;
}

/// One optional listener hook: a target resolved before anything was patched, and the pieces
/// needed to install it.
struct ListenerHook {
    const char* symbol;  // the engine's mangled name
    const char* label;   // what the log and the loader call it
    void* address;       // filled by resolve
    std::size_t size;    // filled by resolve
    void* replacement;   // our function
    void** original;     // where the loader stores the trampoline to the original
    bool resolved;
};
ListenerHook g_listener_hooks[] = {
    {kSymDestroyGame, "CInfGame::DestroyGame", nullptr, 0,
     reinterpret_cast<void*>(&destroy_game_replacement),
     reinterpret_cast<void**>(&g_original_destroy_game), false},
    {kSymShutDown, "CChitin::ShutDown", nullptr, 0, reinterpret_cast<void*>(&shut_down_replacement),
     reinterpret_cast<void**>(&g_original_shut_down), false},
    {kSymUiDoFile, "uiDoFile", nullptr, 0, reinterpret_cast<void*>(&ui_do_file_replacement),
     reinterpret_cast<void**>(&g_original_ui_do_file), false},
    // ADR-0022: the key hook is one more optional hook of the same kind.
    {kSymPollEvent, "SDL_PollEvent", nullptr, 0, reinterpret_cast<void*>(&poll_event_replacement),
     reinterpret_cast<void**>(&g_original_poll_event), false},
};

#endif  // __aarch64__

}  // namespace

bool subscribe(BeforeFn before, AfterFn after, AfterLuaInitFn after_lua_init) noexcept {
    if (g_installed || g_subscriber_count == kMaxSubscribers) return false;
    g_subscribers[g_subscriber_count++] = {before, after, after_lua_init};
    return true;
}

InstallResult install(const il_host_info* host) noexcept {
    if (host == nullptr || host->abi_version != IL_ABI_VERSION || host->api == nullptr ||
        host->api->size < sizeof(il_api) || host->api->resolve_symbol == nullptr ||
        host->api->install_hook == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
                            "Lua bridge: loader does not offer the required API");
        return InstallResult::IncompatibleLoader;
    }
#if !defined(__aarch64__)
    __android_log_print(ANDROID_LOG_WARN, kTag,
                        "Lua bridge: not supported on this CPU architecture yet");
    return InstallResult::Unsupported;
#else
    const il_api* api = host->api;

    // Resolve EVERYTHING before changing any code, so a missing symbol leaves the game untouched.
    struct Wanted {
        const char* name;
        void* address;
        std::size_t size;
    };
    Wanted bootstrap{kSymBootstrapLua, nullptr, 0};
    Wanted state{kSymGlobalState, nullptr, 0};
    Wanted pushcclosure{"lua_pushcclosure", nullptr, 0};
    Wanted setglobal{"lua_setglobal", nullptr, 0};
    Wanted pushnumber{"lua_pushnumber", nullptr, 0};
    Wanted loadbufferx{"luaL_loadbufferx", nullptr, 0};
    Wanted pcallk{"lua_pcallk", nullptr, 0};
    Wanted tolstring{"lua_tolstring", nullptr, 0};
    Wanted gettop{"lua_gettop", nullptr, 0};
    Wanted settop{"lua_settop", nullptr, 0};
    Wanted tonumberx{"lua_tonumberx", nullptr, 0};
    Wanted pushstring{"lua_pushstring", nullptr, 0};
    Wanted type{"lua_type", nullptr, 0};
    Wanted rawgeti{"lua_rawgeti", nullptr, 0};
    Wanted checkstack{"lua_checkstack", nullptr, 0};
    Wanted lerror{"luaL_error", nullptr, 0};
    Wanted newuserdata{"lua_newuserdata", nullptr, 0};
    Wanted touserdata{"lua_touserdata", nullptr, 0};
    Wanted pushnil{"lua_pushnil", nullptr, 0};
    Wanted pushlightuserdata{"lua_pushlightuserdata", nullptr, 0};
    Wanted pushvalue{"lua_pushvalue", nullptr, 0};
    Wanted createtable{"lua_createtable", nullptr, 0};
    Wanted setfield{"lua_setfield", nullptr, 0};
    Wanted rawget{"lua_rawget", nullptr, 0};
    Wanted rawset{"lua_rawset", nullptr, 0};
    Wanted rawgetp{"lua_rawgetp", nullptr, 0};
    Wanted rawsetp{"lua_rawsetp", nullptr, 0};
    Wanted getmetatable{"lua_getmetatable", nullptr, 0};
    Wanted setmetatable{"lua_setmetatable", nullptr, 0};
    Wanted typename_of{"lua_typename", nullptr, 0};
    Wanted toboolean{"lua_toboolean", nullptr, 0};
    Wanted pushboolean{"lua_pushboolean", nullptr, 0};
    Wanted getglobal{"lua_getglobal", nullptr, 0};
    Wanted* all[] = {&bootstrap,   &state,       &pushcclosure, &setglobal,    &pushnumber,
                     &loadbufferx, &pcallk,      &tolstring,    &gettop,       &settop,
                     &tonumberx,   &pushstring,  &type,         &rawgeti,      &checkstack,
                     &lerror,      &newuserdata, &touserdata,   &pushnil,      &pushlightuserdata,
                     &pushvalue,   &createtable, &setfield,     &rawget,       &rawset,
                     &rawgetp,     &rawsetp,     &getmetatable, &setmetatable, &typename_of,
                     &toboolean,   &pushboolean, &getglobal};
    for (Wanted* w : all) {
        const int32_t rc = api->resolve_symbol(kEngineLib, w->name, &w->address, &w->size);
        if (rc != 0) {
            __android_log_print(ANDROID_LOG_ERROR, kTag,
                                "Lua bridge: cannot resolve %s (status %d)", w->name, rc);
            return InstallResult::Failed;
        }
    }
    g_state_slot = static_cast<void**>(state.address);
    // The engine's exports have exactly the C signatures of the stock Lua 5.2 functions (manual,
    // section 4); the cast only restates them with our opaque lua_State.
    g_api.pushcclosure = reinterpret_cast<decltype(g_api.pushcclosure)>(pushcclosure.address);
    g_api.setglobal = reinterpret_cast<decltype(g_api.setglobal)>(setglobal.address);
    g_api.pushnumber = reinterpret_cast<decltype(g_api.pushnumber)>(pushnumber.address);
    g_api.loadbufferx = reinterpret_cast<decltype(g_api.loadbufferx)>(loadbufferx.address);
    g_api.pcallk = reinterpret_cast<decltype(g_api.pcallk)>(pcallk.address);
    g_api.tolstring = reinterpret_cast<decltype(g_api.tolstring)>(tolstring.address);
    g_api.gettop = reinterpret_cast<decltype(g_api.gettop)>(gettop.address);
    g_api.settop = reinterpret_cast<decltype(g_api.settop)>(settop.address);
    g_api.tonumberx = reinterpret_cast<decltype(g_api.tonumberx)>(tonumberx.address);
    g_api.pushstring = reinterpret_cast<decltype(g_api.pushstring)>(pushstring.address);
    g_api.type = reinterpret_cast<decltype(g_api.type)>(type.address);
    g_api.rawgeti = reinterpret_cast<decltype(g_api.rawgeti)>(rawgeti.address);
    g_api.checkstack = reinterpret_cast<decltype(g_api.checkstack)>(checkstack.address);
    g_api.error = reinterpret_cast<decltype(g_api.error)>(lerror.address);
    g_api.newuserdata = reinterpret_cast<decltype(g_api.newuserdata)>(newuserdata.address);
    g_api.touserdata = reinterpret_cast<decltype(g_api.touserdata)>(touserdata.address);
    g_api.pushnil = reinterpret_cast<decltype(g_api.pushnil)>(pushnil.address);
    g_api.pushlightuserdata =
        reinterpret_cast<decltype(g_api.pushlightuserdata)>(pushlightuserdata.address);
    g_api.pushvalue = reinterpret_cast<decltype(g_api.pushvalue)>(pushvalue.address);
    g_api.createtable = reinterpret_cast<decltype(g_api.createtable)>(createtable.address);
    g_api.setfield = reinterpret_cast<decltype(g_api.setfield)>(setfield.address);
    g_api.rawget = reinterpret_cast<decltype(g_api.rawget)>(rawget.address);
    g_api.rawset = reinterpret_cast<decltype(g_api.rawset)>(rawset.address);
    g_api.rawgetp = reinterpret_cast<decltype(g_api.rawgetp)>(rawgetp.address);
    g_api.rawsetp = reinterpret_cast<decltype(g_api.rawsetp)>(rawsetp.address);
    g_api.getmetatable = reinterpret_cast<decltype(g_api.getmetatable)>(getmetatable.address);
    g_api.setmetatable = reinterpret_cast<decltype(g_api.setmetatable)>(setmetatable.address);
    g_api.typename_of = reinterpret_cast<decltype(g_api.typename_of)>(typename_of.address);
    g_api.toboolean = reinterpret_cast<decltype(g_api.toboolean)>(toboolean.address);
    g_api.pushboolean = reinterpret_cast<decltype(g_api.pushboolean)>(pushboolean.address);
    g_api.getglobal = reinterpret_cast<decltype(g_api.getglobal)>(getglobal.address);

    // Which build is this? Read the library's build id (a few memory reads) and look it up in the
    // layout table. The result only decides which types get registered; an unknown build is
    // reported, never guessed (ADR-0015).
    char id[2 * buildid::kMaxIdBytes + 1] = {};
    if (buildid::library_build_id(kEngineLib, id, sizeof id)) {
        for (const layout::Build& build : layout::kBuilds) {
            if (std::strcmp(build.build_id, id) == 0) g_build = &build;
        }
    }
    if (g_build != nullptr) {
        __android_log_print(ANDROID_LOG_INFO, kTag, "Lua bridge: game build %s (build id %s)",
                            g_build->name, id);
    } else {
        __android_log_print(ANDROID_LOG_WARN, kTag,
                            "Lua bridge: unknown game build (build id '%s'): engine types that "
                            "depend on the build are not available",
                            id);
    }
    // The engine's global pointer to its CBaldurChitin object. Optional: without it the types are
    // still registered, only `EngineGlobals.g_pBaldurChitin` is missing.
    void* chitin_address = nullptr;
    std::size_t chitin_size = 0;
    if (api->resolve_symbol(kEngineLib, kSymChitin, &chitin_address, &chitin_size) == 0 &&
        chitin_size == sizeof(void*)) {
        g_chitin_slot = static_cast<void**>(chitin_address);
        g_globals[0].slot = g_chitin_slot;
    } else {
        __android_log_print(ANDROID_LOG_WARN, kTag, "Lua bridge: cannot resolve %s", kSymChitin);
    }

    // The engine's static GetShare. Optional like the chitin pointer: without it the object
    // bindings are simply not registered and EEex_GameObject_Get fails with Lua's own error.
    void* get_share_address = nullptr;
    std::size_t get_share_size = 0;
    if (api->resolve_symbol(kEngineLib, kSymGetShare, &get_share_address, &get_share_size) == 0) {
        g_get_share = reinterpret_cast<userdata::GetShareFn>(get_share_address);
    } else {
        __android_log_print(ANDROID_LOG_WARN, kTag, "Lua bridge: cannot resolve %s", kSymGetShare);
    }

    // The engine functions behind the GameState natives: all or none (ADR-0020).
    {
        struct Fn {
            const char* name;
            void** slot;
        };
        void* ctor = nullptr;
        void* dtor = nullptr;
        void* find_key = nullptr;
        void* add_key = nullptr;
        void* set_mode = nullptr;
        void* toggle = nullptr;
        void* popup = nullptr;
        const Fn fns[] = {{kSymCStringCtor, &ctor},      {kSymCStringDtor, &dtor},
                          {kSymFindKey, &find_key},      {kSymAddKey, &add_key},
                          {kSymSetInputMode, &set_mode}, {kSymTogglePause, &toggle},
                          {kSymPopupActive, &popup}};
        bool all_found = true;
        for (const Fn& fn : fns) {
            std::size_t size = 0;
            if (api->resolve_symbol(kEngineLib, fn.name, fn.slot, &size) != 0) {
                __android_log_print(ANDROID_LOG_WARN, kTag, "Lua bridge: cannot resolve %s",
                                    fn.name);
                all_found = false;
            }
        }
        if (all_found) {
            g_engine.cstring_construct =
                reinterpret_cast<decltype(g_engine.cstring_construct)>(ctor);
            g_engine.cstring_destruct = reinterpret_cast<decltype(g_engine.cstring_destruct)>(dtor);
            g_engine.find_key = reinterpret_cast<decltype(g_engine.find_key)>(find_key);
            g_engine.add_key = reinterpret_cast<decltype(g_engine.add_key)>(add_key);
            g_engine.set_input_mode = reinterpret_cast<decltype(g_engine.set_input_mode)>(set_mode);
            g_engine.toggle_pause = reinterpret_cast<decltype(g_engine.toggle_pause)>(toggle);
            g_engine.popup_active = reinterpret_cast<decltype(g_engine.popup_active)>(popup);
            g_engine_ready = g_engine.complete();
        }
    }

    // The engine pieces behind the 2DA natives: all or none (ADR-0023).
    {
        struct Fn {
            const char* name;
            void** slot;
        };
        void* dtor = nullptr;
        void* load = nullptr;
        void* assign = nullptr;
        void* ctor = nullptr;
        void* cdtor = nullptr;
        void* upper = nullptr;
        void* nil = nullptr;
        const Fn fns[] = {{kSymC2DArrayDtor, &dtor},   {kSymC2DArrayLoad, &load},
                          {kSymResRefAssign, &assign}, {kSymCStringCtor, &ctor},
                          {kSymCStringDtor, &cdtor},   {kSymCStringMakeUpper, &upper},
                          {kSymAfxPchNil, &nil}};
        bool all_found = true;
        for (const Fn& fn : fns) {
            std::size_t size = 0;
            if (api->resolve_symbol(kEngineLib, fn.name, fn.slot, &size) != 0) {
                __android_log_print(ANDROID_LOG_WARN, kTag, "Lua bridge: cannot resolve %s",
                                    fn.name);
                all_found = false;
            }
        }
        if (all_found) {
            g_resource_engine.c2da_destruct =
                reinterpret_cast<decltype(g_resource_engine.c2da_destruct)>(dtor);
            g_resource_engine.c2da_load =
                reinterpret_cast<decltype(g_resource_engine.c2da_load)>(load);
            g_resource_engine.resref_assign =
                reinterpret_cast<decltype(g_resource_engine.resref_assign)>(assign);
            g_resource_engine.cstring_construct =
                reinterpret_cast<decltype(g_resource_engine.cstring_construct)>(ctor);
            g_resource_engine.cstring_destruct =
                reinterpret_cast<decltype(g_resource_engine.cstring_destruct)>(cdtor);
            g_resource_engine.cstring_make_upper =
                reinterpret_cast<decltype(g_resource_engine.cstring_make_upper)>(upper);
            g_resource_engine.cstring_nil = static_cast<void* const*>(nil);
            g_resource_ready = g_resource_engine.complete();
        }
    }

    // The engine pieces behind the IDS natives: all or none, independent of the 2DA group so that
    // a build lacking one of them still gets the 2DA natives (ADR-0024).
    {
        void* ctor = nullptr;
        void* dtor = nullptr;
        void* load = nullptr;
        std::size_t size = 0;
        if (api->resolve_symbol(kEngineLib, kSymIdListCtor, &ctor, &size) == 0 &&
            api->resolve_symbol(kEngineLib, kSymIdListDtor, &dtor, &size) == 0 &&
            api->resolve_symbol(kEngineLib, kSymIdListLoad, &load, &size) == 0) {
            g_resource_engine.ids_construct =
                reinterpret_cast<decltype(g_resource_engine.ids_construct)>(ctor);
            g_resource_engine.ids_destruct =
                reinterpret_cast<decltype(g_resource_engine.ids_destruct)>(dtor);
            g_resource_engine.ids_load_list =
                reinterpret_cast<decltype(g_resource_engine.ids_load_list)>(load);
        } else {
            __android_log_print(
                ANDROID_LOG_WARN, kTag,
                "Lua bridge: cannot resolve the CAIIdList functions; no IDS natives");
        }
    }

    // The SDL helpers of the key natives: both or none (ADR-0022).
    {
        void* from_name = nullptr;
        void* key_name = nullptr;
        std::size_t size = 0;
        if (api->resolve_symbol(kEngineLib, kSymGetKeyFromName, &from_name, &size) == 0 &&
            api->resolve_symbol(kEngineLib, kSymGetKeyName, &key_name, &size) == 0) {
            g_key_engine.get_key_from_name =
                reinterpret_cast<decltype(g_key_engine.get_key_from_name)>(from_name);
            g_key_engine.get_key_name =
                reinterpret_cast<decltype(g_key_engine.get_key_name)>(key_name);
            g_key_ready = g_key_engine.complete();
        } else {
            __android_log_print(ANDROID_LOG_WARN, kTag,
                                "Lua bridge: cannot resolve %s / %s; the key names are unavailable",
                                kSymGetKeyFromName, kSymGetKeyName);
        }
    }

    // The LuaInit observation point (best effort, resolved BEFORE any code is changed).
    void* lua_init_address = nullptr;
    std::size_t lua_init_size = 0;
    const bool have_lua_init =
        api->resolve_symbol(kEngineLib, kSymLuaInit, &lua_init_address, &lua_init_size) == 0;
    if (!have_lua_init) {
        __android_log_print(ANDROID_LOG_WARN, kTag, "Lua bridge: cannot resolve %s", kSymLuaInit);
    }

    // The listener hooks (ADR-0021): resolved now, installed after the bridge's own hooks. Each is
    // optional, so a name that is missing only disables its own listeners.
    for (ListenerHook& hook : g_listener_hooks) {
        hook.resolved =
            api->resolve_symbol(kEngineLib, hook.symbol, &hook.address, &hook.size) == 0;
        if (!hook.resolved) {
            __android_log_print(ANDROID_LOG_WARN, kTag,
                                "Lua bridge: cannot resolve %s; its listeners will not run",
                                hook.symbol);
        }
    }

    // If the state already exists, bootstrapLua() ran before this module and the hook below would
    // never fire: say so loudly instead of pretending the bridge is active.
    if (*g_state_slot != nullptr) {
        __android_log_print(
            ANDROID_LOG_ERROR, kTag,
            "Lua bridge: the engine's Lua state already exists (%p); too late to hook",
            *g_state_slot);
        return InstallResult::Failed;
    }

    uint32_t handle = 0;
    const int32_t rc = api->install_hook("bootstrapLua", bootstrap.address, bootstrap.size,
                                         reinterpret_cast<void*>(&bootstrap_lua_replacement),
                                         reinterpret_cast<void**>(&g_original), &handle);
    if (rc != 0) {
        __android_log_print(ANDROID_LOG_ERROR, kTag, "Lua bridge: hook failed (status %d)", rc);
        return InstallResult::Failed;
    }
    g_installed = true;
    if (have_lua_init) {
        uint32_t init_handle = 0;
        const int32_t init_rc =
            api->install_hook("CLUAConsole::LuaInit", lua_init_address, lua_init_size,
                              reinterpret_cast<void*>(&lua_init_replacement),
                              reinterpret_cast<void**>(&g_original_lua_init), &init_handle);
        if (init_rc != 0) {
            __android_log_print(ANDROID_LOG_WARN, kTag,
                                "Lua bridge: LuaInit hook failed (status %d); initialized "
                                "listeners will not run",
                                init_rc);
        }
    }
    // The listener hooks, one by one: a failure is logged and the others still go in.
    for (ListenerHook& hook : g_listener_hooks) {
        if (!hook.resolved) continue;
        uint32_t listener_handle = 0;
        const int32_t listener_rc = api->install_hook(
            hook.label, hook.address, hook.size, hook.replacement, hook.original, &listener_handle);
        if (listener_rc != 0) {
            __android_log_print(ANDROID_LOG_WARN, kTag,
                                "Lua bridge: hook on %s failed (status %d); its listeners will "
                                "not run",
                                hook.label, listener_rc);
        }
    }
    __android_log_print(ANDROID_LOG_INFO, kTag, "Lua bridge installed (hook %u, %zu subscriber(s))",
                        handle, g_subscriber_count);
    return InstallResult::Installed;
#endif
}

}  // namespace eeex::luahooks
