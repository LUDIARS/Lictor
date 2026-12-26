// Domain: test-support
#pragma once
// The one assertion of the C++ tests. main() prints the totals.
#include <atomic>
#include <cstdio>
#include <string>

namespace lictor::tests {

inline std::atomic<int> g_failures = 0;
inline std::atomic<int> g_checks = 0;

inline void check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    }
}

}  // namespace lictor::tests
