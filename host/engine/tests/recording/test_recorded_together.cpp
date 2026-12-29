// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Files that were recorded together stay in phase when they are stretched.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <random>
#include <string>
#include <vector>

#include "../../../../tests/file_platform.h"
#include "disk/disk_audio.h"
#include "disk/slow_disk.h"
#include "disk/source_audio.h"
#include "engine_fixture.h"
#include "realtime/realtime_common.h"
#include "recording/recorded_together.h"
#include "render/render_host.h"
#include "supple/audio/audio_file.h"
#include "supple/base/sha256.h"
#include "supple/engine/app.h"
#include "supple/model/audio_warp.h"
#include "supple/model/schemas.h"
#include "supple/time/timeline.h"

using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
namespace fs = std::filesystem;
using disk_audio::SlowDisk;
using model::Id;
using model::Kind;

namespace {
const cmd::Origin origin{cmd::Origin::Type::Test, "recorded-together", {}};
constexpr double kRate = 48000;
constexpr double kLength = 3;  // seconds of each file
const Id kNear{Kind::Track, 1}, kFar{Kind::Track, 2};
using Samples = std::vector<float>;

// What both microphones hear: tones that come and go, each at its own time.
Samples voice(double level, unsigned seed) {
    std::minstd_rand random(seed);
    std::uniform_real_distribution<double> any(0, 1);
    Samples out(static_cast<std::size_t>(kLength * kRate));
    for (int k = 0; k < 40; ++k) {
        const double hz = 80 * std::pow(60., any(random)), phase = 6.28 * any(random);
        const auto from = static_cast<std::size_t>(any(random) * static_cast<double>(out.size()));
        for (std::size_t n = 0; from + n < out.size() && n < 24000; ++n) {
            const double t = static_cast<double>(n) / kRate;
            out[from + n] += static_cast<float>(level * .2 * std::exp(-t * 6) *
                                                std::sin(2 * std::numbers::pi * hz * t + phase));
        }
    }
    return out;
}

double peak(const Samples& a, double from = 0, double to = 1e9) {
    double most = 0;
    for (auto n = static_cast<std::size_t>(from * kRate);
         n < std::min(a.size(), static_cast<std::size_t>(to * kRate)); ++n)
        most = std::max(most, std::abs(static_cast<double>(a[n])));
    return most;
}
double furthest(const Samples& a, const Samples& b) {
    REQUIRE(a.size() == b.size());
    double most = 0;
    for (std::size_t n = 0; n < a.size(); ++n)
        most = std::max(most, std::abs(static_cast<double>(a[n]) - static_cast<double>(b[n])));
    return most;
}

// Two tracks, and what two microphones recorded onto them at once: the distant one heard
// the inverse, and each a little that the other didn't.
struct Mics {
    fs::path folder = test::uniqueTempDir("recorded-together-");
    std::atomic<bool> finished{false};  // a job
    EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    Samples close = voice(1, 1), distant = voice(-1, 1);

    explicit Mics(double own = 0) {
        AppOptions options;
        options.workdir = folder;
        options.pluginPath = {FIXTURE_CLAP_PATH};
        options.jobFinishedHook = [this] {
            finished = true;
            finished.notify_all();
        };
        app = createApp(options, model::Project::linear());
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
        run("track.add", R"({"name":"Near"})");
        run("track.add", R"({"name":"Far"})");
        const Samples a = voice(own, 2), b = voice(own, 3);
        for (std::size_t n = 0; n < close.size(); ++n) {
            close[n] += a[n];
            distant[n] += b[n];
        }
    }
    ~Mics() {
        bus.reset();
        app.reset();
        std::error_code ec;
        fs::remove_all(folder, ec);
    }
    json::Value run(const char* command, std::string_view args = "{}") {
        return requireValue(bus->execute({command, *json::parse(args), origin}));
    }
    void finish(const json::Value& job) {
        finished.wait(false);
        bus->flushJobEvents();
        const auto status = requireValue(bus->jobs().status(job.find("job")->asString()));
        REQUIRE_MESSAGE(status.find("status")->asString() == "done", json::writeCompact(status));
    }
    RecordedTake file(const std::string& name, const Samples& sound, Id track) {
        audio::AudioData data;
        data.sampleRate = kRate;
        data.channels = {sound};
        RecordedTake r;
        r.track = track;
        r.file = app->mediaDir() / "rec" / name;
        fs::create_directories(r.file.parent_path());
        REQUIRE(audio::writeWav(r.file, data, {.format = audio::SampleFormat::Float32}));
        r.hash = requireValue(sha256File(r.file));
        r.sampleRate = kRate;
        r.frames = static_cast<std::int64_t>(sound.size());
        r.segments = {{0, 0, RecordedLoop{}}};
        return r;
    }
    std::vector<RecordedTake> files(const std::vector<RecordedAnchor>& anchors = {}) {
        std::vector<RecordedTake> out{file("near.wav", close, kNear),
                                      file("far.wav", distant, kFar)};
        for (RecordedTake& r : out) r.anchors = anchors;
        return out;
    }
    void record(const std::vector<RecordedAnchor>& anchors = {}) {
        REQUIRE(app->commitTakes(files(anchors)));
    }
    const model::Take& take(unsigned n) const { return *app->head().takes.find({Kind::Take, n}); }
    std::string recordingOf(unsigned n) const {
        return app->head().media.find(*take(n).source)->recording;
    }
    void slowDown(double playrate) {
        for (const char* id : {"tk_1", "tk_2"})
            run("take.set", R"({"take":")" + std::string(id) + R"(","playrate":)" +
                                std::to_string(playrate) + "}");
    }
    Samples render(std::optional<Id> track = {}, double seconds = 4) const {
        return render(app->head(), track, seconds);
    }
    Samples render(const model::Session& session, std::optional<Id> track = {},
                   double seconds = 4) const {
        auto pool = makePool();
        OfflineSettings settings{
            .startSeconds = 0, .endSeconds = seconds, .projectDir = app->projectDir()};
        settings.track = track;
        auto out = requireValue(renderOffline(session, pool, settings));
        CHECK(out.warnings.empty());
        return std::move(out.audio.channels[0]);
    }
};

// Three seconds that took 3.4, and not evenly.
const std::vector<RecordedAnchor> kChased = {{0, 0}, {60000, 76800}, {143999, 163199}};
}  // namespace

TEST_CASE("microphones recorded together stay in phase at another speed") {
    // What each hears alone sways a stretcher that knows only one of them.
    Mics m(.03);
    m.record();
    CHECK_FALSE(m.recordingOf(1).empty());
    CHECK(m.recordingOf(1) == m.recordingOf(2));
    m.slowDown(.8);
    const auto both = m.render(), close = m.render(kNear), distant = m.render(kFar);
    CHECK(peak(close) > .2);
    CHECK(peak(both) < .06);
    // Each stem is what the mix has of it.
    Samples sum = close;
    for (std::size_t n = 0; n < sum.size(); ++n) sum[n] += distant[n];
    CHECK(furthest(sum, both) < 1e-6);
}

TEST_CASE("the inverse of a recording made with it silences it, stretched or not") {
    Mics m;
    std::vector<RecordedAnchor> anchors;
    double speed = 1;
    std::size_t markers = 0;
    SUBCASE("as recorded") {}
    SUBCASE("slower") { speed = .8; }
    SUBCASE("faster") { speed = 1.3; }
    SUBCASE("recorded while another machine was slower") { anchors = {{0, 0}, {143999, 163199}}; }
    SUBCASE("recorded while another machine changed its tempo") {
        anchors = kChased;
        markers = 3;
    }
    m.record(anchors);
    if (speed != 1) m.slowDown(speed);
    CHECK(m.take(1).stretchMarkers.size() == markers);
    CHECK(peak(m.render(kNear)) > .2);
    CHECK(peak(m.render()) < 1e-6);

    // Also where the item of one is shorter, begins later and is in two pieces.
    m.run("item.split", R"({"item":"it_2","at":0.7})");
    m.run("item.remove", R"({"item":"it_2"})");
    m.run("item.split", R"({"item":"it_3","at":3.1})");
    CHECK(peak(m.render(), 0, .3) > .05);
    CHECK(peak(m.render(), .351) < 1e-6);
}

TEST_CASE("microphones stay in phase at another tempo, wherever their items begin and end") {
    Mics m;  // at 120 BPM
    double speed = 1;
    SUBCASE("as recorded") { m.record(); }
    SUBCASE("at a speed") {
        m.record();
        speed = .9;
        m.slowDown(speed);
    }
    SUBCASE("along markers") { m.record(kChased); }
    // The distant one's beats 0.7 to 2.6 and 4.1 to 5, in two pieces each.
    for (const char* at : {R"({"item":"it_2","at":0.7})", R"({"item":"it_3","at":1.9})",
                           R"({"item":"it_4","at":2.6})", R"({"item":"it_5","at":4.1})",
                           R"({"item":"it_6","at":5})"})
        m.run("item.split", at);
    for (const char* gone : {"it_2", "it_5", "it_7"})
        m.run("item.remove", R"({"item":")" + std::string(gone) + "\"}");
    for (const char* points :
         {R"([{"beat":0,"bpm":97.3}])", R"([{"beat":0,"bpm":113.7}])",
          // A change where only the close one plays, one where both do, and one all the way.
          R"([{"beat":0,"bpm":120},{"beat":3.2,"bpm":90}])",
          R"([{"beat":0,"bpm":120},{"beat":1.5,"bpm":80},{"beat":4.5,"bpm":131}])",
          R"([{"beat":0,"bpm":90,"ramp":true},{"beat":8,"bpm":140}])"}) {
        CAPTURE(points);
        m.run("tempo.set", R"({"audio":"stretch","points":)" + std::string(points) + "}");
        const auto& map = *m.app->head().timeMap;
        const auto apart = m.render(kFar, 5), both = m.render({}, 5);
        for (const auto& [from, to] : {std::pair(.7, 2.6), std::pair(4.1, 5.)}) {
            const double first = map.secondsAt(from) + .001, last = map.secondsAt(to) - .001;
            CHECK(peak(apart, first, last) > .05);
            CHECK(peak(both, first, last) < 1e-6);
        }
        // Each beat plays what it did.
        const auto playsAt = [&](unsigned item, double beat) {
            const auto& s = m.app->head();
            const auto& it = *s.items.find({Kind::Item, item});
            return model::audioSourceAt(*s.takes.find(*it.activeTake),
                                        map.secondsAt(beat) - model::itemSpan(s, it).startSec);
        };
        CHECK(std::abs(playsAt(1, 2) - playsAt(4, 2)) < .001);
        REQUIRE(m.app->history().undo());
    }
}

TEST_CASE("files recorded together stay so in every render and in both executors") {
    Mics m;
    SUBCASE("at a speed") {
        m.record();
        m.slowDown(.8);
    }
    SUBCASE("along markers, one item shorter than the other") {
        m.record(kChased);
        m.run("item.split", R"({"item":"it_2","at":0.7})");
        m.run("item.remove", R"({"item":"it_2"})");
    }
    const auto session = m.app->head();
    const auto offline = m.render({}, 2);
    const auto distant = m.render(kFar, 2);
    CHECK(peak(distant, .4) > .05);
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 2}}) {
        INFO("anticipative " << options.anticipative);
        auto [pool, media, backend, engine] = ManualRig(
            options, {.sampleRate = kRate, .blockSize = 128}, {.captureFrames = 96000 + 4096});
        REQUIRE(engine.load(session, m.app->projectDir()));
        engine.play();
        const std::int64_t cycles = (96000 + 4096) / 128;
        if (options.anticipative)
            runAhead(engine, backend, cycles, 128);
        else
            backend.run(cycles);
        engine.stop();
        CHECK(engine.processErrors() == 0);
        CHECK(maxDiff(backend.capture().channels[0], engine.outputLatency(), offline, 96000) == 0);
    }
    // From the disk as from memory.
    const SlowDisk disk("recorded-together-streams-");
    MediaCache streamed(disk.streamed()), held(SlowDisk::held());
    const auto from = requireValue(streamed.prepareSources(session, m.app->projectDir(), 44100));
    const auto to = requireValue(held.prepareSources(session, m.app->projectDir(), 44100));
    for (const auto& [take, source] : to->takes) {
        CAPTURE(take.str());
        REQUIRE(source.data);
        const auto& other = from->takes.at(take);
        REQUIRE(other.data);
        CHECK(other.data->stream());
        CHECK(other.first == source.first);
        CHECK(other.itemLocal == source.itemLocal);
        REQUIRE(other.data->frames() == source.data->frames());
        bool same = true;
        for (std::int64_t n = 0; n < source.data->frames(); ++n)
            same = same && other.data->sample(0, n, engine::detail::Miss::Wait) ==
                               source.data->sample(0, n, engine::detail::Miss::Wait);
        CHECK(same);
    }
}

TEST_CASE("prints of a part of a recording sound as it did") {
    Mics m(.03);
    m.record(kChased);
    m.run("item.split", R"({"item":"it_1","at":3})");  // it_3 from 1.5 s on
    m.run("item.split", R"({"item":"it_2","at":2})");  // it_4 from 1 s on
    m.run("item.remove", R"({"item":"it_2"})");        // only it_1 says what came before
    const auto before = m.render();
    SUBCASE("item.consolidate") {
        m.finish(m.run("item.consolidate", R"({"items":["it_3"]})"));
        CHECK_FALSE(m.app->head().takes.contains({Kind::Take, 3}));
    }
    SUBCASE("item.render-fx") { m.run("item.apply-fx", R"({"item":"it_3"})"); }
    SUBCASE("track.freeze") { m.run("track.freeze", R"({"track":"tr_1"})"); }
    CHECK(furthest(m.render(), before) < 1e-5);
}

TEST_CASE("microphones sound as they did when another leaves the project") {
    Mics m(.03);
    const auto leaves = [&] {
        const auto both = m.render(), distant = m.render(kFar);
        REQUIRE(peak(distant) > .05);
        SUBCASE("printed") {
            m.finish(m.run("item.consolidate", R"({"items":["it_1"]})"));
            REQUIRE_FALSE(m.app->head().takes.contains({Kind::Take, 1}));
            CHECK(furthest(m.render(), both) < 1e-5);
        }
        SUBCASE("deleted") { m.run("item.remove", R"({"item":"it_1"})"); }
        SUBCASE("at another speed") { m.run("take.set", R"({"take":"tk_1","playrate":1.1})"); }
        SUBCASE("muted") { m.run("item.set", R"({"item":"it_1","mute":true})"); }
        SUBCASE("its beginning deleted") {
            m.run("item.split", R"({"item":"it_1","at":1})");
            m.run("item.remove", R"({"item":"it_1"})");
        }
        CHECK(furthest(m.render(kFar), distant) < 1e-6);
    };
    SUBCASE("at a speed") {
        m.record();
        m.slowDown(.8);
        leaves();
    }
    SUBCASE("at a pitch") {
        m.record();
        for (const char* id : {"tk_1", "tk_2"})
            m.run("take.set", R"({"take":")" + std::string(id) + R"(","pitch":-2})");
        leaves();
    }
    SUBCASE("along markers") {
        m.record(kChased);
        leaves();
    }
    SUBCASE("along markers, and the other's beginning is gone") {
        m.record(kChased);
        m.run("item.split", R"({"item":"it_2","at":1.4})");
        m.run("item.remove", R"({"item":"it_2"})");
        leaves();
    }
    SUBCASE("with one's markers copied to the other") {
        m.record();
        for (const char* id : {"tk_1", "tk_2"}) {
            m.run("take.stretch.add", R"({"take":")" + std::string(id) + R"(","item_pos":0.7})");
            m.run("take.stretch.move",
                  R"({"take":")" + std::string(id) + R"(","index":1,"item_pos":0.9})");
        }
        leaves();
    }
}

TEST_CASE("a zero crossing is found where a file recorded with another is heard") {
    Mics m(.03);
    m.record(kChased);
    m.run("item.split", R"({"item":"it_2","at":0.7})");
    m.run("item.remove", R"({"item":"it_2"})");  // it_3 begins later than it_1
    REQUIRE(m.app->media().prepareSources(m.app->head(), m.app->projectDir(), kRate));
    const auto heard = m.render(kFar);
    const auto split = m.run("item.split", R"({"item":"it_3","at":2.7,"snap":"zero_crossing"})");
    const auto& right = *m.app->head().items.find(*Id::parse(split.find("right")->asString()));
    const auto at = time::samplesAt(model::itemSpan(m.app->head(), right).startSec, kRate);
    auto expected = time::samplesAt(1.35, kRate);
    const auto sample = [&](std::int64_t n) { return heard[static_cast<std::size_t>(n)]; };
    while (sample(expected - 1) * sample(expected) > 0) --expected;
    CHECK(expected < time::samplesAt(1.35, kRate));
    CHECK(at == expected);
}

TEST_CASE("which files were recorded together stays known") {
    Mics m;
    const auto before = m.app->head();
    auto files = m.files(kChased);
    std::string expected;
    SUBCASE("two at once") { expected = "both"; }
    SUBCASE("one alone") { files.pop_back(); }
    SUBCASE("at different times") { files[1].startSample = files[1].segments[0].timeline = 480; }
    SUBCASE("a file that was cut off sooner is read as the others are") {
        files[1].frames = 100000;
        files[1].anchors.back() = {99999, 117942};  // on the line to the others' last
        expected = "both";
    }
    SUBCASE("two that began at one place while the song moved differently") {
        files[1].anchors[1].timeline -= 4800;
    }
    SUBCASE("two takes of one track") { files[1].track = kNear; }
    REQUIRE(m.app->commitTakes(files));
    CHECK(m.recordingOf(1).empty() == expected.empty());
    if (files.size() == 2) CHECK((m.recordingOf(1) == m.recordingOf(2)));
    if (!expected.empty()) {
        REQUIRE(m.take(1).stretchMarkers.size() == 3);
        CHECK(m.take(1).stretchMarkers == m.take(2).stretchMarkers);
        CHECK(m.take(1).playrate == m.take(2).playrate);
    }

    // As the history has it, and as an older one, which doesn't say, had it.
    const auto* version = m.app->versions().version(m.app->head().version);
    REQUIRE(version);
    auto invocations = version->txn.invocations;
    const auto replayed = [&] {
        return requireValue(m.app->history().replay(m.registry, before, invocations,
                                                    m.app->head().version + 1))
            .session;
    };
    const auto again = replayed();
    CHECK(again.media.find(*again.takes.find({Kind::Take, 1})->source)->recording ==
          m.recordingOf(1));
    for (auto& invocation : invocations)
        for (auto& take : invocation.args["takes"].asArray()) take.asObject().erase("recording");
    const auto old = replayed();
    CHECK(old.media.find(*old.takes.find({Kind::Take, 1})->source)->recording.empty());

    // And through a file and its undo.
    const auto saved = model::serializeProject(m.app->head());
    CHECK(model::serializeProject(requireValue(model::parseProject(saved))) == saved);
}

TEST_CASE("files that took the names of an earlier recording are another recording") {
    // As once a project was saved, which moves its files, and the next take is named anew.
    Mics m;
    m.record();
    const auto media = m.app->mediaDir() / "rec";
    for (const char* name : {"near.wav", "far.wav"})
        fs::rename(media / name, media / ("moved-" + std::string(name)));
    std::swap(m.close, m.distant);  // the same file would be the same source
    m.close[0] = m.distant[0] = .1f;
    m.record();
    REQUIRE(m.app->head().takes.size() == 4);
    CHECK_FALSE(m.recordingOf(3).empty());
    CHECK(m.recordingOf(3) == m.recordingOf(4));
    CHECK(m.recordingOf(3) != m.recordingOf(1));
}

TEST_CASE("a file recorded with one that is gone still plays") {
    Mics m;
    m.record(kChased);
    m.slowDown(.8);
    fs::remove(m.app->mediaDir() / "rec" / "far.wav");
    MediaCache cache;
    const auto sources =
        requireValue(cache.prepareSources(m.app->head(), m.app->projectDir(), kRate));
    CHECK(sources->takes.at({Kind::Take, 1}).data);
    CHECK_FALSE(sources->takes.at({Kind::Take, 1}).error);
    CHECK_FALSE(sources->takes.at({Kind::Take, 2}).data);
    CHECK(sources->takes.at({Kind::Take, 2}).error);
}

TEST_CASE("a missing file that has a say is named, and nothing else is refused for it") {
    Mics m(.03);
    m.record();
    m.slowDown(.8);
    m.run("item.remove", R"({"item":"it_1"})");
    const auto before = m.render();
    fs::remove(m.app->mediaDir() / "rec" / "near.wav");
    auto pool = makePool();
    const auto out = requireValue(
        renderOffline(m.app->head(), pool,
                      {.startSeconds = 0, .endSeconds = 4, .projectDir = m.app->projectDir()}));
    CHECK(furthest(out.audio.channels[0], before) > .05);
    REQUIRE(out.warnings.size() == 1);
    CHECK(out.warnings[0].starts_with("md_1: "));
    CHECK(out.warnings[0].find("near.wav") != std::string::npos);
    m.finish(m.run("item.consolidate", R"({"items":["it_2"]})"));
    CHECK(furthest(m.render(), out.audio.channels[0]) < 1e-6);
}

TEST_CASE("the renders of one job stretch what was recorded together once") {
    // In memory, also where all audio is played from the disk (disk_audio.cpp): converted
    // files are only found with the recorded ones in place.
    const struct InMemory {
        MediaCacheOptions before = std::exchange(MediaCacheTestAccess::defaults(), {});
        ~InMemory() { MediaCacheTestAccess::defaults() = before; }
    } inMemory;
    for (const bool warped : {false, true})
        for (const bool played : {false, true}) {
            CAPTURE(warped);
            CAPTURE(played);
            Mics m(.03);
            if (warped)
                m.record(kChased);
            else
                m.record();
            if (!warped) m.slowDown(.8);
            const auto close = m.render(kNear), distant = m.render(kFar);
            if (played)
                REQUIRE(m.app->media().prepareSources(m.app->head(), m.app->projectDir(), kRate));
            const auto host = requireValue(RenderHost::of(*m.app, false));
            const auto stem = [&](Id track) {
                auto out = requireValue(host.render(
                    m.app->head(), {.startSeconds = 0, .endSeconds = 4, .track = track}));
                CHECK(out.warnings.empty());
                return std::move(out.audio.channels[0]);
            };
            const auto lose = [&] {  // what isn't there can't be made again
                for (const char* name : {"near.wav", "far.wav"})
                    fs::remove(m.app->mediaDir() / "rec" / name);
            };
            if (played) lose();  // and what the project plays need not be made
            CHECK(stem(kNear) == close);
            lose();
            CHECK(stem(kFar) == distant);
            CHECK(stem(kNear) == close);
        }
}

TEST_CASE("a stem writes what the next one plays of a long recording") {
    Mics m(.03);
    m.record();
    m.slowDown(.8);
    const SlowDisk disk("recorded-together-stems-");
    const auto stem = [&](Id track) {
        const auto usual = std::exchange(MediaCacheTestAccess::defaults(), disk.streamed());
        const auto host = requireValue(RenderHost::of(*m.app, false));
        MediaCacheTestAccess::defaults() = usual;
        return requireValue(
                   host.render(m.app->head(), {.startSeconds = 0, .endSeconds = 4, .track = track}))
            .audio.channels[0];
    };
    CHECK(stem(kNear) == m.render(kNear));
    const auto written = [&] {
        const fs::directory_iterator files(disk.folder.path / "cache");
        return std::count_if(begin(files), end(files),
                             [](const auto& file) { return file.is_regular_file(); });
    };
    CHECK(written() == 2);
    CHECK(stem(kFar) == m.render(kFar));
    CHECK(written() == 2);
}

TEST_CASE("clips play files recorded together in phase") {
    Mics m(.03);
    double seconds = kLength;  // of the clip
    // The items it_`first` and the one after it.
    const auto intoClips = [&](unsigned first, const char* mode) {
        m.run("scene.add");
        for (unsigned n = 1; n < 3; ++n) {
            const std::string at = std::to_string(n), item = std::to_string(first + n - 1);
            m.run("clip.add",
                  R"({"track":"tr_)" + at + R"(","scene":"sc_1","item":"it_)" + item + R"("})");
            m.run("clip.set", R"({"clip":"cl_)" + at + R"(","mode":")" + mode + R"("})");
        }
    };
    const auto takeOf = [&](unsigned clip) {
        return m.app->head().clips.find({Kind::Clip, clip})->activeTake->n;
    };
    const auto prepared = [&](unsigned take) {
        MediaCache cache;
        const auto sources =
            requireValue(cache.prepareSources(m.app->head(), m.app->projectDir(), kRate));
        const PreparedSource& source = sources->takes.at({Kind::Take, take});
        REQUIRE(source.data);
        const auto frames = static_cast<std::int64_t>(seconds * kRate);
        REQUIRE(source.data->frames() >= source.first + frames);
        Samples out;
        for (std::int64_t n = 0; n < frames; ++n)
            out.push_back(source.data->sample(0, source.first + n, engine::detail::Miss::Wait));
        return out;
    };
    const auto checkPhase = [&] {
        Samples sum = prepared(takeOf(1));
        const Samples distant = prepared(takeOf(2));
        CHECK(peak(distant) > .05);
        for (std::size_t n = 0; n < sum.size(); ++n) sum[n] += distant[n];
        CHECK(peak(sum) < .06);
        // As it sounds when the other microphone isn't played.
        m.run("clip.remove", R"({"clip":"cl_1"})");
        CHECK(furthest(prepared(takeOf(2)), distant) < 1e-6);
    };
    SUBCASE("at a speed") {
        m.record();
        m.slowDown(.8);
        intoClips(1, "loop");
        m.run("item.remove", R"({"item":"it_1"})");
        m.run("item.remove", R"({"item":"it_2"})");
        checkPhase();
    }
    SUBCASE("along markers, again and again") {
        m.record(kChased);
        seconds = 3.4;
        intoClips(1, "loop");
        checkPhase();
    }
    SUBCASE("along markers, once") {
        m.record(kChased);
        seconds = 3.4;
        unsigned first = 1;
        SUBCASE("") {}
        SUBCASE("from inside the audio") {
            seconds = 2.7;
            first = 3;
            m.run("item.split", R"({"item":"it_1","at":1.4})");
            m.run("item.split", R"({"item":"it_2","at":1.4})");
            m.run("item.remove", R"({"item":"it_1"})");
            m.run("item.remove", R"({"item":"it_2"})");
            m.run("item.set", R"({"item":"it_3","position":0})");
            m.run("item.set", R"({"item":"it_4","position":0})");
        }
        const Samples close = prepared(first), distant = prepared(first + 1);
        intoClips(first, "once");
        CHECK(prepared(takeOf(1)) == close);
        CHECK(prepared(takeOf(2)) == distant);
        m.run("clip.remove", R"({"clip":"cl_1"})");
        CHECK(furthest(prepared(takeOf(2)), distant) < 1e-6);
    }
}

TEST_CASE("a long warped recording is stretched once for every trim") {
    Mics m;
    m.record(kChased);
    MediaCache cache({.trimAtMost = 100000});
    const auto prepared = [&] {
        return requireValue(cache.prepareSources(m.app->head(), m.app->projectDir(), kRate));
    };
    m.run("item.split", R"({"item":"it_1","at":3})");
    m.run("item.split", R"({"item":"it_2","at":3})");
    m.run("item.remove", R"({"item":"it_3"})");
    m.run("item.remove", R"({"item":"it_4"})");
    const auto first = prepared();
    m.run("item.split", R"({"item":"it_1","at":1})");
    m.run("item.remove", R"({"item":"it_1"})");
    m.run("item.split", R"({"item":"it_2","at":2})");
    m.run("item.remove", R"({"item":"it_6"})");
    const auto trimmed = prepared();
    CHECK(trimmed->takes.at({Kind::Take, 5}).data == first->takes.at({Kind::Take, 1}).data);
    CHECK(trimmed->takes.at({Kind::Take, 2}).data == first->takes.at({Kind::Take, 2}).data);
    // As a short one sounds, which is stretched as far as its items go.
    MediaCache other;
    const auto anew = requireValue(other.prepareSources(m.app->head(), m.app->projectDir(), kRate));
    const auto& data = anew->takes.at({Kind::Take, 2}).data;
    CHECK(anew->takes.at({Kind::Take, 2}).first == trimmed->takes.at({Kind::Take, 2}).first);
    CHECK(data->frames() < first->takes.at({Kind::Take, 2}).data->frames());
    double most = 0;
    for (std::int64_t n = 0; n < data->frames(); ++n)
        most = std::max(
            most,
            std::abs(static_cast<double>(
                data->sample(0, n, engine::detail::Miss::Wait) -
                first->takes.at({Kind::Take, 2}).data->sample(0, n, engine::detail::Miss::Wait))));
    CHECK(most == 0);
}

TEST_CASE("files recorded together are not stretched again when their hashes are known") {
    Mics m;
    auto files = m.files(kChased);
    for (RecordedTake& r : files) r.hash.clear();
    REQUIRE(m.app->commitTakes(files));
    MediaCache cache;
    const auto prepared = [&](const model::Session& s) {
        return requireValue(cache.prepareSources(s, m.app->projectDir(), kRate));
    };
    model::Session s = m.app->head();
    for (const auto& e : s.media) REQUIRE(e.value->hash.empty());
    const auto first = prepared(s);
    // One after the other, as they are read.
    for (const unsigned n : {1, 2}) {
        model::EditTxn t(s, s.version + 1);
        const Id source = *s.takes.find({Kind::Take, n})->source;
        t.modify<model::MediaSource>(source, [](model::MediaSource& md) {
            md.hash = "sha256:" + std::string(64, 'a' + char(md.path.size() % 7));
        });
        s = requireValue(t.commit());
        const auto now = prepared(s);
        CHECK(now != first);
        for (const auto& [take, playing] : now->takes)
            CHECK(playing.data == first->takes.at(take).data);
    }
}
