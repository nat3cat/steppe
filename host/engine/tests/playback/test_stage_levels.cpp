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

double largestDifference(const std::vector<float>& x, std::size_t from, std::size_t to) {
    double most = 0;
    for (std::size_t i = from; i < to; ++i)
        most = std::max(most, std::fabs(double(x[i]) - double(x[from])));
    return most;
}

// A channel that is armed and hears the device's constant input through `fx`, or without any.
struct Monitored {
    model::Session s;
    Id track, fx;
    explicit Monitored(const model::FxInstance* effect) {
        model::EditTxn t(model::Session::create(model::Project::linear()), 1);
        track = engine_fixture::addChannel(t);
        if (effect) fx = engine_fixture::addFx(t, track, *effect);
        s = monitoring(requireValue(t.commit()));
    }
};

// A device that somebody plays into, and a transport that moves meanwhile.
struct Heard {
    EngineOptions options;
    std::uint32_t block;
    std::int64_t frames;
    engine_fixture::ManualRig rig{
        options, {.sampleRate = 48000, .blockSize = block, .inputs = 2}, constantInput(frames)};
    Engine& engine = rig.engine;

    void load(const model::Session& s) {
        REQUIRE(engine.load(s));
        REQUIRE(engine.awaitPlan());
    }
    // The first cycle after a move enters its epoch, before the renderer has placed it.
    void run(std::int64_t more) {
        const std::int64_t to = rig.backend.cycles() * block + more;
        if (EngineTestAccess::rtEpoch(engine) != EngineTestAccess::epoch(engine))
            rig.backend.run(1);
        if (const auto left = to - rig.backend.cycles() * block; left > 0)
            runFrames(engine, rig.backend, options, left, block);
    }
    Channels finish() {
        CHECK(engine.processErrors() == 0);
        engine.stop();
        return rig.backend.capture().channels;
    }
};

const std::array<EngineOptions, 2> kEngines = {kInCallback, EngineOptions{.workers = 1}};

}  // namespace

TEST_CASE("levels: what someone is heard through glides over a seek, a stop and a start" *
          doctest::description("rt")) {
    const model::FxInstance effect = gain(-12);
    const Monitored m(&effect), plain(nullptr);
    Id route;
    const model::Session sent = with(plain.s, [&](model::EditTxn& t) {
        t.modify<model::Track>(plain.track, [](model::Track& x) { x.parentSend.enabled = false; });
        model::Route r;
        r.from.track = plain.track;
        r.to.track = engine_fixture::addChannel(t, model::StripType::Buss);
        route = t.create(r);
    });
    // As it comes in in the first second, 12 dB down from then on.
    struct Lane {
        const model::Session& on;
        Id object;
        std::string_view param;
        double dry, wet;
    };
    for (const Lane& lane :
         {Lane{m.s, m.fx, model::kWetParam, 0, 100}, Lane{m.s, m.fx, model::kBypassParam, 1, 0},
          Lane{plain.s, plain.track, "volume", 0, -12}, Lane{sent, route, "volume", 0, -12}})
        for (const EngineOptions& options : kEngines)
            for (const std::uint32_t block : {64u, 333u, 512u}) {
                CAPTURE(lane.object.str());
                CAPTURE(lane.param);
                CAPTURE(options.anticipative);
                CAPTURE(block);
                Heard h{options, block, 96000};
                h.load(with(lane.on, [&](model::EditTxn& t) {
                    draw(t, lane.object, lane.param, {{0, lane.dry, kHold}, {1, lane.wet, kHold}});
                }));
                std::vector<std::pair<std::int64_t, double>> settled;
                const auto runs = [&](double level) {
                    h.run(9600);
                    settled.emplace_back(h.rig.backend.cycles() * block - 1, level);
                };
                runs(0);
                h.engine.play();
                runs(0);
                h.engine.seek(1.5);
                runs(1);
                h.engine.seek(.5);
                runs(0);
                h.engine.seek(1.5);
                runs(1);
                h.engine.pause();
                h.engine.seek(0);  // a stop that goes back to the start
                runs(0);
                const auto out = h.finish();
                for (const std::size_t side : {0u, 1u}) {
                    CAPTURE(side);
                    const float in = side ? -.25f : .5f;
                    const auto wet = float(double(in) * std::pow(10, -12 / 20.));
                    const std::vector<float> a(out[side].size(), in), b(out[side].size(), wet);
                    glides(out[side], a, b, 4800, std::size_t(settled.back().first));
                    for (const auto& [at, level] : settled)
                        CHECK(double(out[side][std::size_t(at)]) ==
                              doctest::Approx(level > 0 ? double(wet) : double(in)));
                }
            }
}

TEST_CASE("levels: while the transport stands, every curve stands where the playhead is" *
          doctest::description("rt")) {
    const model::FxInstance effect = gain(-12);
    const Monitored m(&effect), plain(nullptr);
    struct Case {
        const char* what;
        double left;  // what the constant 0.5 on the left becomes, half way up each curve
        model::Session session;
    };
    const double wet = std::pow(10, -12 / 20.);
    const Points level{{0, 0}, {2, 100}}, db{{0, -24}, {2, 0}};
    const double half = std::pow(10, -12 / 20.);
    const auto sent = [&](const std::function<void(model::EditTxn&, Id)>& edit) {
        return with(plain.s, [&](model::EditTxn& t) {
            t.modify<model::Track>(plain.track,
                                   [](model::Track& x) { x.parentSend.enabled = false; });
            model::Route r;
            r.from.track = plain.track;
            r.to.track = engine_fixture::addChannel(t, model::StripType::Buss);
            edit(t, t.create(r));
        });
    };
    const Case cases[] = {
        {"wet level", .5 * (.5 + .5 * wet),
         with(m.s, [&](model::EditTxn& t) { draw(t, m.fx, model::kWetParam, level); })},
        {"the plug-in's parameter", .5 * half,
         with(m.s, [&](model::EditTxn& t) { draw(t, m.fx, "gain", db); })},
        {"level", .5 * half,
         with(plain.s, [&](model::EditTxn& t) { draw(t, plain.track, "volume", db); })},
        {"pan", .5 * .5,
         with(plain.s,
              [&](model::EditTxn& t) { draw(t, plain.track, "pan", {{0, 0}, {2, 100}}); })},
        {"a send's level", .5 * half,
         sent([&](model::EditTxn& t, Id route) { draw(t, route, "volume", db); })},
        {"a VCA's level", .5 * half,
         with(plain.s,
              [&](model::EditTxn& t) {
                  model::TrackGroup vca;
                  vca.members = {plain.track};
                  vca.vca = model::Vca{};
                  draw(t, t.create(vca), "volume", db);
              })},
    };
    for (const Case& x : cases)
        for (const EngineOptions& options : kEngines)
            for (const std::uint32_t block : {64u, 333u, 512u}) {
                CAPTURE(std::string(x.what));
                CAPTURE(options.anticipative);
                CAPTURE(block);
                Heard h{options, block, 48000};
                h.load(x.session);
                h.engine.seek(1);
                h.run(24000);
                const auto out = h.finish();
                CHECK(largestDifference(out[0], 9600, 24000) < 1e-7);
                if (std::string_view(x.what) != "pan")
                    CHECK(double(out[0][20000]) == doctest::Approx(x.left).epsilon(1e-4));
                else  // whatever the law, neither end of the curve
                    CHECK(std::fabs(double(out[0][20000]) - .25) < .2);
            }
}

TEST_CASE("levels: modulation goes on evenly while the transport stands, in any block size" *
          doctest::description("rt")) {
    // An LFO that runs whatever the transport does, into each kind of target of a strip that is
    // monitored. It is read every 32 frames, also where blocks are shorter or end in between.
    const model::FxInstance effect = gain(0);
    const Monitored m(&effect);
    const auto moved = [&](Id target, const char* param, double depth, bool drawn = false) {
        return with(m.s, [&](model::EditTxn& t) {
            using engine_fixture::addModule;
            const Id rack = t.create(model::Rack{engine_fixture::addChannel(t), ""});
            const Id lfo = addModule(t, rack, "com.suppleaudio.rack.lfo");
            t.modify<model::RackModule>(lfo, [](model::RackModule& x) {
                x.params = json::parse(R"({"rate": 5})").value();
            });
            const Id out = addModule(t, rack, model::kModOutModule);
            t.create(model::Cable{{lfo, "out"}, {out, "in_1"}, std::nullopt, ""});
            if (drawn) draw(t, target, param, {{0, 0}, {2, 0}});
            model::Modulation route;
            route.source = {out, "in_1"};
            route.target = {target, param};
            route.depth = depth;
            t.create(route);
        });
    };
    struct Case {
        const char* what;
        model::Session session;
    };
    for (const Case& x : {Case{"level", moved(m.track, "volume", -12)},
                          Case{"the plug-in's parameter", moved(m.fx, "gain", -.5)},
                          Case{"the plug-in's parameter, drawn", moved(m.fx, "gain", -.5, true)}})
        for (const EngineOptions& options : kEngines) {
            CAPTURE(std::string(x.what));
            CAPTURE(options.anticipative);
            const auto play = [&](std::uint32_t block) {
                Heard h{options, block, 24000};
                h.load(x.session);
                h.run(24000);
                return h.finish();
            };
            const auto even = play(64);
            CHECK(largestDifference(even[0], 2400, 23000) > .2);  // it is heard
            for (const std::uint32_t block : {16u, 24u, 100u, 333u}) {
                CAPTURE(block);
                CHECK(maxDiff(play(block)[0], 0, even[0], 23000) < 1e-6);
            }
        }
}

TEST_CASE("levels: a take's effect starts every pass as it started the first" *
          doctest::description("rt")) {
    // An item that a loop comes back to: its effect goes from dry to wet, in and out of its bypass
    // or up in its own gain over it, and ends elsewhere than it starts. The loop starts before the
    // item, with it or in the middle of it, or ends in it too. With latency, its own or that of an
    // effect after it, the effect is there before the song is; where another track has it, the
    // item's waits, and begins its passes that much after the song.
    enum class Late { No, Itself, Next, Waits, WaitsAhead };
    const engine_fixture::ProcessTempDir folder("supple-take-levels-", true);
    audio::AudioData constant;
    constant.sampleRate = 48000;
    constant.channels = {std::vector<float>(48000, .5f), std::vector<float>(48000, -.25f)};
    REQUIRE(audio::writeWav(folder.path / "media" / "constant.wav", constant));
    struct Loop {
        double start, length;
    };
    const auto session = [&](std::string_view param, const Points& points, Late late, double rate) {
        model::Project project = model::Project::linear();
        project.playrate = {rate, false};
        model::EditTxn t(model::Session::create(project), 1);
        const Id track = engine_fixture::addChannel(t);
        model::Take take;
        take.source = t.create(model::MediaSource{"constant.wav", "", "wav", 48000, 2, 48000});
        const Id fx = t.create(gain(-12, late == Late::Itself));
        take.chain = {fx};
        if (late == Late::Next || late == Late::WaitsAhead)
            take.chain.push_back(t.create(gain(0, true)));
        if (late == Late::Waits || late == Late::WaitsAhead)
            engine_fixture::addFx(t, engine_fixture::addChannel(t), gain(0, true));
        model::Item item;
        item.track = track;
        item.timebase = model::ItemTimebase::Time;
        item.position = .25;
        item.length = .25;
        item.activeTake = t.create(take);
        item.takes = {*item.activeTake};
        t.create(item);
        draw(t, fx, param, points);
        return requireValue(t.commit());
    };
    const std::string_view own = "gain";
    for (const auto& [param, points] :
         {std::pair{model::kWetParam, Points{{.25, 0}, {.5, 100}}},
          {own, Points{{.25, -12}, {.5, -6}}},
          // Just before the item, where no one hears it yet: how far ahead of the item its effect
          // is entered depends on the block.
          {model::kWetParam, Points{{0, 100, kHold}, {.2495, 0, kHold}, {.375, 100, kHold}}},
          {model::kBypassParam, Points{{.25, 1, kHold}, {.375, 0, kHold}}}})
        for (const EngineOptions& options : kEngines)
            for (const auto& [block, rate] : {std::pair{64u, 1.}, {333u, 1.}, {333u, 1.25}})
                for (const auto& [start, length] :
                     {Loop{0, .625}, {.25, .625}, {.375, .625}, {.3, .15}}) {
                    CAPTURE(param);
                    CAPTURE(options.anticipative);
                    CAPTURE(block);
                    CAPTURE(rate);
                    CAPTURE(start);  // of the loop
                    CAPTURE(length);
                    const auto pass = std::size_t(std::llround(length / rate * 48000));
                    const auto played = [&](Late late) {
                        auto [pool, media, backend, engine] =
                            ManualRig(options, {.sampleRate = 48000, .blockSize = block},
                                      {.captureFrames = std::int64_t(3 * pass) + 4096});
                        REQUIRE(engine.load(session(param, points, late, rate), folder.path));
                        engine.setLoop(start, start + length, true);
                        engine.seek(start);
                        engine.play();
                        runFrames(engine, backend, options, std::int64_t(3 * pass) + 4096, block);
                        const auto from = std::ptrdiff_t(engine.outputLatency());
                        CHECK(engine.processErrors() == 0);
                        engine.stop();
                        auto heard = backend.capture().channels;
                        for (auto& x : heard) x.erase(x.begin(), x.begin() + from);
                        return heard;
                    };
                    const auto plain = played(Late::No);
                    // (A loop inside of the item is come into from its end, and a playrate's
                    // converter hears the jump into the middle of the item.)
                    const bool alike = start + length > .5 && (rate == 1. || start < .375);
                    for (std::size_t c = 0; c < 2; ++c) {
                        const std::vector<float> first(plain[c].begin(),
                                                       plain[c].begin() + std::ptrdiff_t(pass));
                        CHECK(peakOf(first, 0, pass) > .05);
                        for (const std::size_t k : {1u, 2u})
                            if (alike) CHECK(maxDiff(plain[c], k * pass, first, pass) == 0);
                    }
                    // An envelope reaches the plug-in in steps of 32 frames, which are not in the
                    // same places of a pass ahead of the song.
                    const double step = param == own ? 5e-4 : 0;
                    for (const Late late :
                         {Late::Itself, Late::Next, Late::Waits, Late::WaitsAhead}) {
                        // The effect sets its own gain where its sound leaves it, so with latency
                        // it is too early in every pass.
                        if (param == own && late == Late::Itself) continue;
                        CAPTURE(int(late));
                        const auto heard = played(late);
                        for (std::size_t c = 0; c < 2; ++c)
                            for (const std::size_t k : {0u, 1u, 2u}) {
                                CAPTURE(k);
                                // What waits comes to the start from before it, and glides where
                                // the envelope has a step there.
                                const bool glides =
                                    k == 0 && start > 0 &&
                                    (late == Late::Waits || late == Late::WaitsAhead);
                                const std::size_t gap = glides ? std::size_t(kFade) : 0;
                                const std::size_t from = k * pass + gap;
                                const std::vector<float> want(
                                    plain[c].begin() + std::ptrdiff_t(from), plain[c].end());
                                CHECK(maxDiff(heard[c], from, want, pass - gap) <= step);
                            }
                    }
                }
}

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
                for (const std::int64_t blocks : {1, 2, 3}) {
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

TEST_CASE(
    "levels: what passes a missing plug-in beside a late one plays on over an edit elsewhere" *
    doctest::description("rt")) {
    const Wide wide;
    const model::Session s = Wide::session(
        {pinned(engine_fixture::fxOf("com.suppleaudio.test.not-installed"), {1, 2}, {1, 2}),
         beside(pinned(gain(-6, true), {5, 6}, {5, 6}))},
        1);
    const model::Session edited = with(s, [](model::EditTxn& t) { engine_fixture::addChannel(t); });
    for (const EngineOptions& options : kEngines) {
        CAPTURE(options.anticipative);
        const Channels out = wide.play(options, 96, {{s, kBefore}, {edited, 9600}});
        CHECK(*std::max_element(out[0].begin(), out[0].end()) > .4f);
        CHECK(out[0] == wide.play(options, 96, {{s, kBefore + 9600}})[0]);
    }
}
