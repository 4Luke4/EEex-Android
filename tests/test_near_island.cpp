// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// Host unit tests for the veneer placement arithmetic (src/near_island.*).
#include <cstdint>
#include <cstring>
#include <initializer_list>

#include "check.h"
#include "near_island.h"

using namespace eeex::island;

namespace {

constexpr std::size_t kPage = 4096;

void test_parse_maps() {
    const char* text =
        "7549e00000-754a000000 r-xp 00000000 fd:00 1 /system/lib64/libfoo.so\n"
        "754a000000-754a001000 rw-p 00000000 00:00 0 \n"
        "garbage line\n"
        "7fff0000-7fff1000 ---p 00000000 00:00 0 [anon:x]\n"
        "12345-12345 r--p 0 0 0 \n";  // empty range: skipped
    Range r[8];
    const std::size_t n = parse_maps(text, std::strlen(text), r, 8);
    CHECK(n == 3);
    CHECK(r[0].start == 0x7549e00000 && r[0].end == 0x754a000000);
    CHECK(r[1].start == 0x754a000000 && r[1].end == 0x754a001000);
    CHECK(r[2].start == 0x7fff0000 && r[2].end == 0x7fff1000);
    CHECK(parse_maps(text, std::strlen(text), r, 2) == 2);  // capacity is respected
    CHECK(parse_maps("", 0, r, 8) == 0);
    CHECK(parse_maps("no-hex-here\n", 12, r, 8) == 0);
}

void test_pick_free_space_next_to_the_target() {
    // One mapping holding the target; everything else is free. The closest page is right after it.
    const Range maps[] = {{0x70000000, 0x70100000}};
    std::uintptr_t where = 0;
    CHECK(pick_address(maps, 1, 0x700ff000, kPage, &where));
    CHECK(where % kPage == 0);
    CHECK(where >= 0x70100000 || where + kPage <= 0x70000000);  // never inside the mapping
    const std::uintptr_t distance = where > 0x700ff000 ? where - 0x700ff000 : 0x700ff000 - where;
    CHECK(distance <= kMaxDistance);
    CHECK(where == 0x70100000);  // nearest free page (the one right behind the mapping)
}

void test_pick_skips_occupied_neighbourhood() {
    // Mappings on both sides of the target leave no gap near it, but a gap exists further away.
    const Range maps[] = {
        {0x10000000, 0x20000000},  // occupies [256 MiB, 512 MiB): the target is inside
        {0x20000000, 0x20400000},
        {0x20500000, 0x28000000},  // a hole of 1 MiB at 0x20400000..0x20500000
    };
    std::uintptr_t where = 0;
    CHECK(pick_address(maps, 3, 0x20000000, kPage, &where));
    CHECK(where >= 0x20400000 && where + kPage <= 0x20500000);
}

void test_pick_fails_when_everything_near_is_mapped() {
    const Range maps[] = {{0x1000, 0x100000000ULL}};  // 4 GiB mapped solid around the target
    std::uintptr_t where = 0;
    CHECK(!pick_address(maps, 1, 0x40000000, kPage, &where));
    CHECK(!pick_address(maps, 1, 0x40000000, 0, &where));     // invalid page size
    CHECK(!pick_address(maps, 1, 0x40000000, 3000, &where));  // not a power of two
}

void test_pick_near_address_zero_and_top() {
    std::uintptr_t where = 0;
    // Target near the bottom of the address space: the window must not underflow.
    CHECK(pick_address(nullptr, 0, 0x2000, kPage, &where));
    CHECK(where % kPage == 0);
    const std::uintptr_t distance = where > 0x2000 ? where - 0x2000 : 0x2000 - where;
    CHECK(distance <= kMaxDistance);
}

void test_result_is_in_branch_reach() {
    // An AArch64 `b` reaches [-128 MiB, +128 MiB - 4]: the chosen page must always satisfy it.
    const Range maps[] = {{0x7000000000ULL, 0x7000100000ULL}, {0x7000100000ULL, 0x7000200000ULL}};
    for (std::uintptr_t target : {0x7000000100ULL, 0x70001fff00ULL, 0x7000150000ULL}) {
        std::uintptr_t where = 0;
        CHECK(pick_address(maps, 2, target, kPage, &where));
        const std::int64_t offset =
            static_cast<std::int64_t>(where) - static_cast<std::int64_t>(target);
        CHECK(offset >= -0x8000000 && offset <= 0x7FFFFFC);
        CHECK(where >= 0x7000200000ULL || where + kPage <= 0x7000000000ULL);
    }
}

void test_veneer_encoding() {
    std::uint32_t w[4];
    encode_veneer(0x0000007654321098ULL, w);
    CHECK(w[0] == 0x58000050);  // ldr x16, #8
    CHECK(w[1] == 0xD61F0200);  // br x16
    CHECK(w[2] == 0x54321098U);
    CHECK(w[3] == 0x00000076U);
}

}  // namespace

int main() {
    test_parse_maps();
    test_pick_free_space_next_to_the_target();
    test_pick_skips_occupied_neighbourhood();
    test_pick_fails_when_everything_near_is_mapped();
    test_pick_near_address_zero_and_top();
    test_result_is_in_branch_reach();
    test_veneer_encoding();
    return TEST_MAIN_RETURN();
}
