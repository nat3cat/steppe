// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The one rule for GUI test fixtures whose offscreen platform, window or
// fonts fail to start: skip only where that is allowed, fail otherwise.
#pragma once
#include <doctest/doctest.h>

#include <cstdlib>

namespace supple::gui::test {

// Whether a GUI test must fail rather than skip when offscreen startup fails.
// SUPPLE_REQUIRE_OFFSCREEN (set, any value, as the plug-in template's UI tests
// read it) requires it on every platform; CI sets it. Off Linux it is always
// required: the offscreen driver there is a hidden native window, never absent.
inline bool offscreenRequired() {
    if (std::getenv("SUPPLE_REQUIRE_OFFSCREEN")) return true;
#if defined(__linux__)
    return false;
#else
    return true;
#endif
}

// Checks one offscreen startup step's Result (Platform::start, Window::open,
// loadFonts). True when it started. Otherwise it fails the test when
// offscreenRequired(), or reports a skip and returns false for the fixture to
// stop early (the caller's existing `ok == false` path).
template <class R>
bool offscreenStarted(const R& result) {
    if (result) return true;
    if (offscreenRequired())
        FAIL("offscreen GUI startup failed (" << result.error().code << ": "
                                              << result.error().message
                                              << "); a GUI test may skip only on Linux without "
                                                 "SUPPLE_REQUIRE_OFFSCREEN");
    MESSAGE("skipped: no offscreen GUI here (" << result.error().code << ": "
                                               << result.error().message << ")");
    return false;
}

}  // namespace supple::gui::test
