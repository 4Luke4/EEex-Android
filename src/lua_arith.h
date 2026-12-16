// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_arith.h - the integer arithmetic behind EEex_BAnd, EEex_BOr, EEex_BNot, EEex_LShift,
// EEex_RShift and EEex_ToDecimalString. Pure functions: no Lua, no engine, no heap, so the exact
// results are pinned down by host tests with explicit expected values (tests/test_lua_natives.cpp).
//
// WHY THIS FILE EXISTS (a reverse-engineering lesson worth keeping)
//   Lua 5.2 numbers are doubles. Upstream's natives turn a Lua number into a 64-bit integer with
//   the C cast `(lua_Integer)double`, then operate on it as an unsigned 64-bit value. In C that
//   cast is *undefined* when the double does not fit (NaN, infinities, |x| >= 2^63), and a shift by
//   64 or more is undefined as well. "Undefined" means each CPU does its own thing:
//
//     * x86-64 `cvttsd2si`  returns 0x8000000000000000 ("integer indefinite") for any such input;
//     * AArch64 `fcvtzs`    saturates (and maps NaN to 0).
//
//   Upstream's results were produced on x86-64 Windows, and mods were written against them. If we
//   simply wrote the same cast, the result on a phone would silently differ from the result on a
//   PC. We therefore spell the x86-64 rule out in code, so the behaviour is identical on every CPU
//   (and no undefined behaviour is left). Evidence for the rule: ADR-0011 (compiled upstream
//   oracle, tools/lua/diff_natives.sh).
#pragma once

#include <cstddef>
#include <cstdint>

namespace eeex::arith {

/// The value x86-64 produces for a double that does not fit into 64 bits: INT64_MIN.
inline constexpr std::int64_t kIndefinite = INT64_MIN;

/// double -> int64 with the x86-64 semantics: truncate toward zero; NaN, infinities and anything
/// outside [-2^63, 2^63) give kIndefinite.
[[nodiscard]] constexpr std::int64_t to_int64(double value) noexcept {
    // 2^63 is exactly representable as a double; every double below it truncates safely.
    constexpr double kTwo63 = 9223372036854775808.0;
    if (!(value >= -kTwo63 && value < kTwo63)) return kIndefinite;  // also true for NaN
    return static_cast<std::int64_t>(value);
}

/// int64 -> double, the conversion lua_pushinteger performs in a 5.2 build (values beyond 2^53
/// are rounded to the nearest double; nothing can be done about that, Lua 5.2 has no integers).
[[nodiscard]] constexpr double to_number(std::int64_t value) noexcept {
    return static_cast<double>(value);
}

[[nodiscard]] constexpr std::uint64_t as_unsigned(std::int64_t v) noexcept {
    return static_cast<std::uint64_t>(v);
}
[[nodiscard]] constexpr std::int64_t as_signed(std::uint64_t v) noexcept {
    // Two's complement wrap, which is what the engine's lua_pushinteger sees (C++20 defines it).
    return static_cast<std::int64_t>(v);
}

[[nodiscard]] constexpr std::int64_t band(std::int64_t a, std::int64_t b) noexcept {
    return as_signed(as_unsigned(a) & as_unsigned(b));
}
[[nodiscard]] constexpr std::int64_t bor(std::int64_t a, std::int64_t b) noexcept {
    return as_signed(as_unsigned(a) | as_unsigned(b));
}
[[nodiscard]] constexpr std::int64_t bnot(std::int64_t a) noexcept {
    return as_signed(~as_unsigned(a));
}
/// Shift counts use only their low 6 bits (count mod 64), as the x86-64 `shl`/`shr` instructions
/// do. A negative count is first reinterpreted as an unsigned 64-bit number, so -1 shifts by 63.
[[nodiscard]] constexpr std::int64_t lshift(std::int64_t a, std::int64_t count) noexcept {
    return as_signed(as_unsigned(a) << (as_unsigned(count) & 63U));
}
/// Logical (zero-filling) right shift: the operand is treated as unsigned.
[[nodiscard]] constexpr std::int64_t rshift(std::int64_t a, std::int64_t count) noexcept {
    return as_signed(as_unsigned(a) >> (as_unsigned(count) & 63U));
}

/// Writes `value` in decimal (leading '-' when negative) to `out`, NUL-terminated; returns the
/// length without the NUL. `out` must hold at least 21 bytes ("-9223372036854775808" + NUL).
inline std::size_t to_decimal(std::int64_t value, char* out) noexcept {
    char reversed[20];
    std::size_t n = 0;
    // Work on the magnitude as unsigned so INT64_MIN does not overflow when negated.
    std::uint64_t magnitude = value < 0 ? 0 - as_unsigned(value) : as_unsigned(value);
    do {
        reversed[n++] = static_cast<char>('0' + magnitude % 10U);
        magnitude /= 10U;
    } while (magnitude != 0);
    std::size_t len = 0;
    if (value < 0) out[len++] = '-';
    while (n != 0) out[len++] = reversed[--n];
    out[len] = '\0';
    return len;
}

}  // namespace eeex::arith
