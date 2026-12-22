// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Numerical buffers in score code (ADR-0150).
#include <supple/music/music.h>
#include <supple/music/trace.h>

#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>
#include <cmath>
#include <complex>
#include <functional>
#include <numbers>
#include <vector>

#include "../src/plan.h"

using namespace supple;

namespace {
constexpr double kPi = std::numbers::pi;

struct Rig {
    time::TimeMap tempo;
    music::Context context{tempo, {}, 48000, 0, 4, 1, {}};
    Rig() { context.inspectOnly = true; }
    music::Program program(std::string_view source) {
        return requireValue(music::compile(source, context));
    }
    json::Value report(std::string_view source) { return program(source).score().report; }
    Error error(std::string_view source) { return requireError(music::compile(source, context)); }
    audio::AudioData hear(std::string_view source) {
        return requireValue(music::render(program(source)));
    }
};

double num(const json::Value& v) { return v.isInt() ? double(v.asInt()) : v.asDouble(); }
std::vector<double> list(const json::Value& v) {
    std::vector<double> out;
    for (std::size_t i = 0; i < v.size(); ++i) out.push_back(num(v.at(i)));
    return out;
}
std::vector<double> field(const json::Value& report, std::string_view key) {
    const auto* v = report.find(key);
    REQUIRE(v);
    return list(*v);
}
double reportScalar(const json::Value& report, std::string_view key) {
    const auto* v = report.find(key);
    REQUIRE(v);
    return num(*v);
}
void close(const std::vector<double>& a, const std::vector<double>& b, double tolerance = 1e-12) {
    REQUIRE(a.size() == b.size());
    for (std::size_t i = 0; i < a.size(); ++i) CHECK(std::abs(a[i] - b[i]) <= tolerance);
}
// Single-bin DFT magnitude of a rendered channel, normalized by length.
double tone(const std::vector<float>& x, std::size_t from, std::size_t to, double hz, double rate) {
    std::complex<double> sum;
    for (std::size_t i = from; i < to; ++i)
        sum += static_cast<double>(x[i]) * std::polar(1.0, -2 * kPi * hz * double(i) / rate);
    return std::abs(sum) / double(to - from);
}
std::shared_ptr<audio::AudioData> recording(double rate, std::vector<float> mono) {
    auto r = std::make_shared<audio::AudioData>();
    r->sampleRate = rate;
    r->channels = {std::move(mono)};
    return r;
}
}  // namespace

TEST_CASE("buffer: constructors match their NumPy counterparts") {
    Rig r;
    const auto out = r.report(R"(
        report("zeros", buffer.zeros(3):table())
        report("full", buffer.full(2, -1.5):table())
        report("ones", buffer.ones(2):table())
        report("array", buffer.array({1, 2.5, -3}):table())
        report("lin", buffer.linspace(0, 1, 5):table())
        report("lin1", buffer.linspace(3, 9, 1):table())
        report("ar", buffer.arange(4):table())
        report("ar2", buffer.arange(1, 2, 0.25):table())
        report("down", buffer.arange(3, 0, -1):table())
        report("time", buffer.time(4/48000):table())
        report("slow", buffer.time(1, 4):table())
        report("hann", buffer.hann(5):table())
        report("fq", buffer.fftfreq(5, 10):table())
        report("rfq", buffer.rfftfreq(5, 10):table())
        report("rates", buffer.time(1, 4):rate(), buffer.zeros(1):rate(), buffer.rfftfreq(4, 10):rate())
        report("len", #buffer.zeros(7), buffer.zeros(7):seconds() * 48000)
    )");
    close(field(out, "zeros"), {0, 0, 0});
    close(field(out, "full"), {-1.5, -1.5});
    close(field(out, "ones"), {1, 1});
    close(field(out, "array"), {1, 2.5, -3});
    close(field(out, "lin"), {0, .25, .5, .75, 1});
    close(field(out, "lin1"), {3});
    close(field(out, "ar"), {0, 1, 2, 3});
    close(field(out, "ar2"), {1, 1.25, 1.5, 1.75});
    close(field(out, "down"), {3, 2, 1});
    close(field(out, "time"), {0, 1 / 48000., 2 / 48000., 3 / 48000.});
    close(field(out, "slow"), {0, .25, .5, .75});
    close(field(out, "hann"), {0, .5, 1, .5, 0});
    close(field(out, "fq"), {0, 2, 4, -4, -2});
    close(field(out, "rfq"), {0, 2, 4});
    close(field(out, "rates"), {4, 48000, 10});
    close(field(out, "len"), {7, 7});
}

TEST_CASE("buffer: seeded noise is repeatable, independent of rand() and follows the score seed") {
    Rig r;
    const auto source = R"(
        local before = rand()
        local u = buffer.noise(20000, 3)
        local again = buffer.noise(20000, 3)
        local other = buffer.noise(20000, 4)
        local g = buffer.normal(40000, 3)
        report("u", u:min(), u:max(), u:mean(), (u - again):peak(), (u - other):peak())
        report("g", g:mean(), g:std())
        report("first", u[1], u[2], g[1])
        report("rand", before)
    )";
    const auto a = r.report(source);
    const auto u = field(a, "u");
    CHECK(u[0] >= -1);
    CHECK(u[1] < 1);
    CHECK(std::abs(u[2]) < .03);
    CHECK(u[3] == 0);
    CHECK(u[4] > .5);
    const auto g = field(a, "g");
    CHECK(std::abs(g[0]) < .03);
    CHECK(std::abs(g[1] - 1) < .03);
    CHECK(r.report(source) == a);
    // A score without buffers draws the same rand() value.
    CHECK(reportScalar(a, "rand") == reportScalar(r.report("report('rand', rand())"), "rand"));
    r.context.seed = 2;
    CHECK(field(r.report(source), "first") != field(a, "first"));
}

TEST_CASE("buffer: indexing, slicing and shape follow Lua positions") {
    Rig r;
    const auto out = r.report(R"(
        local b = buffer.arange(10)
        local seen = 0
        for i, v in ipairs(b) do seen = seen + v end
        report("index", b[1], b[10], seen, #b)
        report("nil", b[0] == nil and b[11] == nil)
        report("sub", b:sub(3, 5):table())
        report("tail", b:sub(-3):table())
        report("neg", b:sub(-4, -3):table())
        report("clamp", b:sub(-100, 2):table())
        report("pad", buffer.array({1, 2}):pad(2, 1):table())
        report("tile", buffer.array({1, 2}):tile(3):table())
        report("cat", buffer.concat(buffer.ones(2), buffer.zeros(1), buffer.full(1, 5)):table())
        report("rev", b:sub(1, 3):reverse():table())
        report("cum", buffer.array({1, 2, 3}):cumsum():table())
        report("diff", buffer.array({1, 4, 9}):diff():table())
    )");
    close(field(out, "index"), {0, 9, 45, 10});
    CHECK(out.find("nil")->asBool());
    close(field(out, "sub"), {2, 3, 4});
    close(field(out, "tail"), {7, 8, 9});
    close(field(out, "neg"), {6, 7});
    close(field(out, "clamp"), {0, 1});
    close(field(out, "pad"), {0, 0, 1, 2, 0});
    close(field(out, "tile"), {1, 2, 1, 2, 1, 2});
    close(field(out, "cat"), {1, 1, 0, 5});
    close(field(out, "rev"), {2, 1, 0});
    close(field(out, "cum"), {1, 3, 6});
    close(field(out, "diff"), {3, 5});
}

TEST_CASE("buffer: statistics, normalization and elementwise math") {
    Rig r;
    const auto out = r.report(R"(
        local b = buffer.array({3, -4, 1, 0})
        report("stats", b:sum(), b:mean(), b:min(), b:max(), b:peak(), b:rms(), b:var(),
               b:std(), b:argmin(), b:argmax(), buffer.dot(b, b))
        report("norm", b:normalize():table())
        report("norm2", b:normalize(0.5):peak())
        report("arith", (b + 1):table(), (1 + b):table(), (2 * b):table(), (b - b):table(),
               (10 - b):table(), (b / 2):table(), (12 / buffer.array({3, 4})):table(),
               (-b):table(), (buffer.array({2, 3}) ^ 2):table(), (2 ^ buffer.array({1, 3})):table())
        local x = buffer.array({0.25, 1, 4})
        report("math", x:sqrt():table(), x:log2():table(), x:log10():sum(), x:exp():sum(),
               x:log():sum(), x:sin():sum(), x:cos():sum(), x:tan():sum(), x:tanh():sum(),
               x:atan():sum(), buffer.array({-1.5, 1.5}):floor():table(),
               buffer.array({-1.5, 1.5}):ceil():table(), buffer.array({-2.5, 2.5}):round():table(),
               b:sign():table(), b:abs():table(), buffer.array({0.1, 1}):db():table(),
               buffer.array({-20, 0}):undb():table(), b:clip(-1, 2):table(),
               b:gt(0):table(), b:lt(0):table(), buffer.minimum(b, 0):table(),
               buffer.maximum(b, buffer.zeros(4)):table(), buffer.atan2(buffer.ones(1), 0):table())
    )");
    close(field(out, "stats"),
          {0, 0, -4, 3, 4, std::sqrt(26 / 4.), 26 / 4., std::sqrt(26 / 4.), 2, 1, 26});
    close(field(out, "norm"), {.75, -1, .25, 0});
    CHECK(reportScalar(out, "norm2") == .5);
    const auto& arith = *out.find("arith");
    close(list(arith.at(0)), {4, -3, 2, 1});
    close(list(arith.at(1)), {4, -3, 2, 1});
    close(list(arith.at(2)), {6, -8, 2, 0});
    close(list(arith.at(3)), {0, 0, 0, 0});
    close(list(arith.at(4)), {7, 14, 9, 10});
    close(list(arith.at(5)), {1.5, -2, .5, 0});
    close(list(arith.at(6)), {4, 3});
    close(list(arith.at(7)), {-3, 4, -1, -0.});
    close(list(arith.at(8)), {4, 9});
    close(list(arith.at(9)), {2, 8});
    const auto& m = *out.find("math");
    close(list(m.at(0)), {.5, 1, 2});
    close(list(m.at(1)), {-2, 0, 2});
    const double xs[] = {.25, 1, 4};
    double l10 = 0, ex = 0, lg = 0, sn = 0, cs = 0, tn = 0, th = 0, at = 0;
    for (double x : xs) {
        l10 += std::log10(x), ex += std::exp(x), lg += std::log(x), sn += std::sin(x);
        cs += std::cos(x), tn += std::tan(x), th += std::tanh(x), at += std::atan(x);
    }
    CHECK(num(m.at(2)) == doctest::Approx(l10));
    CHECK(num(m.at(3)) == doctest::Approx(ex));
    CHECK(num(m.at(4)) == doctest::Approx(lg));
    CHECK(num(m.at(5)) == doctest::Approx(sn));
    CHECK(num(m.at(6)) == doctest::Approx(cs));
    CHECK(num(m.at(7)) == doctest::Approx(tn));
    CHECK(num(m.at(8)) == doctest::Approx(th));
    CHECK(num(m.at(9)) == doctest::Approx(at));
    close(list(m.at(10)), {-2, 1});
    close(list(m.at(11)), {-1, 2});
    close(list(m.at(12)), {-3, 3});
    close(list(m.at(13)), {1, -1, 1, 0});
    close(list(m.at(14)), {3, 4, 1, 0});
    close(list(m.at(15)), {-20, 0});
    close(list(m.at(16)), {.1, 1});
    close(list(m.at(17)), {2, -1, 1, 0});
    close(list(m.at(18)), {1, 0, 1, 0});
    close(list(m.at(19)), {0, 1, 0, 0});
    close(list(m.at(20)), {0, -4, 0, 0});
    close(list(m.at(21)), {3, 0, 1, 0});
    close(list(m.at(22)), {kPi / 2});
}

TEST_CASE("buffer: interpolation matches numpy.interp") {
    Rig r;
    const auto out = r.report(R"(
        local xp, fp = buffer.array({1, 2, 3}), buffer.array({3, 2, 0})
        report("many", buffer.interp(buffer.array({0, 1.5, 2.5, 5, 2}), xp, fp):table())
        report("one", buffer.interp(2.25, xp, fp))
    )");
    close(field(out, "many"), {3, 2.5, 1, 0, 2});
    CHECK(reportScalar(out, "one") == 1.5);
}

TEST_CASE("buffer: FFTs agree with a direct DFT and invert exactly") {
    Rig r;
    const auto out = r.report(R"(
        local x = buffer.array({1, -2, 3.5, 0, 4, -1, 2})
        local X = buffer.fft(x)
        local R = buffer.rfft(x)
        report("fft", X:real():table(), X:imag():table())
        report("rfft", R:real():table(), R:imag():table(), #R)
        report("back", (buffer.irfft(R, #x) - x):peak(), (buffer.ifft(X):real() - x):peak(),
               buffer.ifft(X):imag():peak())
        local z = buffer.complex(x, x:reverse() * 0.5)
        local back = buffer.ifft(buffer.fft(z))
        report("complex", (back:real() - x):peak(), (back:imag() - x:reverse() * 0.5):peak())
        local n = 1024
        local tone = (buffer.arange(n) * (2 * pi * 37 / n)):cos()
        local bins = buffer.rfft(tone):abs()
        report("bin", bins:argmax() - 1, bins:max(), bins:sum() - bins:max())
        local even = buffer.irfft(buffer.rfft(tone))
        report("even", #even, (even - tone):peak())
        local p = buffer.polar(buffer.array({2, 1}), buffer.array({pi / 2, pi}))
        report("polar", p:real():table(), p:imag():table(), p:abs():table(), p:angle():table(),
               p:conj():imag():table())
    )");
    const double x[] = {1, -2, 3.5, 0, 4, -1, 2};
    std::vector<double> re, im;
    for (int k = 0; k < 7; ++k) {
        std::complex<double> s;
        for (int i = 0; i < 7; ++i) s += x[i] * std::polar(1.0, -2 * kPi * k * i / 7);
        re.push_back(s.real());
        im.push_back(s.imag());
    }
    const auto& fft = *out.find("fft");
    close(list(fft.at(0)), re, 1e-12);
    close(list(fft.at(1)), im, 1e-12);
    const auto& rfft = *out.find("rfft");
    close(list(rfft.at(0)), {re.begin(), re.begin() + 4}, 1e-12);
    close(list(rfft.at(1)), {im.begin(), im.begin() + 4}, 1e-12);
    CHECK(num(rfft.at(2)) == 4);
    for (double e : field(out, "back")) CHECK(e < 1e-14);
    for (double e : field(out, "complex")) CHECK(e < 1e-14);
    const auto bin = field(out, "bin");
    CHECK(bin[0] == 37);
    CHECK(bin[1] == doctest::Approx(512));
    CHECK(bin[2] < 1e-9);
    const auto even = field(out, "even");
    CHECK(even[0] == 1024);
    CHECK(even[1] < 1e-14);
    const auto& polar = *out.find("polar");
    close(list(polar.at(0)), {0, -1}, 1e-15);
    close(list(polar.at(1)), {2, 0}, 1e-15);
    close(list(polar.at(2)), {2, 1}, 1e-15);
    close(list(polar.at(3)), {kPi / 2, kPi}, 1e-15);
    close(list(polar.at(4)), {-2, 0}, 1e-15);
}

TEST_CASE("buffer: convolution matches numpy.convolve on both the direct and FFT paths") {
    Rig r;
    const auto out = r.report(R"(
        local a, v = buffer.array({1, 2, 3, 4, 5}), buffer.array({1, 10, 100, 1000})
        report("full", buffer.convolve(a, v):table())
        report("same", buffer.convolve(a, v, "same"):table())
        report("same3", buffer.convolve(a, buffer.array({1, 10, 100}), "same"):table())
        report("valid", buffer.convolve(a, buffer.array({1, 10, 100}), "valid"):table())
        -- Long enough for the FFT path. Compare against the direct sum.
        local x = buffer.noise(3000, 1)
        local h = buffer.normal(700, 2)
        local y = buffer.convolve(x, h)
        local k = 1234
        local direct = 0
        for j = 1, #h do
            local i = k - j + 1
            if i >= 1 and i <= #x then direct = direct + x[i] * h[j] end
        end
        report("long", #y, y[k] - direct, buffer.convolve(h, x):sub(k, k)[1] - direct)
    )");
    close(field(out, "full"), {1, 12, 123, 1234, 2345, 3450, 4500, 5000});
    close(field(out, "same"), {12, 123, 1234, 2345, 3450});
    close(field(out, "same3"), {12, 123, 234, 345, 450});
    close(field(out, "valid"), {123, 234, 345});
    const auto longer = field(out, "long");
    CHECK(longer[0] == 3699);
    CHECK(std::abs(longer[1]) < 1e-10);
    CHECK(std::abs(longer[2]) < 1e-10);
}

TEST_CASE("buffer: resampling keeps a tone in place and equal rates copy exactly") {
    Rig r;
    const auto out = r.report(R"(
        local x = (buffer.time(0.5) * (2 * pi * 1000)):sin()
        local half = x:resample(24000)
        local same = x:resample(48000)
        local spectrum = buffer.rfft(half:sub(4001, 8800)):abs()
        report("half", #half, half:rate(), (spectrum:argmax() - 1) * 24000 / 4800, half:sub(100, -100):peak())
        report("same", (same - x):peak(), same:rate())
        report("up", #buffer.ones(100):with_rate(8000):resample(16000))
    )");
    const auto half = field(out, "half");
    CHECK(half[0] == 12000);
    CHECK(half[1] == 24000);
    CHECK(half[2] == 1000);
    CHECK(half[3] == doctest::Approx(1).epsilon(.01));
    close(field(out, "same"), {0, 48000});
    CHECK(reportScalar(out, "up") == 200);
}

TEST_CASE("buffer: short-time spectra reconstruct the signal and compose spectral edits") {
    Rig r;
    const auto out = r.report(R"(
        local x = (buffer.time(0.25) * (2 * pi * 440)):sin() * 0.5
                + (buffer.time(0.25) * (2 * pi * 6000)):sin() * 0.25
        local frames = buffer.stft(x, 1024, 256)
        report("count", #frames, #frames[1])
        report("identity", (buffer.istft(frames, 256, #x) - x):peak())
        local freqs = buffer.rfftfreq(1024, x:rate())
        local function below(hz) return function(F) return F * freqs:lt(hz) end end
        local function gate(floor) return function(F) return F * F:abs():gt(floor) end end
        local function chain(...)
            local steps = {...}
            return function(F) for _, f in ipairs(steps) do F = f(F) end return F end
        end
        local edit = chain(below(2000), gate(1))
        local edited = {}
        for i, F in ipairs(frames) do edited[i] = edit(F) end
        local y = buffer.istft(edited, 256, #x)
        local function level(b, hz)
            local s = b:sub(1201, 10800)
            local t = buffer.arange(#s) * (2 * pi * hz / 48000)
            return 2 * math.sqrt(buffer.dot(s, t:cos())^2 + buffer.dot(s, t:sin())^2) / #s
        end
        report("levels", level(y, 440), level(y, 6000), level(x, 6000))
    )");
    close(field(out, "count"), {48, 513});
    CHECK(reportScalar(out, "identity") < 1e-12);
    const auto levels = field(out, "levels");
    CHECK(levels[0] == doctest::Approx(.5).epsilon(.01));
    CHECK(levels[1] < 1e-4);
    CHECK(levels[2] == doctest::Approx(.25).epsilon(.01));
}

TEST_CASE("buffer: playback is sample exact at the note's onset and follows the buffer's rate") {
    Rig r;
    r.context.inspectOnly = false;
    const auto program = r.program(R"(
        local ramp = buffer.arange(4800) / 4800
        emit(ramp:play(t), 1, 1, 1)
        local slow = buffer.array({0, 1, 2, 3, 4, 5, 6, 7}):with_rate(24000)
        emit(slow:play(t) * 0.01, 2, 0.5, 1)
    )");
    const auto& score = program.score();
    REQUIRE(score.buffers.size() == 2);
    CHECK(score.buffers[0].line == 3);
    CHECK(score.buffers[0].frames == 4800);
    CHECK(score.buffers[0].sampleRate == 48000);
    CHECK(score.buffers[0].peak == doctest::Approx(4799 / 4800.));
    CHECK(score.buffers[1].sampleRate == 24000);
    CHECK(score.bufferStats.created >= 4);
    CHECK(score.bufferStats.work > 0);
    const auto audio = requireValue(music::render(program));
    const auto& left = audio.channels[0];
    const std::size_t onset = 24000;  // one beat at 120 BPM
    CHECK(left[onset - 1] == 0);
    for (std::size_t i : {std::size_t{0}, std::size_t{1}, std::size_t{257}, std::size_t{4000}})
        CHECK(static_cast<double>(left[onset + i]) ==
              doctest::Approx(double(i) / 4800).epsilon(1e-6));
    CHECK(left[onset + 4800] == 0);  // the buffer has ended
    // At half the rate even frames land on samples and odd ones interpolate.
    const std::size_t second = 48000;
    CHECK(static_cast<double>(left[second + 4]) == doctest::Approx(.02));
    CHECK(static_cast<double>(left[second + 5]) == doctest::Approx(.025));
    CHECK(audio.channels == requireValue(music::render(r.program(R"(
        local ramp = buffer.arange(4800) / 4800
        emit(ramp:play(t), 1, 1, 1)
        local slow = buffer.array({0, 1, 2, 3, 4, 5, 6, 7}):with_rate(24000)
        emit(slow:play(t) * 0.01, 2, 0.5, 1)
    )")))
                                .channels);
    // Signal-rate position: read backwards, and as a stereo pair.
    const auto back = r.hear(R"(
        local ramp = buffer.arange(480) / 480
        emit(stereo(ramp:play(0.01 - t), ramp:play(t * 0.5)), 0, 0.1, 1)
    )");
    CHECK(static_cast<double>(back.channels[0][1]) == doctest::Approx(479 / 480.).epsilon(1e-6));
    CHECK(static_cast<double>(back.channels[1][2]) == doctest::Approx(1 / 480.).epsilon(1e-6));
}

TEST_CASE("buffer: a synthesized room transforms a recording") {
    Rig r;
    r.context.inspectOnly = false;
    r.context.length = 6;  // three seconds at 120 BPM
    // A click at 0.1 s, then a short tone from 0.5 s.
    std::vector<float> dry(48000);
    dry[4800] = 1;
    for (std::size_t i = 24000; i < 33600; ++i)
        dry[i] = static_cast<float>(.5 * std::sin(2 * kPi * 330 * double(i) / 48000) *
                                    std::exp(-double(i - 24000) / 4800));
    r.context.input = recording(48000, dry);
    // The first example of skill/guides/music-buffers.md, verbatim.
    const auto source = R"(
-- An impulse response made from numbers: the direct sound, two early
-- reflections and a noise tail falling 60 dB over 0.8 seconds.
local span = buffer.time(0.8)
local function spike(seconds, gain)
    local k = math.floor(seconds * sample_rate)
    return buffer.full(1, gain):pad(k, #span - k - 1)
end
local tail = buffer.normal(#span, 7) * (span * (-6.9 / 0.8)):exp() * 0.02
local ir = (spike(0, 1) + spike(0.013, 0.5) + spike(0.021, -0.35) + tail):normalize()
local dry = buffer.input(0):resample(sample_rate)
local wet = buffer.convolve(dry, ir)
local mix = dry:pad(0, #ir - 1) * 0.6 + wet * 0.4
report("ir", ir:info())
report("mix", mix:info())
emit(mix:play(t), 0, beat_at(mix:seconds()), 1)
)";
    const auto program = r.program(source);
    const auto& score = program.score();
    REQUIRE(score.buffers.size() == 1);
    CHECK(score.buffers[0].frames == 48000 + 38400 - 1);
    CHECK(score.buffers[0].line == 16);
    const auto audio = requireValue(music::render(program));
    const auto& out = audio.channels[0];
    // The click shows the room itself: the direct sound and two reflections.
    CHECK(static_cast<double>(out[4800]) == doctest::Approx(.6 + .4).epsilon(.05));
    const double first = static_cast<double>(out[4800 + 624]);
    const double second = static_cast<double>(out[4800 + 1008]);
    CHECK(first == doctest::Approx(.4 * .5).epsilon(.15));
    CHECK(second == doctest::Approx(.4 * -.35).epsilon(.15));
    // The tone keeps ringing after the recording ends, then decays.
    const auto energy = [&](std::size_t from, std::size_t to) {
        double sum = 0;
        for (std::size_t i = from; i < to; ++i) sum += double(out[i]) * double(out[i]);
        return sum;
    };
    CHECK(energy(36000, 40800) > 100 * energy(60000, 64800));
    CHECK(energy(60000, 64800) > 0);
    CHECK(energy(76800, 81600) < 1e-20);  // the room is 0.8 s long
    CHECK(tone(out, 24000, 33600, 330, 48000) > tone(out, 24000, 33600, 1000, 48000) * 10);
    // Deterministic, and the same program renders the same audio twice.
    CHECK(requireValue(music::render(program)).channels == audio.channels);
    CHECK(requireValue(music::render(r.program(source))).channels == audio.channels);
    // Everything except the played buffer was released with the Lua state.
    CHECK(score.bufferStats.peakBytes >= 3 * 86399 * 8);
}

TEST_CASE("buffer: a voice that plays a buffer stays offline and says so") {
    Rig r;
    r.context.inspectOnly = false;
    const auto program = r.program(R"(
        local hit = (buffer.time(0.05) * (2 * pi * 220)):sin() * buffer.linspace(1, 0, 2400)
        local voice = instrument("Hit", hit:play(t))
        play(voice, 0, 'C4', 1)
    )");
    const auto e = requireError(music::instrument(program, "Hit"));
    CHECK(e.code == "music.buffer");
    CHECK(e.message.find("live instrument") != std::string::npos);
    CHECK(requireError(music::voiceSource(program, "Hit")).code == "music.buffer");
    // Offline auditions still work, including a key and a single event.
    const auto key = requireValue(music::renderKey(program, {60, "Hit"}));
    CHECK(std::abs(key.channels[0][100]) > 0);
    CHECK(requireValue(music::renderEvent(program, 0)).frames() > 0);
    // The trace names the stage and its position input like sample().
    const auto trace = requireValue(music::trace(program, std::size_t{0}, 4, .01));
    const auto stage = std::find_if(trace.stages.begin(), trace.stages.end(),
                                    [](const auto& s) { return s.op == "buffer"; });
    REQUIRE(stage != trace.stages.end());
    CHECK(stage->line == 3);
    REQUIRE(stage->inputs.size() == 1);
    CHECK(stage->inputs[0].name == "position");
    CHECK(stage->inputs[0].unit == "s");
    CHECK(stage->peak > .5);
}

TEST_CASE("buffer: misuse gives structured errors at the offending line") {
    Rig r;
    struct Case {
        const char* source;
        const char* code;
        const char* text;
    };
    const Case cases[] = {
        {"local x = buffer.zeros(3) + buffer.zeros(4)", "music.buffer", "same length"},
        {"local x = buffer.zeros(3) + buffer.zeros(3):with_rate(44100)", "music.buffer",
         "sample rates"},
        {"local x = buffer.array({1, 0}):log()", "music.buffer", "non-finite value at index 2"},
        {"local x = buffer.ones(2) / buffer.array({1, 0})", "music.buffer", "index 2"},
        {"local x = buffer.array({1e300}) * 1e300", "music.buffer", "non-finite"},
        {"local x = buffer.array({-1}):sqrt()", "music.buffer", "non-finite"},
        {"local x = buffer.ones(2) + sine(440)", "music.buffer", "not a signal"},
        {"emit(buffer.ones(2), 0, 1)", "music.buffer", "not a signal"},
        {"emit(sine(440) * buffer.ones(2), 0, 1)", "music.buffer", "not a signal"},
        {"local x = buffer.ones(2):nope()", "music.buffer", "no method 'nope'"},
        {"local b = buffer.ones(2)\nb[1] = 3", "music.buffer", "in place"},
        {"local x = buffer.ones(2)[1.5]", "music.buffer", "whole number"},
        {"local x = buffer.ones(2):sub(3)", "music.buffer", "no values"},
        {"local x = buffer.array({1, 0/0})", "music.buffer", "finite numbers"},
        {"local x = buffer.array({1, 'a'})", "music.buffer", "finite numbers"},
        {"local x = buffer.array({})", "music.buffer", "at least one"},
        {"local x = buffer.zeros(0)", "music.arguments", "count"},
        {"local x = buffer.zeros(1.5)", "music.arguments", "count"},
        {"local x = buffer.zeros(1e12)", "music.limit", "too many values"},
        {"local x = buffer.arange(1, 1)", "music.buffer", "empty"},
        {"local x = buffer.arange(0, 1, 0)", "music.buffer", "nonzero"},
        {"local x = buffer.rfft(buffer.zeros(5000000))", "music.limit", "4194304"},
        {"local x = buffer.ones(10):resample(500000)", "music.buffer", "1/8 to 8"},
        {"local x = buffer.rfft(buffer.ones(8)):sum()", "music.buffer", "real buffer"},
        {"local x = buffer.rfft(buffer.ones(8))[1]", "music.buffer", "two parts"},
        {"local x = buffer.ones(8):real()", "music.buffer", "complex bins"},
        {"local x = buffer.zeros(4):normalize()", "music.buffer", "silent"},
        {"local x = buffer.input()", "music.input", "audio input"},
        {"local x = buffer.irfft(buffer.ones(4))", "music.buffer", "complex bins"},
        {"local x = buffer.istft({buffer.ones(4), buffer.ones(4)}, 2)", "music.buffer",
         "complex frames"},
        {"local x = buffer.stft(buffer.ones(100), 15, 4)", "music.arguments", "even"},
        {"local x = buffer.stft(buffer.ones(100), 16, 9)", "music.arguments", "hop"},
        {"local x = buffer.interp(buffer.ones(2), buffer.array({1, 1}), buffer.ones(2))",
         "music.buffer", "increase strictly"},
        {"emit(buffer.rfft(buffer.ones(8)):play(t), 0, 1)", "music.buffer", "cannot be played"},
        {"local x = buffer.ones(8):clip(1, 0)", "music.buffer", "low <= high"},
        {"local x = buffer.ones(9):table()", "", ""},
        {"local x = buffer.ones(4):pad(2, -18000)", "music.arguments",
         "after must be 0 or more: pad only adds zeros (got -18000)"},
        {"local x = buffer.ones(4):pad(-1)", "music.arguments", "before must be 0 or more"},
        {"local x = buffer.ones(4):pad(1.5)", "music.arguments", "whole count of zeros (got 1.5)"},
        {"local x = buffer.zeros(2.5)", "music.arguments", "(got 2.5)"},
        {"local x = buffer.mix(10, {buffer.ones(2)})", "music.buffer",
         "buffer.mix entry 1 is not a table"},
        {"local x = buffer.mix(10, {{1, 0}})", "music.buffer", "entry 1 needs a buffer first"},
        {"local x = buffer.mix(10, {{buffer.ones(2), 0}, {buffer.ones(2)}})", "music.buffer",
         "entry 2 needs a whole frame position"},
        {"local x = buffer.mix(10, {{buffer.ones(2), 0.5}})", "music.buffer", "whole frame"},
        {"local x = buffer.mix(10, {{buffer.ones(2), 0, 'loud'}})", "music.buffer", "finite gain"},
        {"local x = buffer.mix(10, {{buffer.ones(2), 0}, {buffer.ones(2):with_rate(44100), 3}})",
         "music.buffer", "entry 2 has rate 44100 Hz, not 48000 Hz"},
        {"local x = buffer.mix(10, {{buffer.ones(2), 0}}, 44100)", "music.buffer",
         "entry 1 has rate 48000 Hz, not 44100 Hz"},
        {"local x = buffer.mix(10, {{buffer.rfft(buffer.ones(4)), 0}})", "music.buffer",
         "complex bins"},
        {"local x = buffer.mix(0, {})", "music.arguments", "length"},
        {"local x = buffer.mix(4, {{buffer.full(2, 1e308), 0}, {buffer.full(2, 1e308), 1}})",
         "music.buffer", "buffer.mix produced a non-finite value at index 2"},
        {"local x = buffer.ones(3):take(buffer.array({1, 4}))", "music.buffer",
         "b:take position 2 is 4, not a whole position in 1..3"},
        {"local x = buffer.ones(3):take(buffer.array({0}))", "music.buffer", "position 1 is 0"},
        {"local x = buffer.ones(3):take(buffer.array({1.5}))", "music.buffer", "1.5"},
        {"local x = buffer.ones(3):take(buffer.rfft(buffer.ones(4)))", "music.buffer",
         "real buffer"},
        {"local x = buffer.where(buffer.ones(3), buffer.ones(2), 0)", "music.buffer",
         "same length"},
        {"local x = buffer.where(buffer.ones(2), buffer.ones(2):with_rate(8000), 0)",
         "music.buffer", "sample rates"},
        {"local x = buffer.ones(2):ge(sine(3))", "music.buffer", "not a signal"},
        {"local x = buffer.rfft(buffer.ones(4)):le(1)", "music.buffer", "real buffers"},
        {"local x = buffer.filter({1}, {0, 1}, buffer.ones(4))", "music.buffer", "a[1]"},
        {"local x = buffer.filter({}, {1}, buffer.ones(4))", "music.limit",
         "1 to 65536 coefficients"},
        {"local x = buffer.filter({1, 'a'}, {1}, buffer.ones(4))", "music.buffer",
         "finite numbers"},
        {"local x = buffer.filter(1, {1}, buffer.ones(4))", "music.arguments", "list of numbers"},
        {"local x = buffer.filter({1}, {1, -2}, buffer.ones(2000))", "music.buffer",
         "buffer.filter produced a non-finite value"},
        {"local x = buffer.ones(70000):table()", "music.limit", "65536"},
    };
    for (const auto& c : cases) {
        CAPTURE(c.source);
        const std::string text = std::string("\n") + c.source + "\nreport('done', true)";
        auto result = music::compile(text, r.context);
        if (!*c.code) {
            CHECK(static_cast<bool>(result));
            continue;
        }
        REQUIRE_FALSE(static_cast<bool>(result));
        const auto& e = result.error();
        CHECK(e.code == c.code);
        CHECK(e.message.find(c.text) != std::string::npos);
        if (e.code != "music.input") {
            REQUIRE(e.loc.has_value());
            CHECK(e.loc->line >= 2);
        }
        CHECK_FALSE(e.hint.empty());
    }
    CHECK(music::detail::liveBufferBytes() == 0);
}

TEST_CASE("buffer: memory and work stay bounded under abuse and nothing leaks") {
    Rig r;
    const auto baseline = music::detail::liveBufferBytes();
    {
        // Dropped garbage is collected when the live limit is reached.
        const auto p = r.program(R"(
            local x
            for i = 1, 30 do x = buffer.zeros(2000000) + i end
            report("last", x[1])
        )");
        CHECK(reportScalar(p.score().report, "last") == 30);
        CHECK(p.score().bufferStats.collections > 0);
        CHECK(p.score().bufferStats.peakBytes <= music::kBufferBytes);
        CHECK(music::detail::liveBufferBytes() == baseline);
    }
    // Buffers that stay reachable cannot exceed the limit.
    auto e = r.error(R"(
        local keep = {}
        for i = 1, 40 do keep[i] = buffer.zeros(4000000) end
    )");
    CHECK(e.code == "music.limit");
    CHECK(e.message.find("128 MiB") != std::string::npos);
    CHECK(music::detail::liveBufferBytes() == baseline);
    // The cumulative work limit stops repeated large operations.
    e = r.error(R"(
        local x = buffer.zeros(1000000)
        for i = 1, 1000 do x = x:sub(1, -2):pad(1) end
    )");
    CHECK(e.code == "music.limit");
    CHECK(e.message.find("work limit") != std::string::npos);
    CHECK(e.hint.find("buffer.mix") != std::string::npos);
    CHECK(music::detail::liveBufferBytes() == baseline);
    // Many tiny operations spend Lua instructions as well as buffer work.
    e = r.error(R"(
        local x = buffer.ones(1)
        while true do x = x + 1 end
    )");
    CHECK(e.code == "music.limit");
    // Large FFT convolutions are charged before they start.
    e = r.error(R"(
        local x = buffer.ones(2000000)
        for i = 1, 100 do local y = buffer.convolve(x, x:sub(1, 1000000)) end
    )");
    CHECK(e.code == "music.limit");
    // A Lua error in the middle of buffer work releases everything.
    e = r.error(R"(
        local a = buffer.normal(100000, 1)
        local frames = buffer.stft(a, 1024, 256)
        error("stop here")
    )");
    CHECK(e.message.find("stop here") != std::string::npos);
    CHECK(music::detail::liveBufferBytes() == baseline);
    // Played buffers are limited and live exactly as long as the program.
    r.context.inspectOnly = false;
    e = r.error(R"(
        for i = 1, 65 do emit(buffer.full(10, i):play(t), 0, 1) end
    )");
    CHECK(e.code == "music.limit");
    CHECK(e.message.find("64") != std::string::npos);
    {
        const auto p = r.program("emit(buffer.ones(1000):play(t), 0, 1)");
        CHECK(music::detail::liveBufferBytes() == baseline + 8000);
    }
    CHECK(music::detail::liveBufferBytes() == baseline);
}

TEST_CASE("buffer: statistics of huge values stay exact or are refused cleanly") {
    Rig r;
    const auto out = r.report(R"(
        local big = buffer.full(4, 1e200)
        local info = big:info()
        report("info", info.peak, info.rms)
        report("stats", big:rms(), big:mean(), big:std(), big:var(), big:peak())
        local edge = buffer.full(2, 1e308)
        report("edge", edge:mean(), edge:rms(), edge:info().rms)
        report("spread", buffer.array({1e200, -1e200}):std(), buffer.array({3e300, 1e300}):mean())
        local X = buffer.complex(buffer.full(3, 3e200), buffer.full(3, 4e200))
        report("complex", X:info().peak, X:info().rms)
        report("tiny", buffer.array({5e-324, 0, -5e-324}):normalize():table())
    )");
    close(field(out, "info"), {1e200, 1e200}, 1e186);
    close(field(out, "stats"), {1e200, 1e200, 0, 0, 1e200}, 1e186);
    close(field(out, "edge"), {1e308, 1e308, 1e308}, 1e294);
    close(field(out, "spread"), {1e200, 2e300}, 1e287);
    close(field(out, "complex"), {5e200, 5e200}, 1e187);
    close(field(out, "tiny"), {1, 0, -1});

    struct Case {
        const char* source;
        const char* code;
        const char* text;
    };
    const Case cases[] = {
        {"local x = buffer.full(2, 1e308):sum()", "music.buffer", "too large"},
        {"local x = buffer.array({1e200, -1e200}):var()", "music.buffer", "too large"},
        {"local x = buffer.complex(buffer.full(2, 1.7e308), buffer.full(2, 1.7e308)):info()",
         "music.buffer", "too large"},
        // A frame of huge samples overflows its bins, as buffer.rfft would.
        {"local x = buffer.stft(buffer.full(64, 1e308), 16, 8)", "music.buffer",
         "buffer.stft frame 1 produced a non-finite value"},
        {"local x = buffer.rfft(buffer.full(16, 1e308))", "music.buffer", "non-finite"},
        // istft keeps stft's frame size limit and the per-buffer value limit.
        {"local F = buffer.complex(buffer.zeros(32770))\n"
         "local x = buffer.istft({F, F}, 2)",
         "music.limit", "65536"},
        {"local F = buffer.complex(buffer.zeros(32769))\nlocal t = {}\n"
         "for i = 1, 16384 do t[i] = F end\nlocal x = buffer.istft(t, 32768)",
         "music.limit", "too many values"},
    };
    for (const auto& c : cases) {
        CAPTURE(c.source);
        const auto e = r.error(c.source);
        CHECK(e.code == c.code);
        CHECK(e.message.find(c.text) != std::string::npos);
        CHECK_FALSE(e.hint.empty());
    }
    CHECK(music::detail::liveBufferBytes() == 0);

    // Played buffers record finite statistics in the score (and its JSON).
    r.context.inspectOnly = false;
    const auto program = r.program(R"(
        emit(buffer.full(100, 1e200):play(t) * 1e-200, 0, 1)
        emit(buffer.array({3e300, -4e300, 0, 0}):play(t) * 1e-300, 1, 1)
    )");
    const auto& score = program.score();
    REQUIRE(score.buffers.size() == 2);
    CHECK(score.buffers[0].peak == doctest::Approx(1e200));
    CHECK(score.buffers[0].rms == doctest::Approx(1e200));
    CHECK(score.buffers[1].peak == doctest::Approx(4e300));
    CHECK(score.buffers[1].rms == doctest::Approx(2.5e300));
    for (const auto& b : score.buffers) CHECK((std::isfinite(b.peak) && std::isfinite(b.rms)));
}

TEST_CASE("buffer: stft and istft of every frame size class round-trip within their charges") {
    Rig r;
    // 1022 = 2 * 7 * 73: a size PocketFFT may run through Bluestein's path.
    const auto out = r.report(R"(
        local x = buffer.normal(6000, 5)
        local result = {}
        for _, size in ipairs({16, 1022, 1024, 4096}) do
            local frames = buffer.stft(x, size, size // 4)
            result[#result + 1] = (buffer.istft(frames, size // 4, #x) - x):peak()
        end
        report("errors", result)
    )");
    for (const double e : field(out, "errors")) CHECK(e < 1e-9);
    CHECK(music::detail::liveBufferBytes() == 0);
}

TEST_CASE("buffer: cancellation stops buffer work") {
    Rig r;
    int calls = 0;
    const std::function<bool()> stop = [&] { return ++calls > 3; };
    const auto e = requireError(music::compile(R"(
        local x = buffer.zeros(10)
        for i = 1, 10 do x = x + 1 end
        report("x", x[1])
    )",
                                               r.context, stop));
    CHECK(e.code == "job.cancelled");
    CHECK(music::detail::liveBufferBytes() == 0);
}

TEST_CASE("buffer: cancellation stops inside one long mix or filter") {
    Rig r;
    // Cancel once the result is allocated: only the periodic checks inside
    // the loop can see it, since the check before the operation passed.
    const auto inside = [](std::int64_t bytes) {
        return std::function<bool()>([bytes] { return music::detail::liveBufferBytes() >= bytes; });
    };
    auto e = requireError(music::compile(R"(
        local x = buffer.mix(4000000, {{buffer.ones(4000000), 0}})
        report("x", x[1])
    )",
                                         r.context, inside(8 * 4000000 + 8 * 4000000)));
    CHECK(e.code == "job.cancelled");
    CHECK(music::detail::liveBufferBytes() == 0);
    e = requireError(music::compile(R"(
        local x = buffer.filter({1, 0.5}, {1, -0.5}, buffer.ones(2000000))
        report("x", x[1])
    )",
                                    r.context, inside(8 * 2000000 + 8 * 2000000)));
    CHECK(e.code == "job.cancelled");
    CHECK(music::detail::liveBufferBytes() == 0);
    // The same calls finish when nothing cancels.
    const auto out = r.report(R"(
        report("mix", buffer.mix(4000000, {{buffer.ones(4000000), 0}})[4000000])
        report("filter", buffer.filter({1}, {1}, buffer.ones(2000000))[2000000])
    )");
    CHECK(reportScalar(out, "mix") == 1);
    CHECK(reportScalar(out, "filter") == 1);
}

TEST_CASE("buffer: a mix list is charged before it is read or copied") {
    Rig r;
    // 128 MB stay live; the 200000-entry scratch list (8 MB) would pass the
    // 128 MiB limit, so the call is refused before any entry is read (each
    // entry here would be "not a table").
    auto e = r.error(R"(
        local keep = buffer.zeros(16000000)
        local places = {}
        for i = 1, 200000 do places[i] = true end
        local x = buffer.mix(1, places)
    )");
    CHECK(e.code == "music.limit");
    CHECK(e.message.find("128 MiB") != std::string::npos);
    CHECK(music::detail::liveBufferBytes() == 0);
    // Every entry is charged.
    const auto p = r.program(R"(
        local places = {}
        local b = buffer.ones(1)
        for i = 1, 1000 do places[i] = {b, i - 1} end
        report("n", #buffer.mix(1000, places))
    )");
    CHECK(reportScalar(p.score().report, "n") == 1000);
    CHECK(p.score().bufferStats.work >= 16 * 1000 + 2000);
    CHECK(music::detail::liveBufferBytes() == 0);
}

// The second example of skill/guides/music-buffers.md, verbatim.
constexpr auto kSpectralEdit =
    R"(-- Keep the low, strong partials of a recording and let the rest go.
local x = buffer.input(0)
local size, hop = 2048, 512
local freqs = buffer.rfftfreq(size, x:rate())
local function below(hz) return function(F) return F * freqs:lt(hz) end end
local function gate(level) return function(F) return F * F:abs():gt(level) end end
local function chain(...)
    local steps = {...}
    return function(F)
        for _, step in ipairs(steps) do F = step(F) end
        return F
    end
end
local edit = chain(below(1800), gate(0.5))
local frames = buffer.stft(x, size, hop)
for i, F in ipairs(frames) do frames[i] = edit(F) end
local y = buffer.istft(frames, hop, #x):resample(sample_rate)
report("edit", {frames = #frames, seconds = y:seconds(), peak = y:peak()})
emit(y:play(t), 0, beat_at(y:seconds()), 1)
)";

TEST_CASE("buffer: the guide's spectral edit plays a recording at another rate") {
    Rig r;
    r.context.inspectOnly = false;
    std::vector<float> mono(44100);
    for (std::size_t i = 0; i < mono.size(); ++i) {
        const double s = double(i) / 44100;
        mono[i] = static_cast<float>(.4 * std::sin(2 * kPi * 440 * s) +
                                     .2 * std::sin(2 * kPi * 5000 * s) +
                                     .0005 * std::sin(2 * kPi * 900 * s));
    }
    r.context.input = recording(44100, mono);
    const auto program = r.program(kSpectralEdit);
    const auto& edit = *program.score().report.find("edit");
    CHECK(num(*edit.find("frames")) == 88);
    CHECK(num(*edit.find("seconds")) == doctest::Approx(1));
    REQUIRE(program.score().buffers.size() == 1);
    CHECK(program.score().buffers[0].sampleRate == 48000);
    CHECK(program.score().buffers[0].frames == 48000);
    const auto audio = requireValue(music::render(program));
    const auto& out = audio.channels[0];
    // 0.1 s to 0.9 s: whole cycles of every tone at 48 kHz.
    CHECK(tone(out, 4800, 43200, 440, 48000) == doctest::Approx(.2).epsilon(.02));
    CHECK(tone(out, 4800, 43200, 5000, 48000) < 1e-4);  // above the cut
    CHECK(tone(out, 4800, 43200, 900, 48000) < 1e-5);   // below the gate
    CHECK(tone(mono, 4410, 39690, 900, 44100) > 2e-4);
}

TEST_CASE("buffer: the guide's short examples compile and sound at any score rate") {
    for (const double rate : {44100., 48000., 96000.}) {
        Rig r;
        r.context.inspectOnly = false;
        r.context.sampleRate = rate;
        const auto audio = r.hear(R"(
local span = buffer.time(0.3)
local hit = (span * (2 * pi * 220)):sin() * buffer.linspace(1, 0, #span)
emit(hit:play(t), 0, beat_at(hit:seconds()), 0.8)
emit(stereo(hit:play(t * 0.5), hit:play(hit:seconds() - t)), 1, 1)
)");
        CHECK(tone(audio.channels[0], 0, std::size_t(.2 * rate), 220, rate) > .1);
        // Backwards on the right: the loudest end of the hit comes last.
        const auto& right = audio.channels[1];
        const auto start = std::size_t(.5 * rate);
        CHECK(std::abs(right[start + std::size_t(.29 * rate)]) >
              std::abs(right[start + std::size_t(.01 * rate)]));
    }
    Rig r;
    std::vector<float> mono(4800, .25f);
    r.context.input = recording(24000, mono);
    const auto out = r.report(R"(
        local x = buffer.input()
        local F = buffer.rfft(x:sub(1, 1024))
        local freqs = buffer.rfftfreq(1024, x:rate())
        report("tilt", #(F * (1 - freqs / x:rate())), buffer.complex(F:abs()):is_complex() and 1 or 0)
    )");
    close(field(out, "tilt"), {513, 1});
}

TEST_CASE("buffer: comparisons, take and where follow NumPy with one-based positions") {
    Rig r;
    const auto out = r.report(R"(
        local x = buffer.array({3, 1, 2, 2})
        report("ge", x:ge(2):table())
        report("le", x:le(2):table())
        report("eq", x:eq(2):table())
        report("ne", x:ne(buffer.array({3, 0, 2, 1})):table())
        report("fn", buffer.ge(2, x):table())
        report("take", x:take(buffer.array({4, 1, -1, 2, 2})):table())
        report("argsorted", x:take(buffer.array({x:argmin(), x:argmax()})):table())
        report("where", buffer.where(x:gt(1.5), x, -x):table())
        report("scalars", buffer.where(x:lt(2), 0, x * 10):table())
        local X = buffer.complex(buffer.array({1, 2}), buffer.array({3, 4}))
        report("ctake", X:take(buffer.array({2, 1})):imag():table())
        report("cwhere", buffer.where(buffer.array({1, 0}), X, 5):real():table())
        report("rate", x:with_rate(1000):take(buffer.array({1})):rate())
    )");
    close(field(out, "ge"), {1, 0, 1, 1});
    close(field(out, "le"), {0, 1, 1, 1});
    close(field(out, "eq"), {0, 0, 1, 1});
    close(field(out, "ne"), {0, 1, 0, 1});
    close(field(out, "fn"), {0, 1, 1, 1});
    close(field(out, "take"), {2, 3, 2, 1, 1});
    close(field(out, "argsorted"), {1, 3});
    close(field(out, "where"), {3, -1, 2, 2});
    close(field(out, "scalars"), {30, 0, 20, 20});
    close(field(out, "ctake"), {4, 3});
    close(field(out, "cwhere"), {1, 5});
    CHECK(reportScalar(out, "rate") == 1000);
    CHECK(music::detail::liveBufferBytes() == 0);
}

TEST_CASE("buffer: mix overlap-adds placed buffers in one pass and cuts at the ends") {
    Rig r;
    const auto out = r.report(R"(
        local a = buffer.array({1, 2, 3})
        report("mix", buffer.mix(6, {{a, 1}, {a, 4, -1}, {a, -2, 2}}):table())
        report("same", (buffer.mix(8, {{a, 2}}) - a:pad(2, 3)):peak())
        report("outside", buffer.mix(3, {{a, 3}, {a, -3}, {a, 100}}):table())
        report("empty", buffer.mix(2, {}):table())
        report("silence", buffer.mix(2, {}):rate())
        report("rates", buffer.mix(2, {}, 1000):rate(), buffer.mix(2, {{a:with_rate(500), 0}}):rate())
    )");
    close(field(out, "mix"), {6, 1, 2, 3, -1, -2});
    CHECK(reportScalar(out, "same") == 0);
    close(field(out, "outside"), {0, 0, 0});
    close(field(out, "empty"), {0, 0});
    CHECK(reportScalar(out, "silence") == 48000);
    close(field(out, "rates"), {1000, 500});
    CHECK(music::detail::liveBufferBytes() == 0);
}

// Placed with pad and + instead, 200 half-second notes in a minute pass the
// limit. Mixed, the work is the length plus the frames written.
TEST_CASE("buffer: 200 placements in a 60 second mix stay well within the work limit") {
    Rig r;
    const auto program = r.program(R"(
        local n = math.floor(0.5 * sample_rate)
        local note = (buffer.time(0.5) * (2 * pi * 220)):sin() * buffer.linspace(1, 0, n)
        local places = {}
        for i = 0, 199 do places[#places + 1] = {note, i * 13920, 0.1} end
        local mix = buffer.mix(math.floor(60 * sample_rate), places)
        report("mix", #mix, mix[1], mix[13921], mix[24001], mix[2794080], mix[2794081])
    )");
    const auto values = field(program.score().report, "mix");
    REQUIRE(values.size() == 6);
    CHECK(values[0] == 2880000);
    const auto note = [](double j) {
        return j < 0 || j >= 24000
                   ? 0.
                   : std::sin(j / 48000 * (2 * kPi * 220)) * (1 + j * (-1. / 23999));
    };
    // One-based Lua positions; placement i starts at frame 13920 i.
    const auto expected = [&](double frame) {
        double sum = 0;
        for (int i = 0; i < 200; ++i) sum += .1 * note(frame - 13920. * i);
        return sum;
    };
    for (const auto& [k, position] : {std::pair{1, 1.}, {2, 13921.}, {3, 24001.}, {4, 2794080.}})
        CHECK(values[static_cast<std::size_t>(k)] ==
              doctest::Approx(expected(position - 1)).epsilon(1e-12));
    CHECK(values[5] == 0);
    // About 2.9 M zeros, 4.8 M written frames and the note's own work.
    const auto work = program.score().bufferStats.work;
    CHECK(work > 7680000);
    CHECK(work < 8000000);
    CHECK(work < music::kBufferWork / 50);
}

TEST_CASE("buffer: pad and unstable filters explain what to do instead") {
    Rig r;
    auto e = r.error("local y = buffer.ones(30000)\nlocal z = y:pad(12000, -18000)");
    CHECK(e.code == "music.arguments");
    CHECK(e.message.find("-18000") != std::string::npos);
    CHECK(e.hint.find("buffer.mix(length, {{b, at}})") != std::string::npos);
    CHECK(e.hint.find("b:sub(1, n)") != std::string::npos);
    REQUIRE(e.loc.has_value());
    CHECK(e.loc->line == 2);
    e = r.error("local y = buffer.filter({1}, {1, -1.5}, buffer.ones(5000))");
    CHECK(e.code == "music.buffer");
    CHECK(e.hint.find("unstable") != std::string::npos);
    e = r.error("local y = buffer.mix(2, {{buffer.full(1, 1e308), 0, 10}})");
    CHECK(e.hint.find("gains") != std::string::npos);
    CHECK(music::detail::liveBufferBytes() == 0);
}

TEST_CASE("buffer: filter matches scipy.signal.lfilter") {
    Rig r;
    const auto out = r.report(R"(
        local impulse = buffer.array({1, 0, 0, 0, 0})
        report("pole", buffer.filter({1}, {1, -0.5}, impulse):table())
        report("scaled", buffer.filter({2}, buffer.array({2, -1}), impulse):table())
        local n = buffer.normal(64, 3)
        local h = buffer.array({0.25, 0.5, 0.25})
        report("fir", (buffer.filter(h, {1}, n) - buffer.convolve(n, h):sub(1, 64)):peak())
        report("x", n:table())
        report("biquad", buffer.filter({0.2, 0.3, 0.1}, {2, -1, 0.5}, n):table())
        report("long", buffer.filter({0, 0, 0, 1}, {1}, impulse):table())
        report("rate", buffer.filter({1}, {1}, n:with_rate(1000)):rate())
    )");
    close(field(out, "pole"), {1, .5, .25, .125, .0625});
    close(field(out, "scaled"), {1, .5, .25, .125, .0625});
    CHECK(reportScalar(out, "fir") < 1e-15);
    close(field(out, "long"), {0, 0, 0, 1, 0});
    CHECK(reportScalar(out, "rate") == 1000);
    // Direct form I with a normalized by a[1].
    const auto x = field(out, "x");
    const double b[] = {.1, .15, .05}, a[] = {1, -.5, .25};
    std::vector<double> y(x.size());
    for (std::size_t i = 0; i < x.size(); ++i) {
        y[i] = b[0] * x[i];
        for (std::size_t k = 1; k < 3 && k <= i; ++k) y[i] += b[k] * x[i - k] - a[k] * y[i - k];
    }
    close(field(out, "biquad"), y, 1e-12);
    CHECK(music::detail::liveBufferBytes() == 0);
}

// The third example of skill/guides/music-buffers.md, verbatim.
constexpr auto kManyNotes =
    R"(-- Two hundred plucks across a minute: mix[at:at + len(y)] += gain * y
local span = buffer.time(0.5)
local function pluck(hz)
    return (span * (2 * pi * hz)):sin() * (span * -8):exp()
end
local notes = {pluck(220), pluck(277.18), pluck(329.63)}
local places = {}
for i = 0, 199 do
    places[#places + 1] = {notes[i % 3 + 1], math.floor(i * 0.29 * sample_rate), 0.2}
end
local mix = buffer.mix(math.floor(60 * sample_rate), places)
-- A plucked string from a feedback comb: y[n] = x[n] + 0.995 y[n - d]
local d = math.floor(sample_rate / 110)
local comb = buffer.mix(d + 1, {{buffer.ones(1), 0}, {buffer.ones(1), d, -0.995}})
local pluck110 = buffer.filter({1}, comb, buffer.noise(d, 3):pad(0, sample_rate - d))
local piece = mix + buffer.mix(#mix, {{pluck110, 0, 0.3}, {pluck110, #mix - #pluck110, 0.3}})
report("piece", piece:info())
emit(piece:normalize(0.9):play(t), 0, beat_at(piece:seconds()), 1)
)";

TEST_CASE("buffer: the guide's mixing example builds a minute within its budgets") {
    for (const double rate : {44100., 48000.}) {
        Rig r;
        r.context.sampleRate = rate;
        r.context.length = 120;  // one minute at 120 BPM
        const auto program = r.program(kManyNotes);
        const auto* piece = program.score().report.find("piece");
        REQUIRE(piece);
        CHECK(num(*piece->find("length")) == std::floor(60 * rate));
        CHECK(num(*piece->find("peak")) > .2);
        CHECK(program.score().bufferStats.work < music::kBufferWork / 4);
    }
    CHECK(music::detail::liveBufferBytes() == 0);
}

// ---------------------------------------------------------------------------
// Grains and streamed spectra (docs/specs/music-buffers.md#parts-made-one-at-a-time)

namespace {
// Catmull-Rom written from its definition, with zeros outside the buffer.
double catmull(const std::vector<double>& v, double frame) {
    if (frame < 0 || frame >= double(v.size())) return 0;
    const auto i = static_cast<std::size_t>(frame);
    const double t = frame - double(i);
    const auto at = [&](std::ptrdiff_t k) {
        const auto j = static_cast<std::ptrdiff_t>(i) + k;
        return j < 0 || j >= static_cast<std::ptrdiff_t>(v.size()) ? 0. : v[std::size_t(j)];
    };
    const double p0 = at(-1), p1 = at(0), p2 = at(1), p3 = at(2);
    return 0.5 * (2 * p1 + (p2 - p0) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t * t +
                  (3 * p1 - p0 - 3 * p2 + p3) * t * t * t);
}
}  // namespace

TEST_CASE("buffer: read gives Catmull-Rom values at fractional positions, as play would") {
    Rig r;
    const auto out = r.report(R"(
        local b = buffer.array({0.5, -1, 2, 0.25, 3}):with_rate(10)
        report("v", b:table())
        local at = buffer.array({-0.05, 0, 0.1, 0.13, 0.25, 0.37, 0.4, 0.45, 0.4999, 0.5, 7})
        report("at", at:table())
        local got = b:read(at)
        report("got", got:table())
        report("rate", got:rate(), #got)
        report("one", b:read(0.13), b:read(-1), b:read(1e300))
    )");
    const auto v = field(out, "v");
    const auto at = field(out, "at");
    const auto got = field(out, "got");
    REQUIRE(got.size() == at.size());
    for (std::size_t i = 0; i < at.size(); ++i)
        CHECK(got[i] == doctest::Approx(catmull(v, at[i] * 10)).epsilon(1e-12));
    CHECK(got[1] == .5);  // whole positions return the value itself
    CHECK(got[2] == -1);
    CHECK(got[0] == 0);  // before the start and from #b / rate on: silence
    CHECK(got[9] == 0);
    CHECK(got[10] == 0);
    close(field(out, "rate"), {48000, 11});  // the positions' rate and length
    close(field(out, "one"), {catmull(v, 1.3), 0, 0});

    // The same positions played and read agree sample for sample.
    r.context.inspectOnly = false;
    {
        const auto program = r.program(R"(
        local b = buffer.normal(3000, 9)
        emit(b:play(t * 0.731 + 0.0005), 0, beat_at(0.04), 1)
        report("read", b:read(buffer.time(0.04) * 0.731 + 0.0005):table())
    )");
        const auto expected = field(program.score().report, "read");
        const auto audio = requireValue(music::render(program));
        REQUIRE(expected.size() == 1920);
        // The renderer fades the last 2 ms of a note; compare before that.
        for (std::size_t i = 0; i < 1800; ++i)
            CHECK(static_cast<double>(audio.channels[0][i]) ==
                  doctest::Approx(static_cast<double>(static_cast<float>(expected[i]))));
    }
    CHECK(music::detail::liveBufferBytes() == 0);
}

TEST_CASE("buffer: a pitched grain from read matches an independent reading") {
    Rig r;
    std::vector<float> mono(4800);
    for (std::size_t i = 0; i < mono.size(); ++i)
        mono[i] = static_cast<float>(std::sin(2 * kPi * 330 * double(i) / 48000) *
                                     (0.5 + 0.5 * std::cos(double(i) / 700)));
    r.context.input = recording(48000, mono);
    const auto out = r.report(R"(
        local x = buffer.input(0)
        local times = buffer.time(0.02)
        local g = x:read(times * 1.5 + 0.01) * buffer.hann(#times)
        report("g", g:table())
    )");
    const auto g = field(out, "g");
    REQUIRE(g.size() == 960);
    std::vector<double> source(mono.begin(), mono.end());
    for (std::size_t j = 0; j < g.size(); ++j) {
        const double window = 0.5 - 0.5 * std::cos(2 * kPi * double(j) / 959);
        const double position = (double(j) / 48000 * 1.5 + 0.01) * 48000;
        CHECK(g[j] ==
              doctest::Approx(catmull(source, position) * window).epsilon(1e-9).scale(1e-12));
    }
}

TEST_CASE("buffer: a streamed mix equals the list form and checks every part") {
    Rig r;
    const auto out = r.report(R"(
        local a, b = buffer.linspace(1, 2, 5), buffer.array({-1, 3})
        local parts = {{a, 2, 0.5}, {b, -1}, {a, 8, -2}, {b, 9}}
        report("list", buffer.mix(10, parts):table())
        local s = buffer.mix(10, 4, function(i) return parts[i][1], parts[i][2], parts[i][3] end)
        report("stream", s:table())
        report("skip", buffer.mix(4, 3, function(i) if i == 2 then return nil end return b, i end):table())
        report("none", buffer.mix(3, 0, function() error("not called") end):table())
        report("silent rate", buffer.mix(3, 0, function() end):rate())
        local slow = buffer.ones(2):with_rate(100)
        report("rate", buffer.mix(4, 1, function() return slow, 1 end):rate(),
               buffer.mix(4, 1, function() return slow, 1 end, 100):rate())
    )");
    close(field(out, "stream"), field(out, "list"));
    close(field(out, "list"), {3, 0, .5, .625, .75, .875, 1, 0, -2, -3.5});
    close(field(out, "skip"), {0, -1, 3, -1});
    close(field(out, "none"), {0, 0, 0});
    CHECK(reportScalar(out, "silent rate") == 48000);
    close(field(out, "rate"), {100, 100});

    struct Case {
        const char* source;
        const char* code;
        const char* text;
    };
    const Case cases[] = {
        {"local x = buffer.mix(4, 2, function(i) return i end)", "music.buffer",
         "buffer.mix part 1 needs a buffer"},
        {"local x = buffer.mix(4, 2, function(i) if i == 2 then return {} end return "
         "buffer.ones(1), 0 end)",
         "music.buffer", "buffer.mix part 2 needs a buffer"},
        {"local x = buffer.mix(4, 1, function() return buffer.ones(1), 0.5 end)", "music.buffer",
         "whole frame"},
        {"local x = buffer.mix(4, 1, function() return buffer.ones(1), 0, 'loud' end)",
         "music.buffer", "finite gain"},
        {"local x = buffer.mix(4, 1, function() return buffer.rfft(buffer.ones(16)), 0 end)",
         "music.buffer", "complex bins"},
        {"local x = buffer.mix(4, 2, function(i) return buffer.ones(1):with_rate(1000 * i), 0 end)",
         "music.buffer", "part 2 has rate 2000 Hz, not 1000 Hz"},
        {"local x = buffer.mix(4, 1, function() return buffer.ones(1), 0 end, 100)", "music.buffer",
         "not 100 Hz"},
        {"local x = buffer.mix(4, 1.5, function() end)", "music.arguments", "count"},
        {"local x = buffer.mix(4, 2, 'f')", "music.arguments", "function"},
        {"local x = buffer.mix(4, 1, function() return buffer.full(1, 1e308), 0, 1e308 end)",
         "music.buffer", "non-finite"},
        {"local x = buffer.mix(4, 3, function(i)\n  if i == 3 then error('grain failed') end\n  "
         "return buffer.ones(1), 0\nend)",
         "music.score", "grain failed"},
    };
    for (const auto& c : cases) {
        CAPTURE(c.source);
        const auto e = r.error(c.source);
        CHECK(e.message.find(c.text) != std::string::npos);
        if (std::string_view(c.code) != "music.score") CHECK(e.code == c.code);
        CHECK(music::detail::liveBufferBytes() == 0);
    }
}

TEST_CASE("buffer: a streamed istft equals the list form and checks every frame") {
    Rig r;
    const auto out = r.report(R"(
        local x = buffer.normal(3000, 4)
        local frames = buffer.stft(x, 256, 64)
        local list = buffer.istft(frames, 64, #x)
        local calls = 0
        local stream = buffer.istft(#frames, 64, function(k) calls = calls + 1; return frames[k] end, #x)
        report("same", (list - stream):peak(), (stream - x):peak(), calls, #stream)
        report("default", #buffer.istft(#frames, 64, function(k) return frames[k] end))
    )");
    const auto same = field(out, "same");
    CHECK(same[0] == 0);  // bit for bit
    CHECK(same[1] < 1e-12);
    CHECK(same[2] == 48);
    CHECK(same[3] == 3000);
    CHECK(reportScalar(out, "default") == 47 * 64);

    struct Case {
        const char* source;
        const char* code;
        const char* text;
    };
    const char* frames = "local F = buffer.stft(buffer.normal(1000, 1), 64, 16)\n";
    const Case cases[] = {
        {"local y = buffer.istft(4, 16, function(k) return buffer.ones(33) end)", "music.buffer",
         "frame 1 is not complex bins"},
        {"local y = buffer.istft(4, 16, function(k) if k == 3 then return 1 end return F[k] end)",
         "music.buffer", "frame 3 is not complex bins"},
        {"local G = buffer.stft(buffer.normal(1000, 1), 128, 16)\n"
         "local y = buffer.istft(4, 16, function(k) return k == 2 and G[1] or F[k] end)",
         "music.buffer", "frame 2 has 65 bins at 48000 Hz; the first had 33 at 48000 Hz"},
        {"local y = buffer.istft(4, 16, function(k) return k == 4 and F[k]:with_rate(100) or F[k] "
         "end)",
         "music.buffer", "frame 4 has 33 bins at 100 Hz"},
        {"local y = buffer.istft(1, 16, function(k) return F[k] end)", "music.arguments",
         "2 to 1048576"},
        {"local y = buffer.istft(4, 40, function(k) return F[k] end)", "music.arguments", "hop"},
        {"local y = buffer.istft(4, 16, function(k) return F[k] end, 49)", "music.arguments",
         "last centre"},
        {"local y = buffer.istft(4, 16, function(k) return buffer.rfft(buffer.ones(8)) end)",
         "music.buffer", "too short"},
        {"local y = buffer.istft(4e6, 16, function(k) return F[1] end)", "music.arguments",
         "1048576"},
        {"local y = buffer.istft(300000, 16, function(k) return F[1] end)", "music.limit",
         "work limit"},
    };
    for (const auto& c : cases) {
        CAPTURE(c.source);
        const auto e = r.error(std::string(frames) + c.source);
        CHECK(e.code == c.code);
        CHECK(e.message.find(c.text) != std::string::npos);
        CHECK(music::detail::liveBufferBytes() == 0);
    }
}

TEST_CASE("buffer: streamed parts need the memory of one part, not of all of them") {
    Rig r;
    // 1000 half-second grains are 192 MB of values: past 128 MiB as a list,
    // and a few MiB streamed.
    constexpr auto kList = R"(
        local x = buffer.normal(48000, 2)
        local times = buffer.time(0.5)
        local places = {}
        for i = 1, 1000 do
            places[i] = {x:read(times * (1 + i % 3 * 0.25) + i % 7 * 0.05), (i - 1) * 2400, 0.01}
        end
        report("n", #buffer.mix(48000 * 50, places))
    )";
    auto e = r.error(kList);
    CHECK(e.code == "music.limit");
    CHECK(e.message.find("128 MiB") != std::string::npos);
    CHECK(music::detail::liveBufferBytes() == 0);
    const auto p = r.program(R"(
        local x = buffer.normal(48000, 2)
        local times = buffer.time(0.5)
        local y = buffer.mix(48000 * 50, 1000, function(i)
            return x:read(times * (1 + i % 3 * 0.25) + i % 7 * 0.05), (i - 1) * 2400, 0.01
        end)
        report("n", #y)
    )");
    CHECK(reportScalar(p.score().report, "n") == 2400000);
    const auto& stats = p.score().bufferStats;
    // The result (19.2 MB) and the source dominate; garbage parts are
    // collected as they go rather than at the limit.
    CHECK(stats.peakBytes < 64u << 20);
    CHECK(stats.collections == 0);
    // 16 per part plus the frames written, the result and each grain's reads.
    CHECK(stats.work > 1000 * (16 + 24000 + 4 * 24000));
    CHECK(music::detail::liveBufferBytes() == 0);

    // A 6000-frame stretch keeps no list of frames.
    const auto s = r.program(R"(
        local F = buffer.stft(buffer.normal(48000, 3), 1024, 256)
        local y = buffer.istft(6000, 256, function(k) return F[k % #F + 1] * 0.5 end)
        report("seconds", y:seconds())
    )");
    CHECK(reportScalar(s.score().report, "seconds") == doctest::Approx(5999 * 256 / 48000.));
    CHECK(s.score().bufferStats.peakBytes < 40u << 20);  // 6000 frames are 49 MB
    CHECK(music::detail::liveBufferBytes() == 0);
}

TEST_CASE("buffer: cancellation stops a streamed mix or istft between parts") {
    Rig r;
    // Each part is one prepared buffer: no buffer work happens inside the
    // function, so only the checks between parts can see the request.
    for (const char* source : {
             R"(local g = buffer.ones(100)
                local y = buffer.mix(1000000, 100000, function(i) return g, i end))",
             R"(local F = buffer.stft(buffer.ones(1000), 64, 16)
                local y = buffer.istft(200000, 16, function(k) return F[1] end))",
         }) {
        CAPTURE(source);
        int calls = 0;
        const std::function<bool()> stop = [&] { return ++calls > 40; };
        const auto e = requireError(music::compile(source, r.context, stop));
        CHECK(e.code == "job.cancelled");
        CHECK(music::detail::liveBufferBytes() == 0);
    }
}

// The grain and freeze examples of skill/guides/music-buffers.md, verbatim.
constexpr auto kGrainCloud =
    R"(-- 900 grains in 12 seconds, drifting through the recording in a chord.
local x = buffer.input(0)
local sr = x:rate()
local times = buffer.time(0.09, sr)              -- 90 ms of read times
local window = buffer.hann(#times):with_rate(sr)
local n = math.floor(12 * sr)
local semis = {0, 7, 12, -12, 19}
local cloud = buffer.mix(n, 900, function(i)
    local from = (0.1 + 0.8 * i / 900) * x:seconds() + (rand() - 0.5) * 0.25
    local ratio = 2 ^ (semis[i % 5 + 1] / 12)
    local at = math.floor((i - 1) / 900 * (n - #times) + (rand() - 0.5) * 0.02 * sr)
    return x:read(times * ratio + from) * window, at, 0.12 + 0.08 * rand()
end)
report("cloud", cloud:info())
emit(cloud:play(t), 0, beat_at(cloud:seconds()), 1)
)";
constexpr auto kDriftingFreeze =
    R"(local x = buffer.input(0, 0, 4)                  -- at most four seconds
local size, hop = 2048, 512
local F = buffer.stft(x, size, hop)
local mags, steps = {}, {}
for j = 1, #F do mags[j] = F[j]:abs() end
for j = 1, #F - 1 do steps[j] = F[j + 1]:angle() - F[j]:angle() end
local frames = math.floor(12 * x:rate() / hop)   -- twelve seconds out
local knots = buffer.array({0, 0.15, 0.4, 0.75, 1})
local places = buffer.array({0, 0.3, 0.45, 0.45, 0.9})
local phase = F[1]:angle()
local y = buffer.istft(frames, hop, function(k)
    local p = 1 + buffer.interp((k - 1) / (frames - 1), knots, places) * (#F - 2)
    local j = math.floor(p)
    local f = p - j
    local frame = buffer.polar(mags[j] * (1 - f) + mags[j + 1] * f, phase)
    phase = phase + steps[j]
    return frame
end)
report("freeze", y:info())
emit(y:play(t), 0, beat_at(y:seconds()), 1)
)";

TEST_CASE("buffer: the guide's grain cloud and freeze run over a recording at either rate") {
    for (const double rate : {44100., 48000.}) {
        CAPTURE(rate);
        Rig r;
        r.context.inspectOnly = false;
        r.context.length = 26;  // 13 s at 120 BPM
        std::vector<float> mono(static_cast<std::size_t>(3 * rate));
        for (std::size_t i = 0; i < mono.size(); ++i) {
            const double s = double(i) / rate;
            mono[i] = static_cast<float>(0.5 * std::sin(2 * kPi * 220 * s) * std::exp(-s) +
                                         0.2 * std::sin(2 * kPi * 1320 * s));
        }
        r.context.input = recording(rate, mono);
        {
            const auto program = r.program(kGrainCloud);
            const auto& cloud = *program.score().report.find("cloud");
            CHECK(num(*cloud.find("length")) == std::floor(12 * rate));
            CHECK(num(*cloud.find("rate")) == rate);
            CHECK(num(*cloud.find("rms")) > 0.01);
            const auto& stats = program.score().bufferStats;
            CHECK(stats.work < music::kBufferWork / 8);
            CHECK(stats.peakBytes < 32u << 20);
            // What plays is the cloud itself.
            const auto audio = requireValue(music::render(program));
            double squares = 0;
            for (std::size_t i = 0; i < 575000; ++i)
                squares += double(audio.channels[0][i]) * double(audio.channels[0][i]);
            CHECK(std::sqrt(squares / 575000) ==
                  doctest::Approx(num(*cloud.find("rms"))).epsilon(0.05));
        }
        {
            const auto program = r.program(kDriftingFreeze);
            const auto& freeze = *program.score().report.find("freeze");
            CHECK(num(*freeze.find("seconds")) == doctest::Approx(12).epsilon(0.002));
            CHECK(num(*freeze.find("rms")) > 0.05);
            const auto& stats = program.score().bufferStats;
            CHECK(stats.work < music::kBufferWork / 2);
            CHECK(stats.peakBytes < 48u << 20);
            const auto audio = requireValue(music::render(program));
            // Held on one moment (4.8 s to 9 s), the steady 1320 Hz partial
            // keeps its level; the decaying 220 Hz one stays where it was.
            CHECK(tone(audio.channels[0], 264000, 408000, 1320, 48000) ==
                  doctest::Approx(0.1).epsilon(0.1));
            const double held = tone(audio.channels[0], 264000, 336000, 220, 48000);
            CHECK(
                held ==
                doctest::Approx(tone(audio.channels[0], 336000, 408000, 220, 48000)).epsilon(0.05));
        }
        CHECK(music::detail::liveBufferBytes() == 0);
    }
}
