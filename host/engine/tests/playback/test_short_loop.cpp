// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A transport loop that is shorter than the latency of what plays in it
// (docs/specs/engine.md#latency-compensation): several of its passes are on their way at once, and
// what it repeats is the same as without the latency.
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/test/result.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#include "engine_test_access.h"
#include "launcher/clip_player_support.h"
#include "realtime/realtime_support.h"

namespace {

using namespace clip_player_test;
namespace midi = supple::midi;

struct Range {
    std::int64_t from, to;
};

// A delay that reports itself.
model::FxInstance lateFx(model::EditTxn& t, std::int64_t frames) {
    model::FxInstance fx;
    fx.plugin.id = "com.suppleaudio.test.edge";
    fx.state = "sha256:late" + std::to_string(frames);
    std::vector<std::uint8_t> state;
    for (const auto byte : {std::int64_t{49}, frames & 0xff, (frames >> 8) & 0xff, frames >> 16})
        state.push_back(static_cast<std::uint8_t>(byte));
    t.putBlob(*fx.state, std::make_shared<const model::Blob>(model::Blob{std::move(state)}));
    return fx;
}
Id late(model::EditTxn& t, std::int64_t frames) { return t.create(lateFx(t, frames)); }

// Each kind of thing that plays through its own effects, the last of which is `latency` late.
enum class What { Audio, Notes, Clip, ClipNotes };
constexpr std::array<What, 4> kAll = {What::Audio, What::Notes, What::Clip, What::ClipNotes};
std::string nameOf(What what) {
    constexpr std::array<const char*, 4> kNames = {"an audio take", "a MIDI take", "an audio clip",
                                                   "a MIDI clip"};
    return kNames[std::size_t(what)];
}

struct Song {
    engine_fixture::ProcessTempDir folder{"supple-short-loop-", true};
    model::EditTxn t{model::Session::create(model::Project::linear()), 1};
    Id track = engine_fixture::addChannel(t), clip;

    // At 120 bpm (a beat is 24000 frames) it begins at `begins` and ends at `ends`.
    Song(What what, std::int64_t latency, std::int64_t begins = 0, std::int64_t ends = 192000) {
        model::Take take;
        const bool notes = what == What::Notes || what == What::ClipNotes;
        if (notes) {
            model::MidiSource source;
            source.sequence.ppq = 24000;  // a tick is a frame
            source.sequence.length = 192000;
            // One over all of it, one that comes and goes many times, and a wheel.
            source.sequence.notes.push_back({100, 190000, 0, 40, 100, 0});
            for (int i = 0; i < 600; ++i)
                source.sequence.notes.push_back(
                    {i * 313, 211, 0, std::uint8_t(50 + i % 13), std::uint8_t(20 + i % 90), 0});
            for (int i = 0; i < 900; ++i)
                source.sequence.controls.push_back(
                    {i * 211, midi::ControlKind::CC, 0, 1, 1 + i % 120});
            source.sequence.canonicalize();
            take.source = t.create(source);
            take.chain.push_back(t.create(engine_fixture::fxOf("com.suppleaudio.test.midi-state")));
        } else {
            // Each frame says where it is.
            audio::AudioData ramp;
            ramp.sampleRate = 48000;
            ramp.channels.assign(2, std::vector<float>(192000));
            for (std::size_t i = 0; i < 192000; ++i)
                ramp.channels[0][i] = ramp.channels[1][i] = float(i + 1) / 262144;
            std::filesystem::create_directories(folder.path / "media");
            REQUIRE(audio::writeWav(folder.path / "media" / "ramp.wav", ramp));
            take.source = t.create(model::MediaSource{"ramp.wav", "", "wav", 48000, 2, 192000});
        }
        take.chain.push_back(late(t, latency));
        const Id made = t.create(take);
        if (what == What::Audio || what == What::Notes) {
            model::Item item;
            item.track = track;
            item.position = double(begins) / 24000;
            item.length = double(ends - begins) / 24000;
            item.takes = {made};
            item.activeTake = made;
            t.create(item);
            return;
        }
        model::Clip c;
        c.track = track;
        c.scene = t.create(model::Scene{"A", "", 0});
        c.kind = notes ? model::ClipKind::Midi : model::ClipKind::Audio;
        c.length = notes ? 8 : 4;
        c.takes = {made};
        c.activeTake = made;
        clip = t.create(c);
    }
    model::Session done() { return requireValue(t.commit()); }
    std::vector<LaunchLogEntry> launches(std::int64_t at) const {
        if (clip == Id{}) return {};
        LaunchLogEntry e;
        e.track = track;
        e.clip = clip;
        e.runningFrame = e.anchorSample = at;
        e.anchorBeat = double(at) / 24000;
        return {e};
    }
};

using Sides = std::vector<std::vector<float>>;

Sides rendered(const Song& song, const model::Session& s, std::int64_t from, std::int64_t frames,
               std::uint32_t block, Range loop, std::vector<LaunchLogEntry> launches) {
    InstancePool pool = makePool();
    OfflineSettings settings;
    settings.startSeconds = double(from) / 48000;
    settings.endSeconds = double(from + frames) / 48000;
    settings.blockSize = block;
    settings.projectDir = song.folder.path;
    settings.loop = {double(loop.from) / 48000, double(loop.to) / 48000};
    settings.launches = std::move(launches);
    return requireValue(renderOffline(s, pool, settings)).audio.channels;
}

// The first frame from `from` on in which they differ, or -1.
std::int64_t apart(const Sides& a, const Sides& b, std::int64_t from = 0) {
    REQUIRE(a.size() == b.size());
    for (std::size_t side = 0; side < a.size(); ++side) {
        REQUIRE(a[side].size() == b[side].size());
        for (std::size_t i = std::size_t(from); i < a[side].size(); ++i)
            if (a[side][i] != b[side][i]) return std::int64_t(i);
    }
    return -1;
}

const std::array<EngineOptions, 3> kEvery = {kInCallback, EngineOptions{.workers = 0},
                                             EngineOptions{.renderBlock = 480, .workers = 1}};

Live played(const Song& song, const model::Session& s, const EngineOptions& options,
            std::uint32_t block, std::int64_t from, std::int64_t frames, Range loop,
            model::LaunchQuantize quantize = model::LaunchQuantize::None) {
    std::vector<Step> steps;
    if (song.clip != Id{}) {
        LaunchRequest ask;
        ask.track = song.track;
        ask.clip = song.clip;
        steps.push_back({0, {ask}, quantize});
    }
    return playLive(s, song.folder.path, engine::test::patient(withoutDeviceFades(options)), block,
                    (frames + 16384) / block * std::int64_t{block}, steps,
                    std::pair{double(loop.from) / 48000, double(loop.to) / 48000},
                    double(from) / 48000);
}

// From where on a song that starts amid an item whose effects take `late` frames sounds as it is
// rendered. The device's callback has no time to let them hear so many frames before, so there the
// item fades in once they have got through.
std::int64_t heardFrom(What what, const EngineOptions& options, std::int64_t late) {
    const bool take = what == What::Audio || what == What::Notes;
    return take && !options.anticipative && late > 2048 ? late + 144 : 0;
}

}  // namespace

TEST_CASE("short loop: a take or a clip repeats the same however late its effects are") {
    constexpr std::int64_t kFrames = 40000;
    for (const What what : kAll)
        // A little longer than the latency, as long, and up to a hundred times shorter.
        for (const std::int64_t length : {5100, 5000, 2500, 777, 50})
            for (const std::int64_t from : {24003, 24010, 9000}) {
                CAPTURE(nameOf(what));
                CAPTURE(length);
                CAPTURE(from);
                constexpr std::int64_t kLate = 5000;
                const Range loop{24003, 24003 + length};
                Song a(what, 0), b(what, kLate);
                const auto launches = a.launches(from);
                const model::Session plain = a.done(), delayed = b.done();
                const Sides want = rendered(a, plain, from, kFrames, 512, loop, launches);
                CHECK(engine_fixture::peakOf(want[0], 20000, 30000) > 0);
                for (const std::uint32_t block : {512u, 48u, 4096u}) {
                    CAPTURE(block);
                    CHECK(apart(rendered(b, delayed, from, kFrames, block, loop, launches), want,
                                kLate) == -1);
                }
            }
}

TEST_CASE("short loop: an item that fills only a part of it repeats the same however late it is") {
    constexpr std::int64_t kFrames = 40000, kLate = 5000, kFrom = 9000;
    for (const What what : {What::Audio, What::Notes})
        for (const std::int64_t length : {5100, 2500, 777})
            // Behind the loop's start, before its end, or neither.
            for (const auto& [before, after] : {std::pair{0, 3}, {3, 0}, {3, 3}}) {
                CAPTURE(nameOf(what));
                CAPTURE(length);
                CAPTURE(before);
                CAPTURE(after);
                const Range loop{24003, 24003 + length};
                const std::int64_t begins = before ? loop.from + length / before : 0;
                const std::int64_t ends = after ? loop.to - length / after : 192000;
                Song a(what, 0, begins, ends), b(what, kLate, begins, ends);
                const model::Session plain = a.done(), delayed = b.done();
                const Sides want = rendered(a, plain, kFrom, kFrames, 512, loop, {});
                CHECK(engine_fixture::peakOf(want[0], 20000, 30000) > 0);
                for (const std::uint32_t block : {512u, 48u}) {
                    CAPTURE(block);
                    CHECK(apart(rendered(b, delayed, kFrom, kFrames, block, loop, {}), want,
                                kLate) == -1);
                }
            }
}

TEST_CASE("short loop: it is played as it is rendered" * doctest::description("rt")) {
    constexpr std::int64_t kFrames = 30000, kFrom = 24010, kLate = 5000;
    for (const What what : kAll)
        for (const std::int64_t length : {5000, 777}) {
            CAPTURE(nameOf(what));
            CAPTURE(length);
            const Range loop{24003, 24003 + length};
            Song song(what, kLate);
            const model::Session s = song.done();
            for (const EngineOptions& options : kEvery)
                for (const std::uint32_t block : {128u, 1024u}) {
                    CAPTURE(options.anticipative);
                    CAPTURE(options.renderBlock);
                    CAPTURE(block);
                    const Live live = played(song, s, options, block, kFrom, kFrames, loop);
                    Sides want = rendered(song, s, kFrom, kFrames, 512, loop, live.log);
                    CHECK(engine_fixture::peakOf(want[0], 20000, 30000) > 0);
                    const std::int64_t from = heardFrom(what, options, kLate);
                    want[0].erase(want[0].begin(), want[0].begin() + from);
                    CHECK(maxDiff(live.left, std::size_t(live.latency + from), want[0],
                                  want[0].size()) == 0.0);
                }
        }
}

TEST_CASE("short loop: at another playrate a take or a clip repeats the same however late it is" *
          doctest::description("rt")) {
    constexpr std::int64_t kFrames = 60000, kLate = 5000;
    for (const What what : kAll)
        for (const std::int64_t length : {8000, 2500, 777}) {
            CAPTURE(nameOf(what));
            CAPTURE(length);
            const Range loop{96003, 96003 + length};
            // In the loop, or before the bar that a clip is launched on.
            const std::int64_t from = what == What::Audio || what == What::Notes ? 96010 : 56000;
            const auto play = [&](std::int64_t latency, const EngineOptions& options,
                                  std::uint32_t block) {
                Song song(what, latency);
                auto project = song.t.project();
                project.playrate = {1.25, false};
                song.t.setProject(project);
                Live live = played(song, song.done(), options, block, from, kFrames, loop,
                                   model::LaunchQuantize::Bar);
                live.left.erase(live.left.begin(), live.left.begin() + live.latency);
                live.left.resize(kFrames);
                return live;
            };
            const Live want = play(0, kInCallback, 64);
            CHECK(engine_fixture::peakOf(want.left, 40000, 50000) > 0);
            for (const EngineOptions& options : kEvery)
                for (const std::uint32_t block : {64u, 1024u}) {
                    CAPTURE(options.anticipative);
                    CAPTURE(options.renderBlock);
                    CAPTURE(block);
                    CHECK(apart({play(kLate, options, block).left}, {want.left},
                                std::max(kLate, heardFrom(what, options, kLate))) == -1);
                }
        }
}

TEST_CASE("short loop: the device gets every frame, however many latencies there are" *
          doctest::description("rt")) {
    // Each effect begins a pass where it gets there itself: here every 64 frames.
    constexpr std::int64_t kFrames = 80000, kFrom = 9000;
    const Range loop{24003, 26003};
    Song song(What::Audio, 64);
    for (int i = 0; i < 40; ++i) engine_fixture::addFx(song.t, song.track, lateFx(song.t, 64));
    const model::Session s = song.done();
    const Sides want = rendered(song, s, kFrom, kFrames, 512, loop, {});
    for (const EngineOptions& options : kEvery) {
        CAPTURE(options.anticipative);
        CAPTURE(options.renderBlock);
        const Live live = played(song, s, options, 4096, kFrom, kFrames, loop);  // no miss
        CHECK(live.latency == 40 * 64);
        CHECK(maxDiff(live.left, live.latency, want[0], want[0].size()) == 0.0);
    }
}

namespace {

// Loops of 150 to 1000 frames, each asked for as the one before has gone round two or three
// times; what is heard of the ramp then, as places in the song, and the epochs begun on the way.
struct Changing {
    std::vector<LoopRange> loops;
    std::vector<std::int64_t> heard;  // from the first frame of the song on
    std::uint64_t epochs = 0;
};
Changing changing(std::int64_t latency, int changes, std::int64_t length) {
    constexpr std::uint32_t kBlock = 32;
    Song song(What::Audio, 0);
    // Another track has the late effect: this one waits for it, behind the transport.
    engine_fixture::addFx(song.t, engine_fixture::addChannel(song.t), lateFx(song.t, latency));
    const model::Session s = song.done();
    const std::vector<float> ramp = rendered(song, s, 0, 40000, 512, {}, {})[0];

    Changing out;
    for (int i = 0; i <= changes; ++i) {
        const std::int64_t start = 24000 + i * 7;
        out.loops.push_back({start, start + length + i % 5, true});
    }
    auto [pool, media, backend, engine] =
        ManualRig(withoutDeviceFades(kInCallback), {.sampleRate = 48000, .blockSize = kBlock},
                  {.captureFrames = 400000});
    REQUIRE(engine.load(s, song.folder.path));
    REQUIRE(engine.awaitPlan());
    CHECK(engine.outputLatency() == latency);
    const auto set = [&](const LoopRange& loop) {
        engine.setLoop(double(loop.start) / 48000, double(loop.end) / 48000, true);
    };
    set(out.loops[0]);
    engine.seek(0.4);
    engine.play();
    const auto epoch = EngineTestAccess::epoch(engine);
    std::int64_t cycles = 0;
    const auto run = [&](std::int64_t n) {
        backend.run(n);
        cycles += n;
    };
    run(5000 / kBlock);
    for (int i = 1; i <= changes; ++i) {
        // Twice round, and then to where neither loop ends in what this block or the next plays.
        run((2 * length) / kBlock);
        const auto close = [&](const LoopRange& loop) {
            const std::int64_t at = engine.transport().sample;
            return loop.endsWithin(at - kBlock, at + 2 * kBlock);
        };
        while (close(out.loops[std::size_t(i)]) || close(out.loops[std::size_t(i - 1)])) run(1);
        set(out.loops[std::size_t(i)]);
        run(1);
        engine.service();  // the app's tick, which sees to a change that was refused
    }
    run((latency + 20000) / kBlock);
    out.epochs = EngineTestAccess::epoch(engine) - epoch;
    engine.stop();
    CHECK(engine.processErrors() == 0);
    std::vector<float> device = backend.capture().channels[0];
    device.resize(std::size_t(cycles * kBlock));
    for (const float x : device)
        out.heard.push_back(x == 0 ? -1 : std::ranges::lower_bound(ramp, x) - ramp.begin());
    return out;
}

// How often it goes on neither with the next frame nor from a loop's end to its start.
int jumps(const Changing& c) {
    int count = 0;
    for (std::size_t i = 1; i < c.heard.size(); ++i) {
        const std::int64_t from = c.heard[i - 1], to = c.heard[i];
        if (to < 0 || to == from + 1) continue;
        count += std::ranges::none_of(c.loops, [&](const LoopRange& loop) {
            return from == loop.end - 1 && to == loop.start;
        });
    }
    return count;
}

}  // namespace

TEST_CASE("short loop: a track that waits hears each of the loops that were changed meanwhile" *
          doctest::description("rt")) {
    constexpr std::int64_t kLate = 30000;
    // Twelve are on their way at once.
    const Changing now = changing(0, 12, 1000), late = changing(kLate, 12, 1000);
    CHECK(now.epochs == 0);
    CHECK(late.epochs == 0);
    CHECK(jumps(now) == 0);
    CHECK(jumps(late) == 0);
    REQUIRE(late.heard.size() > std::size_t(kLate));
    const std::vector<std::int64_t> heard(late.heard.begin() + kLate, late.heard.end());
    const std::size_t both = std::min(heard.size(), now.heard.size());
    CHECK(std::equal(heard.begin(), heard.begin() + std::ptrdiff_t(both), now.heard.begin()));
    // More than are remembered: a change that finds no room begins an epoch, and so none is lost
    // and no place in the song passed over.
    const Changing many = changing(2 * kLate, 200, 150);
    CHECK(many.epochs > 0);
    CHECK(many.epochs < 5);
    CHECK(jumps(many) == 0);
    const LoopRange& last = many.loops.back();
    CHECK(std::ranges::count(many.heard, last.start) > 10);
    CHECK(many.heard.back() >= last.start);
    CHECK(many.heard.back() < last.end);
}

TEST_CASE("short loop: a recorded master says of each pass where it is" *
          doctest::description("rt")) {
    constexpr std::int64_t kLate = 5000, kFrom = 23000;
    const Range loop{24003, 26003};
    Song song(What::Audio, 0);
    engine_fixture::addFx(song.t, song.track, lateFx(song.t, kLate));
    song.t.modify<model::Track>(kMaster, [](model::Track& m) { m.record.armed = true; });
    const model::Session s = song.done();
    const std::vector<float> ramp = rendered(song, s, 0, 40000, 512, {}, {})[0];
    int files = 0;
    for (const EngineOptions& options : kEvery) {
        CAPTURE(options.anticipative);
        CAPTURE(options.renderBlock);
        auto [pool, media, backend, engine] =
            ManualRig(withoutDeviceFades(options), {.sampleRate = 48000, .blockSize = 256});
        REQUIRE(engine.load(s, song.folder.path));
        REQUIRE(engine.awaitPlan());
        engine.setLoop(double(loop.from) / 48000, double(loop.to) / 48000, true);
        engine.seek(double(kFrom) / 48000);
        const auto wav = song.folder.path / ("master" + std::to_string(files++) + ".wav");
        REQUIRE(engine.startRecording({{kMaster, {}, wav, {}, true}}));
        engine.play();
        runCycles(engine, backend, options, 40000 / 256, 256);
        const auto takes = requireValue(engine.stopRecording());
        engine.stop();
        REQUIRE(takes.size() == 1);
        CHECK(takes[0].error.empty());
        const auto file = requireValue(audio::readAudio(takes[0].file));
        const auto& runs = takes[0].segments;
        const auto frames = std::int64_t(file.frames());
        CHECK(std::ssize(runs) == (frames - kLate - (loop.to - kFrom) - 1) / 2000 + 2);
        std::int64_t wrong = 0;
        for (std::size_t k = 0; k < runs.size(); ++k) {
            const std::int64_t end = k + 1 < runs.size() ? runs[k + 1].fileFrame : frames;
            // The first begins its latency before the song does.
            for (std::int64_t i = runs[k].fileFrame + (k ? 0 : kLate); i < end; ++i)
                wrong += file.channels[0][std::size_t(i)] !=
                         ramp[std::size_t(runs[k].timeline + i - runs[k].fileFrame)];
        }
        CHECK(wrong == 0);
    }
}

TEST_CASE("a take's instrument plays on where an effect behind it gets less latency" *
          doctest::description("rt")) {
    // It has played further ahead than it goes on from: that is not a pass that begins anew. It
    // plays on through the frames that the effect, which starts again, hears before it is heard.
    constexpr std::int64_t kFrames = 48000, kLate = 1000, kLater = 200;
    model::EditTxn t{model::Session::create(model::Project::linear()), 1};
    const Id track = engine_fixture::addChannel(t);
    model::MidiSource source;
    source.sequence.ppq = 24000;
    source.sequence.length = 192000;
    source.sequence.notes.push_back({0, 190000, 0, 60, 100, 0});
    model::Take take;
    take.source = t.create(source);
    take.chain = {t.create(engine_fixture::fxOf("com.suppleaudio.test.sine")), late(t, kLate)};
    model::Item item;
    item.track = track;
    item.length = 8;
    item.takes = {t.create(take)};
    item.activeTake = item.takes.front();
    t.create(item);
    const model::Session before = requireValue(t.commit());
    model::EditTxn edit(before, before.version + 1);
    const model::FxInstance less = lateFx(edit, kLater);
    edit.modify<model::FxInstance>(take.chain.back(),
                                   [&](model::FxInstance& fx) { fx.state = less.state; });
    const model::Session after = requireValue(edit.commit());
    for (const EngineOptions& options : kEvery) {
        CAPTURE(options.anticipative);
        CAPTURE(options.renderBlock);
        const auto play = [&](std::vector<Step> steps) {
            for (int cycle = 110; cycle < 140; ++cycle) steps.push_back({cycle, {}});
            return playLive(before, {}, engine::test::patient(withoutDeviceFades(options)), 128,
                            kFrames, steps)
                .left;
        };
        const std::vector<float> one = play({}),
                                 two = play({{.cycle = 100, .requests = {}, .load = &after}});
        CHECK(engine_fixture::peakOf(one, 40000, 47000) > 0.1);
        double most = 0;
        for (std::size_t i = 40000; i < 47000; ++i)
            most = std::max(most, std::abs(double(one[i + kLate]) - double(two[i])));
        CHECK(most == 0);
    }
}
