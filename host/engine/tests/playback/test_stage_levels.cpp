// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The wet level and the bypass around a plug-in where something moves them, or stops moving them,
// while it is heard: a switch, an envelope drawn or taken away, a seek, a stop, a loop. Whatever
// it is, the sound goes from what it was to what it becomes, in 10 ms, through nothing else.
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include "engine_fixture.h"
#include "engine_test_access.h"
#include "realtime/realtime_support.h"

namespace {

using Channels = std::vector<std::vector<float>>;
using Points = std::vector<model::EnvPoint>;

constexpr double kFade = 480;  // frames
constexpr auto kHold = model::PointShape::Square;

model::Session with(const model::Session& s, const std::function<void(model::EditTxn&)>& edit) {
    model::EditTxn t(s, s.version + 1);
    edit(t);
    return requireValue(t.commit());
}

model::FxInstance gain(double db, bool late = false) {
    model::FxInstance fx = engine_fixture::fxOf("com.suppleaudio.test.gain");
    fx.patch =
        json::parse(R"({"schema":"supple.test-gain-patch/1.0","params":{"gain":)" +
                    std::to_string(db) + R"(,"latency":")" + (late ? "short" : "none") + "\"}}")
            .value();
    return fx;
}

// An envelope in seconds.
void draw(model::EditTxn& t, Id object, std::string_view param, Points points) {
    model::Envelope env;
    env.target = {object, std::string(param)};
    env.timebase = model::Timebase::Time;
    env.points = std::move(points);
    t.create(env);
}

// How far `x` is from `a` (0) on its way to `b` (1), frame by frame from `from` to `to`: always
// between the two, and never faster than a fade (`whole`: how much of one leads from `a` to `b`).
// Where the two are too close to tell, a frame is left out. Returns the first and the last place.
std::pair<double, double> glides(const std::vector<float>& x, const std::vector<float>& a,
                                 const std::vector<float>& b, std::size_t from, std::size_t to,
                                 double whole = 1) {
    double first = -1, last = -1, fastest = 0, least = 1, most = 0;
    std::size_t seen = 0;
    for (std::size_t i = from; i < to; ++i) {
        const double way = double(b[i]) - double(a[i]);
        if (std::fabs(way) < .05) continue;
        const double at = (double(x[i]) - double(a[i])) / way;
        least = std::min(least, at);
        most = std::max(most, at);
        if (last >= 0) fastest = std::max(fastest, std::fabs(at - last) / double(i - seen));
        if (first < 0) first = at;
        last = at;
        seen = i;
    }
    CHECK(least > -1e-5);
    CHECK(most < 1 + 1e-5);
    CHECK(fastest * kFade * whole < 1.01);
    return {first, last};
}

const std::array<EngineOptions, 2> kEngines = {kInCallback, EngineOptions{.workers = 1}};

}  // namespace

namespace {

// A buss of six channels, each with a tone of its own, `chain` on it, and its channels `heard` and
// the next at the master.
struct Wide {
    engine_fixture::ProcessTempDir folder{"supple-stage-levels-", true};
    static constexpr std::size_t kFrames = 48000;

    Wide() {
        for (int pair = 0; pair < 3; ++pair) {
            audio::AudioData tones;
            tones.sampleRate = 48000;
            for (int side = 0; side < 2; ++side) {
                std::vector<float> x(kFrames);
                for (std::size_t i = 0; i < x.size(); ++i)
                    x[i] = float((.5 - .06 * pair - .03 * side) *
                                 std::sin(2 * std::numbers::pi * (50 + 9 * pair + 4 * side) *
                                              double(i) / 48000 +
                                          pair + 2 * side));
                tones.channels.push_back(std::move(x));
            }
            REQUIRE(audio::writeWav(folder.path / "media" / file(pair), tones));
        }
    }
    static std::string file(int pair) { return "tones" + std::to_string(pair) + ".wav"; }

    static model::Session session(const std::vector<model::FxInstance>& chain, int heard) {
        model::EditTxn t(model::Session::create(model::Project::linear()), 1);
        const Id buss = engine_fixture::addChannel(t, model::StripType::Buss);
        t.modify<model::Track>(buss, [](model::Track& x) {
            x.channels = 6;
            x.parentSend.enabled = false;
        });
        const auto send = [&](Id from, Id to, int out, int in) {
            model::Route r;
            r.from.track = from;
            r.to.track = to;
            r.channels = {{out, out + 1}, {in, in + 1}};
            t.create(r);
        };
        for (int pair = 0; pair < 3; ++pair) {
            const Id track = engine_fixture::addChannel(t);
            t.modify<model::Track>(track, [](model::Track& x) { x.parentSend.enabled = false; });
            model::Take take;
            take.source = t.create(
                model::MediaSource{file(pair), "", "wav", 48000, 2, std::int64_t{kFrames}});
            model::Item item;
            item.track = track;
            item.length = 2;
            item.activeTake = t.create(take);
            item.takes = {*item.activeTake};
            t.create(item);
            send(track, buss, 1, 1 + 2 * pair);
        }
        for (const model::FxInstance& fx : chain) engine_fixture::addFx(t, buss, fx);
        send(buss, engine_fixture::addChannel(t, model::StripType::Buss), heard, 1);
        return requireValue(t.commit());
    }

    // `steps` one after the other, each for as many frames, from the start of the song.
    Channels play(const EngineOptions& options, std::uint32_t block,
                  const std::vector<std::pair<model::Session, std::int64_t>>& steps) const {
        auto [pool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = block},
                      {.captureFrames = std::int64_t{kFrames}});
        bool playing = false;
        for (const auto& [session, frames] : steps) {
            // The renderer stands where it goes no further: what an edit reaches is its next block.
            if (options.anticipative && playing) engine_fixture::settle(engine);
            REQUIRE(engine.load(session, folder.path));
            REQUIRE(engine.awaitPlan());
            if (!std::exchange(playing, true)) engine.play();
            runFrames(engine, backend, options, frames, block);
            engine.service();
        }
        CHECK(engine.processErrors() == 0);
        CHECK(pool.failedErrors().empty());
        engine.stop();
        return backend.capture().channels;
    }
};

model::FxInstance pinned(model::FxInstance fx, std::vector<int> in, std::vector<int> out) {
    fx.pins.in = std::move(in);
    fx.pins.out = std::move(out);
    return fx;
}
model::FxInstance beside(model::FxInstance fx) {
    fx.parallel = true;
    return fx;
}
Id effectOf(const model::Session& s, std::size_t at) {
    for (const auto& track : s.tracks)
        if (track.value->channels == 6) return track.value->chain[at];
    return {};
}
model::Session set(const model::Session& s, std::size_t at, double wet, bool bypass = false) {
    return with(s, [&](model::EditTxn& t) {
        t.modify<model::FxInstance>(effectOf(s, at), [&](model::FxInstance& fx) {
            fx.wet = wet;
            fx.bypass = bypass;
        });
    });
}
model::Session drawn(const model::Session& s, std::size_t at, std::string_view param,
                     double value) {
    return with(s, [&](model::EditTxn& t) {
        draw(t, effectOf(s, at), param, {{0, value, kHold}, {9, value, kHold}});
    });
}

// Chains whose effect `at` can be told from what its output channels had.
struct Layout {
    const char* what;
    std::vector<model::FxInstance> chain;
    std::size_t at;
    int heard;
    bool instrument = false;
};
std::vector<Layout> layouts() {
    const std::vector<int> all{1, 2, 3, 4, 5, 6};
    return {
        {"the pair as it is", {gain(-12, true)}, 0, 1},
        {"on another pair", {pinned(gain(-12, true), {3, 4}, {3, 4})}, 0, 3},
        {"its sides crossed", {pinned(gain(-12, true), {1, 2}, {2, 1})}, 0, 1},
        {"from one pair to another", {pinned(gain(-12), {1, 2}, {3, 4})}, 0, 3},
        {"every channel turned round",
         {pinned(engine_fixture::fxOf("com.suppleaudio.test.surround-keymix"), all,
                 {3, 4, 5, 6, 1, 2})},
         0,
         5},
        {"first of a parallel group, from a pair that none of it writes",
         {pinned(gain(-12, true), {5, 6}, {1, 2}), beside(pinned(gain(-6, true), {1, 2}, {3, 4}))},
         0,
         1},
        {"last of a parallel group, later than the first",
         {pinned(gain(-6), {1, 2}, {1, 2}), beside(pinned(gain(-12, true), {5, 6}, {2, 1}))},
         1,
         1},
        {"first of a group, earlier than the last",
         {pinned(gain(-12), {3, 4}, {1, 2}), beside(pinned(gain(-6, true), {5, 6}, {5, 6}))},
         0,
         1},
    };
}

constexpr std::int64_t kBefore = 9600;

}  // namespace

TEST_CASE("levels: a switched bypass fades between what is heard with the effect and without" *
          doctest::description("rt")) {
    const Wide wide;
    for (const Layout& x : layouts())
        for (const EngineOptions& options : kEngines)
            for (const double wet : {100., 40.}) {
                CAPTURE(std::string(x.what));
                CAPTURE(options.anticipative);
                CAPTURE(wet);
                constexpr std::uint32_t kBlock = 96;
                const model::Session base = Wide::session(x.chain, x.heard);
                const model::Session on = set(base, x.at, wet), off = set(base, x.at, wet, true);
                const auto a = wide.play(options, kBlock, {{on, 24000}});
                const auto b = wide.play(options, kBlock, {{off, 24000}});
                // Bypassed, back within the fade or after it, and bypassed again within that one.
                for (const std::int64_t blocks : {1, 2}) {
                    CAPTURE(blocks);
                    const std::int64_t some = blocks * kBlock;
                    const auto out = wide.play(options, kBlock,
                                               {{on, kBefore},
                                                {off, 2 * some},
                                                {on, some},
                                                {off, 24000 - kBefore - 3 * some}});
                    for (const std::size_t side : {0u, 1u}) {
                        CAPTURE(side);
                        const auto [from, to] = glides(out[side], a[side], b[side], 4800, 24000);
                        CHECK(from == doctest::Approx(0).epsilon(1e-5));
                        CHECK(to == doctest::Approx(1).epsilon(1e-5));
                    }
                }
            }
}

TEST_CASE("levels: an envelope that comes or goes leaves the sound where it is" *
          doctest::description("rt")) {
    const Wide wide;
    constexpr std::uint32_t kBlock = 96;
    for (const Layout& x : layouts())
        for (const EngineOptions& options : kEngines) {
            CAPTURE(std::string(x.what));
            CAPTURE(options.anticipative);
            const model::Session base = Wide::session(x.chain, x.heard);
            const auto between = [&](const model::Session& first, const model::Session& then,
                                     const model::Session& last, const Channels& a,
                                     const Channels& b, double end, double whole) {
                const auto out =
                    wide.play(options, kBlock, {{first, kBefore}, {then, 14400}, {last, 14400}});
                for (const std::size_t side : {0u, 1u}) {
                    CAPTURE(side);
                    const auto [from, to] = glides(out[side], a[side], b[side], 4800, 38400, whole);
                    CHECK(from == doctest::Approx(0).epsilon(1e-5));
                    CHECK(to == doctest::Approx(end).epsilon(1e-5));
                }
            };
            const auto steady = [&](const model::Session& s) {
                return wide.play(options, kBlock, {{s, 38400}});
            };
            const model::Session half = set(base, x.at, 50), whole = set(base, x.at, 100),
                                 off = set(base, x.at, 50, true);
            const Channels atHalf = steady(half), atWhole = steady(whole), atOff = steady(off);
            // From half wet to a lane that has it whole, and back; then the bypass, both ways.
            between(half, drawn(half, x.at, model::kWetParam, 100), half, atHalf, atWhole, 0, .5);
            between(half, drawn(half, x.at, model::kWetParam, 100), whole, atHalf, atWhole, 1, .5);
            between(half, drawn(half, x.at, model::kBypassParam, 1), half, atHalf, atOff, 0, 1);
            between(off, drawn(off, x.at, model::kBypassParam, 0), off, atOff, atHalf, 0, 1);
            between(off, drawn(off, x.at, model::kBypassParam, 0), half, atOff, atHalf, 1, 1);
            // One that says what the control says is not heard at all, playing or bypassed.
            for (const auto& [s, bypass, heard] :
                 {std::tuple{&half, 0., &atHalf}, {&off, 1., &atOff}}) {
                CAPTURE(bypass);
                CHECK(wide.play(options, kBlock,
                                {{*s, kBefore},
                                 {drawn(*s, x.at, model::kWetParam, 50), 4800},
                                 {drawn(*s, x.at, model::kBypassParam, bypass), 4800},
                                 {*s, 38400 - kBefore - 9600}})[0] == (*heard)[0]);
            }
        }
}
