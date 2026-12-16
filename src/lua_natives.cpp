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
#include <climits>
#include <cstring>
#include <ctime>

#if defined(__ANDROID__)
#include <android/log.h>
#endif

#include "lua_arith.h"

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

// ---- Integer natives (EEex_BAnd, BOr, BNot, LShift, RShift, ToDecStr) -------------------------
//
// Every integer argument is read as a Lua number (a double) and converted by arith::to_int64,
// which fixes what happens for values that do not fit (lua_arith.h explains why we do not leave
// that to the CPU). A missing or non-numeric argument reads as 0, as with lua_tonumber.
// The result goes back through pushnumber: Lua 5.2 has no integer type.

constexpr int kTypeNumber = 3;  // LUA_TNUMBER (manual 4.8)
constexpr int kTypeTable = 5;   // LUA_TTABLE

std::int64_t arg_int(lua_State* L, int index) {
    return arith::to_int64(g_api->tonumberx(L, index, nullptr));
}

void push_int(lua_State* L, std::int64_t value) {
    g_api->pushnumber(L, arith::to_number(value));
}

int eeex_band(lua_State* L) {
    push_int(L, arith::band(arg_int(L, 1), arg_int(L, 2)));
    return 1;
}
int eeex_bor(lua_State* L) {
    push_int(L, arith::bor(arg_int(L, 1), arg_int(L, 2)));
    return 1;
}
int eeex_bnot(lua_State* L) {
    push_int(L, arith::bnot(arg_int(L, 1)));
    return 1;
}
int eeex_lshift(lua_State* L) {
    push_int(L, arith::lshift(arg_int(L, 1), arg_int(L, 2)));
    return 1;
}
int eeex_rshift(lua_State* L) {
    push_int(L, arith::rshift(arg_int(L, 1), arg_int(L, 2)));
    return 1;
}
int eeex_to_dec_str(lua_State* L) {
    char text[24];  // longest result: "-9223372036854775808" (20) + NUL
    arith::to_decimal(arg_int(L, 1), text);
    g_api->pushstring(L, text);
    return 1;
}

// ---- EEex_SelectFromTables(start1, length1, table1, start2, length2, table2, ...) -------------
//
// Returns, in order, the values table[start .. start+length-1] of every triple, as separate
// results. A length of -1 means "up to (not including) the first nil, reading from start".
// Differences from upstream, all deliberate (ADR-0011):
//   * every push is preceded by lua_checkstack: upstream pushes without growing the stack, which
//     overruns it after ~20 values; here too many values raise a Lua error instead;
//   * a length below -1 (upstream returns a negative count, undefined) raises an error;
//   * a start or length outside int32 raises an error (as upstream's bounds check does).
// Like upstream, the type of the length argument is NOT checked (upstream tests the start twice
// by mistake): a non-number length reads as 0.

// Reads argument `index` as an int32; raises a Lua error (does not return) when it does not fit.
bool arg_int32(lua_State* L, int index, int& out) {
    const std::int64_t v = arg_int(L, index);
    if (v < INT_MIN || v > INT_MAX) {
        g_api->error(L, "arg #%d does not fit into a 32-bit integer", index);
        return false;
    }
    out = static_cast<int>(v);
    return true;
}

int eeex_select_from_tables(lua_State* L) {
    const int top = g_api->gettop(L);
    if (top % 3 != 0) {
        g_api->error(L, "Expected number of args to be a multiple of 3 (got %d)", top);
        return 0;
    }
    int total = 0;
    for (int i = 1; i <= top; i += 3) {
        const int length_index = i + 1;
        const int table_index = i + 2;
        if (g_api->type(L, i) != kTypeNumber) {
            g_api->error(L, "Expected number (nStart) at arg %d", i);
            return 0;
        }
        if (g_api->type(L, table_index) != kTypeTable) {
            g_api->error(L, "Expected table at arg %d", table_index);
            return 0;
        }
        int start = 0;
        int length = 0;
        if (!arg_int32(L, i, start) || !arg_int32(L, length_index, length)) return 0;
        if (length < -1) {
            g_api->error(L, "arg #%d (nLength) must be -1 or larger", length_index);
            return 0;
        }
        // 64-bit counter so `start + length` and `++index` cannot overflow int.
        for (std::int64_t k = 0; length == -1 || k < length; ++k) {
            const std::int64_t index = static_cast<std::int64_t>(start) + k;
            if (index > INT_MAX) {
                g_api->error(L, "EEex_SelectFromTables: index out of range at arg %d", table_index);
                return 0;
            }
            if (g_api->checkstack(L, 1) == 0 || total == INT_MAX) {
                g_api->error(L, "EEex_SelectFromTables: too many values to return (%d so far)",
                             total);
                return 0;
            }
            g_api->rawgeti(L, table_index, static_cast<int>(index));
            if (length == -1 && g_api->type(L, -1) == 0 /* LUA_TNIL */) {
                g_api->settop(L, -2);  // drop the nil that ends the run
                break;
            }
            ++total;
        }
    }
    return total;
}

// ---- EEex_Print(text) -------------------------------------------------------------------------
//
// Writes `text` to the diagnostic log. Upstream writes to the loader's console on Windows; here
// the destination is Android's log (tag "EEex", priority INFO). Echoing into the game's message
// area is NOT done: the engine's Infinity_DisplayString has no null check on the world screen and
// no type check on its argument, so a call before the world exists would crash (ADR-0011 fact 8).
// A non-string, non-number argument raises an error where upstream would pass a null pointer on.

PrintSink g_sink = nullptr;

void default_sink(const char* text) {
#if defined(__ANDROID__)
    __android_log_write(ANDROID_LOG_INFO, "EEex", text);
#else
    (void)text;  // host builds: nothing to write to unless a test installs a sink
#endif
}

int eeex_print(lua_State* L) {
    const char* text = g_api->tolstring(L, 1, nullptr);  // numbers are converted, as lua_tostring
    if (text == nullptr) {
        g_api->error(L, "bad argument #1 to EEex_Print (string expected)");
        return 0;
    }
    (g_sink != nullptr ? g_sink : &default_sink)(text);
    return 0;
}

struct Native {
    const char* name;  ///< global Lua name: part of the public contract (api/eeex_api.json)
    CFunction function;
};

// Names must match api/eeex_api.json exactly; tools/check_api.py's `implemented` status and
// tests/test_lua_natives.cpp keep the two in step.
constexpr Native kNatives[] = {
    {"EEex_Utility_GetMicroseconds", &eeex_utility_get_microseconds},
    // Same clock under upstream's second name; the origin differs slightly (ADR-0011 decision 5).
    {"EEex_GetMicroseconds", &eeex_utility_get_microseconds},
    {"EEex_BAnd", &eeex_band},
    {"EEex_BOr", &eeex_bor},
    {"EEex_BNot", &eeex_bnot},
    {"EEex_LShift", &eeex_lshift},
    {"EEex_RShift", &eeex_rshift},
    {"EEex_ToDecStr", &eeex_to_dec_str},
    {"EEex_SelectFromTables", &eeex_select_from_tables},
    {"EEex_Print", &eeex_print},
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

void set_print_sink(PrintSink sink) noexcept {
    g_sink = sink;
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
