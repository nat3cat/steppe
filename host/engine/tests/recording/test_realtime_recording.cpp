// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Recording takes: placement, loops, masters, MIDI, faults of the writer and recovery.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <thread>
#include <tuple>
#include <vector>
#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>
#endif

#include <supple/audio/audio_file.h>
#include <supple/base/files.h>
#include <supple/base/main_thread_wake.h>
#include <supple/base/thread.h>
#include <supple/test/result.h>

#include "../../../../tests/file_platform.h"
#include "../../../../tests/wav_stream_test_support.h"
#include "engine_test_access.h"
#include "realtime/realtime_support.h"
#include "recording/recorder.h"

using namespace supple;
using namespace supple::engine;

using model::Id;
using model::kMaster;

namespace supple::engine::detail {
struct RecorderTestAccess {
    // Waits until the writer has begun and ended `count` passes from now:
    // the last of them drained everything published before the call.
    static void passes(Recorder& recorder, unsigned count = 2) {
        const auto target = recorder.writerPasses_.load() + count;
        for (;;) {
            const auto at = recorder.writerPasses_.load(std::memory_order_acquire);
            if (at >= target) return;
            recorder.writerPasses_.wait(at);
        }
    }
    static void stall(Recorder& recorder) { recorder.writerStalled_.store(true); }
    static bool stalled(const Recorder& recorder) { return recorder.writerStallAck_.load(); }
    static void waitStalled(Recorder& recorder) {
        while (!recorder.writerStallAck_.load(std::memory_order_acquire))
            recorder.writerStallAck_.wait(false);
    }
    static void resume(Recorder& recorder) { recorder.writerStalled_.store(false); }
#if defined(__linux__)
    static bool failHeader(Recorder& recorder, std::size_t index) {
        const auto& file = recorder.tracks_[index]->target.file;
        std::error_code ec;
        const auto target = std::filesystem::canonical(file, ec);
        if (ec) return false;
        for (const auto& entry : std::filesystem::directory_iterator("/proc/self/fd")) {
            const auto opened = std::filesystem::canonical(entry.path(), ec);
            if (ec || opened != target) continue;
            const int descriptor = std::stoi(entry.path().filename().string());
            const int readOnly = ::open(file.c_str(), O_RDONLY);
            if (readOnly < 0) return false;
            const bool ok = ::dup2(readOnly, descriptor) >= 0;
            ::close(readOnly);
            return ok;
        }
        return false;
    }
#endif
    // Every platform: the target's writer fails its flushes from now on (its own
    // I/O seam, audio::WavStreamWriterTestAccess), as a full disk would.
    static void failFlushes(Recorder& recorder, std::size_t index,
                            audio::WavStreamWriterTestAccess::Fault& fault) {
        fault.failFlush = true;
        audio::WavStreamWriterTestAccess::inject(recorder.tracks_[index]->writer, fault);
    }
    static void updateHeaders(Recorder& recorder) { recorder.updateHeaders(); }
    static void failTarget(Recorder& recorder, std::size_t index) {
        recorder.tracks_[index]->writer.abandon();
    }
};
}  // namespace supple::engine::detail

namespace {

template <class Predicate>
bool waitForRecorder(Predicate predicate) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!predicate() && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
    return predicate();
}

// Two synths into the main master; the first also feeds a cue master with no
// device outputs. Both masters armed.
struct MasterMix {
    model::Session session;
    Id cue, first, second;
};

MasterMix masterMix() {
    model::Session base = synthSession(-3.0, "com.suppleaudio.test.gain", 2);
    MasterMix m;
    for (const auto& e : base.tracks)
        if (e.value->type == model::StripType::Channel) (m.first.n ? m.second : m.first) = e.id;
    model::EditTxn t(base, 2);
    model::Track cue;
    cue.type = model::StripType::Master;
    cue.name = "Cue";
    cue.record.armed = true;
    m.cue = t.create(cue);
    auto project = t.project();
    project.masters.push_back(m.cue);
    t.setProject(project);
    t.modify<model::Track>(kMaster, [](model::Track& x) {
        x.record.armed = true;
        x.volumeDb = -2;
        x.pan = 30;
    });
    model::Route send;
    send.from.track = m.first;
    send.to.track = m.cue;
    t.create(send);
    m.session = t.commit().value();
    return m;
}

}  // namespace

TEST_CASE("a stalled recording writer preserves overflow gaps and loop file positions") {
    using Access = detail::RecorderTestAccess;
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-rec-stall-" + std::to_string(supple::test::processId()));
    std::filesystem::remove_all(dir);
    detail::Recorder recorder({{Id{model::Kind::Track, 1}, {0}, dir / "take.wav", {}}}, 16, 0,
                              {0, 200, true});
    Access::stall(recorder);
    REQUIRE(recorder.open());
    REQUIRE(waitForRecorder([&] { return Access::stalled(recorder); }));
    std::array<float, 200> data;
    data.fill(1);
    const float* input[] = {data.data()};
    recorder.capture(input, 1, 200, 0);  // 160 fit, 40 are dropped
    Access::resume(recorder);
    REQUIRE(waitForRecorder([&] { return !Access::stalled(recorder); }));
    Access::stall(recorder);
    REQUIRE(waitForRecorder([&] { return Access::stalled(recorder); }));
    data.fill(.5f);
    recorder.capture(input, 1, 24, 0);    // loop wraps at file frame 200
    recorder.capture(input, 1, 200, 24);  // a dropped tail, no following timestamp
    const auto takes = recorder.finish();
    REQUIRE(takes.size() == 1);
    CHECK(takes[0].error.empty());
    CHECK(takes[0].overflowFrames == 104);
    CHECK(takes[0].frames == 424);
    REQUIRE(takes[0].segments.size() == 2);
    CHECK(takes[0].segments[1].fileFrame == 200);
    const auto decoded = requireValue(audio::readAudio(takes[0].file));
    REQUIRE(decoded.frames() == 424);
    for (std::size_t frame = 0; frame < decoded.frames(); ++frame) {
        const float expected = frame < 160 ? 1.f : frame < 200 ? 0.f : frame < 360 ? .5f : 0.f;
        CHECK(decoded.channels[0][frame] == expected);
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("a master's take starts with the device input's takes, padded by the round trip") {
    // Device input captured at P was heard at P - 100 (round trip); the
    // master's output at P belongs to P - 40 (its own shift). Its frames go 60
    // frames later in its file, so both files start at P - 100.
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-rec-master-" + std::to_string(supple::test::processId()));
    std::filesystem::remove_all(dir);
    RecordTarget input{Id{model::Kind::Track, 1}, {0}, dir / "input.wav", {}};
    RecordTarget master{model::kMaster, {}, dir / "master.wav", {}, true, 40};
    detail::Recorder recorder({input, master}, 16, 100);
    REQUIRE(recorder.open());
    std::array<float, 50> ramp;
    for (std::size_t i = 0; i < ramp.size(); ++i) ramp[i] = float(i + 1);
    const float* in[] = {ramp.data()};
    const detail::ProcessedInput out{model::kMaster, {ramp.data(), ramp.data()}, 0};
    recorder.capture(in, 1, 50, 1000, std::span(&out, 1));
    const auto takes = recorder.finish();
    REQUIRE(takes.size() == 2);
    for (const RecordedTake& take : takes) CHECK(take.startSample == 900);
    const auto& rec = takes[0].track == model::kMaster ? takes[0] : takes[1];
    CHECK(rec.frames == 110);
    const auto decoded = requireValue(audio::readAudio(rec.file));
    REQUIRE(decoded.channels.size() == 2);
    CHECK(decoded.channels[0][59] == 0.f);  // padding: before this recording
    CHECK(decoded.channels[0][60] == 1.f);  // timeline 960 = 1000 - 40
    CHECK(decoded.channels[1][109] == 50.f);
    std::filesystem::remove_all(dir);
}

TEST_CASE("a failed recording target leaves other targets writing") {
    using Access = detail::RecorderTestAccess;
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-rec-error-" + std::to_string(supple::test::processId()));
    std::filesystem::remove_all(dir);
    detail::Recorder recorder({{Id{model::Kind::Track, 1}, {0}, dir / "bad.wav", {}},
                               {Id{model::Kind::Track, 2}, {0}, dir / "good.wav", {}}},
                              16, 0);
    Access::stall(recorder);
    REQUIRE(recorder.open());
    REQUIRE(waitForRecorder([&] { return Access::stalled(recorder); }));
    Access::failTarget(recorder, 0);
    const std::array<float, 32> data = [] {
        std::array<float, 32> result;
        result.fill(.5f);
        return result;
    }();
    const float* input[] = {data.data()};
    recorder.capture(input, 1, 32, 0);
    const auto takes = recorder.finish();
    REQUIRE(takes.size() == 2);
    CHECK_FALSE(takes[0].error.empty());
    CHECK(takes[0].overflowFrames == 32);
    CHECK(takes[1].error.empty());
    CHECK(takes[1].frames == 32);
    CHECK(takes[1].overflowFrames == 0);
    CHECK(takes[1].hash.empty());
    const auto decoded = requireValue(audio::readAudio(takes[1].file));
    CHECK(decoded.channels[0] == std::vector<float>(32, .5f));
    std::filesystem::remove_all(dir);
}

TEST_CASE("recording: every input frame lands in the take, placed where it was heard" *
          doctest::description("rt")) {
    for (const EngineOptions& options : {kInCallback, EngineOptions{}}) {
        INFO("anticipative " << options.anticipative);
        auto [pool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                      {.input = [](float* const* in, std::uint32_t channels, std::uint32_t n,
                                   std::int64_t frame) {
                          for (std::uint32_t c = 0; c < channels; ++c)
                              for (std::uint32_t i = 0; i < n; ++i)
                                  in[c][i] = static_cast<float>((frame + i) % 1000) / 1000.0f *
                                             (c ? -1.0f : 1.0f);
                      }});
        const model::Session s = synthSession(0.0);
        REQUIRE(engine.load(s));
        Id track;
        for (const auto& e : s.tracks)
            if (e.value->type == model::StripType::Channel) track = e.id;
        const auto dir = std::filesystem::temp_directory_path() /
                         ("supple-rec-" + std::to_string(supple::test::processId()));
        std::filesystem::remove_all(dir);
        REQUIRE(engine.startRecording({{track, {0, 1}, dir / "take.wav", {}}}));
        CHECK(engine.recording());
        engine.seek(1.0);
        engine.play();
        runCycles(engine, backend, options, 100, 256);
        auto takes = requireValue(engine.stopRecording());
        REQUIRE(takes.size() == 1);
        const RecordedTake& t = takes[0];
        CHECK(t.startSample == 48000);  // no device or plan latency here
        CHECK(t.frames == 100 * 256);
        CHECK(t.overflowFrames == 0);
        auto audio = requireValue(audio::readAudio(t.file));
        REQUIRE(audio.frames() == static_cast<std::size_t>(t.frames));
        int breaks = 0;
        for (std::size_t i = 1; i < audio.frames(); ++i) {
            const double d = double(audio.channels[0][i]) - double(audio.channels[0][i - 1]);
            if (std::fabs(d - 0.001) > 1e-5 && std::fabs(d + 0.999) > 1e-5)
                ++breaks;  // wraps at 1000
            if (audio.channels[1][i] != -audio.channels[0][i]) ++breaks;
        }
        CHECK(breaks == 0);     // contiguous: nothing lost, nothing doubled
        CHECK(t.hash.empty());  // header finalized; hashing belongs to the app worker
        engine.stop();
        std::filesystem::remove_all(dir);
    }
}

TEST_CASE("recording through a playback dropout keeps the take on the timeline" *
          doctest::description("rt")) {
    // The renderer stalls mid-take (a 384-frame block against 1024-frame
    // chunks, so one cycle is half played). Input that went with played
    // audio is recorded; input during the dropout had no timeline position
    // and is counted as lost, never recorded as if it had been heard.
    auto [pool, media, backend, engine] = ManualRig(
        {}, {.sampleRate = 48000, .blockSize = 384, .inputs = 2},
        {.input = [](float* const* in, std::uint32_t channels, std::uint32_t n, std::int64_t) {
            for (std::uint32_t c = 0; c < channels; ++c)
                for (std::uint32_t i = 0; i < n; ++i) in[c][i] = 0.5f;
        }});
    const model::Session s = synthSession(0.0);
    REQUIRE(engine.load(s));
    Id track;
    for (const auto& e : s.tracks)
        if (e.value->type == model::StripType::Channel) track = e.id;
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-rec-gap-" + std::to_string(supple::test::processId()));
    std::filesystem::remove_all(dir);
    REQUIRE(engine.startRecording({{track, {0}, dir / "take.wav", {}}}));
    engine.play();
    runAhead(engine, backend, 20, 384);
    engine.holdRenderer(true);
    REQUIRE(engine.awaitRendererHeld());
    backend.run(80);  // 30720 frames: more than was rendered ahead
    engine.holdRenderer(false);
    runAhead(engine, backend, 20, 384);
    CHECK(engine.anticipationMisses() > 0);
    auto takes = requireValue(engine.stopRecording());
    const RecordedTake& t = takes[0];
    CHECK(t.startSample == 0);
    CHECK(t.overflowFrames > 0);
    CHECK(t.frames + static_cast<std::int64_t>(t.overflowFrames) == 120 * 384);
    CHECK(t.frames == engine.transport().sample);  // exactly what was heard
    engine.stop();
    std::filesystem::remove_all(dir);
}

TEST_CASE("recording a master: its take is render.mix of that master, in every executor" *
          doctest::description("rt")) {
    const MasterMix mix = masterMix();
    auto pool = makePool();
    std::map<Id, audio::AudioData> offline;
    for (Id master : {kMaster, mix.cue})
        offline[master] =
            renderOffline(mix.session, pool, {.master = master, .startSeconds = 0, .endSeconds = 2})
                .value()
                .audio;
    CHECK(maxDiff(offline[kMaster].channels[0], 0, offline[mix.cue].channels[0], 96000) > 0);
    struct Run {
        EngineOptions options;
        bool live;  // a monitored (silent) input: the callback runs tr_0, the renderer the cue
    };
    for (const Run& run :
         {Run{kInCallback, false}, Run{EngineOptions{}, false}, Run{EngineOptions{}, true}}) {
        INFO("anticipative " << run.options.anticipative << ", live " << run.live);
        const model::Session s = run.live ? monitoring(mix.session) : mix.session;
        auto [rtPool, media, backend, engine] =
            ManualRig(run.options, {.sampleRate = 48000, .blockSize = 128, .inputs = 2});
        REQUIRE(engine.load(s));
        const auto dir = std::filesystem::temp_directory_path() /
                         ("supple-master-rec-" + std::to_string(supple::test::processId()));
        std::filesystem::remove_all(dir);
        RecordTarget main{kMaster, {}, dir / "main.wav", {}, true};
        RecordTarget cue{mix.cue, {}, dir / "cue.wav", {}, true};
        // It has played and stopped before: what the device then hears fade in
        // is not in the takes.
        engine.play();
        runCycles(engine, backend, run.options, 64, 128);
        engine.pause();
        engine.seek(0);
        REQUIRE(engine.awaitTransport());
        backend.run(16);
        REQUIRE(engine.startRecording({main, cue}));
        engine.play();
        const std::int64_t cycles = (48000 * 2 + 4096) / 128;
        runCycles(engine, backend, run.options, cycles, 128);
        auto takes = requireValue(engine.stopRecording());
        REQUIRE(takes.size() == 2);
        CHECK(engine.anticipationMisses() == 0);
        CHECK(engine.processErrors() == 0);
        const std::int64_t L = engine.outputLatency();
        CHECK(L == 64);
        for (const RecordedTake& take : takes) {
            INFO(take.track.str());
            CHECK(take.overflowFrames == 0);
            CHECK(take.startSample == -L);  // the play position minus the plan's latency
            auto audio = requireValue(audio::readAudio(take.file));
            REQUIRE(audio.channels.size() == 2);
            REQUIRE(audio.frames() >= static_cast<std::size_t>(L + 96000));
            const auto& want = offline[take.track];
            for (int c = 0; c < 2; ++c)
                CHECK(maxDiff(audio.channels[static_cast<std::size_t>(c)],
                              static_cast<std::size_t>(L),
                              want.channels[static_cast<std::size_t>(c)], 96000) == 0.0);
        }
        engine.stop();
        std::filesystem::remove_all(dir);
    }
}

TEST_CASE("an armed master that is not recording keeps its record ring drained" *
          doctest::description("rt")) {
    const MasterMix mix = masterMix();
    auto pool = makePool();
    const auto offline =
        renderOffline(mix.session, pool, {.startSeconds = 0, .endSeconds = 2}).value();
    auto [rtPool, media, backend, engine] =
        ManualRig({}, {.sampleRate = 48000, .blockSize = 128}, {.captureFrames = 48000 * 2 + 4096});
    REQUIRE(engine.load(mix.session));
    engine.play();
    runAhead(engine, backend, (48000 * 2 + 4096) / 128, 128);
    engine.stop();
    CHECK(engine.anticipationMisses() == 0);
    CHECK(maxDiff(backend.capture().channels[0], 64, offline.audio.channels[0], 96000) == 0.0);
}

TEST_CASE("a recording master: its prints are silent in the punch range and never recorded" *
          doctest::description("rt")) {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-master-punch-" + std::to_string(supple::test::processId()));
    std::filesystem::remove_all(dir);
    audio::AudioData tone;
    tone.sampleRate = 48000;
    tone.channels.assign(2, std::vector<float>(96000));
    for (std::size_t i = 0; i < 96000; ++i)
        tone.channels[0][i] = tone.channels[1][i] =
            static_cast<float>(0.25 * std::sin(double(i) * 0.003));
    REQUIRE(audio::writeWav(dir / "media" / "print.wav", tone));
    const MasterMix mix = masterMix();
    model::EditTxn t(mix.session, 3);
    const Id md = t.create(model::MediaSource{"print.wav", "", "wav", 48000, 2, 96000});
    model::Take take;
    take.source = md;
    const Id tk = t.create(take);
    model::Item print;  // an earlier print over the whole span: 0 .. 2 s
    print.track = kMaster;
    print.length = 4.0;
    print.takes = {tk};
    print.activeTake = tk;
    t.create(print);
    const model::Session s = t.commit().value();
    model::EditTxn without(s, 4);
    for (const auto& e : s.items)
        if (e.value->track == kMaster) {
            without.remove<model::Item>(e.id);
            for (Id x : e.value->takes) without.remove<model::Take>(x);
        }
    const model::Session dry = without.commit().value();
    auto pool = makePool();
    MediaCache offlineMedia;
    auto renderOf = [&](const model::Session& session) {
        return renderOffline(
                   session, pool,
                   {.startSeconds = 0, .endSeconds = 2, .projectDir = dir, .media = &offlineMedia})
            .value()
            .audio;
    };
    const auto withPrint = renderOf(s), live = renderOf(dry);
    for (const EngineOptions& options : {kInCallback, EngineOptions{}}) {
        INFO("anticipative " << options.anticipative);
        auto [rtPool, media, backend, engine] = ManualRig(
            options, {.sampleRate = 48000, .blockSize = 128}, {.captureFrames = 48000 * 2 + 4096});
        // As transport.record does: punch 0.5 .. 1.5 s, the plan first.
        engine.setRecordingMasters({{kMaster, false, 0.5, 1.5}});
        REQUIRE(engine.load(s, dir));
        const auto file = dir / "rec" / (options.anticipative ? "ahead.wav" : "callback.wav");
        REQUIRE(engine.startRecording({{kMaster, {}, file, {}, true}}));
        engine.play();
        const std::int64_t cycles = (48000 * 2 + 4096) / 128;
        runCycles(engine, backend, options, cycles, 128);
        auto takes = engine.stopRecording();
        engine.stop();
        REQUIRE(takes);
        REQUIRE(takes->size() == 1);
        const auto L = static_cast<std::size_t>(engine.outputLatency());
        auto audio = requireValue(audio::readAudio((*takes)[0].file));
        // The take never holds the master's own items; what plays does, outside the punch, and
        // fades over the 5 ms on either side of it.
        CHECK(maxDiff(audio.channels[0], L, live.channels[0], 96000) == 0.0);
        const auto& heard = backend.capture().channels[0];
        double inside = 0, outside = 0, fades = 0;
        for (std::size_t i = 0; i < 96000; ++i) {
            const auto plays = double(heard[L + i]), alone = double(live.channels[0][i]);
            const auto printed = double(withPrint.channels[0][i]);
            if (i >= 24000 && i < 72000)
                inside = std::max(inside, std::fabs(plays - alone));
            else if (i < 24000 - 240 || i >= 72000 + 240)
                outside = std::max(outside, std::fabs(plays - printed));
            else {
                const double gain = double(i < 24000 ? 24000 - i : i - 72000) / 240;
                fades = std::max(fades, std::fabs(plays - alone - gain * (printed - alone)));
            }
        }
        CHECK(inside == 0.0);
        CHECK(outside == 0.0);
        CHECK(fades < 1e-6);
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("loop recording: one contiguous file, a run per pass, placed on the timeline" *
          doctest::description("rt")) {
    // Loop 0.5 s .. 1 s, recording from 0.25 s: the first run is heard from
    // 0.25 s, every later one from the loop start. The input counts device
    // frames, so the file shows exactly what was captured.
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        auto [pool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                      {.input = [](float* const* in, std::uint32_t channels, std::uint32_t n,
                                   std::int64_t frame) {
                          for (std::uint32_t c = 0; c < channels; ++c)
                              for (std::uint32_t i = 0; i < n; ++i)
                                  in[c][i] = static_cast<float>(frame + i);
                      }});
        const model::Session s = synthSession(0.0);
        REQUIRE(engine.load(s));
        Id track;
        for (const auto& e : s.tracks)
            if (e.value->type == model::StripType::Channel) track = e.id;
        const auto dir = std::filesystem::temp_directory_path() /
                         ("supple-rec-loop-" + std::to_string(supple::test::processId()));
        std::filesystem::remove_all(dir);
        engine.setLoop(0.5, 1.0, true);
        engine.seek(0.25);
        REQUIRE(engine.startRecording({{track, {0}, dir / "take.wav", {}}}));
        engine.play();
        constexpr std::int64_t kCycles = 400;  // 102400 frames: 36000 + 24000 * 2 + 18400
        runCycles(engine, backend, options, kCycles, 256);
        auto takes = requireValue(engine.stopRecording());
        const RecordedTake& t = takes[0];
        CHECK(t.frames == kCycles * 256);
        CHECK(t.loop.start == 24000);
        CHECK(t.loop.end == 48000);
        REQUIRE(t.segments.size() == 4);
        const std::int64_t want[4][2] = {
            {0, 12000}, {36000, 24000}, {60000, 24000}, {84000, 24000}};
        for (int k = 0; k < 4; ++k) {
            CHECK(t.segments[static_cast<std::size_t>(k)].fileFrame == want[k][0]);
            CHECK(t.segments[static_cast<std::size_t>(k)].timeline == want[k][1]);
        }
        auto audio = requireValue(audio::readAudio(t.file));
        REQUIRE(audio.frames() == static_cast<std::size_t>(t.frames));
        std::size_t breaks = 0;  // contiguous device input, nothing lost or doubled
        for (std::size_t i = 1; i < audio.frames(); ++i)
            if (audio.channels[0][i] != audio.channels[0][i - 1] + 1.0f) ++breaks;
        CHECK(breaks == 0);
        engine.stop();
        std::filesystem::remove_all(dir);
    }
}

TEST_CASE("a loop moved or switched off while recording: each run says which loop began it" *
          doctest::description("rt")) {
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        auto [pool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = 256, .inputs = 2});
        const model::Session s = synthSession(0.0);
        REQUIRE(engine.load(s));
        Id track;
        for (const auto& e : s.tracks)
            if (e.value->type == model::StripType::Channel) track = e.id;
        const auto dir = std::filesystem::temp_directory_path() /
                         ("supple-rec-loop-moved-" + std::to_string(supple::test::processId()));
        std::filesystem::remove_all(dir);
        engine.setLoop(0.0, 0.5, true);
        REQUIRE(engine.startRecording({{track, {0}, dir / "take.wav", {}}}));
        engine.play();
        runFrames(engine, backend, options, 36000, 256);  // half way through the second pass
        engine.setLoop(0.5, 1.0, true);                   // on to the next bar
        runFrames(engine, backend, options, 24000 + 24000 + 8000, 256);
        engine.setLoop(0.5, 1.0, false);  // and out of it
        runFrames(engine, backend, options, 24000 + 8000, 256);
        engine.seek(0.25);
        runFrames(engine, backend, options, 8000, 256);
        const auto takes = requireValue(engine.stopRecording());
        engine.stop();
        const RecordedTake& t = takes[0];
        const RecordedLoop none, first{0, 24000}, second{24000, 48000};
        CHECK(t.loop == first);  // the one it started with
        REQUIRE(t.segments.size() >= 4);
        std::vector<std::pair<std::int64_t, RecordedLoop>> runs;
        for (const auto& run : t.segments) {
            REQUIRE(run.loop);
            runs.emplace_back(run.timeline, *run.loop);
        }
        CHECK(runs == std::vector<std::pair<std::int64_t, RecordedLoop>>{
                          {0, none}, {0, first}, {24000, second}, {12000, none}});
        std::filesystem::remove_all(dir);
    }
}

TEST_CASE("a loop moved away from what plays while recording: not a frame is lost" *
          doctest::description("rt")) {
    // The input counts device frames. The loop is moved, switched off and set
    // again where no executor has got to its ends, so time never stands still:
    // the file is what came in from the first frame on, and each run begins on
    // the very frame its loop wrapped.
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        auto [pool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                      {.input = [](float* const* in, std::uint32_t channels, std::uint32_t n,
                                   std::int64_t frame) {
                          for (std::uint32_t c = 0; c < channels; ++c)
                              for (std::uint32_t i = 0; i < n; ++i)
                                  in[c][i] = static_cast<float>(frame + i);
                      }});
        const model::Session s = synthSession(0.0);
        REQUIRE(engine.load(s));
        Id track;
        for (const auto& e : s.tracks)
            if (e.value->type == model::StripType::Channel) track = e.id;
        const auto dir = supple::test::uniqueTempDir("supple-rec-loop-on-");
        const auto loop = [&](std::int64_t from, std::int64_t to, bool on) {
            engine.setLoop(double(from) / 48000, double(to) / 48000, on);
        };
        loop(12000, 48000, true);
        REQUIRE(engine.startRecording({{track, {0}, dir / "take.wav", {}}}));
        engine.play();
        std::int64_t played = 0;
        const auto until = [&](std::int64_t frame) {  // device frames, whole callbacks
            const std::int64_t cycles = (frame - played + 255) / 256;
            runCycles(engine, backend, options, cycles, 256);
            played += cycles * 256;
        };
        until(20000);
        const auto epoch = EngineTestAccess::epoch(engine);
        loop(24000, 60000, true);  // its end moved on: the first wrap at 60000
        until(70000);              // the song at 34000
        loop(6000, 60000, true);   // its start moved: the next at 96000
        until(100000);             // the song at 10000
        loop(6000, 60000, false);  // no wrap at 150000
        until(130000);
        loop(30000, 72000, true);  // the last at 162000
        until(180000);
        CHECK(EngineTestAccess::epoch(engine) == epoch);
        const auto takes = requireValue(engine.stopRecording());
        engine.stop();
        const RecordedTake& t = takes[0];
        CHECK(t.frames == played);
        std::vector<std::tuple<std::int64_t, std::int64_t, RecordedLoop>> runs;
        for (const auto& run : t.segments) {
            REQUIRE(run.loop);
            runs.emplace_back(run.fileFrame, run.timeline, *run.loop);
        }
        CHECK(runs == std::vector<std::tuple<std::int64_t, std::int64_t, RecordedLoop>>{
                          {0, 0, {}},
                          {60000, 24000, {24000, 60000}},
                          {96000, 6000, {6000, 60000}},
                          {162000, 30000, {30000, 72000}}});
        const auto audio = requireValue(audio::readAudio(t.file));
        REQUIRE(audio.frames() == static_cast<std::size_t>(t.frames));
        std::size_t lost = 0;
        for (std::size_t i = 1; i < audio.frames(); ++i)
            lost += audio.channels[0][i] != audio.channels[0][i - 1] + 1.0f;
        CHECK(lost == 0);
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
}

TEST_CASE("a loop moved just as it goes round while recording: that pass is still of the old one" *
          doctest::description("rt")) {
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        auto [pool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = 256, .inputs = 2});
        const model::Session s = synthSession(0.0);
        REQUIRE(engine.load(s));
        Id track;
        for (const auto& e : s.tracks)
            if (e.value->type == model::StripType::Channel) track = e.id;
        const auto dir = std::filesystem::temp_directory_path() /
                         ("supple-rec-loop-edge-" + std::to_string(supple::test::processId()));
        std::filesystem::remove_all(dir);
        constexpr std::int64_t kPass = 96 * 256;
        const auto seconds = [](std::int64_t frames) { return double(frames) / 48000; };
        engine.setLoop(0.0, seconds(kPass), true);
        REQUIRE(engine.startRecording({{track, {0}, dir / "take.wav", {}}}));
        engine.play();
        runFrames(engine, backend, options, kPass, 256);  // the whole of the first pass
        engine.setLoop(seconds(kPass / 2), seconds(kPass * 3 / 2), true);
        runFrames(engine, backend, options, kPass * 2, 256);
        const auto takes = requireValue(engine.stopRecording());
        engine.stop();
        const RecordedLoop none, first{0, kPass}, second{kPass / 2, kPass * 3 / 2};
        std::vector<std::pair<std::int64_t, RecordedLoop>> runs;
        for (const auto& run : takes[0].segments) {
            REQUIRE(run.loop);
            runs.emplace_back(run.timeline, *run.loop);
        }
        CHECK(runs == std::vector<std::pair<std::int64_t, RecordedLoop>>{
                          {0, none}, {0, first}, {kPass / 2, second}});
        std::filesystem::remove_all(dir);
    }
}

TEST_CASE("MIDI recording: events land on the timeline where they were heard, per loop pass" *
          doctest::description("rt")) {
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        // Loop 0.5 s .. 1 s from 0: pass 0 is 0 .. 1 s, then passes of 0.5 s
        // (device frames 48000.. and 72000..). The same note in each pass.
        auto [pool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = 256, .midiInputs = true},
                      keyboard({{30000, 0x90, 60, 90},
                                {36000, 0x80, 60, 40},
                                {54000, 0x90, 60, 90},
                                {60000, 0x80, 60, 40},
                                {78000, 0x90, 62, 90},
                                {84000, 0x80, 62, 40},
                                {90000, 0xb0, 1, 64}},
                               0));
        const model::Session s = keyboardSession(true);
        REQUIRE(engine.load(s));
        Id track;
        for (const auto& e : s.tracks)
            if (e.value->type == model::StripType::Channel) track = e.id;
        engine.setLoop(0.5, 1.0, true);
        RecordTarget target;
        target.track = track;
        target.midi = RecordTarget::Midi{midiPortMask(engine.midiPorts(), "key"), 1, 0};
        REQUIRE(engine.startRecording({target}));
        REQUIRE(engine.awaitPlan());  // everything is live: nothing renders ahead
        engine.play();
        REQUIRE(engine.awaitTransport());
        backend.run(400);  // 102400 frames
        auto takes = requireValue(engine.stopRecording());
        REQUIRE(takes.size() == 1);
        const RecordedTake& t = takes[0];
        CHECK(t.isMidi);
        REQUIRE(t.midi.size() == 7);
        const std::int64_t want[7][2] = {{30000, 0}, {36000, 0}, {30000, 1}, {36000, 1},
                                         {30000, 2}, {36000, 2}, {42000, 2}};
        for (std::size_t i = 0; i < 7; ++i) {
            CHECK(t.midi[i].timeline == want[i][0]);
            CHECK(t.midi[i].run == static_cast<std::uint32_t>(want[i][1]));
        }
    }
}

TEST_CASE("a long, dense MIDI performance records without overflow (the writer drains)" *
          doctest::description("rt")) {
    // A controller sweep every 8 frames (6000 events/s) for 1.2 s of audio:
    // more than one ring (4096 events) holds, drained while recording. The
    // test runs the cycles itself, a ring's worth at most between writer
    // passes, so how busy the machine is cannot decide it.
    auto [pool, media, backend, engine] = ManualRig(
        kInCallback, {.sampleRate = 48000, .blockSize = 256, .midiInputs = true},
        {.midiPorts = {"Keyboard"},
         .midi = [](std::vector<MidiInputEvent>& out, std::uint32_t n, std::int64_t frame) {
             for (std::uint32_t i = 0; i < n; i += 8) {
                 MidiInputEvent m;
                 m.frame = i;
                 m.size = 3;
                 m.bytes[0] = 0xb0;
                 m.bytes[1] = 1;
                 m.bytes[2] = static_cast<std::uint8_t>((frame + i) / 8 % 128);
                 out.push_back(m);
             }
         }});
    const model::Session s = keyboardSession(true);
    REQUIRE(engine.load(s));
    Id track;
    for (const auto& e : s.tracks)
        if (e.value->type == model::StripType::Channel) track = e.id;
    RecordTarget target;
    target.track = track;
    target.midi = RecordTarget::Midi{midiPortMask(engine.midiPorts(), "*"), 0, 0};
    REQUIRE(engine.startRecording({target}));
    engine.play();
    // 225 cycles of 256 frames: 1.2 s, 32 events each. 64 cycles (2048
    // events) between passes stay well inside the ring.
    auto& recorder = EngineTestAccess::recorder(engine);
    for (int done = 0; done < 225; done += 64) {
        backend.run(std::min(64, 225 - done));
        detail::RecorderTestAccess::passes(recorder);
    }
    auto takes = requireValue(engine.stopRecording());
    const RecordedTake& t = takes[0];
    CHECK(t.overflowFrames == 0);
    CHECK(t.midi.size() > 4096);
}

// Linux only: it fails the header write by dup2-ing over the recorder's
// descriptor, found through /proc/self/fd.
#if defined(__linux__)
TEST_CASE("recording header errors retain the first error and spare other targets") {
    using Access = detail::RecorderTestAccess;
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-rec-header-" + std::to_string(supple::test::processId()));
    std::filesystem::remove_all(dir);
    detail::Recorder recorder({{Id{model::Kind::Track, 1}, {0}, dir / "bad.wav", {}},
                               {Id{model::Kind::Track, 2}, {0}, dir / "good.wav", {}}},
                              16, 0);
    Access::stall(recorder);
    REQUIRE(recorder.open());
    REQUIRE(waitForRecorder([&] { return Access::stalled(recorder); }));
    REQUIRE(Access::failHeader(recorder, 0));
    Access::updateHeaders(recorder);  // the same routine the writer runs periodically
    Access::failTarget(recorder, 0);  // later append errors must not replace the header error
    const std::array<float, 32> data{};
    const float* input[] = {data.data()};
    recorder.capture(input, 1, 32, 0);
    const auto takes = recorder.finish();
    REQUIRE(takes.size() == 2);
    CHECK(takes[0].error.find("file.write") != std::string::npos);
    CHECK(takes[1].error.empty());
    CHECK(takes[1].frames == 32);
    std::filesystem::remove_all(dir);
}

#endif
// The same on every platform, through the writer's I/O seam: the header
// update's flush fails while the writer thread is stalled.
TEST_CASE("a failed header update keeps its error and spares the other targets (I/O seam)") {
    using Access = detail::RecorderTestAccess;
    const auto dir = supple::test::uniqueTempDir("supple-rec-header-seam-");
    detail::Recorder recorder({{Id{model::Kind::Track, 1}, {0}, dir / "bad.wav", {}},
                               {Id{model::Kind::Track, 2}, {0}, dir / "good.wav", {}}},
                              16, 0);
    Access::stall(recorder);
    REQUIRE(recorder.open());
    REQUIRE(waitForRecorder([&] { return Access::stalled(recorder); }));
    audio::WavStreamWriterTestAccess::Fault fault;
    Access::failFlushes(recorder, 0, fault);
    Access::updateHeaders(recorder);  // the same routine the writer runs periodically
    Access::failTarget(recorder, 0);  // later append errors must not replace the header error
    const std::array<float, 32> data{};
    const float* input[] = {data.data()};
    recorder.capture(input, 1, 32, 0);
    const auto takes = recorder.finish();
    REQUIRE(takes.size() == 2);
    CHECK(takes[0].error.find("file.write") != std::string::npos);
    CHECK(takes[1].error.empty());
    CHECK(takes[1].frames == 32);
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

TEST_CASE("a stalled segment ring overflow wakes immediately, reports once and recovers cleanly") {
    using Access = detail::RecorderTestAccess;
    const auto dir = supple::test::uniqueTempDir("supple-rec-runs-");
    struct Cleanup {
        std::filesystem::path dir;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    } cleanup{dir};
    RecordTarget audioTarget{Id{model::Kind::Track, 1}, {0}, dir / "take.wav", {}};
    RecordTarget midiTarget{
        Id{model::Kind::Track, 2}, {}, dir / "take.midi.jsonl", RecordTarget::Midi{.ports = 1}};
    MainThreadWake wake;
    detail::Recorder recorder({audioTarget, midiTarget}, 500, 0, {0, 1, true});
    recorder.setMainThreadWake(&wake);
    Access::stall(recorder);
    REQUIRE(recorder.open());
    Access::waitStalled(recorder);
    // Pass 0 establishes start_; passes 1..4096 fill all 4096 SPSC segment ring slots.
    for (int pass = 0; pass < 4097; ++pass) {
        const float sample = pass == 0 ? .25f : pass == 4096 ? .75f : .5f;
        const float* input[] = {&sample};
        recorder.capture(input, 1, 1, 0);
        if (pass == 0 || pass == 4096) {
            const MidiInputEvent ev{
                0, 0, 3, {0x90, static_cast<std::uint8_t>(pass == 0 ? 60 : 64), 100}};
            recorder.captureMidi(std::span(&ev, 1), 0, 1);
        }
    }
    CHECK(recorder.takeErrors().empty());
    CHECK_FALSE(wake.drain());
    // Pass 4097 overflows the undrained segment ring: immediate wake + one-shot error.
    for (int pass = 4097; pass < 4100; ++pass) {
        const float dropped = -.5f;
        const float* input[] = {&dropped};
        recorder.capture(input, 1, 1, 0);
        const MidiInputEvent ev{0, 0, 3, {0x90, 72, 100}};
        recorder.captureMidi(std::span(&ev, 1), 0, 1);
    }
    WaitItem ready{wake.waitable(), kWaitRead};
    REQUIRE(waitFor(std::span(&ready, 1), -1) == 1);
    CHECK(wake.drain());
    const auto errors = recorder.takeErrors();
    REQUIRE(errors.size() == 2);
    CHECK(errors[0].track == audioTarget.track);
    CHECK(errors[0].file == audioTarget.file);
    CHECK(errors[0].error.code == "recording.loop_runs_full");
    CHECK(errors[0].error.path == "/recording");
    CHECK_FALSE(errors[0].error.hint.empty());
    CHECK(errors[1].track == midiTarget.track);
    CHECK(errors[1].file == midiTarget.file);
    CHECK(errors[1].error.code == "recording.loop_runs_full");
    CHECK(recorder.takeErrors().empty());  // strictly one-shot
    const auto takes = recorder.finish();
    REQUIRE(takes.size() == 2);
    const auto& midi = takes[0].isMidi ? takes[0] : takes[1];
    const auto& audio = takes[0].isMidi ? takes[1] : takes[0];
    REQUIRE(audio.failure.has_value());
    CHECK(audio.failure->code == "recording.loop_runs_full");
    CHECK_FALSE(audio.error.empty());
    CHECK(audio.frames == 4097);
    CHECK(audio.overflowFrames == 0);
    REQUIRE(audio.segments.size() == 4097);
    CHECK(audio.segments.back().fileFrame == 4096);
    REQUIRE(audio.warnings.size() == 1);
    CHECK(audio.warnings[0].code == "recording.loop_runs_full");
    const auto decoded = requireValue(audio::readAudio(audio.file));
    REQUIRE(decoded.frames() == 4097);
    CHECK(decoded.channels[0][0] == .25f);
    CHECK(decoded.channels[0][4096] == .75f);
    const auto side = requireValue(detail::readSidecar(audio.file, dir));
    CHECK(side.frames == 4097);
    CHECK(side.segments.size() == 4097);
    const auto audioJournal = requireValue(detail::readAudioJournal(audio.file, dir));
    CHECK(audioJournal.frames == 4097);
    CHECK(audioJournal.segments.size() == 4097);
    REQUIRE(midi.failure.has_value());
    CHECK(midi.failure->code == "recording.loop_runs_full");
    REQUIRE(midi.warnings.size() == 1);
    CHECK(midi.warnings[0].code == "recording.loop_runs_full");
    CHECK(midi.frames == 4097);
    REQUIRE(midi.segments.size() == 4097);
    REQUIRE(midi.midi.size() == 2);
    CHECK(midi.midi[0].run == 0);
    CHECK(midi.midi[0].bytes[1] == 60);
    CHECK(midi.midi[1].run == 4096);
    CHECK(midi.midi[1].bytes[1] == 64);
    const auto recoveredMidi =
        detail::placeMidi(requireValue(detail::readMidiJournal(midi.file, dir)));
    CHECK(recoveredMidi.frames == 4097);
    CHECK(recoveredMidi.segments.size() == 4097);
    REQUIRE(recoveredMidi.midi.size() == 2);
    CHECK(recoveredMidi.midi[1].run == 4096);
    CHECK(recoveredMidi.midi[1].bytes[1] == 64);
}

TEST_CASE("recording drains past 4096 segments and preserves beyond-4096 placement and recovery") {
    using Access = detail::RecorderTestAccess;
    const auto dir = supple::test::uniqueTempDir("supple-rec-many-runs-");
    struct Cleanup {
        std::filesystem::path dir;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    } cleanup{dir};
    RecordTarget audioTarget{Id{model::Kind::Track, 1}, {0}, dir / "take.wav", {}};
    RecordTarget midiTarget{
        Id{model::Kind::Track, 2}, {}, dir / "take.midi.jsonl", RecordTarget::Midi{.ports = 1}};
    MainThreadWake wake;
    // Latency = 3 frames; loop = [100, 104). Rate 1000 gives a 10000-frame ring so
    // chunks of 1000 passes * 4 frames = 4000 frames drain without audio overflow.
    detail::Recorder recorder({audioTarget, midiTarget}, 1000, 3, {100, 104, true});
    recorder.setMainThreadWake(&wake);
    REQUIRE(recorder.open());
    constexpr int kPasses = 5000;
    constexpr int kChunk = 1000;
    constexpr std::uint32_t kFrames = 4;
    for (int pass = 0; pass < kPasses; ++pass) {
        std::array<float, kFrames> block{};
        block.fill(pass == 0 ? .25f : pass == 4500 ? .75f : 0.f);
        const float* input[] = {block.data()};
        recorder.capture(input, 1, kFrames, 100);
        if (pass == 4500) {
            // Captured frames 18000..18003. Segment 4500 starts at 18000 + latency(3) = 18003,
            // so frame 1 (at=18001) belongs to run 4499 (timeline 102) and frame 3 (at=18003)
            // belongs to run 4500 (timeline 100).
            const std::array<MidiInputEvent, 2> evs = {{
                {1, 0, 3, {0x90, 60, 100}},
                {3, 0, 3, {0x90, 67, 110}},
            }};
            recorder.captureMidi(evs, 0, kFrames);
        }
        if ((pass + 1) % kChunk == 0) Access::passes(recorder);
    }
    CHECK(recorder.takeErrors().empty());
    CHECK(wake.drain());  // for the passes to show, of which none is left out
    CHECK(recorder.midiProgress() == RecordedMidiProgress{.notes = 0, .runs = kPasses - 1});
    const auto takes = recorder.finish();
    REQUIRE(takes.size() == 2);
    const auto& midi = takes[0].isMidi ? takes[0] : takes[1];
    const auto& audio = takes[0].isMidi ? takes[1] : takes[0];
    CHECK(audio.error.empty());
    CHECK_FALSE(audio.failure.has_value());
    CHECK(audio.warnings.empty());
    CHECK(audio.overflowFrames == 0);
    CHECK(audio.startSample == 97);
    CHECK(audio.frames == kPasses * static_cast<std::int64_t>(kFrames));
    REQUIRE(audio.segments.size() == kPasses);
    CHECK(audio.segments[0].fileFrame == 0);
    CHECK(audio.segments[0].timeline == 97);
    CHECK(audio.segments[4500].fileFrame == 4500 * 4 + 3);
    CHECK(audio.segments[4500].timeline == 100);
    CHECK(audio.segments[4999].fileFrame == 4999 * 4 + 3);
    CHECK(audio.segments[4999].timeline == 100);
    const auto decoded = requireValue(audio::readAudio(audio.file));
    REQUIRE(decoded.frames() == static_cast<std::size_t>(kPasses * kFrames));
    CHECK(decoded.channels[0][0] == .25f);
    CHECK(decoded.channels[0][4500 * 4] == .75f);
    const auto side = requireValue(detail::readSidecar(audio.file, dir));
    CHECK(side.frames == audio.frames);
    REQUIRE(side.segments.size() == kPasses);
    CHECK(side.segments[4500].fileFrame == 4500 * 4 + 3);
    CHECK(side.segments[4999].fileFrame == 4999 * 4 + 3);
    const auto audioJournal = requireValue(detail::readAudioJournal(audio.file, dir));
    CHECK(audioJournal.frames == audio.frames);
    REQUIRE(audioJournal.segments.size() == kPasses);
    CHECK(audioJournal.segments[4500].fileFrame == 4500 * 4 + 3);
    CHECK(audioJournal.segments[4999].fileFrame == 4999 * 4 + 3);
    CHECK(midi.error.empty());
    CHECK_FALSE(midi.failure.has_value());
    CHECK(midi.warnings.empty());
    CHECK(midi.startSample == 97);
    CHECK(midi.frames == audio.frames);
    REQUIRE(midi.segments.size() == kPasses);
    REQUIRE(midi.midi.size() == 2);
    CHECK(midi.midi[0].run == 4499);
    CHECK(midi.midi[0].timeline == 102);
    CHECK(midi.midi[0].bytes[1] == 60);
    CHECK(midi.midi[1].run == 4500);
    CHECK(midi.midi[1].timeline == 100);
    CHECK(midi.midi[1].bytes[1] == 67);
    const auto recoveredMidi =
        detail::placeMidi(requireValue(detail::readMidiJournal(midi.file, dir)));
    CHECK(recoveredMidi.frames == midi.frames);
    REQUIRE(recoveredMidi.segments.size() == kPasses);
    REQUIRE(recoveredMidi.midi.size() == 2);
    CHECK(recoveredMidi.midi[0].run == 4499);
    CHECK(recoveredMidi.midi[0].timeline == 102);
    CHECK(recoveredMidi.midi[1].run == 4500);
    CHECK(recoveredMidi.midi[1].timeline == 100);
}

TEST_CASE("recording processed input lookup stays accurate across reordered or removed entries") {
    const auto dir = supple::test::uniqueTempDir("supple-rec-processed-swap-");
    struct Cleanup {
        std::filesystem::path dir;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    } cleanup{dir};
    const Id tr1{model::Kind::Track, 1}, tr2{model::Kind::Track, 2};
    detail::Recorder recorder({{tr1, {0}, dir / "tr1.wav", {}}, {tr2, {0}, dir / "tr2.wav", {}}},
                              64, 0);
    REQUIRE(recorder.open());
    const std::array<float, 4> raw = {.1f, .1f, .1f, .1f};
    const std::array<float, 4> p1a = {.2f, .2f, .2f, .2f}, p2a = {.3f, .3f, .3f, .3f};
    const std::array<float, 4> p1b = {.4f, .4f, .4f, .4f}, p2b = {.5f, .5f, .5f, .5f};
    const std::array<float, 4> p2c = {.6f, .6f, .6f, .6f};
    const float* in[] = {raw.data()};
    const std::array<detail::ProcessedInput, 2> orderA = {{
        {tr2, {p2a.data(), p2a.data()}, 0},
        {tr1, {p1a.data(), p1a.data()}, 0},
    }};
    const std::array<detail::ProcessedInput, 2> orderB = {{
        {tr1, {p1b.data(), p1b.data()}, 0},
        {tr2, {p2b.data(), p2b.data()}, 0},
    }};
    const std::array<detail::ProcessedInput, 1> onlyTwo = {{
        {tr2, {p2c.data(), p2c.data()}, 0},
    }};
    recorder.capture(in, 1, 4, 0, orderA);
    recorder.capture(in, 1, 4, 4, orderB);
    recorder.capture(in, 1, 4, 8, onlyTwo);
    const auto takes = recorder.finish();
    REQUIRE(takes.size() == 2);
    const auto a1 = requireValue(audio::readAudio(dir / "tr1.wav"));
    const auto a2 = requireValue(audio::readAudio(dir / "tr2.wav"));
    REQUIRE(a1.frames() == 12);
    REQUIRE(a2.frames() == 12);
    CHECK(a1.channels[0][0] == .2f);
    CHECK(a1.channels[0][4] == .4f);
    CHECK(a1.channels[0][8] == .1f);
    CHECK(a2.channels[0][0] == .3f);
    CHECK(a2.channels[0][4] == .5f);
    CHECK(a2.channels[0][8] == .6f);
}

TEST_CASE("recording recovery requires a complete valid sidecar") {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-rec-sidecar-" + std::to_string(supple::test::processId()));
    std::filesystem::create_directories(dir);
    const auto wav = dir / "take.wav";
    auto original = json::parse(R"({"schema":"supple.recording/1.0","track":"tr_000001",
        "start_sample":-4,"sample_rate":48000,"segments":[[0,-4],[10,0]],"loop":[0,10]})")
                        .value();
    // Use the model's actual canonical id spelling.
    original["track"] = Id{model::Kind::Track, 1}.str();
    REQUIRE(writeFileAtomic(detail::sidecarPath(wav), json::writeCanonical(original)));
    REQUIRE(detail::readSidecar(wav));
    for (int mutation = 0; mutation < 12; ++mutation) {
        auto v = original;
        switch (mutation) {
            case 0:
                v["schema"] = "other/1.0";
                break;
            case 1:
                v["schema"] = "supple.recording/2.0";
                break;
            case 2:
                v["track"] = Id{model::Kind::Fx, 1}.str();
                break;
            case 3:
                v["sample_rate"] = 0;
                break;
            case 4:
                v["sample_rate"] = -1;
                break;
            case 5:
                v["sample_rate"] = "48000";
                break;
            case 6:
                v["segments"] = json::Value::array();
                break;
            case 7:
                v["loop"] = json::Value();
                break;
            case 8:
                v["segments"] = json::parse("[[0,-4],[-1,0]]").value();
                break;
            case 9:
                v["segments"] = json::parse("[[0,-4],[0,0]]").value();
                break;
            case 10:
                v["loop"] = json::parse("[4,2]").value();
                break;
            case 11:
                v["segments"] = json::parse("[[0,0],[10,0]]").value();
                break;
        }
        REQUIRE(writeFileAtomic(detail::sidecarPath(wav), json::writeCanonical(v)));
        const auto info = detail::readSidecar(wav);
        CHECK_FALSE(info);
        if (!info) {
            CHECK(info.error().code == "record.sidecar");
            CHECK_FALSE(info.error().path.empty());
            CHECK_FALSE(info.error().hint.empty());
        }
    }
    std::filesystem::remove_all(dir);
}

TEST_CASE("a recording split by a seek, not a loop, has a sidecar its reader accepts") {
    const auto dir = std::filesystem::temp_directory_path() /
                     ("supple-rec-seek-" + std::to_string(supple::test::processId()));
    std::filesystem::remove_all(dir);
    detail::Recorder recorder({{Id{model::Kind::Track, 1}, {0}, dir / "take.wav", {}}}, 48000, 0,
                              {.start = 24000, .end = 96000, .on = false});
    REQUIRE(recorder.open());
    const std::array<float, 64> data{};
    const float* in[] = {data.data()};
    recorder.capture(in, 1, 64, 0);
    recorder.capture(in, 1, 64, 48000);  // a seek during capture: a second run
    // A loop range that is set but switched off does not make the runs passes.
    const auto takes = recorder.finish();
    REQUIRE(takes.size() == 1);
    REQUIRE(takes[0].segments.size() == 2);
    CHECK(takes[0].loop.start == 0);
    CHECK(takes[0].loop.end == 0);
    const auto side = requireValue(detail::readSidecar(dir / "take.wav"));
    CHECK(side.segments.size() == 2);
    CHECK(side.segments[1].timeline == 48000);
    CHECK(side.loopEnd == 0);
    std::filesystem::remove_all(dir);
}
