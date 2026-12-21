// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Voice Lead keeps three common tones tied through a falling progression") {
    ModuleHarness h(stock("voicing"));
    h.input("chord", 4, [](int c, std::int64_t n) {
        const int chords[][4] = {{0, 4, 7, 11}, {9, 12, 16, 19}, {5, 9, 12, 16}};
        return chords[n / 100][c] / 12.0;
    });
    h.run(300);
    const int actual[][4] = {{-5, -1, 0, 4}, {-5, -3, 0, 4}, {-7, -3, 0, 4}};
    for (int j = 0; j < 3; ++j)
        for (int c = 0; c < 4; ++c)
            CHECK(h.output("pitch", c)[static_cast<std::size_t>(j * 100)] * 12.0 ==
                  doctest::Approx(actual[j][c]));
    CHECK(rises(h.output("gate", 0)) == std::vector<std::int64_t>{0, 201});
    CHECK(rises(h.output("gate", 1)) == std::vector<std::int64_t>{0, 101});
    CHECK(rises(h.output("gate", 2)) == std::vector<std::int64_t>{0});
    CHECK(rises(h.output("gate", 3)) == std::vector<std::int64_t>{0});
    CHECK(h.output("motion", 0)[201] * 12.0 == doctest::Approx(-2.0));
    CHECK(h.output("top")[201] * 12.0 == doctest::Approx(4.0));
}

TEST_CASE("Voice Lead uses a guide after reset and keeps velocity with its source") {
    ModuleHarness h(stock("voicing"));
    h.set("aim", 1);
    h.set("follow", 100);
    h.input("chord", 3, [](int c, std::int64_t) {
        return (c == 0 ? 7.0 : c == 1 ? 0.0 : 4.0) / 12.0;
    });
    h.input("touch", 3, [](int c, std::int64_t) { return 0.2 + 0.3 * c; });
    h.input("guide", 1, [](int, std::int64_t n) { return n < 100 ? 0.0 : 16.0 / 12.0; });
    h.input("reset", 1, pulseAt(200));
    h.run(300);
    CHECK(h.output("bass")[0] == 0.0);
    CHECK(h.output("velocity", 0)[0] == doctest::Approx(0.5));
    CHECK(h.output("bass")[120] == 0.0);
    CHECK(h.output("bass")[200] * 12.0 == doctest::Approx(16.0));
    CHECK(h.output("velocity", 0)[201] == doctest::Approx(0.8));
}

TEST_CASE("Voice Lead packs held notes, including octave doubles, and releases an empty chord") {
    ModuleHarness h(stock("voicing"));
    h.input("chord", 5, [](int c, std::int64_t) { return c == 1 ? 0.0 : c == 3 ? 1.0 : 0.5; });
    h.input("active", 5, [](int c, std::int64_t n) {
        return n < 100 && (c == 1 || c == 3 || c == 4) ? 1.0 : 0.0;
    });
    h.run(140);
    REQUIRE(h.channels("gate") == 5);
    for (int c = 0; c < 5; ++c) {
        CHECK(h.output("gate", c)[0] == (c < 3 ? 1.0 : 0.0));
        CHECK(h.output("gate", c)[100] == 0.0);
    }
    CHECK(h.output("pitch", 0)[0] < h.output("pitch", 1)[0]);
    CHECK(h.output("pitch", 1)[0] < h.output("pitch", 2)[0]);
}

TEST_CASE("Voice Lead does not rehearse a silent chord before the first Strike") {
    ModuleHarness h(stock("voicing"));
    h.set("aim", 1);
    h.set("follow", 100);
    h.input("strike", 1, pulseAt(64));
    h.input("guide", 1, [](int, std::int64_t n) { return n < 32 ? 0.0 : 1.0; });
    h.run(160);
    CHECK(rises(h.output("gate")) == std::vector<std::int64_t>{64});
    CHECK(h.output("bass")[64] == doctest::Approx(1.0));
    CHECK(h.output("gate")[112] == 0.0);
}
