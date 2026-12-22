// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <functional>
#include <limits>
#include <numbers>
#include <thread>
#include <vector>

#include "playrate/playrate_dsp.h"
#include "playrate/playrate_timeline.h"
#include "signalsmith-stretch/signalsmith-stretch.h"
#include "supple/dsp/dsp.h"

using namespace supple::engine::detail;

namespace {
struct Source {
    double frequency = .01;
    bool constant = false;
    static float read(const void* context, int channel, std::int64_t frame) noexcept {
        const auto& s = *static_cast<const Source*>(context);
        return (channel == 0 ? 1.f : -1.f) *
               (s.constant ? .25f
                           : static_cast<float>(.4 * std::sin(2 * std::numbers::pi * s.frequency *
                                                              double(frame))));
    }
    static const float* fetch(const void* context, std::size_t channel, std::int64_t first,
                              std::span<float> scratch) noexcept {
        for (std::size_t i = 0; i < scratch.size(); ++i)
            scratch[i] =
                read(context, static_cast<int>(channel), first + static_cast<std::int64_t>(i));
        return scratch.data();
    }
    RateSource reader() const { return {this, fetch, 2}; }
};

double square(const void*, double sample) noexcept { return sample < 100 ? .25 : 4; }

const float* impulse(const void*, std::size_t, std::int64_t first,
                     std::span<float> scratch) noexcept {
    for (std::size_t i = 0; i < scratch.size(); ++i)
        scratch[i] = first + static_cast<std::int64_t>(i) == 12000 ? 1.f : 0.f;
    return scratch.data();
}

void clockRun(PlayrateClock& clock, std::span<double> output) SUPPLE_RT { clock.advance(output); }

// An executor that advances its timeline `step` frames per ensure().
void stepTo(PlayrateTimeline& timeline, std::int64_t last, std::int64_t step) {
    while (timeline.nextFrame() <= last)
        timeline.ensure(std::min(last, timeline.nextFrame() + step - 1));
}

// Frames in [first, end) whose phase or rate differ from the reference's.
int differing(const PlayrateTimeline& timeline, const PlayrateTimeline& reference,
              std::int64_t first, std::int64_t end) {
    int count = 0;
    for (auto at = first; at < end; ++at)
        if (timeline.absolutePhase(at) != reference.absolutePhase(at) ||
            timeline.rate(at) != reference.rate(at))
            ++count;
    return count;
}

// Engine::Impl::applyScalarRate's queueing, which a test can stall after.
void queueScalar(ScalarPublication& publication, const ScalarRateEdit& edit,
                 PlayrateTimeline& renderer, PlayrateTimeline& live) {
    REQUIRE(renderer.scalarEdits.free() > 0);
    REQUIRE(live.scalarEdits.free() > 0);
    publication.open(edit.sequence);
    REQUIRE(renderer.scalarEdits.push(edit));
    REQUIRE(live.scalarEdits.push(edit));
}

void stretchRun(StretchReader& reader, RateSource source, double rate, std::span<float> left,
                std::span<float> right) SUPPLE_RT {
    supple::dsp::DenormalGuard denormals;
    while (!left.empty()) {
        float* outputs[] = {left.data(), right.data()};
        const bool ok =
            reader.process(source, reader.inputPosition() + rate * kRateQuantum, outputs);
        // No doctest/logging inside the RT annotation.
        if (!ok) {
            left[0] = std::numeric_limits<float>::quiet_NaN();
            return;
        }
        left = left.subspan(kRateQuantum);
        right = right.subspan(kRateQuantum);
    }
}

void start(StretchReader& reader, RateSource source, double rate, std::uint32_t budget) {
    reader.seek(source, 0, rate);
    for (int tries = 0; !reader.ready() && tries < 1000; ++tries) reader.prime(source, budget);
    REQUIRE(reader.ready());
}

// Moves the cursor ahead to `to` in legal advances, priming while it can.
bool walkTo(StretchReader& reader, RateSource source, double to, std::span<float* const> out) {
    for (double left; (left = to - reader.inputPosition()) > 0;) {
        const double end = left > 256 ? reader.inputPosition() + std::min(256., left - 16) : to;
        if (!(reader.ready() ? reader.process(source, end, out) : reader.primeTo(source, end)))
            return false;
    }
    return true;
}

double amplitude(std::span<const float> samples, double frequency) {
    double real = 0, imaginary = 0;
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const double phase = 2 * std::numbers::pi * frequency * double(i);
        real += double(samples[i]) * std::cos(phase);
        imaginary += double(samples[i]) * std::sin(phase);
    }
    return 2 * std::hypot(real, imaginary) / double(samples.size());
}
// Phase variation can cancel a long-window complex amplitude while preserving
// energy and pitch. Average short-window tone power against total steady
// energy.
double toneEnergyRatio(std::span<const float> samples, double frequency) {
    double total = 0, tone = 0;
    for (float value : samples) total += double(value) * double(value);
    for (std::size_t at = 0; at < samples.size(); at += 1024) {
        const auto window = samples.subspan(at, std::min<std::size_t>(1024, samples.size() - at));
        const auto value = amplitude(window, frequency);
        tone += .5 * value * value * double(window.size());
    }
    return total > 0 ? tone / total : 0;
}

using Stretch = signalsmith::stretch::SignalsmithStretch<float>;
using Channels = std::vector<std::vector<float>>;

// Deterministic, nonconstant sound with exact silences [a,b) and [c,e). The
// silences hold -0.0 and two whispers that are not blank, though one lies
// below the noise floor and the other's square underflows.
struct Scene {
    std::int64_t block = 0, a = 0, b = 0, c = 0, e = 0;
    Scene() = default;
    Scene(int blockSamples, bool gaps)
        : block(blockSamples),
          a(3 * block + 17),
          b(gaps ? a + 12 * block + 5 : a),
          c(b + 4 * block),
          e(gaps ? c + 2 * block + 7 : c) {}
    float operator()(std::size_t channel, std::int64_t frame) const noexcept {
        if ((frame >= a && frame < b) || (frame >= c && frame < e))
            return frame == a + 6 * block + 3   ? 1e-9f
                   : frame == a + 9 * block + 1 ? -1e-25f
                   : frame % 3                  ? 0.f
                                                : -0.f;
        auto h = static_cast<std::uint32_t>(frame) * 2654435761u +
                 static_cast<std::uint32_t>(channel) * 0x9e3779b9u;
        h = (h ^ (h >> 15)) * 0x2c1b3c6du;
        h ^= h >> 12;
        const double t = double(frame), k = double(channel);
        return static_cast<float>(.3 * std::sin(t * (.05 + .01 * k) + 2e-6 * t * t) +
                                  .1 * std::sin(t * .9 + k) +
                                  .05 * (double(h >> 8) * 0x1p-24 - .5));
    }
    Channels read(std::size_t channels, std::int64_t first, std::size_t count) const {
        Channels input(channels, std::vector<float>(count));
        for (std::size_t channel = 0; channel < channels; ++channel)
            for (std::size_t i = 0; i < count; ++i)
                input[channel][i] = (*this)(channel, first + static_cast<std::int64_t>(i));
        return input;
    }
    static const float* fetch(const void* context, std::size_t channel, std::int64_t first,
                              std::span<float> scratch) noexcept {
        for (std::size_t i = 0; i < scratch.size(); ++i)
            scratch[i] = (*static_cast<const Scene*>(context))(channel, first + std::int64_t(i));
        return scratch.data();
    }
};

std::uint32_t bits(float value) noexcept { return std::bit_cast<std::uint32_t>(value); }

// The unsplit D=0 streaming reference beside a spread stretch with
// StretchReader's D, given identical calls as production makes them: reset
// and seek on inputLatency() frames of history, then 64-frame outputs. Each
// quantum is checked as it is produced: after a seek the spread output holds
// D silent frames, then replays the reference D frames late, bit for bit (a
// D-frame delay line per channel). A reader's quantum, when given, must match
// the spread one bit for bit too.
struct Unsplit {
    std::size_t channels;
    Stretch zero{11}, spread{11};
    Scene scene;
    int d = 0;
    double cursor = 0;
    Channels delay;                // the reference's latest D frames, by frame % D
    int sinceSeek = 0, seeks = 0;  // output frames since the latest seek; seeks so far
    int midCall = 0;               // calls whose input resumes sound past their first frame
    double power = 0, frames = 0;  // of the reference's channel 0
    Unsplit(double sampleRate, std::size_t channelCount, bool gaps = true)
        : channels(channelCount) {
        zero.presetStreaming(int(channels), float(sampleRate), 0);
        d = StretchReader(sampleRate, channels).lookahead() - zero.outputLatency();
        spread.presetStreaming(int(channels), float(sampleRate), d);
        scene = Scene(zero.blockSamples(), gaps);
        REQUIRE(d > 0);
        delay.assign(channels, std::vector<float>(static_cast<std::size_t>(d)));
        CHECK(d % kRateQuantum == 0);
        CHECK(d <= zero.intervalSamples());
        CHECK(spread.outputLatency() == zero.outputLatency() + d);
        CHECK(spread.inputLatency() == zero.inputLatency());
    }
    void seek(double at, double rate) {
        cursor = at;
        const int history = zero.inputLatency();
        const auto input = scene.read(channels, std::int64_t(std::floor(at)) - history,
                                      static_cast<std::size_t>(history));
        for (Stretch* stretch : {&zero, &spread}) {
            stretch->reset(11);
            stretch->seek(input, history, rate);
        }
        sinceSeek = 0;
        ++seeks;
    }
    void call(double end, std::span<float* const> played = {}) {
        supple::dsp::DenormalGuard denormals;
        const auto from = std::int64_t(std::floor(cursor)), to = std::int64_t(std::floor(end));
        for (const auto sound : {scene.b, scene.e}) midCall += from < sound && sound < to;
        const auto input = scene.read(channels, from, static_cast<std::size_t>(to - from));
        Channels reference(channels, std::vector<float>(kRateQuantum)), late = reference;
        zero.process(input, int(to - from), reference, kRateQuantum);
        spread.process(input, int(to - from), late, kRateQuantum);
        for (std::size_t c = 0; c < channels; ++c) {
            for (int i = 0; i < kRateQuantum; ++i) {
                const int frame = sinceSeek + i;
                float& delayed = delay[c][static_cast<std::size_t>(frame % d)];
                const float got = late[c][static_cast<std::size_t>(i)];
                if (frame < d ? got != 0 : bits(got) != bits(delayed))
                    FAIL("spread at seek " << seeks << ", channel " << c << ", frame " << frame
                                           << " got " << bits(got) << ", expected "
                                           << (frame < d ? 0u : bits(delayed)));
                if (!played.empty() && bits(played[c][i]) != bits(got))
                    FAIL("reader at seek " << seeks << ", channel " << c << ", frame " << frame
                                           << " got " << bits(played[c][i]) << ", expected "
                                           << bits(got));
                delayed = reference[c][static_cast<std::size_t>(i)];
            }
        }
        for (float v : reference[0]) power += double(v) * double(v);
        frames += kRateQuantum;
        sinceSeek += kRateQuantum;
        cursor = end;
    }
    // Sound into the long silence and out again (zero-length calls just after
    // audio, deep in the silence and after the resumed sound), then a reseek
    // whose history is quiet and whose sound resumes 7 frames into a call.
    void play(const auto& rate) {
        seek(0, rate(0));
        while (cursor < double(scene.b + 3 * scene.block)) {
            const double from = cursor;
            call(cursor + rate(cursor) * kRateQuantum);
            for (const auto hold : {scene.a, scene.a + 5 * scene.block, scene.b})
                if (from < double(hold) && double(hold) <= cursor) call(cursor);
        }
        seek(double(scene.e - 7), rate(double(scene.e)));
        while (cursor < double(scene.e + 2 * scene.block))
            call(cursor + rate(cursor) * kRateQuantum);
    }
    void checkSound() const { CHECK(power > 1e-3 * frames); }
};

}  // namespace

TEST_CASE(
    "playrate clock: fractional consumption and ramps ignore caller "
    "partitioning") {
    for (const double rate : {.25, .731, 1., 1.137, 4.}) {
        PlayrateClock whole, split;
        whole.reset(-123.5, rate);
        split.reset(-123.5, rate);
        whole.setRate(2.371, 480);
        split.setRate(2.371, 480);
        std::array<double, 4097> a{}, b{};
        clockRun(whole, a);
        std::size_t at = 0;
        for (std::size_t chunk : {1, 63, 137, 1024, 3, 2048, 820}) {
            clockRun(split, std::span(b).subspan(at, chunk + 1));
            at += chunk;
        }
        REQUIRE(at == 4096);
        CHECK(a == b);
        CHECK(whole.timeline() == split.timeline());
        CHECK(whole.rate() == 2.371);
        CHECK(a[1] - a[0] == doctest::Approx(rate));
    }
}

TEST_CASE(
    "playrate clock: authored square steps are immediate and crossings "
    "are device offsets") {
    PlayrateClock clock;
    clock.reset(0, 1);
    clock.setEnvelope(square, nullptr);
    std::array<double, 465> points{};
    clockRun(clock, points);
    CHECK(points[400] == 100);
    CHECK(points[401] == 104);
    CHECK(PlayrateClock::crossing(points, 100) == 400);
    CHECK(PlayrateClock::crossing(points, 101) == 401);
    CHECK(PlayrateClock::crossing(points, -1) == 0);
    CHECK(PlayrateClock::crossing(points, 1e6) == points.size());
    clock.setEnvelope(nullptr, nullptr);
    clock.reset(9.25, 1);
    std::array<double, 1025> unity{};
    clockRun(clock, unity);
    for (std::size_t i = 0; i < unity.size(); ++i) CHECK(unity[i] == 9.25 + double(i));
}

TEST_CASE(
    "tape reader: exact unity, fractional DC, stereo linking and "
    "anti-alias cutoff") {
    TapeReader tape(2);
    auto tapeAt = [&](RateSource source, double pos, double rate) {
        std::array<double, 65> positions{};
        for (std::size_t i = 0; i < positions.size(); ++i) positions[i] = pos + double(i) * rate;
        std::array<float, 64> left{}, right{};
        float* outputs[] = {left.data(), right.data()};
        REQUIRE(tape.process(source, positions, outputs));
        return std::array<float, 2>{left[0], right[0]};
    };
    Source source;
    for (int i = -100; i < 100; ++i) {
        auto value = tapeAt(source.reader(), i, 1);
        CHECK(value[0] == Source::read(&source, 0, i));
        CHECK(value[1] == -value[0]);
    }
    source.constant = true;
    for (double rate : {.25, 1.137, 2., 4.}) {
        const auto value = tapeAt(source.reader(), 100.333, rate);
        CHECK(value[0] == doctest::Approx(.25).epsilon(1e-6));
        CHECK(value[1] == -value[0]);
    }
    source.constant = false;
    // At 4x, source .3 cycles/sample must not fold to device .2 cycles/sample.
    source.frequency = .3;
    double aliasPeak = 0;
    for (int i = 0; i < 2048; ++i)
        aliasPeak = std::max(aliasPeak, std::abs(double(tapeAt(source.reader(), i * 4., 4)[0])));
    CHECK(aliasPeak < .0001);
    source.frequency = .01;
    std::array<float, 4096> pass{};
    for (std::size_t i = 0; i < pass.size(); ++i)
        pass[i] = tapeAt(source.reader(), double(i) * 4., 4)[0];
    CHECK(amplitude(pass, .04) > .39);

    // Invalid boundaries must be rejected before converting them to sample indices.
    std::array<double, kRateQuantum + 1> positions{};
    for (std::size_t i = 0; i < positions.size(); ++i) positions[i] = double(i);
    float* outputs[] = {pass.data(), pass.data() + kRateQuantum};
    for (const double bad : {std::numeric_limits<double>::quiet_NaN(),
                             std::numeric_limits<double>::infinity(), 1e100, -1.}) {
        positions[3] = bad;
        CHECK_FALSE(tape.process(source.reader(), positions, outputs));
    }
}

TEST_CASE(
    "streaming stretch: seek reseeds, priming budgets and caller groups "
    "are deterministic") {
    Source source;
    StretchReader a(48000), b(48000);
    constexpr std::size_t n = 64 * 512;
    std::vector<float> al(n), ar(n), bl(n), br(n);
    for (double rate : {.25, .731, 1., 1.137, 4.}) {
        CAPTURE(rate);
        start(a, source.reader(), rate, 1);
        start(b, source.reader(), rate, 1000);
        stretchRun(a, source.reader(), rate, al, ar);
        for (std::size_t at = 0; at < n; at += 256)
            stretchRun(b, source.reader(), rate, std::span(bl).subspan(at, 256),
                       std::span(br).subspan(at, 256));
        CHECK(al == bl);
        CHECK(ar == br);
        CHECK(std::all_of(al.begin(), al.end(), [](float v) { return std::isfinite(v); }));
        const auto steady = std::span(al).subspan(8192);
        double power = 0;
        for (float value : steady) power += double(value) * double(value);
        const double rms = std::sqrt(power / double(steady.size()));
        CHECK(rms > .2);
        CHECK(rms < .35);
        CHECK(toneEnergyRatio(steady, source.frequency) > .8);
        if (rate == .25 || rate == 4.)
            CHECK(toneEnergyRatio(steady, source.frequency * rate) < .02);
        start(a, source.reader(), rate, 3);
        stretchRun(a, source.reader(), rate, al, ar);
        CHECK(al == bl);
        CHECK(ar == br);
    }
}

TEST_CASE(
    "streaming stretch: unprimed and discontinuous trajectories do not "
    "advance") {
    StretchReader reader(44100);
    Source source;
    reader.seek(source.reader(), 1000, .25);
    CHECK_FALSE(reader.ready());
    std::array<float, 64> left{}, right{};
    float* outputs[] = {left.data(), right.data()};
    const auto pos = reader.inputPosition();
    CHECK_FALSE(reader.process(source.reader(), pos + 16, outputs));
    CHECK(reader.inputPosition() == pos);
    for (int tries = 0; !reader.ready() && tries < 100; ++tries) reader.prime(source.reader(), 1);
    REQUIRE(reader.ready());
    const auto primed = reader.inputPosition();
    for (double bad : {-64., 0., 15., 257., std::numeric_limits<double>::infinity()}) {
        CHECK_FALSE(reader.process(source.reader(), primed + bad, outputs));
        CHECK(reader.inputPosition() == primed);
    }
    CHECK(reader.process(source.reader(), primed + 16., outputs));
}

TEST_CASE("playrate readers: rounded clock steps at the rate extremes play; beyond them fail") {
    // Crossing a power of two rounds a clock step past .25 or 4 (by 2^-46 at
    // 128, 2^-40 at 8192, 2^-18 at 2^35), as does a source position taken
    // from a large project position less a clip start, plus an integer offset.
    struct Case {
        double start, rate, offset;
    };
    Source source;
    std::array<float, 64> left{}, right{};
    float* outputs[] = {left.data(), right.data()};
    for (const Case c :
         {Case{8191.7, 4, 0}, Case{127.825, .25, 0}, Case{0x1p35 - 128 + .3, 4, 0x1p35 - 1000},
          Case{0x1p35 - 8 + .7, .25, 0x1p35 - 1000}}) {
        CAPTURE(c.start);
        PlayrateClock clock;
        clock.reset(c.start, c.rate);
        std::array<double, kRateQuantum + 1> positions{};
        clock.advance(positions);
        for (double& position : positions) position -= c.offset;
        const auto rounded = [](double a, double b) { return b - a < .25 || b - a > 4; };
        CHECK(std::adjacent_find(positions.begin(), positions.end(), rounded) != positions.end());
        const double first = positions.front(), last = positions.back();
        const double beyond = c.rate + (c.rate > 1 ? 2 : -2) * kRateSlack;
        TapeReader tape(2);
        CHECK(tape.process(source.reader(), positions, outputs));
        positions.back() = positions[kRateQuantum - 1] + beyond;
        CHECK_FALSE(tape.process(source.reader(), positions, outputs));
        for (const bool ready : {false, true}) {
            CAPTURE(ready);
            StretchReader reader(48000);
            const double lead = ready ? reader.lookahead() * c.rate : 0;
            reader.seek(source.reader(), first - reader.analysisLookahead() - 1000 - lead, c.rate);
            if (ready) reader.prime(source.reader(), 1000);
            REQUIRE(walkTo(reader, source.reader(), first, outputs));
            REQUIRE(reader.ready() == ready);
            const auto advance = [&](double end) {
                return ready ? reader.process(source.reader(), end, outputs)
                             : reader.primeTo(source.reader(), end);
            };
            CHECK_FALSE(advance(first + kRateQuantum * beyond));
            CHECK(reader.inputPosition() == first);
            CHECK(advance(last));
            CHECK(reader.inputPosition() == last);
        }
    }
}

TEST_CASE("streaming stretch: primed output aligns with the requested source time") {
    StretchReader reader(48000);
    const RateSource source{nullptr, impulse, 2};
    for (double rate : {.25, 1., 4.}) {
        CAPTURE(rate);
        start(reader, source, rate, 1);
        std::vector<float> left(64 * 1024), right(left.size());
        stretchRun(reader, source, rate, left, right);
        const auto peak = std::max_element(
            left.begin(), left.end(), [](float a, float b) { return std::abs(a) < std::abs(b); });
        const double at = double(peak - left.begin());
        // Stretching can move a transient within a synthesis hop. At unity,
        // however, the impulse must align exactly: missing analysis lookahead
        // shifted it by 2880 frames (and by 11520 device frames at 0.25x).
        if (rate == 1.)
            CHECK(at == 12000);
        else
            CHECK(std::abs(at - 12000. / rate) < 1440);
    }
}

TEST_CASE("streaming stretch: presets share analysis; only the spread adds output latency") {
    Stretch base(5), zero(5), spread(5);
    base.presetDefault(2, 48000.f);
    zero.presetStreaming(2, 48000.f, 0);
    spread.presetStreaming(2, 48000.f, 512);
    for (const Stretch* stretch : {&zero, &spread}) {
        CHECK(stretch->blockSamples() == base.blockSamples());
        CHECK(stretch->intervalSamples() == base.intervalSamples());
        CHECK(stretch->inputLatency() == base.inputLatency());
    }
    CHECK(base.outputLatency() == 2880);
    CHECK(zero.outputLatency() == 2880);
    CHECK(spread.outputLatency() == 3392);
    // The default preset still copies long silence straight through.
    base.presetDefault(1, 8000.f);
    base.reset(5);
    Channels silence(1, std::vector<float>(kRateQuantum)), out = silence;
    for (std::size_t i = 0; i < silence[0].size(); i += 3) silence[0][i] = -0.f;
    for (int call = 0; call < 40; ++call) base.process(silence, kRateQuantum, out, kRateQuantum);
    CHECK(std::ranges::equal(silence[0], out[0], {}, bits, bits));
}

TEST_CASE("streaming stretch: spread work is the unsplit reference D frames later, bit for bit") {
    // Skipped blank hops must still advance normalization and the RNG: at
    // 0.25x (time factor 4) each owes 2*(bands-1) draws that the resumed
    // sound then uses.
    for (const std::size_t channels : {1u, 2u}) {
        for (const double rate : {.25, 1., 4.}) {
            CAPTURE(channels);
            CAPTURE(rate);
            Unsplit run(8000, channels);
            run.play([rate](double) { return rate; });
            CHECK(run.midCall == 2);
            run.checkSound();
        }
    }
    // The rate falls through 0.5 (time factor 2) inside the silence.
    Unsplit ramp(8000, 2);
    ramp.play([&ramp](double at) {
        const auto& scene = ramp.scene;
        return 1 - .75 * std::clamp((at - double(scene.a + scene.block)) / double(4 * scene.block),
                                    0., 1.);
    });
    ramp.checkSound();
    // Continuous, as configured at 44.1 kHz: hops of 1323 frames.
    Unsplit steady(44100, 2, false);
    steady.play([](double) { return 1.137; });
    steady.checkSound();
}

TEST_CASE("streaming stretch: StretchReader plays the unsplit reference through gaps and reseeks") {
    // At 1x and 4x nothing draws from the RNG, so any seed reproduces the
    // reader. Once primed, each quantum it plays is the spread stretch's.
    for (const std::size_t channels : {1u, 2u}) {
        for (const double rate : {1., 4.}) {
            CAPTURE(channels);
            CAPTURE(rate);
            Unsplit reference(8000, channels);
            const auto& scene = reference.scene;
            const RateSource source{&scene, Scene::fetch, channels};
            StretchReader reader(8000, channels);
            Channels played(channels, std::vector<float>(kRateQuantum));
            std::vector<float*> outputs(channels);
            for (std::size_t c = 0; c < channels; ++c) outputs[c] = played[c].data();
            const auto segment = [&](double position, std::int64_t until) {
                supple::dsp::DenormalGuard denormals;
                reader.seek(source, position, rate);
                reference.seek(reader.inputPosition(), rate);
                for (int quanta = 0; !reader.ready() && quanta < 1000; ++quanta) {
                    reader.prime(source, 1);
                    reference.call(reference.cursor + rate * kRateQuantum);
                }
                REQUIRE(reader.ready());
                REQUIRE(reader.inputPosition() == reference.cursor);
                while (reader.inputPosition() < double(until)) {
                    const double end = reader.inputPosition() + rate * kRateQuantum;
                    REQUIRE(reader.process(source, end, outputs));
                    reference.call(end, outputs);
                }
            };
            segment(0, scene.b + 3 * scene.block);
            // Quiet history: the reseek lands a block into the second silence.
            segment(double(scene.c + scene.block), scene.e + 2 * scene.block);
            reference.checkSound();
        }
    }
}

TEST_CASE(
    "source conversion: mono and multichannel use one block fetch per "
    "channel") {
    struct Memory {
        std::vector<std::vector<float>> channels;
        mutable std::size_t calls = 0;
        static const float* fetch(const void* ctx, std::size_t channel, std::int64_t first,
                                  std::span<float> scratch) noexcept {
            const auto& self = *static_cast<const Memory*>(ctx);
            ++self.calls;
            const auto& data = self.channels[channel];
            if (first >= 0 && static_cast<std::size_t>(first) + scratch.size() <= data.size())
                return data.data() + first;
            for (std::size_t i = 0; i < scratch.size(); ++i) {
                const auto at = first + static_cast<std::int64_t>(i);
                scratch[i] = at >= 0 && static_cast<std::size_t>(at) < data.size()
                                 ? data[static_cast<std::size_t>(at)]
                                 : 0.f;
            }
            return scratch.data();
        }
    };
    for (std::size_t channels : {1u, 2u, 6u}) {
        CAPTURE(channels);
        Memory memory;
        memory.channels.assign(channels, std::vector<float>(20000));
        for (std::size_t c = 0; c < channels; ++c)
            for (std::size_t i = 0; i < memory.channels[c].size(); ++i)
                memory.channels[c][i] =
                    static_cast<float>((c + 1) * .01 * std::sin(double(i) * .04));
        const RateSource source{&memory, Memory::fetch, channels};
        TapeReader tape(channels);
        StretchReader stretch(48000, channels);
        std::vector<std::array<float, 64>> data(channels);
        std::vector<float*> outputs(channels);
        for (std::size_t c = 0; c < channels; ++c) outputs[c] = data[c].data();
        std::array<double, 65> positions{};
        for (std::size_t i = 0; i < positions.size(); ++i) positions[i] = 1000 + 1.137 * double(i);
        REQUIRE(tape.process(source, positions, outputs));
        CHECK(memory.calls == channels);
        for (std::size_t c = 1; c < channels; ++c)
            for (std::size_t i = 0; i < 64; ++i)
                CHECK(data[c][i] ==
                      doctest::Approx(double(data[0][i]) * double(c + 1)).epsilon(1e-5));
        start(stretch, source, 1.137, 1);
        memory.calls = 0;
        REQUIRE(stretch.process(source, stretch.inputPosition() + 1.137 * 64, outputs));
        CHECK(memory.calls == channels);
        for (const auto& channel : data)
            for (float sample : channel) CHECK(std::isfinite(sample));
    }
}

TEST_CASE(
    "timeline window: partitioning, PDC history, loops and plan adoption "
    "share phase") {
    using supple::model::PointShape;
    const std::vector<RatePoint> points{{0, .731, PointShape::Linear, 0},
                                        {10000, 2.137, PointShape::Square, 0},
                                        {12000, .25, PointShape::Linear, 0}};
    PlayrateTimeline a(16384, 1, points), b(16384, 1, points);
    a.reset(123, 100.5);
    b.reset(123, 100.5);
    a.loop(1000, 12000, true);
    b.loop(1000, 12000, true);
    a.ensure(14000);
    for (std::int64_t at = 123; at < 14000; at += 127) b.ensure(std::min<std::int64_t>(at, 14000));
    b.ensure(14000);
    for (std::int64_t at = 0; at <= 14000; ++at) {
        CHECK(a.phase(at) == b.phase(at));
        CHECK(a.position(at) == b.position(at));
        CHECK(a.rate(at) == b.rate(at));
    }
    // Adoption is anchored at consumption/render boundary, never at the last
    // lookahead sample. PDC reads the preceding device frames' old trajectory.
    PlayrateTimeline next(16384, 1, points);
    next.adopt(a, 9001, 480);
    next.ensure(14000);
    for (std::int64_t at = 8000; at <= 14000; ++at) {
        CHECK(next.phase(at) == a.phase(at));
        CHECK(next.position(at) == a.position(at));
        CHECK(next.rate(at) == a.rate(at));
    }
    PlayrateTimeline scalar(16384, 1, {}), changed(16384, 2, {});
    scalar.ensure(1000);
    changed.adopt(scalar, 333, 480);
    changed.ensure(1000);
    CHECK(changed.phase(333) == 333);
    CHECK(changed.phase(334) == 334);
    CHECK(changed.rate(813) == 2);
    CHECK(changed.phase(332) == scalar.phase(332));
}

TEST_CASE("playrate timeline: manual transitions wait for compensated lookahead") {
    PlayrateTimeline previous(262144, 1.137, {}), next(262144, 2, {});
    previous.ensure(40000);
    next.adopt(previous, 1024, 480, 32768);
    next.ensure(40000);
    for (std::int64_t device = 1024; device <= 33792; ++device) {
        CHECK(next.phase(device) == previous.phase(device));
        CHECK(next.rate(device) == 1.137);
    }
    CHECK(next.rate(33793) > 1.137);
    CHECK(next.rate(34272) == 2);
}

TEST_CASE(
    "playrate timeline: nonzero range origins share absolute clock "
    "accumulation") {
    std::vector<RatePoint> absolute{{0, .5, supple::model::PointShape::Linear, 0},
                                    {960, 2, supple::model::PointShape::Linear, 0}};
    auto relative = absolute;
    for (auto& point : relative) point.sample -= 336;
    PlayrateTimeline seek(32768, 1.137, absolute), range(32768, 1.137, relative, 336);
    seek.reset(336, 336);
    range.reset(0, 0);
    seek.ensure(3336);
    range.ensure(3000);
    for (std::int64_t device = 0; device < 3000; ++device) {
        CHECK(seek.absolutePhase(device + 336) == range.absolutePhase(device));
        CHECK(seek.rate(device + 336) == range.rate(device));
    }
}

TEST_CASE("playrate timeline: retained history is tagged across ring wrap") {
    PlayrateTimeline clock(256, .8, {});
    CHECK(clock.hasHistory(-128, 0));
    CHECK_FALSE(clock.hasHistory(-129, 0));
    clock.ensure(320);
    CHECK_FALSE(clock.hasHistory(0, 320));
    CHECK(clock.hasHistory(65, 320));
    CHECK_FALSE(clock.hasHistory(65, 321));
}

TEST_CASE(
    "playrate timeline: small graph edits retain earlier variable-rate "
    "history") {
    PlayrateTimeline original(2048, 1,
                              {{0, .5, supple::model::PointShape::Linear, 0},
                               {1000, 2, supple::model::PointShape::Linear, 0}});
    original.ensure(1400);
    PlayrateTimeline copied(2048, 1, original.points());
    copied.seed(original.snapshot(1000));
    REQUIRE(copied.copyPast(original, 936,
                            1000));  // edit currently needs just 64 frames
    PlayrateTimeline adopted(2048, 1, original.points());
    copied.ensure(1400);
    adopted.adopt(copied, 1100, 0, 0, false);
    adopted.ensure(1400);
    REQUIRE(adopted.hasHistory(200, 1100));
    for (std::int64_t at = 200; at <= 1100; ++at) {
        CHECK(adopted.absolutePhase(at) == original.absolutePhase(at));
        CHECK(adopted.rate(at) == original.rate(at));
    }
    // An oversized new window must not make up history beyond the old floor.
    PlayrateTimeline oversized(8192, 1, original.points());
    oversized.seed(original.snapshot(1000));
    CHECK_FALSE(oversized.copyPast(original, -100, 1000));
    CHECK_FALSE(oversized.hasHistory(-100, 1000));
}

TEST_CASE(
    "streaming stretch: default RNG and uniform conversion have fixed "
    "bit patterns") {
    using signalsmith::stretch::_impl::PortableRandomEngine;
    using signalsmith::stretch::_impl::portableUnit;
    PortableRandomEngine random(0);
    for (auto expected : {0xe220a839u, 0x6e789e6au, 0x06c45d18u, 0xf88bb8a8u, 0x1b39896au,
                          0x53cb9f0cu, 0x2c829abeu, 0xc584133au})
        CHECK(random() == expected);
    random.seed(0);
    for (auto expected : {0x3f6220a8u, 0x3edcf13cu, 0x3cd88ba0u, 0x3f788bb8u, 0x3dd9cc48u,
                          0x3ea7973eu, 0x3e320a68u, 0x3f458413u})
        CHECK(std::bit_cast<std::uint32_t>(portableUnit<float>(random)) == expected);
    random.seed(0);
    for (auto expected : {0x3fec4415072dcf13ull, 0x3f9b117463e22ee0ull, 0x3fbb39896a53cb98ull,
                          0x3fc6414d5f62c208ull})
        CHECK(std::bit_cast<std::uint64_t>(portableUnit<double>(random)) == expected);
}

TEST_CASE("playrate timeline: scheduled scalar ramps survive checkpoints and partitioning") {
    PlayrateTimeline whole(8192, .8, {}), split(8192, .8, {});
    ScalarPublication publication;
    whole.bindScalarPublication(&publication, 0);
    split.bindScalarPublication(&publication, 1);
    for (const ScalarRateEdit edit :
         {ScalarRateEdit{128, 1.3, 1, 80}, ScalarRateEdit{192, .9, 2, 80},
          ScalarRateEdit{320, 1.7, 3, 80}})
        queueScalar(publication, edit, whole, split);
    whole.ensure(64);
    split.ensure(64);
    CHECK(whole.rate(64) == .8);
    publication.commit(3);
    // Neither timeline has played that far: placed where proposed.
    CHECK(publication.resolve(1, 128) == 128);
    CHECK(publication.resolve(2, 192) == 192);
    CHECK(publication.resolve(3, 320) == 320);
    whole.ensure(1024);
    for (int end = 65; end <= 1024; ++end) split.ensure(end);
    for (int at = 0; at < 1024; ++at) {
        CHECK(whole.phase(at) == split.phase(at));
        CHECK(whole.rate(at) == split.rate(at));
        const auto state = whole.snapshot(at).clock;
        CHECK(state.timeline == whole.absolutePhase(at));
    }
    CHECK(whole.rate(128) == .8);
    CHECK(whole.rate(192) > .8);
    CHECK(whole.rate(400) == 1.7);
    CHECK_FALSE(whole.scalarLate.load());
    CHECK_FALSE(split.scalarLate.load());
}

TEST_CASE("scalar publication: one placement per edit, on the 64-frame grid") {
    CHECK(ceil64(0) == 0);
    CHECK(ceil64(1) == 64);
    CHECK(ceil64(64) == 64);
    CHECK(ceil64(-1) == 0);
    CHECK(ceil64(-64) == -64);
    CHECK(ceil64(-65) == -64);
    CHECK(ceil64(-129) == -128);
    ScalarPublication publication;
    publication.reserve(0, 700);
    publication.reserve(1, 300);
    publication.open(1);
    publication.commit(1);
    CHECK(publication.committed() == 1);
    // Reader 1 has played nothing past its proposal; the renderer has.
    CHECK(publication.resolve(1, 400, 1) == 704);
    CHECK(publication.resolve(1, 5000) == 704);  // resolved once: everyone takes the winner
    // The slot again, for the edit a whole queue later: reopened, unresolved.
    constexpr auto again = 1 + ScalarPublication::kSlots;
    publication.open(again);
    publication.commit(again);
    CHECK(publication.resolve(again, 64, 0) == 320);
    CHECK(publication.resolve(again, 64) == 320);
}

TEST_CASE("playrate timeline: a scalar edit committed after a stall lands past both executors") {
    // Main read the frontier, proposed and queued an edit, then stalled
    // before the commit while both executors played past the proposal.
    PlayrateTimeline renderer(8192, .8, {}), live(8192, .8, {}), reference(8192, .8, {});
    ScalarPublication publication;
    renderer.bindScalarPublication(&publication, 0);
    live.bindScalarPublication(&publication, 1);
    renderer.ensure(127);
    stepTo(live, 127, 32);
    const auto proposal = ceil64(std::max(renderer.frontier(), live.frontier()) + 128);
    REQUIRE(proposal == 256);
    const ScalarRateEdit edit{proposal, 1.6, 1, 200, 400};
    queueScalar(publication, edit, renderer, live);
    renderer.ensure(1000);
    stepTo(live, 600, 37);
    CHECK(renderer.rate(1000) == .8);  // queued, not committed: not played
    CHECK(live.rate(600) == .8);
    publication.commit(1);
    const auto placed = publication.resolve(1, proposal);
    CHECK(placed == 1024);  // past the renderer's window, through 1000
    renderer.ensure(4000);
    stepTo(live, 4000, 50);
    REQUIRE(reference.scalarEdits.push({placed, 1.6, 0, 200, 400}));
    reference.ensure(4000);
    CHECK(differing(renderer, reference, 0, 4001) == 0);
    CHECK(differing(live, reference, 0, 4001) == 0);
    CHECK(live.rate(1023) == .8);
    CHECK(live.rate(1100) > .8);
    CHECK_FALSE(renderer.scalarLate.load());
    CHECK_FALSE(live.scalarLate.load());
}

TEST_CASE("playrate timeline: an executor resolves an edit whose producer stalled after commit") {
    PlayrateTimeline renderer(8192, .8, {}), live(8192, .8, {}), reference(8192, .8, {});
    ScalarPublication publication;
    renderer.bindScalarPublication(&publication, 0);
    live.bindScalarPublication(&publication, 1);
    renderer.ensure(511);
    stepTo(live, 191, 64);
    // Proposed at 256 and committed; main stalls before resolving it.
    const ScalarRateEdit first{256, 1.5, 1, 120};
    queueScalar(publication, first, renderer, live);
    publication.commit(1);
    // The live executor meets it first and places it after the renderer's
    // window; the renderer and the resumed producer take that placement.
    stepTo(live, 2047, 23);
    renderer.ensure(2047);
    CHECK(publication.resolve(1, 256) == 512);
    // Met in time, an executor places an edit where it was proposed.
    const ScalarRateEdit second{2304, .7, 2, 120, 240};
    queueScalar(publication, second, renderer, live);
    publication.commit(2);
    renderer.ensure(2400);
    CHECK(publication.resolve(2, 2304) == 2304);
    stepTo(live, 4000, 41);
    renderer.ensure(4000);
    REQUIRE(reference.scalarEdits.push({512, 1.5, 0, 120}));
    REQUIRE(reference.scalarEdits.push({2304, .7, 0, 120, 240}));
    reference.ensure(4000);
    CHECK(differing(renderer, reference, 0, 4001) == 0);
    CHECK(differing(live, reference, 0, 4001) == 0);
    CHECK(renderer.rate(511) == .8);
    CHECK(renderer.rate(600) > .8);
    CHECK_FALSE(renderer.scalarLate.load());
    CHECK_FALSE(live.scalarLate.load());
}

TEST_CASE("playrate timeline: scalar publication slots recycle across many edits") {
    // Over two whole queues of edits, stalled before the commit, before the
    // resolution (an executor resolves) or not at all, with the executors
    // partitioned differently: both always play the placed trajectory.
    PlayrateTimeline renderer(8192, 1, {}), live(8192, 1, {}), reference(8192, 1, {});
    ScalarPublication publication;
    renderer.bindScalarPublication(&publication, 0);
    live.bindScalarPublication(&publication, 1);
    constexpr std::array rates{.7, 1.3, 2.1, .9};
    std::int64_t played = -1, compared = 0;
    int mismatches = 0, early = 0;
    const auto play = [&](std::int64_t frames, bool liveFirst) {
        played += frames;
        if (liveFirst) stepTo(live, played, 29);
        renderer.ensure(played);
        if (!liveFirst) stepTo(live, played, 29);
    };
    for (std::uint64_t sequence = 1; sequence <= 2600; ++sequence) {
        const auto frontier = std::max(renderer.frontier(), live.frontier());
        const auto proposal = std::max(
            ceil64(frontier + static_cast<std::int64_t>(64 * (sequence % 3))), publication.latest);
        const ScalarRateEdit edit{proposal, rates[sequence % rates.size()], sequence, 48,
                                  sequence % 2 ? 96u : 0u};
        queueScalar(publication, edit, renderer, live);
        if (sequence % 4 == 1) play(150, sequence % 8 == 1);  // stalled before the commit
        publication.commit(sequence);
        if (sequence % 4 == 2) play(150, sequence % 8 == 2);  // stalled before resolving
        const auto placed = publication.resolve(sequence, proposal);
        if (placed < proposal) ++early;
        publication.latest = placed;
        REQUIRE(
            reference.scalarEdits.push({placed, edit.rate, 0, edit.rampFrames, edit.smoothing}));
        play(96, sequence % 2 == 0);
        reference.ensure(played);
        mismatches += differing(renderer, reference, compared, played + 1);
        mismatches += differing(live, reference, compared, played + 1);
        compared = played + 1;
    }
    CHECK(publication.committed() == 2600);
    CHECK(early == 0);
    CHECK(mismatches == 0);
    CHECK_FALSE(renderer.scalarLate.load());
    CHECK_FALSE(live.scalarLate.load());
    CHECK_FALSE(reference.scalarLate.load());
}

TEST_CASE("playrate timeline: reset, seed and adopt rebase scalar reservations") {
    ScalarPublication publication;
    PlayrateTimeline renderer(8192, 1, {}), live(8192, 1, {});
    renderer.bindScalarPublication(&publication, 0);
    live.bindScalarPublication(&publication, 1);
    CHECK(publication.reserved(0) == 0);
    renderer.ensure(5000);
    CHECK(publication.reserved(0) == 5001);
    renderer.reset(0, 0);  // a seek back: nothing after frame 0 is played now
    CHECK(publication.reserved(0) == 0);
    renderer.ensure(3000);
    renderer.seed(renderer.snapshot(1000));
    CHECK(publication.reserved(0) == 1000);
    renderer.ensure(1300);
    live.ensure(3000);
    CHECK(publication.reserved(1) == 3001);
    live.adopt(renderer, 1200, 0, 0, false);
    CHECK(publication.reserved(1) == 1200);
    // No stale reservation (5001, 3001) delays the next edit.
    const ScalarRateEdit edit{1280, 1.4, 1, 64};
    queueScalar(publication, edit, renderer, live);
    publication.commit(1);
    CHECK(publication.resolve(1, edit.device) == 1344);  // the renderer's 1301
}

TEST_CASE("playrate timeline: bound timelines play placed history as queued") {
    // Historical (sequence 0) edits need no commit and keep their device, as
    // on unbound timelines; one queued behind the next frame is a genuine
    // divergence, played from the next 64-frame boundary and reported.
    ScalarPublication publication;
    PlayrateTimeline bound(4096, .8, {}), unbound(4096, .8, {}), reference(4096, .8, {});
    bound.bindScalarPublication(&publication, 0);
    const ScalarRateEdit historical{256, 1.2, 0, 64};
    REQUIRE(bound.scalarEdits.push(historical));
    REQUIRE(unbound.scalarEdits.push(historical));
    REQUIRE(reference.scalarEdits.push(historical));
    bound.ensure(1000);
    unbound.ensure(1000);
    CHECK(publication.committed() == 0);
    CHECK(differing(bound, unbound, 0, 1001) == 0);
    CHECK(bound.rate(255) == .8);
    CHECK(bound.rate(400) > .8);
    CHECK_FALSE(bound.scalarLate.load());
    const ScalarRateEdit behind{960, .6, 0, 64};
    REQUIRE(bound.scalarEdits.push(behind));
    REQUIRE(reference.scalarEdits.push({1024, .6, 0, 64}));
    bound.ensure(2000);
    reference.ensure(2000);
    CHECK(bound.scalarLate.load());
    CHECK(differing(bound, reference, 0, 2001) == 0);
}

TEST_CASE("playrate timeline: adopting again plays the history still ahead once, never late") {
    // A preparation that missed its boundary adopts again, later
    // (configureRateTransition, retried by prepareRatePlan). What the first
    // adoption queued and left unplayed stayed queued beside the history
    // queued again: an edit behind the next frame, played late and reported
    // (a recovery seek), and a duplicate.
    PlayrateTimeline old(8192, .8, {});
    const std::array history{ScalarRateEdit{1536, 1.2, 0, 64}, ScalarRateEdit{2560, .9, 0, 64}};
    for (const auto& edit : history) REQUIRE(old.scalarEdits.push(edit));
    old.ensure(4000);
    const auto adoptAt = [&](PlayrateTimeline& timeline, std::int64_t device) {
        timeline.adopt(old, device, 0, 0, false);
        for (const auto& edit : history)
            if (edit.device > device) REQUIRE(timeline.scalarEdits.push(edit));
    };
    PlayrateTimeline retried(8192, .8, {}), once(8192, .8, {});
    adoptAt(retried, 1000);
    retried.ensure(1400);    // the first attempt's window: both edits still queued
    adoptAt(retried, 1600);  // the retry, past the first edit
    adoptAt(once, 1600);
    retried.ensure(4000);
    once.ensure(4000);
    CHECK_FALSE(retried.scalarLate.load());
    CHECK(differing(retried, once, 1600, 4001) == 0);
    CHECK(retried.snapshot(4000).clock.target == .9);
}

TEST_CASE("playrate timeline: two executors and a publisher on threads play one trajectory") {
    // R1 with real threads: the control thread proposes from the frontiers it
    // reads, stalls (yields) before committing or resolving, while both
    // executors advance in their own steps. Each edit resolves once, past
    // whatever either played (a sequenced edit is never late: asserted in
    // ensure()), so both end on the same clock. Nothing depends on timing.
    constexpr std::int64_t kEnd = 1 << 18;
    constexpr std::uint64_t kEdits = 3000;
    PlayrateTimeline renderer(1 << 14, 1, {}), live(1 << 14, 1, {});
    ScalarPublication publication;
    renderer.bindScalarPublication(&publication, 0);
    live.bindScalarPublication(&publication, 1);
    std::atomic<int> playing{2};
    int early = 0, lost = 0;
    std::thread control([&] {
        constexpr std::array rates{.7, 1.3, 2.1, .9};
        for (std::uint64_t sequence = 1; sequence <= kEdits; ++sequence) {
            while (renderer.scalarEdits.free() == 0 || live.scalarEdits.free() == 0) {
                if (playing.load() == 0) return;  // both ended: nothing consumes
                std::this_thread::yield();
            }
            const auto frontier = std::max(renderer.frontier(), live.frontier());
            const auto proposal =
                std::max(ceil64(frontier + 64 * static_cast<std::int64_t>(sequence % 3)),
                         publication.latest);
            publication.open(sequence);
            const ScalarRateEdit edit{proposal, rates[sequence % rates.size()], sequence, 48,
                                      sequence % 2 ? 96u : 0u};
            lost += !renderer.scalarEdits.push(edit) + !live.scalarEdits.push(edit);
            if (sequence % 4 == 1) std::this_thread::yield();  // before the commit
            publication.commit(sequence);
            if (sequence % 4 == 2) std::this_thread::yield();  // before resolving
            publication.latest = publication.resolve(sequence, proposal);
            early += publication.latest < proposal;
        }
    });
    const auto play = [&](PlayrateTimeline& timeline, std::int64_t step) {
        while (timeline.nextFrame() <= kEnd)
            timeline.ensure(std::min(kEnd, timeline.nextFrame() + step - 1));
        playing.fetch_sub(1);
    };
    std::thread rendering(play, std::ref(renderer), 61), callback(play, std::ref(live), 37);
    rendering.join();
    callback.join();
    control.join();
    CHECK(lost == 0);
    CHECK(early == 0);
    CHECK_FALSE(renderer.scalarLate.load());
    CHECK_FALSE(live.scalarLate.load());
    using Words = std::array<std::uint64_t, 6>;
    CHECK(std::bit_cast<Words>(renderer.snapshot(kEnd).clock) ==
          std::bit_cast<Words>(live.snapshot(kEnd).clock));
    CHECK(differing(renderer, live, kEnd - 8192, kEnd + 1) == 0);
}

TEST_CASE("playrate timeline: scheduled scalar edits leave authored envelopes authoritative") {
    PlayrateTimeline timeline(4096, .8, {{0, .75, supple::model::PointShape::Linear, 0}});
    REQUIRE(timeline.scalarEdits.push({128, 1.7, 0, 80}));
    timeline.ensure(1024);
    CHECK(timeline.rate(512) == .75);
    CHECK(timeline.position(512) == 384);
    CHECK(timeline.snapshot(512).clock.target == 1.7);
}

TEST_CASE("playrate timeline: a smoothed scalar glide resumes exactly from a snapshot") {
    // Live knob moves: ramps joined through a low-pass (PlayrateClock smoothing).
    const std::vector<ScalarRateEdit> edits{
        {128, 1.3, 0, 300, 600}, {448, 1.1, 0, 200, 600}, {640, 1.6, 0, 300, 600}};
    PlayrateTimeline whole(16384, .8, {});
    for (const auto& edit : edits) REQUIRE(whole.scalarEdits.push(edit));
    whole.ensure(12000);
    CHECK(whole.rate(128) == .8);
    CHECK(whole.rate(11999) == 1.6);  // settled exactly
    // The rate and its slope are continuous: no step and no corner.
    double steepest = 0, corner = 0;
    for (int at = 130; at < 12000; ++at) {
        const double slope = whole.rate(at) - whole.rate(at - 1);
        const double before = whole.rate(at - 1) - whole.rate(at - 2);
        steepest = std::max(steepest, std::abs(slope));
        corner = std::max(corner, std::abs(slope - before));
    }
    CHECK(corner < .02 * steepest);
    // Structural preparation seeds a timeline from a snapshot mid-glide and
    // replays the later edits: it must continue the same trajectory.
    for (const std::int64_t at : {200, 520, 700}) {
        CAPTURE(at);
        PlayrateTimeline resumed(16384, .8, {});
        resumed.seed(whole.snapshot(at));
        for (const auto& edit : edits)
            if (edit.device > at) REQUIRE(resumed.scalarEdits.push(edit));
        resumed.ensure(12000);
        for (std::int64_t device = at; device < 12000; ++device)
            REQUIRE(resumed.rate(device) == whole.rate(device));
    }
}

TEST_CASE("streaming stretch: its lead is 60 ms of analysis, and 60 ms plus the spread of output") {
    // A launched clip's converter warms up cooperatively
    // over ceil(lookahead / 64) quanta before its switch (one prime per
    // quantum played); the analysis lookahead is read ahead in the source,
    // which placement already knows, so it costs no device time. The spread
    // is 10 ms rounded up to whole quanta (128, 448, 512 and 960 frames).
    struct Lead {
        double sampleRate;
        int analysis, output;
        std::uint32_t quanta;
    };
    for (const Lead lead : {Lead{8000, 480, 608, 10}, Lead{44100, 2646, 3094, 49},
                            Lead{48000, 2880, 3392, 53}, Lead{96000, 5760, 6720, 105}}) {
        CAPTURE(lead.sampleRate);
        StretchReader reader(lead.sampleRate);
        CHECK(reader.lookahead() == lead.output);
        CHECK(reader.analysisLookahead() == lead.analysis);
        // Seek and prime: not ready until the last of those quanta.
        const RateSource source{nullptr, impulse, 2};
        reader.seek(source, 0, 1);
        reader.prime(source, lead.quanta - 1);
        CHECK_FALSE(reader.ready());
        CHECK(reader.primeTo(source, reader.inputPosition() + kRateQuantum));
        CHECK(reader.ready());
        CHECK_FALSE(reader.primeTo(source, reader.inputPosition() + kRateQuantum));
    }
}
