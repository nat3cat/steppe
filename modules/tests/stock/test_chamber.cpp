// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include "module_harness.h"
#include "signals.h"
#include "stock_lookup.h"

using namespace supple::rack::test;

TEST_CASE("Chamber has a distinct first return, then a dense stereo tail") {
    ModuleHarness h(stock("chamber"));
    h.set("mix", 100);
    h.set("predelay", 10);
    h.set("drift", 0);
    h.input("in_l", 1, [](int, std::int64_t n) { return n == 3 ? 1.0 : 0.0; });
    h.run(36000);
    CHECK(peak(slice(h.output("out_l"), 0, 1424)) < 1e-12);
    CHECK(std::abs(h.output("out_l")[1424]) > 0.01);
    CHECK(peak(slice(h.output("out_r"), 0, 1586)) < 1e-12);
    CHECK(std::abs(h.output("out_r")[1586]) > 0.01);
    auto l = slice(h.output("out_l"), 12000);
    auto r = slice(h.output("out_r"), 12000);
    CHECK(rms(l) > 0.00005);
    CHECK(rms(r) > 0.00005);
    CHECK(std::count_if(l.begin(), l.end(), [](double x) { return std::abs(x) > 1e-7; }) > 23000);
    const double correlation = std::inner_product(l.begin(), l.end(), r.begin(), 0.0) /
                               (rms(l) * rms(r) * static_cast<double>(l.size()));
    CHECK(std::abs(correlation) < 0.2);
    CHECK(peak(h.output("tail")) > 0.01);
}

TEST_CASE("Chamber holds the current room while excluding fresh sound") {
    ModuleHarness a(stock("chamber"), 16000), b(stock("chamber"), 16000),
        c(stock("chamber"), 16000);
    for (auto* h : {&a, &b, &c}) {
        h->set("mix", 100);
        h->set("decay", 600);
        h->set("drift", 0.3);
        h->input("in_l", 1, [h, &b](int, std::int64_t n) {
            return n < 5000 || (h == &b && n >= 9000) ? sine(n, 155, 0.5) : 0.0;
        });
        if (h != &c) h->input("hold", 1, [](int, std::int64_t n) { return n >= 5500 ? 1.0 : 0.0; });
        h->run(45000);
    }
    const double early = rms(slice(a.output("out_l"), 9000, 20000));
    const double late = rms(slice(a.output("out_l"), 34000));
    CHECK(early > 0.005);
    CHECK(late > early * 0.8);
    CHECK(late < early * 1.2);
    CHECK(a.output("out_l") == b.output("out_l"));
    CHECK(rms(slice(c.output("out_l"), 34000)) < early * 1e-4);
}
