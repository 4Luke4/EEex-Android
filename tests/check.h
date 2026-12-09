// SPDX-License-Identifier: LicenseRef-EEex-Android-Source-Available
//
// check.h - a deliberately tiny test harness (no third-party dependency to pin or audit).
// A failed CHECK prints file, line and the failed expression - never just "exit code 1".
#pragma once

#include <cstdio>

namespace eeex_test {
inline int& failures() {
    static int count = 0;
    return count;
}
}  // namespace eeex_test

#define CHECK(expr)                                                                       \
    do {                                                                                  \
        if (!(expr)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK FAILED: %s\n", __FILE__, __LINE__, #expr); \
            ++eeex_test::failures();                                                      \
        }                                                                                 \
    } while (0)

#define TEST_MAIN_RETURN()                         \
    (eeex_test::failures() == 0                    \
         ? (std::printf("all checks passed\n"), 0) \
         : (std::fprintf(stderr, "%d check(s) failed\n", eeex_test::failures()), 1))
