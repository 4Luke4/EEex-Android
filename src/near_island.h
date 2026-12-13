// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// near_island.h - make a replacement function reachable by a 4-byte AArch64 branch.
//
// THE PROBLEM (observed on a device, EEex-Android ADR-0004 fact 1)
//   The loader's AArch64 backend patches a hooked function's entry in one of two ways: a 4-byte
//   `b <replacement>` (reach: +-128 MiB) or a 16-byte `ldr x16,#8; br x16; .quad <replacement>`.
//   Some engine functions we must hook are shorter than 16 bytes (CChitin::IsTouchUI is 8,
//   onNativeMouse is 12), so only the 4-byte form is possible - and whether our own library
//   (libEEex.so) happens to be within 128 MiB of the engine library depends on where Android's
//   address-space randomisation places it. The hook worked on one launch and was refused on the
//   next.
//
// THE FIX
//   Put a 16-byte "veneer" (the absolute jump above) in a small anonymous page that WE place within
//   reach of the target, and give the loader the veneer's address as the replacement. The loader
//   then always finds a replacement in reach and uses the 4-byte branch; the veneer forwards to the
//   real replacement wherever it lives.
//
// WHY A SEPARATE FILE
//   Choosing where the page may go is pure arithmetic on the process's memory map, so it is
//   unit-tested on the build machine (tests/test_near_island.cpp).
#pragma once

#include <cstddef>
#include <cstdint>

namespace eeex::island {

/// One mapped address range [start, end) of the process.
struct Range {
    std::uintptr_t start;
    std::uintptr_t end;
};

/// How far from the target an island may be: well inside the +-128 MiB reach of an AArch64 `b`,
/// leaving room for the page itself and for rounding.
inline constexpr std::uintptr_t kMaxDistance = 0x7000000;  // 112 MiB

/// Parse the text of /proc/self/maps ("start-end perms offset dev inode path", hexadecimal) into
/// `out`. Returns the number of ranges written (at most `capacity`); lines that do not parse are
/// skipped.
std::size_t parse_maps(const char* text, std::size_t length, Range* out,
                       std::size_t capacity) noexcept;

/// Pick a page-aligned address for one new page of `page_size` bytes that does not overlap any of
/// the `count` ranges (which must be sorted by start and non-overlapping, as /proc/self/maps lists
/// them) and lies within kMaxDistance of `target`, as close to it as possible. Returns false if
/// there is none.
bool pick_address(const Range* ranges, std::size_t count, std::uintptr_t target,
                  std::size_t page_size, std::uintptr_t* out) noexcept;

/// Encode the 16-byte veneer `ldr x16, #8; br x16; .quad replacement` into `words` (little-endian
/// 32-bit words: two instructions, then the 64-bit address as two words).
void encode_veneer(std::uintptr_t replacement, std::uint32_t words[4]) noexcept;

/// Create a veneer for `replacement` within reach of `target` and return its address, or nullptr
/// (nothing changed) if no page could be placed or protected. AArch64 only; elsewhere always
/// nullptr. The page is never freed: it is referenced by the patched engine code for the rest of
/// the process's life.
void* create_veneer_near(const void* target, const void* replacement) noexcept;

}  // namespace eeex::island
