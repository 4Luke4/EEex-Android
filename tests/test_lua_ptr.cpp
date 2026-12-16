// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// Host unit tests for the pointer codec (src/lua_ptr.h). Expected values are written out by hand
// from the rules in the header, never computed with the code under test.
//
// The "simulated" pointers use the shape seen on a device (ADR-0007): top byte 0xb4, address in
// the low 47 bits. No real memory is touched: the codec is pure.
#include <cstdint>

#include "check.h"
#include "lua_ptr.h"

namespace {

using eeex::ptr::TagTable;

constexpr std::uint64_t kTagged = 0xb40000755b9b9e00ULL;  // the engine's Lua state, ADR-0007

void test_round_trip_tagged_pointer() {
    TagTable table;
    double number = 0;
    CHECK(eeex::ptr::encode(table, kTagged, number));
    // First tag learned gets index 1: 1 * 2^48 + 0x0000755b9b9e00.
    CHECK(number == 281474976710656.0 + 0x755b9b9e00ULL);
    CHECK(number < 9007199254740992.0);  // below 2^53: exact in a double
    std::uint64_t back = 0;
    CHECK(eeex::ptr::decode_address(table, number, back));
    CHECK(back == kTagged);
    CHECK(table.size() == 1);
}

void test_untagged_pointer_is_the_plain_address() {
    TagTable table;
    double number = 0;
    CHECK(eeex::ptr::encode(table, 0x755b9b9e00ULL, number));
    CHECK(number == 504048098816.0);  // 0x755b9b9e00 as a decimal: identical to upstream's value
    CHECK(table.size() == 0);
    std::uint64_t back = 0;
    CHECK(eeex::ptr::decode_address(table, number, back));
    CHECK(back == 0x755b9b9e00ULL);
}

void test_same_tag_same_index_different_tag_new_index() {
    TagTable table;
    double a = 0, b = 0, c = 0;
    CHECK(eeex::ptr::encode(table, 0xb400000000001000ULL, a));
    CHECK(eeex::ptr::encode(table, 0xb400000000002000ULL, b));
    CHECK(eeex::ptr::encode(table, 0x0a00000000003000ULL, c));
    CHECK(a == 281474976710656.0 + 0x1000);      // index 1
    CHECK(b == 281474976710656.0 + 0x2000);      // index 1 again
    CHECK(c == 2 * 281474976710656.0 + 0x3000);  // index 2
    std::uint64_t back = 0;
    CHECK(eeex::ptr::decode_address(table, c, back) && back == 0x0a00000000003000ULL);
}

void test_arithmetic_inside_the_address_keeps_the_tag() {
    TagTable table;
    double number = 0;
    CHECK(eeex::ptr::encode(table, kTagged, number));
    std::uint64_t back = 0;
    CHECK(eeex::ptr::decode_address(table, number + 8, back));
    CHECK(back == kTagged + 8);
}

void test_unencodable_and_unknown() {
    TagTable table;
    double number = 0;
    CHECK(!eeex::ptr::encode(table, 0xb4ff000000001000ULL, number));  // middle byte not empty
    std::uint64_t back = 0;
    CHECK(!eeex::ptr::decode_address(table, 281474976710656.0 + 0x1000, back));  // index 1 unknown
    CHECK(!eeex::ptr::decode_address(table, 9007199254740992.0, back));          // index 32
    CHECK(!eeex::ptr::decode_address(table, -1.0, back));
    CHECK(!eeex::ptr::decode_address(table, 1e300, back));
}

void test_table_full() {
    TagTable table;
    double number = 0;
    for (std::uint64_t tag = 1; tag <= 31; ++tag) {
        CHECK(eeex::ptr::encode(table, (tag << 56) | 0x1000, number));
        CHECK(number == static_cast<double>(tag) * 281474976710656.0 + 0x1000);
    }
    CHECK(table.size() == 31);
    CHECK(!eeex::ptr::encode(table, (32ULL << 56) | 0x1000, number));
    CHECK(eeex::ptr::encode(table, (5ULL << 56) | 0x2000, number));  // known tag still works
}

void test_values_read_from_memory() {
    TagTable table;
    // Plain integers keep upstream's results, and reading data NEVER learns a tag.
    CHECK(eeex::ptr::encode_value(table, 5) == 5.0);
    CHECK(eeex::ptr::encode_value(table, 0xFFFFFFFFFFFFFFFFULL) == -1.0);
    CHECK(eeex::ptr::encode_value(table, 0xb400000000000010ULL) ==  // page 0: not a pointer
          static_cast<double>(static_cast<std::int64_t>(0xb400000000000010ULL)));
    // 2^56 + 8192 looks like a pointer with tag 1 but no heap allocation ever had that tag: it
    // stays upstream's exact number.
    CHECK(eeex::ptr::encode_value(table, 0x0100000000002000ULL) == 72057594037936128.0);
    for (std::uint64_t tag = 1; tag <= 40; ++tag) {
        (void)eeex::ptr::encode_value(table, (tag << 56) | 0x2000);
    }
    CHECK(table.size() == 0);
    // After a real allocation taught the tag, the same shape is a pointer and survives a
    // write-back byte for byte.
    double learned = 0;
    CHECK(eeex::ptr::encode(table, kTagged, learned));
    const double number = eeex::ptr::encode_value(table, kTagged);
    CHECK(number == 281474976710656.0 + 0x755b9b9e00ULL);
    CHECK(eeex::ptr::decode_value(table, number) == kTagged);
    CHECK(eeex::ptr::encode_value(table, 0xc400000000002000ULL) ==  // other tag: still plain
          static_cast<double>(static_cast<std::int64_t>(0xc400000000002000ULL)));
    CHECK(table.size() == 1);
    // Lenient on the way in: unknown numbers are stored as plain integers.
    CHECK(eeex::ptr::decode_value(table, 3.0 * 281474976710656.0) == 3ULL * 281474976710656ULL);
    CHECK(eeex::ptr::decode_value(table, -1.0) == 0xFFFFFFFFFFFFFFFFULL);
    CHECK(eeex::ptr::decode_value(table, 1e300) == 0x8000000000000000ULL);  // x86-64 rule
}

}  // namespace

int main() {
    test_round_trip_tagged_pointer();
    test_untagged_pointer_is_the_plain_address();
    test_same_tag_same_index_different_tag_new_index();
    test_arithmetic_inside_the_address_keeps_the_tag();
    test_unencodable_and_unknown();
    test_table_full();
    test_values_read_from_memory();
    return TEST_MAIN_RETURN();
}
