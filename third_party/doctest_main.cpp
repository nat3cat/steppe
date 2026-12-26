#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#if defined(__linux__)
#include <cstdlib>

namespace {
// The plug-in scans and peaks of the tests stay out of the caches of whoever runs them. (macOS and
// Windows have no variable for the cache alone.)
[[maybe_unused]] const int kOwnCache = setenv("XDG_CACHE_HOME", SUPPLE_TEST_CACHE, 1);
}  // namespace
#endif
