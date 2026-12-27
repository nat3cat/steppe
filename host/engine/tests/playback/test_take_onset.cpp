// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The effects of a take start afresh at the very frame at which its item begins in what they hear
// (docs/specs/session-plugins.md): what a plug-in does by itself, as an oscillator does, is the
// same in blocks of every size, in an export and on the device.
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/host/scan.h>
#include <supple/test/result.h>

#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

#include "launcher/clip_player_support.h"
#include "realtime/realtime_support.h"

namespace {

using namespace clip_player_test;

constexpr std::int64_t kSwing = 9600;  // frames of the fixture's oscillator

// The edge fixture: an oscillator that turns the level from where the plug-in was reset, or a
// plain delay with this latency.
model::FxInstance edge(model::EditTxn& t, std::array<std::uint8_t, 4> mode) {
    model::FxInstance fx;
    fx.plugin.id = "com.suppleaudio.test.edge";
    fx.state = "sha256:";
    for (const auto byte : mode) *fx.state += std::to_string(byte) + "-";
    t.putBlob(*fx.state,
              std::make_shared<const model::Blob>(model::Blob{{mode.begin(), mode.end()}}));
    return fx;
}
model::FxInstance oscillator(model::EditTxn& t, int oversampling = 1) {
    model::FxInstance fx = edge(t, {26, CLAP_PROCESS_CONTINUE, 0, 0});
    fx.oversampling = oversampling;
    return fx;
}
model::FxInstance late(model::EditTxn& t, std::int64_t frames) {
    return edge(t, {49, std::uint8_t(frames & 0xff), std::uint8_t((frames >> 8) & 0xff), 0});
}

// Half scale for five seconds, and items of it at frames of the song at 120 bpm.
struct Song {
    engine_fixture::ProcessTempDir folder{"supple-onset-", true};
    model::EditTxn t{model::Session::create(model::Project::linear()), 1};
    Id track = engine_fixture::addChannel(t), source;
    // The latency of delays in front of the oscillator and behind it.
    std::int64_t before = 0, after = 0;
    int oversampling = 1;
    model::Isolation isolation = model::Isolation::InProcess;
    std::string plugin;  // instead of the oscillator
    Id effect;           // the last take's

    Song() {
        audio::AudioData half;
        half.sampleRate = 48000;
        half.channels.assign(2, std::vector<float>(240000, .5f));
        std::filesystem::create_directories(folder.path / "media");
        REQUIRE(audio::writeWav(folder.path / "media" / "half.wav", half));
        source = t.create(model::MediaSource{"half.wav", "", "wav", 48000, 2, 240000});
    }
    Id take() {
        model::Take take;
        take.source = source;
        if (before) take.chain.push_back(t.create(late(t, before)));
        model::FxInstance fx = oscillator(t, oversampling);
        fx.isolation = isolation;
        if (!plugin.empty()) {
            fx = {};
            fx.plugin.id = plugin;
        }
        effect = t.create(fx);
        take.chain.push_back(effect);
        if (after) take.chain.push_back(t.create(late(t, after)));
        return t.create(take);
    }
    void item(std::int64_t from, std::int64_t to) {
        model::Item item;
        item.track = track;
        item.position = double(from) / 24000;
        item.length = double(to - from) / 24000;
        item.activeTake = take();
        item.takes = {*item.activeTake};
        t.create(item);
    }
    Id clip(double seconds, model::ClipMode mode) {
        model::Clip clip;
        clip.track = track;
        clip.scene = t.create(model::Scene{"A", "", 0});
        clip.kind = model::ClipKind::Audio;
        clip.length = seconds;
        clip.mode = mode;
        clip.activeTake = take();
        clip.takes = {*clip.activeTake};
        return t.create(clip);
    }
    void rate(double now, double then) {
        model::Envelope rate;
        rate.target = {model::kMaster, "playrate"};
        rate.timebase = model::Timebase::Time;
        rate.points = {{0, now, model::PointShape::Square}, {1.1, then}};
        t.create(rate);
    }
    model::Session done() { return requireValue(t.commit()); }
};

using Range = std::optional<std::pair<double, double>>;

std::vector<float> rendered(const Song& song, const model::Session& s, double from, double to,
                            std::uint32_t block, Range loop = {},
                            std::vector<LaunchLogEntry> launches = {}) {
    InstancePool pool = makePool();
    OfflineSettings settings;
    settings.startSeconds = from;
    settings.endSeconds = to;
    settings.blockSize = block;
    settings.projectDir = song.folder.path;
    settings.loop = loop;
    settings.launches = std::move(launches);
    return requireValue(renderOffline(s, pool, settings)).audio.channels[0];
}

const std::array<EngineOptions, 3> kEvery = {kInCallback, EngineOptions{.workers = 0},
                                             EngineOptions{.renderBlock = 480, .workers = 1}};

// The first of `n` frames in which they differ, or -1.
std::int64_t apart(const std::vector<float>& a, std::size_t from, const std::vector<float>& b,
                   std::size_t n) {
    REQUIRE(a.size() >= from + n);
    REQUIRE(b.size() >= n);
    for (std::size_t i = 0; i < n; ++i)
        if (a[from + i] != b[i]) return std::int64_t(i);
    return -1;
}

// Offline in blocks of other sizes and on the device in every executor: `want`, bit for bit.
void everywhere(const Song& song, const model::Session& s, const std::vector<float>& want,
                double from, double to, Range loop = {}) {
    for (const std::uint32_t block : {1u, 37u, 128u, 4096u}) {
        CAPTURE(block);
        CHECK(apart(rendered(song, s, from, to, block, loop), 0, want, want.size()) == -1);
    }
    for (const EngineOptions& options : kEvery)
        for (const std::uint32_t block : {128u, 1024u}) {
            CAPTURE(options.anticipative);
            CAPTURE(options.renderBlock);
            CAPTURE(block);
            const std::int64_t frames =
                (std::int64_t(want.size()) + 16384) / block * std::int64_t{block};
            const Live live =
                playLive(s, song.folder.path, engine::test::patient(withoutDeviceFades(options)),
                         block, frames, {}, loop, from);
            CHECK(apart(live.left, live.latency, want, want.size()) == -1);
        }
}

}  // namespace

TEST_CASE("take onset: an item's effects start at its first frame" * doctest::description("rt")) {
    host::setBridgeExecutable(BRIDGE_PATH);
    // No block and no grid begins at these. The third begins where the second ends.
    const std::array<std::pair<std::int64_t, std::int64_t>, 3> items = {
        {{5003, 12345}, {20001, 31013}, {31013, 47999}}};
    struct Case {
        std::string what;
        std::int64_t before = 0, after = 0;
        bool bridged = false;
    };
    for (const Case& x :
         {Case{"by itself"}, Case{"behind latency", 1000}, Case{"in front of latency", 0, 777},
          Case{"between latencies", 3001, 64}, Case{"in a bridge", 0, 0, true}}) {
        CAPTURE(x.what);
        Song song;
        song.before = x.before;
        song.after = x.after;
        if (x.bridged) song.isolation = model::Isolation::Dedicated;
        for (const auto& [from, to] : items) song.item(from, to);
        const model::Session s = song.done();
        std::vector<float> want(48000);
        for (const auto& [from, to] : items)
            for (std::int64_t t = from; t < to; ++t)
                want[std::size_t(t)] = float(
                    .5 * std::sin(2 * M_PI * double((t - from + x.before) % kSwing) / kSwing));
        const auto offline = rendered(song, s, 0, 1, 512);
        CHECK(apart(offline, 0, want, want.size()) == -1);
        everywhere(song, s, offline, 0, 1);
    }
}

TEST_CASE("take onset: blocks have no say in an item's effects from any start" *
          doctest::description("rt")) {
    // Oversampled, at two playrates, and from a place in an item or just before one, whose
    // effects then start with the song or while the start is still under way in them.
    struct Case {
        std::string what;
        int oversampling = 1;
        bool rate = false;
    };
    for (const Case& x :
         {Case{"as it is"}, Case{"oversampled", 4}, Case{"at other playrates", 1, true},
          Case{"oversampled at other playrates", 2, true}})
        for (const double from : {0., 7001. / 48000, 19500. / 48000}) {
            CAPTURE(x.what);
            CAPTURE(from);
            Song song;
            song.before = 1000;
            song.after = 77;
            song.oversampling = x.oversampling;
            song.item(5003, 12345);
            song.item(20001, 71013);
            song.item(71013, 90001);
            if (x.rate) song.rate(1.25, .8);
            const model::Session s = song.done();
            const double to = from + 2;
            const auto offline = rendered(song, s, from, to, 512);
            CHECK(engine_fixture::peakOf(offline, 30000, 60000) > .4);
            everywhere(song, s, offline, from, to);
        }
}

TEST_CASE("take onset: a stock effect's oscillator and a knob it smooths start with the item") {
    // Its mix goes with the beat, by a cable.
    const std::filesystem::path file[] = {std::filesystem::path(STOCK_CLAP_DIR) / "Eddy.clap"};
    const host::PluginInfo eddy = requireValue(host::scan(file)).at(0);
    Song song;
    song.plugin = eddy.id;
    song.item(5003, 40001);
    const Id rack = song.t.create(model::Rack{song.track, ""});
    const Id beat = engine_fixture::addModule(song.t, rack, "com.suppleaudio.rack.transport"),
             out = engine_fixture::addModule(song.t, rack, model::kModOutModule);
    song.t.create(model::Cable{{beat, "beat_phase"}, {out, "in_1"}, std::nullopt, ""});
    model::Modulation knob;
    knob.source = {out, "in_1"};
    knob.target = {song.effect, "mix"};
    knob.depth = -.5;
    song.t.create(knob);
    const model::Session s = song.done();
    const auto render = [&](std::uint32_t block) {
        InstancePool pool([&](const model::PluginRef&) { return Result<host::PluginInfo>(eddy); });
        OfflineSettings settings;
        settings.endSeconds = 1;
        settings.blockSize = block;
        settings.projectDir = song.folder.path;
        const auto result = requireValue(renderOffline(s, pool, settings));
        CHECK(result.warnings.empty());
        return result.audio.channels[0];
    };
    const auto want = render(512);
    CHECK(engine_fixture::peakOf(want, 6000, 40000) > .1);
    for (const std::uint32_t block : {1u, 37u, 4096u}) {
        CAPTURE(block);
        CHECK(apart(render(block), 0, want, want.size()) == -1);
    }
}

TEST_CASE("take onset: an item's effects start afresh in each pass of a loop" *
          doctest::description("rt")) {
    // The loop's edges lie in items, beside them by less than a block, or on them; the effects'
    // latency is shorter than the gaps between two passes of an item, or longer.
    struct Loop {
        std::int64_t from, to;
    };
    for (const std::int64_t before : {0, 20, 40, 1000})
        for (const Loop loop : {Loop{4801, 31100}, Loop{4990, 12360}, Loop{8000, 25000}}) {
            CAPTURE(before);
            CAPTURE(loop.from);
            Song song;
            song.before = before;
            song.item(5003, 12345);
            song.item(20001, 31013);
            const model::Session s = song.done();
            const Range range = std::pair{double(loop.from) / 48000, double(loop.to) / 48000};
            const auto offline = rendered(song, s, 0, 1.5, 512, range);
            everywhere(song, s, offline, 0, 1.5, range);
        }
}

TEST_CASE("take onset: an item's effects start afresh in each pass at another playrate" *
          doctest::description("rt")) {
    // The gap between two passes of the item is 28 frames of the song. (An offline render loops at
    // the song's own speed only.)
    constexpr std::int64_t kLoop = 4990, kEnd = 12360, kItem = 5003;
    for (const std::int64_t before : {0, 20, 40, 1000})
        for (const double then : {1.25, .8}) {
            CAPTURE(before);
            CAPTURE(then);
            Song song;
            song.before = before;
            song.item(kItem, 12345);
            song.rate(1.25, then);
            const model::Session s = song.done();
            const auto play = [&](const EngineOptions& options, std::uint32_t block) {
                const Live live = playLive(s, song.folder.path, withoutDeviceFades(options), block,
                                           96000 / block * std::int64_t{block}, {},
                                           std::pair{double(kLoop) / 48000, double(kEnd) / 48000});
                return std::vector<float>(live.left.begin() + live.latency, live.left.end());
            };
            const auto want = play(kInCallback, 64);
            if (then == 1.25 && before <= 20) {
                // It has left the item before it comes to it again: the oscillator starts there.
                for (std::int64_t pass = 1; pass < 12; ++pass) {
                    CAPTURE(pass);
                    const double begins =
                        double(kEnd + (pass - 1) * (kEnd - kLoop) + kItem - kLoop);
                    const auto at = std::int64_t(std::ceil(begins / 1.25));
                    const auto turned =
                        .5 * std::sin(2 * M_PI * double(1000 + before) / double(kSwing));
                    CHECK(double(want[std::size_t(at + 1000)]) ==
                          doctest::Approx(turned).epsilon(1e-3));
                }
            }
            for (const EngineOptions& options : kEvery)
                for (const std::uint32_t block : {48u, 128u, 1024u}) {
                    CAPTURE(options.anticipative);
                    CAPTURE(options.renderBlock);
                    CAPTURE(block);
                    const auto got = play(options, block);
                    CHECK(apart(got, 0, want, std::min(got.size(), want.size())) == -1);
                }
        }
}

TEST_CASE("take onset: a clip's effects start with it" * doctest::description("rt")) {
    for (const bool rate : {false, true})
        for (const model::ClipMode mode : {model::ClipMode::Loop, model::ClipMode::Once})
            for (const std::int64_t before : {0, 1000}) {
                CAPTURE(rate);
                CAPTURE(int(mode));
                CAPTURE(before);
                Song song;
                song.before = before;
                const Id clip = song.clip(.61, mode);
                if (rate) song.rate(1.25, .8);
                const model::Session s = song.done();
                for (const EngineOptions& options : kEvery)
                    for (const std::uint32_t block : {128u, 1024u}) {
                        CAPTURE(options.anticipative);
                        CAPTURE(options.renderBlock);
                        CAPTURE(block);
                        LaunchRequest request;
                        request.track = song.track;
                        request.clip = clip;
                        LaunchRequest stop;
                        stop.track = song.track;
                        stop.action = LaunchLogEntry::Action::Stop;
                        // Beside every block's and every grid's start; off, and on again. Between
                        // them the engine is serviced as the app does, which places a launch
                        // again that the renderer passed while it was being placed.
                        using Quantize = model::LaunchQuantize;
                        std::vector<Step> steps{{4096 / block, {request}, Quantize::None}};
                        const auto service = [&](std::int64_t from, std::int64_t to) {
                            for (std::int64_t at = from; at < to; at += 2048)
                                steps.push_back({at / block, {}});
                        };
                        service(6144, 40960);
                        steps.push_back({std::int64_t{41984} / block, {stop}, Quantize::None});
                        service(44032, 61440);
                        steps.push_back({std::int64_t{61440} / block, {request}, Quantize::Beat});
                        service(63488, 81920);
                        const Live live = playLive(s, song.folder.path, withoutDeviceFades(options),
                                                   block, 144384, steps);
                        INFO(live.report << describe(live.log));
                        CHECK(live.log.size() == 3);
                        const double seconds = 2.5;
                        for (const std::uint32_t offline : {37u, 512u, 4096u}) {
                            CAPTURE(offline);
                            const auto want = rendered(song, s, 0, seconds, offline, {}, live.log);
                            CHECK(engine_fixture::peakOf(want, 20000, 40000) > .4);
                            CHECK(apart(live.left, live.latency, want, want.size()) == -1);
                        }
                    }
            }
}
