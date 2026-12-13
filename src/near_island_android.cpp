// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// near_island_android.cpp - the part of near_island.h that touches the operating system (module
// only; the arithmetic it relies on is host-tested in near_island.cpp).
#include <android/log.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cstring>

#include "near_island.h"

namespace eeex::island {

void* create_veneer_near(const void* target, const void* replacement) noexcept {
#if !defined(__aarch64__)
    (void)target;
    (void)replacement;
    return nullptr;
#else
    constexpr const char* kTag = "EEex";
    constexpr std::size_t kMapsCapacity = 16384;
    static Range
        ranges[kMapsCapacity];  // static: this runs once, during module init, on one thread
    static char text[1 << 20];

    const long page = sysconf(_SC_PAGESIZE);
    if (page <= 0) return nullptr;
    const int fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        __android_log_print(ANDROID_LOG_WARN, kTag, "veneer: cannot open /proc/self/maps");
        return nullptr;
    }
    std::size_t length = 0;
    for (;;) {
        const ssize_t n = read(fd, text + length, sizeof text - length);
        if (n <= 0) break;
        length += static_cast<std::size_t>(n);
        if (length == sizeof text) break;
    }
    close(fd);
    const std::size_t count = parse_maps(text, length, ranges, kMapsCapacity);

    std::uintptr_t where = 0;
    if (!pick_address(ranges, count, reinterpret_cast<std::uintptr_t>(target),
                      static_cast<std::size_t>(page), &where)) {
        __android_log_print(ANDROID_LOG_WARN, kTag, "veneer: no free page within reach of %p",
                            target);
        return nullptr;
    }
    // MAP_FIXED_NOREPLACE refuses (instead of clobbering) a mapping that appeared since we read the
    // map; on kernels that do not know the flag it is only a hint, so the result is checked.
    void* page_ptr =
        mmap(reinterpret_cast<void*>(where), static_cast<std::size_t>(page), PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (page_ptr == MAP_FAILED) {
        __android_log_print(ANDROID_LOG_WARN, kTag, "veneer: mmap at %p failed",
                            reinterpret_cast<void*>(where));
        return nullptr;
    }
    if (page_ptr != reinterpret_cast<void*>(where)) {
        munmap(page_ptr, static_cast<std::size_t>(page));
        __android_log_print(ANDROID_LOG_WARN, kTag,
                            "veneer: the kernel placed the page elsewhere; not used");
        return nullptr;
    }
    std::uint32_t words[4];
    encode_veneer(reinterpret_cast<std::uintptr_t>(replacement), words);
    std::memcpy(page_ptr, words, sizeof words);
    __builtin___clear_cache(static_cast<char*>(page_ptr),
                            static_cast<char*>(page_ptr) + sizeof words);
    if (mprotect(page_ptr, static_cast<std::size_t>(page), PROT_READ | PROT_EXEC) !=
        0) {  // W^X: never writable again
        munmap(page_ptr, static_cast<std::size_t>(page));
        __android_log_print(ANDROID_LOG_WARN, kTag, "veneer: mprotect(RX) failed");
        return nullptr;
    }
    return page_ptr;
#endif
}

}  // namespace eeex::island
