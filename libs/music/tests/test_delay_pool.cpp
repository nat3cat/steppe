// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The per-voice delay pool (src/delay_pool.h): the offline DelayNote against
// an independent full-history model, and the layout cap. Parity of the
// generated live text with DelayNote is checked through the engine.
#include <doctest/doctest.h>
#include <supple/base/sha256.h>
#include <supple/script_scalar.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <random>
#include <string>
#include <vector>

#include "../src/delay_pool.h"

namespace m = supple::music::detail;

namespace {
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();
const double kRates[] = {8000, 22050, 44100, 48000, 88200, 96000, 192000, 384000, 768000};

bool same(double a, double b) { return std::memcmp(&a, &b, sizeof a) == 0; }

// Everything pushed to one lane since its start, newest last, kept whole: no
// ring, no wrap. The pool must read the same bits from its ring.
struct History {
    double longest = 1.0;
    std::vector<double> pushed;

    double at(int age) const {  // age 1 = the newest; older than the start reads 0
        return age >= 1 && age <= static_cast<int>(pushed.size())
                   ? pushed[pushed.size() - static_cast<std::size_t>(age)]
                   : 0.0;
    }
    double read(double samples) const {
        double d = samples;
        if (std::isnan(d)) d = 1.0;
        if (d < 1.0) d = 1.0;
        if (d > longest) d = longest;
        const double whole = std::floor(d);
        const int w = static_cast<int>(whole);
        const double a = at(w), b = at(w + 1);
        return a + (b - a) * (d - whole);  // the documented lerp order
    }
    void push(double x) { pushed.push_back(std::isfinite(x) ? x : 0.0); }
};

struct Model {
    std::vector<History> lanes;
    Model(const std::vector<double>& seconds, double rate) {
        for (double s : seconds) {
            History h;
            h.longest = std::ceil(std::max(1.0, s * rate));
            lanes.push_back(h);
        }
    }
    void start() {
        for (History& h : lanes) h.pushed.clear();
    }
};

struct Rng {
    std::mt19937_64 g{20261217};
    double unit() { return std::uniform_real_distribution<double>(0, 1)(g); }
};

// Random reads and pushes on every lane, with starts, taps past both ends,
// whole and fractional taps, non-finite taps and inputs, and feedback.
int compare(const std::vector<double>& seconds, double rate, int samples, double startChance) {
    m::DelayNote note;
    note.prepare(seconds, rate);
    Model model(seconds, rate);
    Rng r;
    int mismatches = 0;
    const int stages = static_cast<int>(seconds.size());
    for (int t = 0; t < samples; ++t) {
        if (r.unit() < startChance) {
            note.start();
            model.start();
        }
        for (int k = 0; k < stages; ++k) {
            const double longest = note.longest(k);
            const double u = r.unit();
            double d = u * (longest + 6.0) - 3.0;
            if (u < 0.3) d = std::floor(d);
            if (u < 0.002) d = kNaN;
            if (u > 0.998) d = u > 0.999 ? kInf : -kInf;
            const double got = note.read(k, d);
            const double want = model.lanes[static_cast<std::size_t>(k)].read(d);
            if (!same(got, want)) ++mismatches;
            double x = r.unit() * 2.0 - 1.0 + 0.5 * got;
            if (r.unit() < 0.001) x = r.unit() < 0.5 ? kNaN : kInf;
            note.push(k, x);
            model.lanes[static_cast<std::size_t>(k)].push(x);
        }
    }
    return mismatches;
}

// The largest single stage the classic (first-release) pool holds, found by
// bisection.
double largestStage() {
    double lo = 0, hi = 1;
    for (int i = 0; i < 200; ++i) {
        const double mid = (lo + hi) / 2;
        (m::delayVoiceElements({mid}, m::kDelayCapRate) <= m::kDelayClassicElements ? lo : hi) =
            mid;
    }
    return lo;
}
}  // namespace

TEST_CASE("delay pool: whole and fractional taps read the pushed history") {
    m::DelayNote n;
    n.prepare({0.001}, 10000.0);  // longest 10 samples, ring of 11
    CHECK(n.stages() == 1);
    CHECK(n.longest(0) == 10.0);
    for (int i = 1; i <= 37; ++i) n.push(0, i);  // wraps the ring three times
    CHECK(n.read(0, 1) == 37.0);
    CHECK(n.read(0, 2) == 36.0);
    CHECK(n.read(0, 10) == 28.0);
    CHECK(n.read(0, 1.25) == 36.75);
    CHECK(n.read(0, 9.5) == 28.5);
    CHECK(n.read(0, 99) == 28.0);   // clamped to the longest tap
    CHECK(n.read(0, 0.3) == 37.0);  // clamped to 1
    CHECK(n.read(0, -kInf) == 37.0);
    CHECK(n.read(0, kInf) == 28.0);
    CHECK(n.read(0, kNaN) == 37.0);
    // every wrap position, whole and fractional, against the history
    History h;
    h.longest = 10.0;
    m::DelayNote w;
    w.prepare({0.001}, 10000.0);
    for (int i = 0; i < 50; ++i) {
        w.push(0, i * 0.5 - 3.0);
        h.push(i * 0.5 - 3.0);
        for (double d = 1.0; d <= 10.0; d += 0.125) CHECK(same(w.read(0, d), h.read(d)));
    }
}

TEST_CASE("delay pool: a comb of total delay d reads d before it pushes") {
    m::DelayNote c;
    c.prepare({0.01}, 1000.0);
    std::vector<double> y;
    for (int t = 0; t < 13; ++t) {
        const double out = (t == 0 ? 1.0 : 0.0) + 0.5 * c.read(0, 4);
        c.push(0, out);
        y.push_back(out);
    }
    CHECK(y[0] == 1.0);
    CHECK(y[3] == 0.0);
    CHECK(y[4] == 0.5);
    CHECK(y[8] == 0.25);
    CHECK(y[12] == 0.125);
}

TEST_CASE("delay pool: ages forget a reused voice without clearing, and non-finite input is 0") {
    m::DelayNote n;
    n.prepare({0.001, 0.0005}, 10000.0);
    for (int i = 0; i < 50; ++i) {
        n.push(0, 7.0);
        n.push(1, -7.0);
    }
    n.start();  // the voice is reused for a new note
    for (double d = 1; d <= 10; d += 0.25) CHECK(n.read(0, d) == 0.0);
    for (double d = 1; d <= 5; d += 0.25) CHECK(n.read(1, d) == 0.0);
    n.push(0, 1.0);
    n.push(0, 2.0);
    n.push(0, 3.0);
    CHECK(n.read(0, 3) == 1.0);
    CHECK(n.read(0, 3.5) == 0.5);  // half the oldest valid sample, half nothing
    CHECK(n.read(0, 4) == 0.0);
    CHECK(n.read(1, 1) == 0.0);  // lanes age apart: stage 1 has nothing yet
    // a lane that fills past its length reads the whole ring again
    for (int i = 0; i < 11; ++i) n.push(0, 4.0 + i);
    CHECK(n.read(0, 10) == 5.0);
    CHECK(n.read(0, 9.5) == 5.5);
    n.push(0, kNaN);
    n.push(0, kInf);
    n.push(0, -kInf);
    CHECK(n.read(0, 1) == 0.0);
    CHECK(n.read(0, 3) == 0.0);
    CHECK(n.read(0, 4) == 14.0);
}

TEST_CASE("delay pool: lanes stay apart and match an independent model at every rate") {
    for (double rate : kRates) {
        INFO("rate " << rate);
        // several lanes of different lengths, one at the 1-sample minimum
        CHECK(compare({0.0013, 0.0, 0.0004, 0.00021}, rate, 6000, 0.002) == 0);
        // few starts: lanes wrap many times before a voice is reused
        CHECK(compare({0.0002, 0.00005}, rate, 20000, 0.0001) == 0);
    }
    // a lane written alone never disturbs its neighbours
    m::DelayNote n;
    n.prepare({0.001, 0.001, 0.001}, 10000.0);
    for (int i = 0; i < 25; ++i) n.push(1, 9.0);
    for (double d = 1; d <= 10; d += 0.5) {
        CHECK(n.read(0, d) == 0.0);
        CHECK(n.read(1, d) == 9.0);
        CHECK(n.read(2, d) == 0.0);
    }
}

TEST_CASE("delay pool: ring sizes and bytes at every rate") {
    const std::vector<double> seconds{0.02, 0.0, 0.15, 1e-9};
    for (double rate : kRates) {
        INFO("rate " << rate);
        m::DelayNote n;
        n.prepare(seconds, rate);
        std::int64_t span = 0;
        for (int k = 0; k < n.stages(); ++k) {
            const double s = seconds[static_cast<std::size_t>(k)];
            const int ring = m::delayRing(s, rate);
            CHECK(ring == static_cast<int>(std::ceil(std::max(1.0, s * rate))) + 1);
            CHECK(n.longest(k) == ring - 1);
            span += ring;
        }
        CHECK(m::delayVoiceElements(seconds, rate) == span);
        CHECK(n.bytes() == m::delayScratchBytes(seconds, rate));
        CHECK(m::delayPoolBytes(seconds, rate) == span * m::kDelayVoices * 8);
    }
    // a second prepare at another rate lays out again and starts every lane
    m::DelayNote n;
    n.prepare({0.001}, 10000.0);
    n.push(0, 1.0);
    n.prepare({0.001}, 20000.0);
    CHECK(n.longest(0) == 20.0);
    CHECK(n.read(0, 1) == 0.0);
}

TEST_CASE("delay pool: layouts over the cap or malformed are refused") {
    CHECK(m::checkDelayLayout({0.05, 0.1}).ok());
    CHECK(m::checkDelayLayout({}).error().code == "music.delay");
    CHECK(m::checkDelayLayout({kNaN}).error().code == "music.delay");
    CHECK(m::checkDelayLayout({kInf}).error().code == "music.delay");
    CHECK(m::checkDelayLayout({0.01, -0.001}).error().code == "music.delay");
    CHECK(m::checkDelayLayout(std::vector<double>(64, 0.0)).ok());
    CHECK(m::checkDelayLayout(std::vector<double>(65, 0.0)).error().code == "music.limit");
    CHECK(!m::delayPoolSource({}).ok());

    // One line holds at most 2 s.
    CHECK(m::checkDelayLayout({2.0}).ok());
    const auto line = m::checkDelayLayout({0.1, std::nextafter(2.0, 3.0)});
    REQUIRE(!line.ok());
    CHECK(line.error().code == "music.limit");
    CHECK(line.error().message.find("delay stage 2") != std::string::npos);
    CHECK(line.error().message.find("at most 2 s") != std::string::npos);

    // A voice holds 8 s of lines together, counted at 384 kHz whatever the rate.
    CHECK(m::checkDelayLayout({2.0, 2.0, 2.0, 2.0}).ok());
    CHECK(m::delayCapSamples({2.0, 2.0, 2.0, 2.0}) == 8 * 384000);
    CHECK(m::checkDelayLayout(std::vector<double>(64, 0.125)).ok());
    const auto sum = m::checkDelayLayout({2.0, 2.0, 2.0, 2.0, 1.0 / 384000});
    REQUIRE(!sum.ok());
    CHECK(sum.error().code == "music.limit");
    CHECK(sum.error().message.find("at most 8.0 s fit") != std::string::npos);
    CHECK(sum.error().hint.find("8 s or less") != std::string::npos);
    CHECK(!m::checkDelayLayout(std::vector<double>(64, 0.126)).ok());

    // One component over a buffer may use all eight of its 2 s lines.
    CHECK(m::checkDelayLayout(std::vector<double>(8, 2.0), m::DelayUse::Buffer).ok());
    CHECK(!m::checkDelayLayout(std::vector<double>(8, 2.0)).ok());
    CHECK(m::checkDelayLayout(std::vector<double>(9, 2.0), m::DelayUse::Buffer)
              .error()
              .message.find("at most 16.0 s") != std::string::npos);
    CHECK(!m::checkDelayLayout({2.5}, m::DelayUse::Buffer).ok());
}

TEST_CASE("delay pool: the classic pool keeps the first release's layouts and bytes") {
    // The first release admitted rings of at most 131072 doubles per voice at
    // 384 kHz; those layouts still write the classic single-buffer pool.
    const double lo = largestStage();
    CHECK(m::delayVoiceElements({lo}, m::kDelayCapRate) == m::kDelayClassicElements);
    CHECK(m::delayLayoutClassic({lo}));
    CHECK(m::checkDelayLayout({lo}).ok());
    CHECK(m::delayPoolSource({lo}).ok());
    CHECK(m::delayPoolBytes({lo}, m::kDelayCapRate) == m::kDelayPoolCapBytes);
    const double up = std::nextafter(lo, 1.0);
    CHECK(!m::delayLayoutClassic({up}));
    CHECK(m::checkDelayLayout({up}).ok());  // legal now, in the per-voice pool
    CHECK(!m::delayPoolSource({up}).ok());
    CHECK(m::delayLargePoolSource({up}, 8).ok());
    CHECK(m::delayLayoutClassic({0.25, 0.09}));
    CHECK(!m::delayLayoutClassic({0.2, 0.15}));
    for (double rate : kRates)
        if (rate <= m::kDelayCapRate) CHECK(m::delayPoolBytes({lo}, rate) <= m::kDelayPoolCapBytes);

    // Byte for byte what the first release wrote, so installed IDs stay.
    CHECK(supple::sha256Hex(*m::delayPoolSource({0.02, 0.02, 0.15})) ==
          "9bd535ba1e4ef0497f38fdc273a11955d0996d342130b974e59bbf310ac5883c");
    CHECK(supple::sha256Hex(*m::delayPoolSource({0.25, 0.09})) ==
          "ab5cdc13a313ea7ba82652ec53cb5cf4870aa252bcdd5e96760bb0e190376027");

    // the largest classic stage still reads its whole length at 768 kHz
    m::DelayNote n;
    n.prepare({lo}, 768000.0);
    const double longest = n.longest(0);
    CHECK(longest == std::ceil(lo * 768000.0));
    for (int i = 0; i <= static_cast<int>(longest); ++i) n.push(0, i);
    CHECK(n.read(0, longest) == 1.0);
    CHECK(n.read(0, longest - 0.5) == 1.5);
    CHECK(n.read(0, 1) == longest);
}

TEST_CASE("delay pool: the per-voice pool's slots, memory and text") {
    const std::vector<double> full{2.0, 2.0, 2.0, 2.0};
    // Memory: slots times one voice's rings at the actual rate.
    CHECK(m::delayLargePoolBytes(full, 8, 48000.0) == 8 * (4 * 96001) * 8);
    // 8 s of lines for the default 8 voices fit Script Player's 1 GiB at
    // every rate it runs at; 64 voices fit up to 192 kHz and are refused by
    // the runtime above it.
    for (double rate : kRates) {
        CHECK(m::delayLargePoolBytes(full, 8, rate) < m::kDelayLiveLimitBytes / 2);
        CHECK((m::delayLargePoolBytes(full, 64, rate) < m::kDelayLiveLimitBytes) ==
              (rate <= 192000.0));
    }
    // One slot's buffer never reaches Script Player's 2^26-element Buffer
    // bound at the highest rate a host runs (768 kHz).
    CHECK(m::delayVoiceElements(full, 768000.0) < (std::int64_t{1} << 26));
    // Every stage at 2 s reads its whole length at 768 kHz.
    m::DelayNote n;
    n.prepare({2.0}, 768000.0);
    CHECK(n.longest(0) == 1536000.0);
    for (int i = 0; i <= 1536000; ++i) n.push(0, i);
    CHECK(n.read(0, 1536000.0) == 1.0);

    const auto text = m::delayLargePoolSource({0.5, 1.5}, 12);
    REQUIRE(text.ok());
    CHECK(text->find("Array<double, 2> seconds = {0.5, 1.5};") != std::string::npos);
    CHECK(text->find("Array<ScratchBuffer<double>, 12> memory;") != std::string::npos);
    CHECK(text->find("Array<DelayLane, 24> lanes;") != std::string::npos);
    CHECK(text->find("for (int v = 0; v < 12; ++v) {") != std::string::npos);
    CHECK(text->find("memory[v].resize(at);") != std::string::npos);
    CHECK(text->find("memory[v][l.base + a]") != std::string::npos);
    // The same lane arithmetic as the classic pool, line for line.
    const auto classic = *m::delayPoolSource({0.05, 0.1});
    for (const char* line :
         {"l.length = ceilToInt(clamp(seconds[k] * rate, 1.0, 16777216.0)) + 1;",
          "const double d = samples == samples ? clamp(samples, 1.0, l.longest) : 1.0;",
          "l.write = l.write + 1 < l.length ? l.write + 1 : 0;",
          "if (l.fresh < l.length) l.fresh += 1;", "return lerp(x0, x1, d - whole);"}) {
        CHECK(classic.find(line) != std::string::npos);
        CHECK(text->find(line) != std::string::npos);
    }
    CHECK(!m::delayLargePoolSource({0.5}, 0).ok());
    CHECK(!m::delayLargePoolSource({0.5}, 65).ok());
    CHECK(!m::delayLargePoolSource({2.0, 2.0, 2.0, 2.0, 0.1}, 8).ok());
    CHECK(!m::delayLargePoolSource({}, 8).ok());
}

TEST_CASE("delay pool: generated text carries the exact layout") {
    const auto text = m::delayPoolSource({0.02, 0.02, 0.15});
    REQUIRE(text.ok());
    CHECK(text->find("Array<double, 3> seconds = {0.02, 0.02, 0.15};") != std::string::npos);
    CHECK(text->find("Array<DelayLane, 192> lanes;") != std::string::npos);
    CHECK(*m::delayPoolSource({0.02, 0.02, 0.15}) == *text);
    CHECK(m::delayReal(1.0) == "1.0");
    CHECK(m::delayReal(1e-5) == "1e-05");
    CHECK(m::delayReal(0.1 + 0.2) == "0.30000000000000004");
}
