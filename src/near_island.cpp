// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// near_island.cpp - see near_island.h.
#include "near_island.h"

namespace eeex::island {

namespace {

int hex_digit(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/// Parse hexadecimal digits at `text[pos...]`; advances `pos`. False if there is no digit.
bool parse_hex(const char* text, std::size_t length, std::size_t& pos,
               std::uintptr_t* out) noexcept {
    std::uintptr_t value = 0;
    bool any = false;
    while (pos < length && hex_digit(text[pos]) >= 0) {
        value = (value << 4) | static_cast<std::uintptr_t>(hex_digit(text[pos]));
        ++pos;
        any = true;
    }
    *out = value;
    return any;
}

}  // namespace

std::size_t parse_maps(const char* text, std::size_t length, Range* out,
                       std::size_t capacity) noexcept {
    std::size_t count = 0;
    std::size_t pos = 0;
    while (pos < length && count < capacity) {
        Range range{};
        if (parse_hex(text, length, pos, &range.start) && pos < length && text[pos] == '-') {
            ++pos;
            if (parse_hex(text, length, pos, &range.end) && range.end > range.start)
                out[count++] = range;
        }
        while (pos < length && text[pos] != '\n') ++pos;  // skip the rest of the line
        ++pos;
    }
    return count;
}

bool pick_address(const Range* ranges, std::size_t count, std::uintptr_t target,
                  std::size_t page_size, std::uintptr_t* out) noexcept {
    if (page_size == 0 || (page_size & (page_size - 1)) != 0)
        return false;  // must be a power of two
    const std::uintptr_t lowest = target > kMaxDistance ? target - kMaxDistance : 0;
    const std::uintptr_t highest = target + kMaxDistance;
    bool found = false;
    std::uintptr_t best = 0;
    std::uintptr_t best_distance = 0;
    // The free gaps are [previous end, next start), plus everything before the first and after the
    // last range.
    std::uintptr_t gap_start = 0;
    for (std::size_t i = 0; i <= count; ++i) {
        const std::uintptr_t gap_end =
            i < count ? ranges[i].start : ~static_cast<std::uintptr_t>(0);
        // Candidate window: the gap clipped to [lowest, highest], page aligned, room for one page.
        std::uintptr_t lo = gap_start > lowest ? gap_start : lowest;
        lo = (lo + page_size - 1) & ~(static_cast<std::uintptr_t>(page_size) - 1);
        std::uintptr_t hi = gap_end < highest ? gap_end : highest;
        if (hi >= page_size && hi - page_size >= lo) {
            hi = (hi - page_size) &
                 ~(static_cast<std::uintptr_t>(page_size) - 1);  // last page that fits
            if (lo <= hi) {
                // The point of the window closest to the target (target clamped into [lo, hi]),
                // page aligned.
                std::uintptr_t pick = target < lo ? lo : (target > hi ? hi : target);
                pick &= ~(static_cast<std::uintptr_t>(page_size) - 1);
                if (pick < lo) pick = lo;
                const std::uintptr_t distance = pick > target ? pick - target : target - pick;
                if (!found || distance < best_distance) {
                    found = true;
                    best = pick;
                    best_distance = distance;
                }
            }
        }
        if (i < count && ranges[i].end > gap_start) gap_start = ranges[i].end;
    }
    if (found) *out = best;
    return found;
}

void encode_veneer(std::uintptr_t replacement, std::uint32_t words[4]) noexcept {
    words[0] = 0x58000050;  // ldr x16, [pc, #8]   (LDR literal: imm19 = 2 -> +8 bytes, Rt = x16)
    words[1] = 0xD61F0200;  // br  x16
    words[2] = static_cast<std::uint32_t>(replacement & 0xFFFFFFFFU);
    words[3] = static_cast<std::uint32_t>(static_cast<std::uint64_t>(replacement) >> 32);
}

}  // namespace eeex::island
