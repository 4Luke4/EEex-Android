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

#include <cstddef>

#include "engine_layout.h"
#include "lua_chunks.h"
#include "lua_natives.h"
#include "lua_userdata.h"

namespace eeex::luahooks {

namespace {

constexpr const char* kTag = "EEex";

constexpr std::size_t kMaxSubscribers = 4;
struct Subscriber {
    BeforeFn before;
    AfterFn after;
};
// Written during module init only (single-threaded, before the hook exists); read afterwards.
Subscriber g_subscribers[kMaxSubscribers] = {};
std::size_t g_subscriber_count = 0;
bool g_installed = false;

#if defined(__aarch64__)

constexpr const char* kEngineLib = "libBaldursGate.so";
constexpr const char* kSymBootstrapLua = "_Z12bootstrapLuav";
constexpr const char* kSymGlobalState = "g_lua";  // lua_State* g_lua (8-byte object)

using BootstrapFn = void (*)();
BootstrapFn g_original = nullptr;
void** g_state_slot = nullptr;  // address of the engine's global `g_lua`
lua::Api g_api;  // the engine's exports; must outlive the state (natives keep a pointer)

/// Replacement for bootstrapLua(): same signature (no arguments).
void bootstrap_lua_replacement() {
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
    const lua::RegisterResult types = userdata::register_types(g_api, L, layout::kArm64);
    if (types.ok) {
        __android_log_print(ANDROID_LOG_INFO, kTag, "Lua bridge: registered %zu engine type(s)",
                            types.count);
    } else {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
                            "Lua bridge: engine type registration failed (status %d, stack %s): %s",
                            types.status, types.stack_restored ? "restored" : "NOT restored",
                            types.message);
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

#endif  // __aarch64__

}  // namespace

bool subscribe(BeforeFn before, AfterFn after) noexcept {
    if (g_installed || g_subscriber_count == kMaxSubscribers) return false;
    g_subscribers[g_subscriber_count++] = {before, after};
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
    Wanted* all[] = {&bootstrap,   &state,       &pushcclosure, &setglobal,    &pushnumber,
                     &loadbufferx, &pcallk,      &tolstring,    &gettop,       &settop,
                     &tonumberx,   &pushstring,  &type,         &rawgeti,      &checkstack,
                     &lerror,      &newuserdata, &touserdata,   &pushnil,      &pushlightuserdata,
                     &pushvalue,   &createtable, &setfield,     &rawget,       &rawset,
                     &rawgetp,     &rawsetp,     &getmetatable, &setmetatable, &typename_of,
                     &toboolean};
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
    __android_log_print(ANDROID_LOG_INFO, kTag, "Lua bridge installed (hook %u, %zu subscriber(s))",
                        handle, g_subscriber_count);
    return InstallResult::Installed;
#endif
}

}  // namespace eeex::luahooks
