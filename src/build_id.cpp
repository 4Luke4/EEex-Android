// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// build_id.cpp - see build_id.h.
//
// ELF NOTE RECORD LAYOUT (ELF specification, "Note Section")
//   word namesz   length of the name INCLUDING its terminating NUL
//   word descsz   length of the descriptor (for a build id: the id bytes)
//   word type     3 = NT_GNU_BUILD_ID when the name is "GNU"
//   name          namesz bytes, then padding to a multiple of 4
//   desc          descsz bytes, then padding to a multiple of 4
//   (a "word" is 32 bits, in the file's byte order: little-endian on every Android ABI)
#include "build_id.h"

#include <cstring>

#if defined(__ANDROID__) || defined(__linux__)
#include <elf.h>
#include <link.h>
#endif

namespace eeex::buildid {

namespace {

constexpr std::uint32_t kNtGnuBuildId = 3;

std::uint32_t read_word(const unsigned char* at) noexcept {
    return static_cast<std::uint32_t>(at[0]) | static_cast<std::uint32_t>(at[1]) << 8 |
           static_cast<std::uint32_t>(at[2]) << 16 | static_cast<std::uint32_t>(at[3]) << 24;
}

/// Rounds up to the next multiple of 4 without overflowing (`value` is below 2^32 here).
std::uint64_t align4(std::uint64_t value) noexcept {
    return (value + 3) & ~std::uint64_t{3};
}

}  // namespace

bool parse_build_id(const unsigned char* notes, std::size_t size, char* hex,
                    std::size_t capacity) noexcept {
    if (notes == nullptr || hex == nullptr || capacity == 0) return false;
    static constexpr char kDigits[] = "0123456789abcdef";
    std::uint64_t at = 0;
    while (size - at >= 12 && at <= size) {  // a record header is three words
        const std::uint32_t name_size = read_word(notes + at);
        const std::uint32_t desc_size = read_word(notes + at + 4);
        const std::uint32_t type = read_word(notes + at + 8);
        const std::uint64_t name_at = at + 12;
        const std::uint64_t desc_at = name_at + align4(name_size);
        const std::uint64_t next = desc_at + align4(desc_size);
        // 64-bit sums of two 32-bit values cannot wrap; the bound check keeps us inside the block.
        if (desc_at > size || desc_size > size - desc_at) return false;
        if (type == kNtGnuBuildId && name_size == 4 &&
            std::memcmp(notes + name_at, "GNU", 4) == 0) {
            if (desc_size == 0 || desc_size > kMaxIdBytes || desc_size * 2 + 1 > capacity) {
                return false;
            }
            for (std::uint32_t i = 0; i < desc_size; ++i) {
                const unsigned char byte = notes[desc_at + i];
                hex[2 * i] = kDigits[byte >> 4];
                hex[2 * i + 1] = kDigits[byte & 0x0f];
            }
            hex[desc_size * 2] = '\0';
            return true;
        }
        if (next > size) return false;
        at = next;
    }
    return false;
}

#if defined(__ANDROID__) || defined(__linux__)

namespace {

struct Search {
    const char* suffix;
    char* hex;
    std::size_t capacity;
    bool found;
};

/// `dl_iterate_phdr` callback: looks at one loaded object. Returning non-zero stops the walk.
int visit(struct dl_phdr_info* info, std::size_t /*size*/, void* data) {
    auto* search = static_cast<Search*>(data);
    if (info->dlpi_name == nullptr) return 0;
    const std::size_t name_length = std::strlen(info->dlpi_name);
    const std::size_t suffix_length = std::strlen(search->suffix);
    if (name_length < suffix_length ||
        std::strcmp(info->dlpi_name + name_length - suffix_length, search->suffix) != 0) {
        return 0;
    }
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr) & header = info->dlpi_phdr[i];
        if (header.p_type != PT_NOTE) continue;
        // A PT_NOTE segment lies inside a loaded PT_LOAD segment, so its bytes are mapped at
        // load bias + virtual address.
        const auto* notes =
            reinterpret_cast<const unsigned char*>(info->dlpi_addr + header.p_vaddr);
        if (parse_build_id(notes, static_cast<std::size_t>(header.p_memsz), search->hex,
                           search->capacity)) {
            search->found = true;
            return 1;
        }
    }
    return 1;  // the library was found but has no build id: stop, the answer is "none"
}

}  // namespace

bool library_build_id(const char* suffix, char* hex, std::size_t capacity) noexcept {
    if (suffix == nullptr || hex == nullptr || capacity == 0) return false;
    Search search{suffix, hex, capacity, false};
    dl_iterate_phdr(&visit, &search);
    return search.found;
}

#else

bool library_build_id(const char*, char*, std::size_t) noexcept {
    return false;
}

#endif

}  // namespace eeex::buildid
