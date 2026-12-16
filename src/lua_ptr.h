// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// lua_ptr.h - how a native pointer travels through a Lua number and comes back unchanged.
// Pure functions and one small table: no Lua, no engine, no heap. The exact rules are pinned down
// by host tests with explicit expected values (tests/test_lua_ptr.cpp).
//
// THE PROBLEM (a reverse-engineering lesson worth keeping)
//   Lua 5.2 has one number type, the IEEE-754 double. A double stores 53 significant bits, so only
//   integers below 2^53 survive a trip through Lua. A 64-bit Android process stores heap addresses
//   with a TAG in the top byte (Android 11+, "tagged pointers": the kernel ignores that byte on
//   access, the heap allocator checks it when memory is freed). The engine's own Lua state was
//   logged as 0xb40000755b9b9e00 (ADR-0007): the tag is 0xb4 and the real address is the low 47
//   bits. That value is above 2^63, so it cannot be stored in a double exactly.
//
//   Upstream's EEex (a Windows program) never had this problem: its pointers are below 2^47.
//   Mods use the pointer natives like this and expect it to work:
//
//       local p = EEex_Malloc(16)       -- a pointer
//       EEex_WritePtr(a, EEex_ReadPtr(a))  -- must leave memory byte-for-byte unchanged
//       EEex_Free(p)                    -- the allocator aborts the app on a wrong tag
//
//   Simply dropping the tag breaks the second and third lines, so the tag must survive.
//
// THE DESIGN (maintainer decision, ADR-0012)
//   A pointer is VA (low 48 bits) + TAG (top byte). The 8 bits between them (bits 48-55) are zero
//   in every user-space pointer we have seen. We re-use bits 48-52 as a small INDEX into a table
//   of the tag values met so far:
//
//       lua number  = index * 2^48 + VA          (always below 2^53: exact in a double)
//       index 0     = "no tag": the number is the plain address, exactly as upstream
//       index 1..31 = the tag stored in slot `index` of the TagTable
//
//   The tag values are LEARNED at run time from real heap allocations (never from data read out of
//   memory) and never hard-coded (they are implementation dependent: the platform documentation
//   names no constant, and under MTE they are random 4-bit values). Arithmetic that stays inside
//   the VA bits
//   (`p + 8`) keeps working because the index lives above them.
//
//   If a pointer cannot be encoded (bits 48-55 not zero, or more than 31 distinct tags) the
//   encoder reports it and the native raises a Lua error instead of returning a corrupt number.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "lua_arith.h"

namespace eeex::ptr {

/// Number of low bits that hold the virtual address.
inline constexpr unsigned kVaBits = 48;
/// Mask of the virtual-address bits.
inline constexpr std::uint64_t kVaMask = (std::uint64_t{1} << kVaBits) - 1;
/// Highest index that fits below 2^53 (5 bits above the address: 31 * 2^48 + VA < 2^53).
inline constexpr unsigned kMaxIndex = 31;
/// Addresses below this are refused as "null or nearly null" (page 0 is never mapped).
inline constexpr std::uint64_t kMinAddress = 4096;

/// The tag value of a pointer (its top byte).
[[nodiscard]] constexpr std::uint8_t tag_of(std::uint64_t address) noexcept {
    return static_cast<std::uint8_t>(address >> 56);
}

/// True when the 8 bits between the address and the tag are zero, i.e. the pointer can be
/// represented by this codec.
[[nodiscard]] constexpr bool is_encodable(std::uint64_t address) noexcept {
    return ((address >> kVaBits) & 0xFFU) == 0;
}

/// True for a 64-bit value that looks like a tagged heap pointer: a non-zero tag, empty middle
/// byte and an address that is not in page 0. Used for values READ from memory, which may be
/// pointers or plain integers: only the former are encoded, so plain integers keep upstream's
/// results.
[[nodiscard]] constexpr bool looks_like_tagged_pointer(std::uint64_t value) noexcept {
    return tag_of(value) != 0 && is_encodable(value) && (value & kVaMask) >= kMinAddress;
}

/// The tag values met so far. Slot i (1..31) holds the tag of index i; index 0 is "no tag" and
/// needs no slot. Lock-free: a slot is claimed with a compare-and-swap, so concurrent callers
/// agree on the index of a tag. Slots are never freed (a process meets few distinct tags).
class TagTable {
public:
    /// Finds or assigns the index of `tag`; false when all 31 slots hold other tags.
    /// Tag 0 always has index 0.
    [[nodiscard]] bool intern(std::uint8_t tag, unsigned& index) noexcept {
        if (tag == 0) {
            index = 0;
            return true;
        }
        const std::uint16_t wanted = static_cast<std::uint16_t>(kUsed | tag);
        for (unsigned i = 1; i <= kMaxIndex; ++i) {
            std::uint16_t seen = slots_[i].load(std::memory_order_acquire);
            if (seen == 0) {
                // Empty: try to claim it. On failure `seen` holds what another thread stored.
                if (slots_[i].compare_exchange_strong(seen, wanted, std::memory_order_acq_rel)) {
                    index = i;
                    return true;
                }
            }
            if (seen == wanted) {
                index = i;
                return true;
            }
        }
        return false;
    }

    /// The index of `tag` if it was learned before; never learns (so data cannot fill the table).
    [[nodiscard]] bool find(std::uint8_t tag, unsigned& index) const noexcept {
        if (tag == 0) {
            index = 0;
            return true;
        }
        const std::uint16_t wanted = static_cast<std::uint16_t>(kUsed | tag);
        for (unsigned i = 1; i <= kMaxIndex; ++i) {
            if (slots_[i].load(std::memory_order_acquire) == wanted) {
                index = i;
                return true;
            }
        }
        return false;
    }

    /// The tag stored in slot `index` (1..31); false when the slot is empty or out of range.
    [[nodiscard]] bool lookup(unsigned index, std::uint8_t& tag) const noexcept {
        if (index == 0 || index > kMaxIndex) return false;
        const std::uint16_t seen = slots_[index].load(std::memory_order_acquire);
        if (seen == 0) return false;
        tag = static_cast<std::uint8_t>(seen & 0xFFU);
        return true;
    }

    /// Number of tags learned so far (for logs and tests).
    [[nodiscard]] std::size_t size() const noexcept {
        std::size_t n = 0;
        for (unsigned i = 1; i <= kMaxIndex; ++i) {
            if (slots_[i].load(std::memory_order_acquire) != 0) ++n;
        }
        return n;
    }

private:
    // 0 = empty; otherwise kUsed | tag. The marker lets tag value 0x00 never collide with "empty"
    // (tag 0 is not stored anyway, but the marker keeps the invariant obvious).
    static constexpr std::uint16_t kUsed = 0x100;
    std::atomic<std::uint16_t> slots_[kMaxIndex + 1] = {};
};

/// Address -> Lua number. False when the pointer cannot be represented exactly (see file header).
[[nodiscard]] inline bool encode(TagTable& table, std::uint64_t address, double& out) noexcept {
    if (!is_encodable(address)) return false;
    unsigned index = 0;
    if (!table.intern(tag_of(address), index)) return false;
    out = static_cast<double>((static_cast<std::uint64_t>(index) << kVaBits) | (address & kVaMask));
    return true;
}

/// Address -> Lua number for an address whose tag was ALREADY learned; never learns a tag. False
/// when the tag is unknown or the address is not encodable.
[[nodiscard]] inline bool encode_known(const TagTable& table, std::uint64_t address,
                                       double& out) noexcept {
    unsigned index = 0;
    if (!is_encodable(address) || !table.find(tag_of(address), index)) return false;
    out = static_cast<double>((static_cast<std::uint64_t>(index) << kVaBits) | (address & kVaMask));
    return true;
}

/// A 64-bit value read from memory -> Lua number. The value may be a pointer or any integer
/// (flags, packed fields, a double's bit pattern), so tags are NEVER learned from it: learning
/// from data would let a mod that scans engine structures fill the 31 slots with garbage and lock
/// real heap pointers out. Tags are learned only from real allocations (EEex_Malloc,
/// EEex_WriteStringAuto) and from the measured seed taken when the natives are registered. A
/// value whose top byte is a learned heap tag (and that is otherwise pointer-shaped) is encoded;
/// every other value is the integer rounded to a double, exactly as upstream returns it.
[[nodiscard]] inline double encode_value(const TagTable& table, std::uint64_t value) noexcept {
    double out = 0;
    if (looks_like_tagged_pointer(value) && encode_known(table, value, out)) return out;
    return arith::to_number(arith::as_signed(value));
}

/// Lua number -> address, for an argument that must be a pointer. Strict: the index must be 0 or
/// a known slot. False for anything else (a number that did not come from this codec).
[[nodiscard]] inline bool decode_address(const TagTable& table, double number,
                                         std::uint64_t& out) noexcept {
    const std::uint64_t raw = arith::as_unsigned(arith::to_int64(number));
    const std::uint64_t index = raw >> kVaBits;
    if (index == 0) {
        out = raw;
        return true;
    }
    std::uint8_t tag = 0;
    if (index > kMaxIndex || !table.lookup(static_cast<unsigned>(index), tag)) return false;
    out = (static_cast<std::uint64_t>(tag) << 56) | (raw & kVaMask);
    return true;
}

/// Lua number -> 64-bit value to store in memory. Lenient: a number whose index is a known slot
/// becomes the tagged pointer; every other number is stored as upstream would (truncated to a
/// 64-bit integer by arith::to_int64).
[[nodiscard]] inline std::uint64_t decode_value(const TagTable& table, double number) noexcept {
    std::uint64_t address = 0;
    const std::uint64_t raw = arith::as_unsigned(arith::to_int64(number));
    if (raw >> kVaBits != 0 && decode_address(table, number, address)) return address;
    return raw;
}

}  // namespace eeex::ptr
