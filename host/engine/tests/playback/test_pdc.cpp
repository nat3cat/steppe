// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include "../../../../tests/file_platform.h"
#include "playback/plan.h"
#include "playback/plan_compile.h"
#include "playback/plan_process.h"
#include "playback/playback_fixture.h"
#include "supple/audio/audio_file.h"
#include "supple/engine/offline.h"
#include "supple/engine/realtime.h"

using namespace supple;
using namespace supple::engine;
using model::Id;
using model::kMaster;

namespace {
using engine_fixture::makePool;
using engine_fixture::ManualRig;

Id track(model::EditTxn& edit, model::StripType type = model::StripType::Channel) {
    model::Track value;
    value.parent = kMaster;
    value.type = type;
    const Id id = edit.create(value);
    edit.modify<model::Track>(kMaster, [&](auto& master) { master.children.push_back(id); });
    return id;
}

Id delay(model::EditTxn& edit, Id owner, unsigned frames) {
    model::FxInstance fx;
    fx.plugin.id = "com.suppleaudio.test.edge";
    fx.state = "sha256:pdc-delay-" + std::to_string(frames);
    edit.putBlob(*fx.state,
                 std::make_shared<const model::Blob>(model::Blob{
                     {49, static_cast<std::uint8_t>(frames), static_cast<std::uint8_t>(frames >> 8),
                      static_cast<std::uint8_t>(frames >> 16)}}));
    const Id id = edit.create(fx);
    edit.modify<model::Track>(owner, [&](auto& value) { value.chain.push_back(id); });
    return id;
}

void monitor(model::EditTxn& edit, Id owner) {
    model::Route input;
    input.from.hwChannels = std::vector<int>{1, 2};
    input.to.track = owner;
    const Id route = edit.create(input);
    edit.modify<model::Track>(owner, [&](auto& value) {
        value.record.input = route;
        value.record.armed = true;
        value.record.monitor = model::Monitor::On;
    });
}

model::Session commit(model::EditTxn& edit) { return requireValue(edit.commit()); }

DummyBackend::Options impulse(std::int64_t at) {
    return {.mode = DummyBackend::Mode::Manual,
            .captureFrames = 4096,
            .input = [at](float* const* in, std::uint32_t channels, std::uint32_t frames,
                          std::int64_t first) {
                for (std::uint32_t c = 0; c < channels; ++c)
                    for (std::uint32_t i = 0; i < frames; ++i)
                        in[c][i] = first + i == at ? .25f : 0.f;
            }};
}

void run(Engine& engine, DummyBackend& backend, bool anticipative, int cycles) {
    for (int i = 0; i < cycles; ++i) {
        if (anticipative) REQUIRE(engine.awaitRendered((backend.cycles() + 1) * 128));
        backend.run(1);
    }
}

struct AudioFile {
    std::filesystem::path directory = supple::test::uniqueTempDir("supple-pdc-");
    std::filesystem::path path = directory / "source.wav";
    explicit AudioFile(bool pulses = false) {
        std::filesystem::create_directories(directory);
        audio::AudioData data;
        data.sampleRate = 48000;
        data.channels.assign(2, std::vector<float>(16384));
        for (std::size_t i = 0; i < data.frames(); ++i)
            data.channels[0][i] = data.channels[1][i] =
                pulses ? (i == 479 || i == 480 ? .25f : 0.f)
                       : static_cast<float>(std::sin(double(i) * .07) * .1);
        REQUIRE(audio::writeWav(path, data));
    }
    ~AudioFile() { std::filesystem::remove_all(directory); }
    void add(model::EditTxn& edit, Id owner) const {
        const Id media = edit.create(model::MediaSource{path.string(), "", "wav", 48000, 2, 16384});
        model::Take take;
        take.source = media;
        const Id taken = edit.create(take);
        model::Item item;
        item.track = owner;
        item.length = 16384. / 24000.;
        item.takes = {taken};
        item.activeTake = taken;
        edit.create(item);
    }
};

detail::Plan prepared(const model::Session& session, InstancePool& pool, MediaCache& media) {
    auto plan = requireValue(detail::compile(session, pool, 0, 128));
    plan.media = &media;
    REQUIRE(detail::prepare(plan, session));
    REQUIRE_MESSAGE(plan.warnings.empty(), (plan.warnings.empty() ? "" : plan.warnings.front()));
    return plan;
}
}  // namespace

TEST_CASE("read-ahead PDC: unrelated playback latency does not delay monitoring" *
          doctest::description("rt")) {
    for (bool anticipative : {false, true})
        for (unsigned latency : {1000u, 12000u}) {  // also beyond the 200 ms render horizon
            CAPTURE(anticipative);
            CAPTURE(latency);
            model::EditTxn edit(model::Session::create(model::Project::linear()), 1);
            const Id playback = track(edit), live = track(edit);
            delay(edit, playback, latency);
            delay(edit, live, 37);
            delay(edit, kMaster, 11);
            monitor(edit, live);
            const auto session = commit(edit);
            auto pool = makePool();
            MediaCache media;
            DummyBackend backend(impulse(512));
            Engine engine(pool, media, {.anticipative = anticipative, .workers = 0});
            REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 128, .inputs = 2}));
            REQUIRE(engine.load(session));
            engine.play();
            run(engine, backend, anticipative, 24);
            engine.stop();
            const auto& samples = backend.capture().channels[0];
            const auto first =
                std::find_if(samples.begin(), samples.end(), [](float v) { return v != 0; });
            CHECK(std::distance(samples.begin(), first) == 512 + 37 + 11);
            CHECK(engine.processErrors() == 0);
            CHECK(engine.anticipationMisses() == 0);
        }
}

TEST_CASE("read-ahead PDC: monitored playback equals offline including playrate" *
          doctest::description("rt")) {
    AudioFile file;
    for (double rate : {1., 1.5}) {
        model::EditTxn edit(model::Session::create(model::Project{}), 1);
        const Id playback = track(edit), live = track(edit);
        for (Id owner : {playback, live}) file.add(edit, owner);
        delay(edit, playback, 37);
        monitor(edit, live);
        auto project = edit.project();
        project.playrate.rate = rate;
        edit.setProject(project);
        const auto session = commit(edit);
        auto pool = makePool();
        auto reference = requireValue(
            renderOffline(session, pool, {.endSeconds = 2048. / 48000., .threads = 1}));
        auto repeated = requireValue(
            renderOffline(session, pool, {.endSeconds = 2048. / 48000., .threads = 1}));
        CHECK(reference.audio.channels == repeated.audio.channels);
        for (bool anticipative : {false, true}) {
            CAPTURE(rate);
            CAPTURE(anticipative);
            auto [livePool, media, backend, engine] = ManualRig(
                {.anticipative = anticipative, .workers = 1},
                {.sampleRate = 48000, .blockSize = 128, .inputs = 2}, {.captureFrames = 4096});
            REQUIRE(engine.load(session));
            engine.play();
            run(engine, backend, anticipative, 32);
            engine.stop();
            for (std::size_t c = 0; c < 2; ++c)
                CHECK(std::equal(reference.audio.channels[c].begin(),
                                 reference.audio.channels[c].end(),
                                 backend.capture().channels[c].begin() + reference.outputLatency));
            CHECK(engine.processErrors() == 0);
            CHECK(engine.anticipationMisses() == 0);
        }
    }
}

TEST_CASE("read-ahead PDC: arm and monitor edits retain timing and continuous playback" *
          doctest::description("rt")) {
    // Linear strips isolate timing continuity from Console RNG phase on class changes.
    AudioFile file;
    model::EditTxn edit(model::Session::create(model::Project::linear()), 1);
    const Id playback = track(edit), live = track(edit);
    for (Id owner : {playback, live}) file.add(edit, owner);
    delay(edit, playback, 37);
    monitor(edit, live);
    edit.modify<model::Track>(live, [](auto& value) { value.record.armed = false; });
    const auto initial = commit(edit);
    auto pool = makePool();
    MediaCache media;
    auto baseline = prepared(initial, pool, media);
    auto reference =
        requireValue(renderOffline(initial, pool, {.endSeconds = 8192. / 48000., .threads = 1}));
    for (bool anticipative : {false, true}) {
        auto livePool = makePool();
        MediaCache liveMedia;
        DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 16384});
        Engine engine(
            livePool, liveMedia,
            {.anticipative = anticipative, .renderBlock = 128, .renderAheadMs = 10, .workers = 0});
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 128, .inputs = 2}));
        REQUIRE(engine.load(initial));
        engine.play();
        run(engine, backend, anticipative, 16);
        auto session = initial;
        for (const auto& [armed, mode] :
             {std::pair{true, model::Monitor::On}, std::pair{true, model::Monitor::Off},
              std::pair{false, model::Monitor::Off}}) {
            model::EditTxn change(session, session.version + 1);
            change.modify<model::Track>(live, [&](auto& value) {
                value.record.armed = armed;
                value.record.monitor = mode;
            });
            session = commit(change);
            auto next = prepared(session, pool, media);
            REQUIRE(next.nodes.size() == baseline.nodes.size());
            REQUIRE(next.edges.size() == baseline.edges.size());
            CHECK(next.outputLatency == baseline.outputLatency);
            for (std::size_t i = 0; i < next.nodes.size(); ++i)
                CHECK(next.nodes[i].timelineShift == baseline.nodes[i].timelineShift);
            for (std::size_t i = 0; i < next.edges.size(); ++i)
                CHECK(next.edges[i].delay.length == baseline.edges[i].delay.length);
            REQUIRE(engine.load(session));
            run(engine, backend, anticipative, 16);
        }
        run(engine, backend, anticipative, 1);  // flush the output latency
        engine.stop();
        for (std::size_t c = 0; c < 2; ++c)
            CHECK(std::equal(reference.audio.channels[c].begin(), reference.audio.channels[c].end(),
                             backend.capture().channels[c].begin() + reference.outputLatency));
        CHECK(engine.processErrors() == 0);
        CHECK(engine.anticipationMisses() == 0);
    }
}

TEST_CASE("read-ahead PDC: live dry and latent bus paths meet at one sample" *
          doctest::description("rt")) {
    model::EditTxn edit(model::Session::create(model::Project::linear()), 1);
    const Id live = track(edit), bus = track(edit, model::StripType::Buss);
    monitor(edit, live);
    delay(edit, bus, 37);
    model::Route send;
    send.from.track = live;
    send.to.track = bus;
    edit.create(send);
    const auto session = commit(edit);
    for (bool anticipative : {false, true}) {
        auto pool = makePool();
        MediaCache media;
        DummyBackend backend(impulse(512));
        Engine engine(pool, media, {.anticipative = anticipative, .workers = 0});
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 128, .inputs = 2}));
        REQUIRE(engine.load(session));
        engine.play();
        run(engine, backend, anticipative, 16);
        engine.stop();
        const auto& samples = backend.capture().channels[0];
        CHECK(std::count_if(samples.begin(), samples.end(), [](float x) { return x != 0; }) == 1);
        constexpr double strip = 1.0;  // a centred hop at unity
        CHECK(samples[512 + 37] == doctest::Approx(.25 * strip * (1 + strip)).epsilon(1e-6));
        CHECK(engine.processErrors() == 0);
    }
}

TEST_CASE("read-ahead PDC: recording retains the performed timeline position" *
          doctest::description("rt")) {
    AudioFile files;
    audio::AudioData cue;
    cue.sampleRate = 48000;
    cue.channels.assign(2, std::vector<float>(16384));
    // Cue at 1008 reaches output at 2008; device output/input latency returns
    // the performed impulse at 2048. The take must place it back at 1008.
    cue.channels[0][1008] = cue.channels[1][1008] = .25f;
    REQUIRE(audio::writeWav(files.path, cue));
    for (bool anticipative : {false, true}) {
        model::EditTxn edit(model::Session::create(model::Project::linear()), 1);
        const Id playback = track(edit), live = track(edit);
        delay(edit, playback, 1000);
        files.add(edit, playback);
        delay(edit, live, 37);
        monitor(edit, live);
        const auto session = commit(edit);
        auto pool = makePool();
        MediaCache media;
        struct LatentBackend : DummyBackend {
            using DummyBackend::DummyBackend;
            BackendStatus status() const override {
                auto value = DummyBackend::status();
                value.outputLatency = 17;
                value.inputLatency = 23;
                return value;
            }
        } backend(impulse(2048));
        Engine engine(pool, media, {.anticipative = anticipative, .workers = 0});
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 128, .inputs = 2}));
        REQUIRE(engine.load(session));
        const auto path = files.directory / (anticipative ? "ahead.wav" : "callback.wav");
        REQUIRE(engine.startRecording({{live, {0, 1}, path, {}}}));
        engine.play();
        run(engine, backend, anticipative, 24);
        auto takes = engine.stopRecording();
        engine.stop();
        CHECK(backend.capture().channels[0][2008] == doctest::Approx(.25).epsilon(1e-6));
        REQUIRE(takes);
        REQUIRE(takes->size() == 1);
        const auto& take = takes->front();
        auto recorded = requireValue(audio::readAudio(take.file));
        const auto& samples = recorded.channels[0];
        const auto at =
            std::find_if(samples.begin(), samples.end(), [](float x) { return x != 0; });
        CHECK(take.startSample + std::distance(samples.begin(), at) == 2048 - 1000 - 17 - 23);
        CHECK(take.overflowFrames == 0);
    }
}

TEST_CASE("read-ahead PDC: non-grid latency aligns exact automation points with impulses" *
          doctest::description("rt")) {
    AudioFile file(true);
    model::EditTxn edit(model::Session::create(model::Project::linear()), 1);
    const Id silent = track(edit), source = track(edit);
    delay(edit, silent, 37);
    file.add(edit, source);
    model::FxInstance gain;
    gain.plugin.id = "com.suppleaudio.test.gain";
    const Id fx = edit.create(gain);
    edit.modify<model::Track>(source, [&](auto& value) { value.chain.push_back(fx); });
    model::Envelope envelope;
    envelope.target = {fx, "gain"};
    envelope.timebase = model::Timebase::Time;
    envelope.points = {{0, -40, model::PointShape::Square}, {.01, 0, model::PointShape::Square}};
    edit.create(envelope);
    const auto session = commit(edit);
    auto pool = makePool();
    auto output = requireValue(renderOffline(session, pool, {.endSeconds = .02, .threads = 1}));
    const auto& samples = output.audio.channels[0];
    CHECK(std::count_if(samples.begin(), samples.end(), [](float x) { return x != 0; }) == 2);
    CHECK(samples[480] == doctest::Approx(.25).epsilon(1e-6));
    CHECK(samples[479] == doctest::Approx(double(samples[480]) * .01).epsilon(1e-6));
}

TEST_CASE("read-ahead PDC: a take behind a late effect of its own sounds from the first frame" *
          doctest::description("rt")) {
    // It is heard from the frame on where the song starts, as if the effect weren't late: from the
    // item's start, from its middle, and after a jump.
    AudioFile file;
    struct Way {
        bool ahead, live;  // the callback plays all of the song, or what is live of it
        double rate;
    };
    const auto song = [&](unsigned late, const Way& way) {
        model::EditTxn edit(model::Session::create(model::Project::linear()), 1);
        const Id owner = track(edit);
        file.add(edit, owner);
        const Id take = *edit.all<model::Item>().begin()->value->activeTake;
        const Id fx = delay(edit, kMaster, late);
        edit.modify<model::Track>(kMaster, [&](auto& value) { value.chain.clear(); });
        edit.modify<model::Take>(take, [&](auto& value) { value.chain.push_back(fx); });
        if (way.live) monitor(edit, owner);
        if (way.rate != 1) {
            auto project = edit.project();
            project.playrate.rate = way.rate;
            project.playrate.preservePitch = false;
            edit.setProject(project);
        }
        return commit(edit);
    };
    constexpr std::size_t kStretch = 48 * 128;
    const auto heard = [&](unsigned late, const Way& way, double from) {
        auto [pool, media, backend, engine] =
            ManualRig({.anticipative = way.ahead, .workers = 0},
                      {.sampleRate = 48000, .blockSize = 128, .inputs = 2, .outputs = 2},
                      {.mode = DummyBackend::Mode::Manual, .captureFrames = 2 * kStretch});
        REQUIRE(engine.load(song(late, way)));
        engine.seek(from);
        engine.play();
        run(engine, backend, way.ahead, kStretch / 128);
        engine.seek(.05);
        for (std::size_t i = 0; i < kStretch / 128; ++i) {
            engine_fixture::settle(engine);
            backend.run(1);
        }
        CHECK(engine.processErrors() == 0);
        CHECK(engine.anticipationMisses() == 0);
        engine.stop();
        return backend.capture().channels[0];
    };
    for (const Way& way : {Way{false, false, 1}, Way{true, false, 1}, Way{true, true, 1},
                           Way{false, false, .8}, Way{true, false, .8}})
        for (const double from : {0., .1})
            for (const unsigned late : {37u, 1000u, 5000u}) {
                CAPTURE(way.ahead);
                CAPTURE(way.live);
                CAPTURE(way.rate);
                CAPTURE(from);
                CAPTURE(late);
                const auto plain = heard(0, way, from), out = heard(late, way, from);
                REQUIRE(plain.size() == 2 * kStretch);
                REQUIRE(out.size() == plain.size());
                CHECK(engine_fixture::peakOf(plain, 0, 200) > .05);
                // The device doesn't wait until the callback has caught up with so much: what the
                // effect lets out rises over 3 ms.
                const bool waits =
                    late > detail::Plan::kCallbackCatchesUp && (!way.ahead || way.live);
                const std::size_t gap = waits ? late : 0, rise = waits ? 144 : 0;
                for (const std::size_t start : {std::size_t{0}, kStretch}) {
                    CAPTURE(start);
                    // (What played before the jump fades out as long.)
                    CHECK(engine_fixture::peakOf(out, start + rise, start + gap) == 0);
                    double off = 0;
                    for (std::size_t i = start + gap + rise; i < start + kStretch; ++i)
                        off = std::max(off, std::fabs(double(out[i]) - double(plain[i])));
                    CHECK(off < 1e-6);
                }
            }
}

TEST_CASE("read-ahead PDC: a split take behind a late effect begins amid its second half" *
          doctest::description("rt")) {
    // At another playrate the halves are read by one converter, the first one's. They sound as the
    // whole does, wherever the song starts, also where the pitch is kept and nothing can be caught
    // up with.
    AudioFile file;
    constexpr std::int64_t kFrames = 16384, kSplit = 6000;
    const auto song = [&](bool split, bool pitch, unsigned late) {
        model::EditTxn edit(model::Session::create(model::Project::linear()), 1);
        const Id owner = track(edit);
        const Id media =
            edit.create(model::MediaSource{file.path.string(), "", "wav", 48000, 2, kFrames});
        const auto add = [&](std::int64_t from, std::int64_t to) {
            model::Take take;
            take.source = media;
            take.startOffset = double(from) / 48000;
            const Id fx = delay(edit, kMaster, late);
            edit.modify<model::Track>(kMaster, [&](auto& value) { value.chain.clear(); });
            take.chain = {fx};
            const Id taken = edit.create(take);
            model::Item item;
            item.track = owner;
            item.position = double(from) / 24000;
            item.length = double(to - from) / 24000;
            item.takes = {taken};
            item.activeTake = taken;
            edit.create(item);
        };
        if (split) {
            add(0, kSplit);
            add(kSplit, kFrames);
        } else {
            add(0, kFrames);
        }
        auto project = edit.project();
        project.playrate.rate = .8;
        project.playrate.preservePitch = pitch;
        edit.setProject(project);
        return commit(edit);
    };
    for (const bool pitch : {false, true})
        for (const unsigned late : {256u, 3000u})
            for (const double from : {.05, .2}) {
                CAPTURE(pitch);
                CAPTURE(late);
                CAPTURE(from);
                const auto rendered = [&](bool split) {
                    auto pool = makePool();
                    return requireValue(
                        renderOffline(song(split, pitch, late), pool,
                                      {.startSeconds = from, .endSeconds = from + .1}));
                };
                const auto whole = rendered(false), halves = rendered(true);
                REQUIRE(whole.audio.frames() == halves.audio.frames());
                CHECK(engine_fixture::peakOf(whole.audio.channels[0], 0, 4800) > .05);
                CHECK(engine_fixture::maxDiff(whole.audio.channels[0], 0, halves.audio.channels[0],
                                              whole.audio.frames()) < 1e-6);
                for (const bool ahead : {false, true}) {
                    CAPTURE(ahead);
                    const auto played = [&](bool split) {
                        auto [pool, media, backend, engine] =
                            ManualRig({.anticipative = ahead, .workers = 0},
                                      {.sampleRate = 48000, .blockSize = 128, .outputs = 2},
                                      {.mode = DummyBackend::Mode::Manual, .captureFrames = 8192});
                        REQUIRE(engine.load(song(split, pitch, late)));
                        engine.seek(from);
                        engine.play();
                        run(engine, backend, ahead, 64);
                        CHECK(engine.processErrors() == 0);
                        engine.stop();
                        return backend.capture().channels[0];
                    };
                    const auto one = played(false), two = played(true);
                    REQUIRE(one.size() == two.size());
                    CHECK(engine_fixture::peakOf(one, 4000, 8192) > .05);
                    CHECK(engine_fixture::maxDiff(one, 0, two, one.size()) < 1e-6);
                }
            }
}

TEST_CASE("read-ahead PDC: takes behind late effects share what a callback catches up with" *
          doctest::description("rt")) {
    // The device waits for all of them, however many there are: those that were to wait longest for
    // their effect are heard from the first frame on, the others once it lets something out.
    AudioFile file;
    {
        audio::AudioData one;
        one.sampleRate = 48000;
        one.channels.assign(2, std::vector<float>(16384, 1.f));
        REQUIRE(audio::writeWav(file.path, one, {.format = audio::SampleFormat::Float32}));
    }
    struct Way {
        const char* name;
        bool ahead, live;
        int workers;
        unsigned block;
        std::vector<unsigned> late;
        std::vector<int> atOnce;  // of them, heard from the first frame on
    };
    const std::vector<unsigned> alike(10, 2000), mixed{260, 1500, 900, 1200, 1500, 512};
    const Way ways[] = {
        {"alike", false, false, 0, 128, alike, {0}},
        {"alike, by workers", false, false, 2, 128, alike, {0}},
        {"alike, live", true, true, 0, 128, alike, {0}},
        {"alike, in long blocks", false, false, 0, 1024, alike, {0}},
        // 1500, then 512, and 36 are left.
        {"mixed", false, false, 0, 128, mixed, {1, 5}},
        {"mixed, live, by workers", true, true, 2, 128, mixed, {1, 5}},
        // The rendering ahead has the time.
        {"alike, ahead", true, false, 0, 128, alike, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9}},
    };
    for (const Way& way : ways) {
        INFO(std::string(way.name));
        // Each plays a level of its own, a bit of what is heard.
        const auto bit = [](std::size_t k) { return std::ldexp(1., -int(k) - 2); };
        model::EditTxn edit(model::Session::create(model::Project::linear()), 1);
        for (std::size_t k = 0; k < way.late.size(); ++k) {
            const Id owner = track(edit);
            file.add(edit, owner);
            Id item;
            for (const auto& entry : edit.all<model::Item>())
                if (entry.value->track == owner) item = entry.id;
            const Id fx = delay(edit, owner, way.late[k]);
            edit.modify<model::Track>(owner, [&](auto& value) { value.chain.clear(); });
            edit.modify<model::Take>(*edit.get<model::Item>(item)->activeTake,
                                     [&](auto& value) { value.chain = {fx}; });
            edit.modify<model::Item>(item,
                                     [&](auto& value) { value.gainDb = 20 * std::log10(bit(k)); });
            if (way.live) monitor(edit, owner);
        }
        auto [pool, media, backend, engine] =
            ManualRig({.anticipative = way.ahead, .workers = way.workers},
                      {.sampleRate = 48000, .blockSize = way.block, .inputs = 2, .outputs = 2},
                      {.mode = DummyBackend::Mode::Manual, .captureFrames = 4096});
        REQUIRE(engine.load(commit(edit)));
        engine.seek(.1);
        engine.play();
        for (unsigned i = 0; i < 4096 / way.block; ++i) {
            if (way.ahead) REQUIRE(engine.awaitRendered((backend.cycles() + 1) * way.block));
            backend.run(1);
        }
        CHECK(engine.processErrors() == 0);
        engine.stop();
        const auto& out = backend.capture().channels[0];
        // Which of them are heard at a frame, clear of the 3 ms in which another rises.
        const auto heard = [&](std::int64_t at) {
            std::vector<int> all;
            double left = double(out.at(std::size_t(at)));
            for (std::size_t k = 0; k < way.late.size(); ++k)
                if (left > bit(k) * (1 - 1e-3)) {
                    left -= bit(k);
                    all.push_back(int(k));
                }
            CHECK(std::fabs(left) < 1e-4);
            return all;
        };
        CHECK(heard(200) == way.atOnce);
        CHECK(heard(4000).size() == way.late.size());
        for (std::size_t k = 0; k < way.late.size(); ++k) {
            const auto at = std::int64_t(way.late[k]);
            const auto before = heard(at - 1), after = heard(at + 160);
            const bool once = std::ranges::find(way.atOnce, int(k)) != way.atOnce.end();
            CHECK((std::ranges::find(before, int(k)) != before.end()) == once);
            CHECK(std::ranges::find(after, int(k)) != after.end());
        }
        float step = 0;
        for (std::size_t i = 1; i < out.size(); ++i)
            step = std::max(step, std::fabs(out[i] - out[i - 1]));
        CHECK(step < 1.6 / 144);
    }
}

TEST_CASE("read-ahead PDC: unity plugin transport follows its stage input" *
          doctest::description("rt")) {
    model::EditTxn edit(model::Session::create(model::Project::linear()), 1);
    const Id silent = track(edit), source = track(edit);
    delay(edit, silent, 1000);
    delay(edit, source, 37);
    edit.create(model::TempoPointObj{1, 60, false});  // frame 24000 at the initial 120 BPM
    model::FxInstance probe;
    probe.plugin.id = "com.suppleaudio.test.edge";
    probe.state = "sha256:pdc-tempo-probe";
    edit.putBlob(*probe.state, std::make_shared<const model::Blob>(model::Blob{{48, 0, 0, 0}}));
    const Id fx = edit.create(probe);  // outputs the received tempo / 1000
    edit.modify<model::Track>(source, [&](auto& value) { value.chain.push_back(fx); });
    auto pool = makePool();
    MediaCache media;
    auto plan = prepared(commit(edit), pool, media);
    for (auto* instance : plan.instances) REQUIRE(instance->startProcessing());
    REQUIRE(detail::processBlock(plan, 24000, 1));
    // Its input is still at frame 23000: the node's 963 plus 37 before this stage.
    CHECK(plan.nodes[plan.mainMaster].post.l[0] == doctest::Approx(.12).epsilon(1e-6));
    for (auto* instance : plan.instances) instance->stopProcessing();
}

TEST_CASE("no compile-time decision depends on an FX's bypass or wet") {
    // A running plan takes wet and bypass without compiling, so a compile must
    // not decide anything from them: latencies, the latency solve, edge
    // delays, the live region, MIDI bus slots and note targets come out the
    // same with every FX bypassed and its wet moved. Only the stages' own
    // bypass and wet differ.
    model::EditTxn edit(model::Session::create(model::Project::linear()), 1);
    const Id playback = track(edit), live = track(edit);
    const Id bus = track(edit, model::StripType::Buss);
    delay(edit, playback, 1000);
    delay(edit, live, 37);
    delay(edit, bus, 300);
    delay(edit, kMaster, 11);
    monitor(edit, live);
    model::Route send;
    send.from.track = playback;
    send.to.track = bus;
    send.volumeDb = -3;
    edit.create(send);
    // A note generator on a MIDI-bus chain, ahead of an instrument.
    edit.modify<model::Track>(playback, [](auto& t) { t.chainMidi = model::ChainMidi::Bus; });
    for (const char* plugin : {"com.suppleaudio.test.note-gen", "com.suppleaudio.test.sine"}) {
        model::FxInstance fx;
        fx.plugin.id = plugin;
        const Id id = edit.create(fx);
        edit.modify<model::Track>(playback, [&](auto& t) { t.chain.push_back(id); });
    }
    const auto session = commit(edit);
    model::EditTxn change(session, 2);
    for (const auto& fx : session.fx)
        change.modify<model::FxInstance>(fx.id, [](auto& f) {
            f.bypass = true;
            f.wet = 35;
        });
    const auto bypassed = commit(change);
    auto pool = makePool(), otherPool = makePool();
    MediaCache media;
    const detail::Plan a = prepared(session, pool, media);
    const detail::Plan b = prepared(bypassed, otherPool, media);
    CHECK(a.outputLatency == b.outputLatency);
    CHECK(a.outputLatency >= 1000 + 300 + 11);  // the delays do count
    REQUIRE(a.nodes.size() == b.nodes.size());
    std::size_t stages = 0;
    for (std::size_t i = 0; i < a.nodes.size(); ++i) {
        const detail::Node &x = a.nodes[i], &y = b.nodes[i];
        CAPTURE(x.id.str());
        CHECK(x.id == y.id);
        CHECK(x.live == y.live);
        CHECK(x.latIn == y.latIn);
        CHECK(x.latChain == y.latChain);
        CHECK(x.timelineShift == y.timelineShift);
        CHECK(x.noteTarget == y.noteTarget);
        CHECK(x.midiBusStages == y.midiBusStages);
        std::vector<const detail::Stage*> sx, sy;
        detail::forEachStage(x, [&](const detail::Stage& st) { sx.push_back(&st); });
        detail::forEachStage(y, [&](const detail::Stage& st) { sy.push_back(&st); });
        REQUIRE(sx.size() == sy.size());
        for (std::size_t k = 0; k < sx.size(); ++k) {
            CHECK(sx[k]->fx == sy[k]->fx);
            CHECK(sx[k]->latency == sy[k]->latency);
            CHECK(sx[k]->inputLatency == sy[k]->inputLatency);
            CHECK(sx[k]->busPart == sy[k]->busPart);
            CHECK(sx[k]->dry.length == sy[k]->dry.length);
            CHECK_FALSE(sx[k]->bypass);
            CHECK(sy[k]->bypass);
            CHECK(sx[k]->wet == 1.0);
            CHECK(sy[k]->wet == doctest::Approx(0.35));
            ++stages;
        }
    }
    CHECK(stages == session.fx.size());
    REQUIRE(a.edges.size() == b.edges.size());
    for (std::size_t i = 0; i < a.edges.size(); ++i) {
        CHECK(a.edges[i].delay.length == b.edges[i].delay.length);
        CHECK(a.edges[i].encode == b.edges[i].encode);
    }
}
