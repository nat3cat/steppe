// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Where in the song a plug-in is told to be, around a loop's end: at the sound
// that it works on, however far it runs ahead of the song or behind it
// (docs/specs/engine.md#latency-compensation).
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include "../../../../tests/file_platform.h"
#include "engine_fixture.h"
#include "realtime/realtime_support.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

namespace {

constexpr double kRate = 48000.0;

// The edge fixture as a delay of so many frames, or as what says where it is
// told to be (mode 46: on the left; the right passes).
model::FxInstance edge(model::EditTxn& t, std::uint8_t mode, unsigned frames = 0) {
    model::FxInstance fx;
    fx.plugin.id = "com.suppleaudio.test.edge";
    fx.state = "sha256:told-" + std::to_string(mode) + "-" + std::to_string(frames);
    t.putBlob(*fx.state, std::make_shared<const model::Blob>(
                             model::Blob{{mode, static_cast<std::uint8_t>(frames),
                                          static_cast<std::uint8_t>(frames >> 8), 0}}));
    return fx;
}

enum class Where { Take, Track, Bus };

// An item over ten seconds that plays where it is: frame k holds k / 48000 / 8.
struct Ruler {
    static constexpr std::int64_t kFrames = 480000;
    std::filesystem::path dir = supple::test::uniqueTempDir("supple-told-");
    std::filesystem::path file = dir / "ruler.wav";

    Ruler() {
        std::filesystem::create_directories(dir);
        audio::AudioData a;
        a.sampleRate = 48000;
        a.channels.assign(1, std::vector<float>(kFrames));
        for (std::size_t k = 0; k < kFrames; ++k)
            a.channels[0][k] = static_cast<float>(double(k) / kRate / 8);
        REQUIRE(audio::writeWav(file, a));
    }
    ~Ruler() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    Ruler(const Ruler&) = delete;
    Ruler& operator=(const Ruler&) = delete;

    // The effects on the item's take, on its track or on a bus behind it; `beside` another track
    // with more latency than they have.
    model::Session session(double rate, Where where, bool beside, bool live) const {
        model::EditTxn t(
            live ? keyboardSession() : model::Session::create(model::Project::linear()), 2);
        auto project = t.project();
        project.playrate = {rate, false};
        t.setProject(project);
        const Id track = engine_fixture::addChannel(t);
        model::Take tk;
        tk.source =
            t.create(model::MediaSource{file.generic_string(), "", "wav", 48000, 1, kFrames});
        const auto late = t.create(edge(t, 49, 700)), told = t.create(edge(t, 46)),
                   after = t.create(edge(t, 49, 90));
        if (where == Where::Take) tk.chain = {late, told, after};
        t.modify<model::Track>(track, [&](model::Track& x) {
            if (where == Where::Track) x.chain = {late, told, after};
            if (where == Where::Bus) x.chain = {late};
        });
        if (where == Where::Bus) {
            const Id bus = engine_fixture::addChannel(t, model::StripType::Buss);
            t.modify<model::Track>(bus, [&](model::Track& x) { x.chain = {told, after}; });
            t.modify<model::Track>(track, [](model::Track& x) { x.parentSend.enabled = false; });
            model::Route send;
            send.from.track = track;
            send.to.track = bus;
            t.create(send);
        }
        if (beside) {
            const Id other = engine_fixture::addChannel(t);
            const Id later = t.create(edge(t, 49, 1500));
            t.modify<model::Track>(other, [&](model::Track& x) { x.chain = {later}; });
        }
        model::Item item;
        item.track = track;
        item.length = 10.0;
        item.timebase = model::ItemTimebase::Time;
        item.takes = {t.create(tk)};
        item.activeTake = item.takes.front();
        t.create(item);
        return t.commit().value();
    }
};

struct Played {
    std::vector<float> told, heard;
};

Played play(const model::Session& s, const EngineOptions& options, std::uint32_t block,
            std::int64_t frames, const LoopRange& loop) {
    auto [pool, media, backend, engine] =
        ManualRig(options, {.sampleRate = kRate, .blockSize = block, .midiInputs = true},
                  keyboard({}, frames + block));
    REQUIRE(engine.load(s));
    REQUIRE(engine.awaitPlan());
    engine.setLoop(double(loop.start) / kRate, double(loop.end) / kRate, loop.on);
    engine.play();
    runCycles(engine, backend, options, (frames + block - 1) / block, block);
    CHECK(engine.anticipationMisses() == 0);
    CHECK(engine.processErrors() == 0);
    engine.stop();
    return {backend.capture().channels[0], backend.capture().channels[1]};
}

// The frames at which the loop begins again.
std::vector<std::size_t> turns(const std::vector<float>& place) {
    std::vector<std::size_t> out;
    for (std::size_t i = 1; i < place.size(); ++i)
        if (place[i] != 0 && place[i] < place[i - 1] - .01f &&
            (out.empty() || i > out.back() + 200))
            out.push_back(i);
    return out;
}

}  // namespace

TEST_CASE("a plug-in is told where the sound it works on is, through a loop's end" *
          doctest::description("rt")) {
    const Ruler ruler;
    constexpr LoopRange loop{24000, 24000 + 14011, true};
    for (const double rate : {1.0, 1.25})
        for (const auto& [where, beside] : {std::pair{Where::Take, false},
                                            {Where::Take, true},
                                            {Where::Track, false},
                                            {Where::Track, true},
                                            {Where::Bus, true}})
            for (const bool live : {false, true}) {
                const model::Session s = ruler.session(rate, where, beside, live);
                for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
                    for (const std::uint32_t block : {64u, 512u}) {
                        INFO("rate " << rate << ", place " << int(where) << ", beside " << beside
                                     << ", live " << live << ", anticipative "
                                     << options.anticipative << ", block " << block);
                        const Played got = play(s, options, block, 80000, loop);
                        const auto jumps = turns(got.heard), told = turns(got.told);
                        int off = 0;
                        std::size_t first = 0;
                        for (std::size_t i = 1; i < got.told.size(); ++i) {
                            // A playrate's reader rings where the loop jumps.
                            if (got.heard[i] == 0 ||
                                (rate != 1 && std::ranges::any_of(jumps, [&](std::size_t jump) {
                                     return i + 200 > jump && i < jump + 200;
                                 })))
                                continue;
                            const double by = double(got.told[i] - got.heard[i]) * 8 * kRate;
                            if (std::abs(by) > 3 && off++ == 0) first = i;
                        }
                        INFO("first at " << first << ": told "
                                         << double(got.told[first]) * 8 * kRate << ", heard "
                                         << double(got.heard[first]) * 8 * kRate);
                        REQUIRE(jumps.size() >= 2);
                        REQUIRE(told.size() == jumps.size());
                        for (std::size_t k = 0; k < jumps.size(); ++k)
                            CHECK(std::max(told[k], jumps[k]) - std::min(told[k], jumps[k]) < 4);
                        CHECK(off == 0);
                    }
            }
}

TEST_CASE("a loop shorter than the latency is told in as many passes as it plays" *
          doctest::description("rt")) {
    const Ruler ruler;
    const model::Session s = ruler.session(1, Where::Track, false, false);
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (const std::uint32_t block : {64u, 512u}) {
            CAPTURE(options.anticipative);
            CAPTURE(block);
            const Played got = play(s, options, block, 40000, {24000, 24300, true});
            std::size_t passes = 0, off = 0;
            for (std::size_t i = 1; i < got.told.size(); ++i) {
                passes += got.heard[i] < got.heard[i - 1];
                off += got.heard[i] != 0 &&
                       std::abs(double(got.told[i] - got.heard[i])) * 8 * kRate > 1;
            }
            CHECK(passes > 40);
            CHECK(off == 0);
        }
}

TEST_CASE("what is drawn before a loop is not heard at its end behind latency" *
          doctest::description("rt")) {
    const Ruler ruler;
    constexpr LoopRange loop{24000, 24000 + 14011, true};
    // 12 dB down until the loop begins: the fader, a plug-in's gain and a send, all behind 700
    // frames of latency.
    for (const int target : {0, 1, 2})
        for (const bool live : {false, true}) {
            const auto session = [&](bool drawn) {
                model::EditTxn t(
                    live ? keyboardSession() : model::Session::create(model::Project::linear()), 2);
                const Id track = engine_fixture::addChannel(t);
                const Id bus = engine_fixture::addChannel(t, model::StripType::Buss);
                const Id late = t.create(edge(t, 49, 700));
                const Id gain = t.create(engine_fixture::fxOf("com.suppleaudio.test.gain"));
                t.modify<model::Track>(track, [&](model::Track& x) {
                    x.chain = {late, gain};
                    x.parentSend.enabled = false;
                });
                model::Route send;
                send.from.track = track;
                send.to.track = bus;
                const Id route = t.create(send);
                model::Take tk;
                tk.source = t.create(model::MediaSource{ruler.file.generic_string(), "", "wav",
                                                        48000, 1, Ruler::kFrames});
                model::Item item;
                item.track = track;
                item.length = 10.0;
                item.timebase = model::ItemTimebase::Time;
                item.takes = {t.create(tk)};
                item.activeTake = item.takes.front();
                t.create(item);
                if (drawn) {
                    model::Envelope env;
                    env.target = {target == 0   ? track
                                  : target == 1 ? gain
                                                : route,
                                  target == 1 ? "gain" : "volume"};
                    env.timebase = model::Timebase::Time;
                    env.points = {{0, -12, model::PointShape::Square},
                                  {double(loop.start) / kRate, 0}};
                    t.create(env);
                }
                return t.commit().value();
            };
            const auto even = session(false), drawn = session(true);
            for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
                for (const std::uint32_t block : {64u, 512u}) {
                    CAPTURE(target);
                    CAPTURE(live);
                    CAPTURE(options.anticipative);
                    CAPTURE(block);
                    const auto a = play(even, options, block, 80000, loop).heard;
                    const auto b = play(drawn, options, block, 80000, loop).heard;
                    const auto from = std::size_t(loop.start) + 5000;
                    CHECK(b[5000] < .5f * a[5000]);
                    CHECK(std::vector(a.begin() + from, a.end()) ==
                          std::vector(b.begin() + from, b.end()));
                }
        }
}

TEST_CASE("a plug-in in a rack is told one place while the song stands" *
          doctest::description("rt")) {
    // It is played in parts of 32 frames, and what it says goes on from the start of each.
    model::EditTxn t(model::Session::create(model::Project::linear()), 1);
    // A strip that hears the device, so that all of it is heard though the song stands, plays into
    // the rack, and another hears that.
    const Id source = engine_fixture::addChannel(t), track = engine_fixture::addChannel(t),
             rack = t.create(model::Rack{track, ""});
    model::RackModule plugin;
    plugin.rack = rack;
    plugin.type = std::string(model::kPluginModule);
    plugin.version = "1.0.0";
    plugin.fx = t.create(edge(t, 46));
    const Id told = t.create(plugin),
             in = engine_fixture::addModule(t, rack, "com.suppleaudio.rack.in"),
             out = engine_fixture::addModule(t, rack, "com.suppleaudio.rack.out");
    t.create(model::Cable{{in, "l"}, {told, "in_l"}, std::nullopt, ""});
    t.create(model::Cable{{told, "out_l"}, {out, "l"}, std::nullopt, ""});
    model::Route input;
    input.from.hwChannels = std::vector<int>{1, 2};
    input.to.track = source;
    const Id device = t.create(input);
    t.modify<model::Track>(source, [&](model::Track& x) {
        x.record.input = device;
        x.record.monitor = model::Monitor::On;
        x.record.armed = true;
    });
    model::Route send;
    send.from.track = source;
    send.to.module = in;
    t.create(send);
    model::Route heard;
    heard.from.module = out;
    heard.to.track = track;
    const Id route = t.create(heard);
    t.modify<model::Track>(track, [&](model::Track& x) { x.record.input = route; });
    const auto session = requireValue(t.commit());
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 1}}) {
        CAPTURE(options.anticipative);
        auto [pool, media, backend, engine] = ManualRig(
            options, {.sampleRate = kRate, .blockSize = 128, .inputs = 2}, {.captureFrames = 8192});
        REQUIRE(engine.load(session));
        engine.seek(2.0);
        runFrames(engine, backend, options, 8192, 128);
        engine.stop();
        const auto& x = backend.capture().channels[0];
        const auto [least, most] = std::minmax_element(x.end() - 2048, x.end());
        CHECK(double(*least) == doctest::Approx(2.0 / 8));
        CHECK(double(*most - *least) <= 32 / kRate / 8);
    }
}
