// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// Host tests for src/build_id.*: parsing of ELF note records (the pure part) and a smoke test of
// the loaded-library walk. The note records here are built by hand following the ELF layout, so
// the tests also document the format.
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "build_id.h"
#include "check.h"

namespace {

using Bytes = std::vector<unsigned char>;

void word(Bytes& out, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<unsigned char>(value >> (8 * i)));
}

/// One note record: header words, name padded to 4, descriptor padded to 4.
void note(Bytes& out, const char* name, std::uint32_t type, const Bytes& desc) {
    const std::uint32_t name_size = static_cast<std::uint32_t>(std::strlen(name)) + 1;
    word(out, name_size);
    word(out, static_cast<std::uint32_t>(desc.size()));
    word(out, type);
    for (std::uint32_t i = 0; i < name_size; ++i)
        out.push_back(static_cast<unsigned char>(name[i]));
    while (out.size() % 4 != 0) out.push_back(0);
    out.insert(out.end(), desc.begin(), desc.end());
    while (out.size() % 4 != 0) out.push_back(0);
}

bool parse(const Bytes& notes, std::string& hex, std::size_t capacity = 129) {
    std::vector<char> buffer(capacity);
    const bool ok =
        eeex::buildid::parse_build_id(notes.data(), notes.size(), buffer.data(), capacity);
    hex = ok ? buffer.data() : "";
    return ok;
}

void test_parse() {
    std::string hex;
    Bytes id = {0x91, 0xad, 0x1c, 0x00, 0xff};
    Bytes only;
    note(only, "GNU", 3, id);
    CHECK(parse(only, hex) && hex == "91ad1c00ff");

    // The Android note (type 1, 132 bytes of text) usually comes first: it is skipped.
    Bytes android;
    note(android, "Android", 1, Bytes(132, 'x'));
    note(android, "GNU", 3, id);
    CHECK(parse(android, hex) && hex == "91ad1c00ff");

    // A "GNU" note of another type (e.g. 1 = ABI tag) is not a build id.
    Bytes abi;
    note(abi, "GNU", 1, id);
    CHECK(!parse(abi, hex));
    // Right type, wrong owner name.
    Bytes other;
    note(other, "GNX", 3, id);
    CHECK(!parse(other, hex));

    // Capacity: needs 2 * bytes + 1.
    CHECK(!parse(only, hex, 10));
    CHECK(parse(only, hex, 11));
    // An empty or oversized descriptor is refused.
    Bytes empty;
    note(empty, "GNU", 3, Bytes());
    CHECK(!parse(empty, hex));
    Bytes big;
    note(big, "GNU", 3, Bytes(65, 1));
    CHECK(!parse(big, hex));
}

void test_malformed_never_reads_outside() {
    std::string hex;
    Bytes good;
    note(good, "GNU", 3, Bytes(20, 0xab));
    // Every truncation of a valid block must fail cleanly (the sanitizers/valgrind would flag a
    // read beyond `size`; the vector is exactly sized).
    for (std::size_t cut = 0; cut < good.size(); ++cut) {
        Bytes truncated(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(cut));
        CHECK(!parse(truncated, hex));
    }
    // A descriptor length that points far beyond the block, and one that would overflow 32 bits.
    for (std::uint32_t length : {0x1000u, 0xfffffffcu, 0xffffffffu}) {
        Bytes lie;
        word(lie, 4);
        word(lie, length);
        word(lie, 3);
        for (char c : {'G', 'N', 'U', '\0'}) lie.push_back(static_cast<unsigned char>(c));
        CHECK(!parse(lie, hex));
    }
    // A name length that overruns.
    Bytes long_name;
    word(long_name, 0xffffffffu);
    word(long_name, 20);
    word(long_name, 3);
    CHECK(!parse(long_name, hex));
    CHECK(!eeex::buildid::parse_build_id(nullptr, 0, nullptr, 0));
}

void test_library_walk() {
    char hex[129] = {};
    // A library that is not loaded has no id.
    CHECK(!eeex::buildid::library_build_id("libThisIsNotLoaded.so", hex, sizeof hex));
    CHECK(!eeex::buildid::library_build_id(nullptr, hex, sizeof hex));
}

}  // namespace

int main() {
    test_parse();
    test_malformed_never_reads_outside();
    test_library_walk();
    return TEST_MAIN_RETURN();
}
