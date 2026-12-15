// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_natives.cpp - native EEex Lua functions and their registration. See lua_natives.h.
//
// HOW A NATIVE FUNCTION REACHES LUA (Lua 5.2 reference manual, section 4.6)
//   A "C function" has the shape `int f(lua_State* L)`. Lua calls it with the Lua arguments already
//   on the stack, the function pushes its results and returns how many it pushed. To make one
//   callable from a script we (1) push it with lua_pushcclosure (n = 0 upvalues) and (2) store it
//   under a name with lua_setglobal, which also pops it. Every Lua call goes through the Api table
//   (lua_api.h), so these exact lines run both inside the game and in the host tests.
#include "lua_natives.h"

#include <atomic>
#include <cstring>
#include <ctime>

namespace eeex::lua {

namespace {

// ---- Clock ---------------------------------------------------------------------------------
//
// EEex_Utility_GetMicroseconds() is documented as "the number of microseconds that have elapsed
// since EEex's initialization". We take "EEex's initialization" to be the moment the module's
// init function started (mark_initialized() is its first action). CLOCK_MONOTONIC is used so the
// value never jumps backwards when the user changes the wall clock; it does not advance while the
// device is suspended (CLOCK_BOOTTIME would). Upstream's native does the same thing with the
// Windows performance counter: whole microseconds since the moment EEex initialised, returned as an
// integer (ADR-0007 decision 5); what happens across a suspend is not defined by it, so that part
// is a recorded choice, not a claim about upstream.

constexpr std::int64_t kUnset = -1;
std::atomic<std::int64_t> g_epoch_us{kUnset};

std::int64_t monotonic_us() noexcept {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<std::int64_t>(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}

// ---- State shared with the natives ----------------------------------------------------------
//
// A lua_CFunction receives only the lua_State, so the Api table is reached through this pointer.
// It is written once by register_natives() before any native can run, and only read afterwards.
const Api* g_api = nullptr;
// Incremented by register_all(); lets register_natives() report how far a failed run got.
std::size_t g_registered = 0;

// ---- The natives ---------------------------------------------------------------------------

/// EEex_Utility_GetMicroseconds(): returns one number, the microseconds elapsed since
/// mark_initialized().
int eeex_utility_get_microseconds(lua_State* L) {
    std::int64_t epoch = g_epoch_us.load(std::memory_order_relaxed);
    if (epoch == kUnset) epoch = monotonic_us();  // unreachable once registered; never negative
    g_api->pushnumber(L, static_cast<double>(monotonic_us() - epoch));
    return 1;  // one result on the stack
}

struct Native {
    const char* name;  ///< global Lua name: part of the public contract (api/eeex_api.json)
    CFunction function;
};

// Names must match api/eeex_api.json exactly; tools/check_api.py's `implemented` status and
// tests/test_lua_natives.cpp keep the two in step.
constexpr Native kNatives[] = {
    {"EEex_Utility_GetMicroseconds", &eeex_utility_get_microseconds},
};
constexpr std::size_t kNativeCount = sizeof kNatives / sizeof kNatives[0];

/// Runs INSIDE lua_pcallk, so a Lua error (for example out of memory) cannot escape.
int register_all(lua_State* L) {
    for (const Native& native : kNatives) {
        g_api->pushcclosure(L, native.function, 0);
        g_api->setglobal(L, native.name);  // pops the function
        ++g_registered;
    }
    return 0;  // no results
}

}  // namespace

std::size_t native_count() noexcept {
    return kNativeCount;
}

const char* native_name(std::size_t index) noexcept {
    return index < kNativeCount ? kNatives[index].name : nullptr;
}

void mark_initialized() noexcept {
    std::int64_t expected = kUnset;
    g_epoch_us.compare_exchange_strong(expected, monotonic_us());  // first caller wins
}

RegisterResult register_natives(const Api& api, lua_State* L) noexcept {
    RegisterResult result;
    if (!api.complete() || L == nullptr) {
        result.status = -1;  // not a Lua status: the caller handed us nothing usable
        std::strncpy(result.message, "incomplete Lua API table or null state",
                     sizeof result.message - 1);
        return result;
    }
    mark_initialized();  // a registered clock must have an origin
    g_api = &api;
    g_registered = 0;

    const int top_before = api.gettop(L);
    api.pushcclosure(L, &register_all, 0);
    // 0 arguments, 0 results, no message handler, no continuation: a plain pcall.
    result.status = api.pcallk(L, 0, 0, 0, 0, nullptr);
    result.count = g_registered;
    result.ok = result.status == 0 && result.count == kNativeCount;
    if (result.status != 0) {
        // On error Lua leaves the message on the top of the stack.
        const char* text = api.tolstring(L, -1, nullptr);
        if (text != nullptr) std::strncpy(result.message, text, sizeof result.message - 1);
    }
    api.settop(L, top_before);  // drop the error message, or nothing on success
    result.stack_restored = api.gettop(L) == top_before;
    return result;
}

}  // namespace eeex::lua
