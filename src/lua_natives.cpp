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
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <limits>

#if defined(__ANDROID__)
#include <android/log.h>
#endif

#include "lua_arith.h"
#include "lua_ptr.h"
#include "lua_userdata.h"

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

// ---- Memory natives (EEex_Malloc, Free, Memcpy, Memset, Read*, Write*, ReadString, ...) --------
//
// These give a Lua script raw access to the process's memory, which is what upstream's EEex Lua
// code is built on (ADR-0012). Three rules shape the code:
//
//   1. POINTERS ARE LUA NUMBERS. lua_ptr.h explains how a tagged 64-bit address becomes a double
//      without losing its tag. Every address argument is decoded with `arg_address`, every
//      pointer result is produced with `push_pointer`.
//   2. UPSTREAM'S VALUE CHECKS ARE KEPT. A value argument is range-checked against its C type:
//      `EEex_Write8(p, 200)` is an error (int8 holds -128..127), `EEex_WriteU8(p, 256)` too. The
//      text of the message is upstream's, because a mod may show or match it. 64-bit unsigned
//      types and `size_t` are not range-checked: a negative number wraps to a huge unsigned one.
//   3. NO PAGE PROBING. A bad non-null address faults exactly as it does upstream (a Lua `pcall`
//      cannot catch a SIGSEGV). Probing every access would slow hot paths that mods call
//      thousands of times per frame. What IS refused with a Lua error, because it cannot work:
//      a number that is not a pointer this module produced, an address in page 0, and a size
//      above 2^47 for Memcpy/Memset.
//
// Loads and stores go through memcpy with a constant size, which the compiler turns into one
// load or store instruction and which is legal for unaligned or differently typed memory (a plain
// pointer cast would be undefined behaviour in C++).

ptr::TagTable g_tags;

/// Largest block size accepted by Memcpy/Memset/WriteLString: 2^47, half of a 48-bit address
/// space. (Compared as 64-bit so the check also compiles, and is simply never true, on 32-bit.)
constexpr std::uint64_t kMaxBlock = ptr::kVaMask >> 1;

/// Raises "arg #N (value) too small/large (min|max: bound)": upstream's message format.
void bounds_error(lua_State* L, int index, std::int64_t value, const char* what, std::int64_t bound,
                  const char* bound_name) {
    char v[24];
    char b[24];
    arith::to_decimal(value, v);
    arith::to_decimal(bound, b);
    g_api->error(L, "arg #%d (%s) too %s (%s: %s)", index, v, what, bound_name, b);
}

/// Reads argument `index` as integer type T and checks it fits, like upstream's bounds check.
/// Returns false only after raising a Lua error (which does not return).
template <typename T>
bool arg_bounded(lua_State* L, int index, T& out) {
    const std::int64_t value = arg_int(L, index);
    if constexpr (sizeof(T) < sizeof(std::int64_t)) {
        constexpr std::int64_t kMin = static_cast<std::int64_t>(std::numeric_limits<T>::lowest());
        constexpr std::int64_t kMax = static_cast<std::int64_t>(std::numeric_limits<T>::max());
        if (value < kMin) {
            bounds_error(L, index, value, "small", kMin, "min");
            return false;
        }
        if (value > kMax) {
            bounds_error(L, index, value, "large", kMax, "max");
            return false;
        }
    }
    // 64-bit types: signed ones accept every int64; unsigned ones wrap (negative -> huge).
    out = static_cast<T>(value);
    return true;
}

/// Reads argument `index` as a pointer. `allow_null` lets Free(0) through, as free(NULL) is legal.
bool arg_address(lua_State* L, int index, void*& out, bool allow_null = false) {
    std::uint64_t address = 0;
    const double number = g_api->tonumberx(L, index, nullptr);
    if (allow_null && number == 0) {
        out = nullptr;
        return true;
    }
    if (!ptr::decode_address(g_tags, number, address)) {
        g_api->error(
            L, "arg #%d is not a pointer (it was not returned by an EEex pointer function)", index);
        return false;
    }
    if ((address & ptr::kVaMask) < ptr::kMinAddress || address > UINTPTR_MAX) {
        g_api->error(L, "arg #%d is a null or invalid address", index);
        return false;
    }
    out = reinterpret_cast<void*>(static_cast<std::uintptr_t>(address));
    return true;
}

/// Pushes a pointer result; raises an error (after freeing `owned`, if any) when the codec cannot
/// represent it. Returns false after raising.
bool push_pointer(lua_State* L, void* pointer, bool owned) {
    double number = 0;
    const std::uint64_t address = reinterpret_cast<std::uintptr_t>(pointer);
    if (!ptr::encode(g_tags, address, number)) {
        if (owned) std::free(pointer);
        g_api->error(L, "this pointer cannot be represented as a Lua number (tag table full)");
        return false;
    }
    g_api->pushnumber(L, number);
    return true;
}

/// Reads a sizeof(T) value at address argument 1 and pushes it as a number (sign or zero
/// extended by the type T, then rounded to a double like any Lua 5.2 number).
template <typename T>
int read_integer(lua_State* L) {
    void* p = nullptr;
    if (!arg_address(L, 1, p)) return 0;
    T value;
    std::memcpy(&value, p, sizeof value);
    push_int(L, static_cast<std::int64_t>(value));
    return 1;
}

/// Reads a 64-bit value; pointer-shaped values keep their tag (lua_ptr.h), plain integers give
/// upstream's result. (Upstream's unsigned 64-bit read also returns the SIGNED value: it goes
/// through lua_pushinteger, so EEex_ReadU64 and EEex_Read64 agree: ADR-0012.)
int read_u64_or_pointer(lua_State* L) {
    void* p = nullptr;
    if (!arg_address(L, 1, p)) return 0;
    std::uint64_t value;
    std::memcpy(&value, p, sizeof value);
    g_api->pushnumber(L, ptr::encode_value(g_tags, value));  // read-only: never learns a tag
    return 1;
}

/// Writes argument 2, range-checked as T, at address argument 1.
template <typename T>
int write_integer(lua_State* L) {
    void* p = nullptr;
    T value;
    if (!arg_address(L, 1, p) || !arg_bounded<T>(L, 2, value)) return 0;
    std::memcpy(p, &value, sizeof value);
    return 0;
}

int eeex_read8(lua_State* L) {
    return read_integer<std::int8_t>(L);
}
int eeex_read16(lua_State* L) {
    return read_integer<std::int16_t>(L);
}
int eeex_read32(lua_State* L) {
    return read_integer<std::int32_t>(L);
}
int eeex_read_u8(lua_State* L) {
    return read_integer<std::uint8_t>(L);
}
int eeex_read_u16(lua_State* L) {
    return read_integer<std::uint16_t>(L);
}
int eeex_read_u32(lua_State* L) {
    return read_integer<std::uint32_t>(L);
}
int eeex_write8(lua_State* L) {
    return write_integer<std::int8_t>(L);
}
int eeex_write32(lua_State* L) {
    return write_integer<std::int32_t>(L);
}
int eeex_write_u8(lua_State* L) {
    return write_integer<std::uint8_t>(L);
}
int eeex_write_u16(lua_State* L) {
    return write_integer<std::uint16_t>(L);
}
int eeex_write_u32(lua_State* L) {
    return write_integer<std::uint32_t>(L);
}

/// EEex_WritePtr(address, value): stores a 64-bit value; a number that is a pointer of this
/// module becomes the tagged address again, any other number is stored as an integer.
int eeex_write_ptr(lua_State* L) {
    void* p = nullptr;
    if (!arg_address(L, 1, p)) return 0;
    const std::uint64_t value = ptr::decode_value(g_tags, g_api->tonumberx(L, 2, nullptr));
    std::memcpy(p, &value, sizeof value);
    return 0;
}

/// EEex_ReadString(address): the NUL-terminated string at `address` (bytes copied into Lua).
int eeex_read_string(lua_State* L) {
    void* p = nullptr;
    if (!arg_address(L, 1, p)) return 0;
    g_api->pushstring(L, static_cast<const char*>(p));
    return 1;
}

/// The string argument `index` (a number is converted, as lua_tostring does); error otherwise.
bool arg_string(lua_State* L, int index, const char*& out) {
    out = g_api->tolstring(L, index, nullptr);
    if (out == nullptr) {
        g_api->error(L, "bad argument #%d (string expected)", index);
        return false;
    }
    return true;
}

/// EEex_WriteString(address, text): copies text and its terminating NUL.
int eeex_write_string(lua_State* L) {
    void* p = nullptr;
    const char* text = nullptr;
    if (!arg_address(L, 1, p) || !arg_string(L, 2, text)) return 0;
    std::memcpy(p, text, std::strlen(text) + 1);
    return 0;
}

/// EEex_WriteLString(address, text, limit): writes exactly `limit` bytes: the text up to its
/// first NUL or `limit`, then NUL padding up to `limit`. (No terminator is added when the text is
/// at least `limit` long, as upstream.)
int eeex_write_lstring(lua_State* L) {
    void* p = nullptr;
    const char* text = nullptr;
    std::size_t limit = 0;
    if (!arg_address(L, 1, p) || !arg_string(L, 2, text) ||
        !arg_bounded<std::size_t>(L, 3, limit)) {
        return 0;
    }
    if (static_cast<std::uint64_t>(limit) > kMaxBlock) {
        g_api->error(L, "arg #3 is too large");
        return 0;
    }
    char* dst = static_cast<char*>(p);
    std::size_t length = 0;
    while (length < limit && text[length] != '\0') ++length;
    std::memcpy(dst, text, length);
    std::memset(dst + length, 0, limit - length);
    return 0;
}

/// EEex_WriteStringAuto(text): copies the text and a NUL into a new malloc block, returns its
/// pointer (the caller frees it with EEex_Free).
int eeex_write_string_auto(lua_State* L) {
    const char* text = nullptr;
    if (!arg_string(L, 1, text)) return 0;
    const std::size_t size = std::strlen(text) + 1;
    void* block = std::malloc(size);
    if (block == nullptr) {
        g_api->error(L, "out of memory (%d bytes)", static_cast<int>(size));
        return 0;
    }
    std::memcpy(block, text, size);
    return push_pointer(L, block, true) ? 1 : 0;
}

/// EEex_Malloc(size): a new block from the process allocator (the one the engine's own code
/// imports: libc's malloc, ADR-0012). Pushes 0 when the allocation fails, as upstream does.
int eeex_malloc(lua_State* L) {
    std::size_t size = 0;
    if (!arg_bounded<std::size_t>(L, 1, size)) return 0;
    void* block = std::malloc(size);
    if (block == nullptr) {
        g_api->pushnumber(L, 0);
        return 1;
    }
    return push_pointer(L, block, true) ? 1 : 0;
}

/// EEex_Free(pointer): releases a block of the process allocator. Free(0) does nothing.
int eeex_free(lua_State* L) {
    void* p = nullptr;
    if (!arg_address(L, 1, p, true)) return 0;
    std::free(p);
    return 0;
}

/// A size is refused above 2^47 bytes (more than a process can map), before it can fault.
bool arg_block_size(lua_State* L, int index, std::size_t& size) {
    if (!arg_bounded<std::size_t>(L, index, size)) return false;
    if (static_cast<std::uint64_t>(size) > kMaxBlock) {
        g_api->error(L, "arg #%d is too large for a memory block", index);
        return false;
    }
    return true;
}

/// EEex_Memcpy(destination, source, size): the blocks must not overlap (as C's memcpy).
int eeex_memcpy(lua_State* L) {
    void* dst = nullptr;
    void* src = nullptr;
    std::size_t size = 0;
    if (!arg_address(L, 1, dst) || !arg_address(L, 2, src) || !arg_block_size(L, 3, size)) return 0;
    std::memcpy(dst, src, size);
    return 0;
}

/// EEex_Memset(destination, byte, size): `byte` must fit an int; only its low 8 bits are used.
int eeex_memset(lua_State* L) {
    void* dst = nullptr;
    int value = 0;
    std::size_t size = 0;
    if (!arg_address(L, 1, dst) || !arg_bounded<int>(L, 2, value) || !arg_block_size(L, 3, size)) {
        return 0;
    }
    std::memset(dst, value, size);
    return 0;
}

/// Teaches the codec the tags that real heap pointers of this process carry, by MEASUREMENT: the
/// tag of the Lua state itself (an engine heap block) and of one fresh allocation. Without this a
/// pointer read from engine memory before the first EEex_Malloc would not be recognised (reads
/// never learn tags, see lua_ptr.h). A failed lookup is harmless: the first Malloc teaches it.
void seed_pointer_tags(const lua_State* L) {
    double ignored = 0;
    (void)ptr::encode(g_tags, reinterpret_cast<std::uintptr_t>(L), ignored);
    void* probe = std::malloc(1);
    if (probe != nullptr) {
        (void)ptr::encode(g_tags, reinterpret_cast<std::uintptr_t>(probe), ignored);
        std::free(probe);
    }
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
    // Memory natives (ADR-0012).
    {"EEex_Malloc", &eeex_malloc},
    {"EEex_Free", &eeex_free},
    {"EEex_Memcpy", &eeex_memcpy},
    {"EEex_Memset", &eeex_memset},
    {"EEex_Read8", &eeex_read8},
    {"EEex_Read16", &eeex_read16},
    {"EEex_Read32", &eeex_read32},
    {"EEex_Read64", &read_u64_or_pointer},
    {"EEex_ReadU8", &eeex_read_u8},
    {"EEex_ReadU16", &eeex_read_u16},
    {"EEex_ReadU32", &eeex_read_u32},
    {"EEex_ReadU64", &read_u64_or_pointer},
    {"EEex_ReadPtr", &read_u64_or_pointer},
    {"EEex_ReadString", &eeex_read_string},
    {"EEex_Write8", &eeex_write8},
    {"EEex_Write32", &eeex_write32},
    {"EEex_WriteU8", &eeex_write_u8},
    {"EEex_WriteU16", &eeex_write_u16},
    {"EEex_WriteU32", &eeex_write_u32},
    {"EEex_WritePtr", &eeex_write_ptr},
    {"EEex_WriteString", &eeex_write_string},
    {"EEex_WriteLString", &eeex_write_lstring},
    {"EEex_WriteStringAuto", &eeex_write_string_auto},
    // Typed userdata (ADR-0014). Both work on any ABI; the types themselves are registered
    // separately (lua_userdata.h) and only where their layout is established.
    {"EEex_PtrToUD", &userdata::ptr_to_ud},
    {"EEex_UDToPtr", &userdata::ud_to_ptr},
    {"EEex_NewUD", &userdata::new_ud},
    {"EEex_CastUD", &userdata::cast_ud},
    {"EEex_FreeUD", &userdata::free_ud},
    {"EEex_LightUDToPtr", &userdata::light_ud_to_ptr},
    {"EEex_SetUDGCFunc", &userdata::set_udgc_func},
};
constexpr std::size_t kNativeCount = sizeof kNatives / sizeof kNatives[0];

/// Runs INSIDE lua_pcallk, so a Lua error (for example out of memory) cannot escape.
int register_all(lua_State* L) {
    for (const Native& native : kNatives) {
        g_api->pushcclosure(L, native.function, 0);
        g_api->setglobal(L, native.name);  // pops the function
        ++g_registered;
    }
    // `EEex_PointerSize`: a constant, not a function (upstream's loader publishes it the same
    // way, ADR-0017 fact 1). Derived from the compiler, never a literal 8.
    g_api->pushnumber(L, static_cast<double>(sizeof(void*)));
    g_api->setglobal(L, "EEex_PointerSize");
    return 0;  // no results
}

}  // namespace

std::size_t native_count() noexcept {
    return kNativeCount;
}

const char* native_name(std::size_t index) noexcept {
    return index < kNativeCount ? kNatives[index].name : nullptr;
}

bool pointer_to_number(const void* p, double& out) noexcept {
    return ptr::encode(g_tags, reinterpret_cast<std::uintptr_t>(p), out);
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
    seed_pointer_tags(L);
    g_api = &api;
    userdata::bind(api, g_tags);  // the userdata natives share this module's pointer codec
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
