// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <thread>

#include "../../../../tests/file_platform.h"
#include "../../../../tests/wav_stream_test_support.h"
#include "app_rig.h"
#include "engine_fixture.h"
#include "engine_test_access.h"
#include "recording/recorder.h"
#include "supple/audio/audio_file.h"
#include "supple/base/files.h"
#include "supple/base/main_thread_wake.h"
#include "supple/engine/app.h"
#include "supple/model/schemas.h"

using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
using app_test::AppRig;
namespace fs = std::filesystem;

namespace supple::engine {
struct RecordingErrorTestAccess {
    static void clock(detail::Recorder& recorder, std::atomic<std::int64_t>& milliseconds) {
        recorder.clockContext_ = &milliseconds;
        recorder.nowForTests_ = [](void* context) {
            return std::chrono::steady_clock::time_point(std::chrono::milliseconds(
                static_cast<std::atomic<std::int64_t>*>(context)->load()));
        };
    }
    static void fault(detail::Recorder& recorder, std::size_t index,
                      audio::WavStreamWriterTestAccess::Fault& fault) {
        audio::WavStreamWriterTestAccess::inject(recorder.tracks_[index]->writer, fault);
    }
    static void passes(detail::Recorder& recorder, unsigned count = 2) {
        const auto target = recorder.writerPasses_.load() + count;
        for (;;) {
            const auto at = recorder.writerPasses_.load(std::memory_order_acquire);
            if (at >= target) return;
            recorder.writerPasses_.wait(at);
        }
    }
    static void passes(Engine& engine) { passes(EngineTestAccess::recorder(engine)); }
    struct WriterStall {
        detail::Recorder* recorder = nullptr;
        explicit WriterStall(Engine& engine) : WriterStall(EngineTestAccess::recorder(engine)) {}
        explicit WriterStall(detail::Recorder& stalled) : recorder(&stalled) {
            recorder->writerStalled_.store(true, std::memory_order_release);
            while (!recorder->writerStallAck_.load(std::memory_order_acquire))
                recorder->writerStallAck_.wait(false);
        }
        WriterStall(const WriterStall&) = delete;
        WriterStall& operator=(const WriterStall&) = delete;
        void resume() {
            if (recorder) {
                recorder->writerStalled_.store(false, std::memory_order_release);
                recorder = nullptr;
            }
        }
        ~WriterStall() { resume(); }
    };
    static void failNextAudioWrite(Engine& engine, audio::WavStreamWriterTestAccess::Fault& fault) {
        failNextAudioWrite(EngineTestAccess::recorder(engine), fault);
    }
    static void failNextAudioWrite(detail::Recorder& recorder,
                                   audio::WavStreamWriterTestAccess::Fault& fault) {
        WriterStall stall(recorder);
        audio::WavStreamWriterTestAccess::inject(recorder.tracks_[0]->writer, fault);
    }
    static void awaitError(Engine& engine) {
        auto& pending = EngineTestAccess::recorder(engine).tracks_[0]->errorPending;
        while (!pending.load()) pending.wait(false);
    }
};
}  // namespace supple::engine

TEST_CASE("audio checkpoints share the five-second journal cadence and isolate sync failures") {
    const auto root =
        fs::temp_directory_path() / ("supple-record-sync-" + std::to_string(test::processId()));
    REQUIRE(fs::create_directory(root));
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};
    std::atomic<std::int64_t> clock{0};
    audio::WavStreamWriterTestAccess::Fault failed, healthy;
    MainThreadWake wake;
    detail::Recorder recorder({{model::Id{model::Kind::Track, 1}, {0}, root / "failed.wav", {}},
                               {model::Id{model::Kind::Track, 2}, {0}, root / "healthy.wav", {}}},
                              48000, 0);
    RecordingErrorTestAccess::clock(recorder, clock);
    RecordingErrorTestAccess::fault(recorder, 0, failed);
    RecordingErrorTestAccess::fault(recorder, 1, healthy);
    recorder.setMainThreadWake(&wake);
    REQUIRE(recorder.open());
    REQUIRE(failed.syncCalls.load() == 1);
    std::array<float, 64> samples;
    samples.fill(.25f);
    const float* input[]{samples.data()};
    recorder.capture(input, 1, 64, 0);
    RecordingErrorTestAccess::passes(recorder);
    clock.store(4999);
    RecordingErrorTestAccess::passes(recorder);
    CHECK(failed.syncCalls.load() == 1);
    auto info = audio::inspectWavStream(root / "failed.wav");
    REQUIRE(info);
    CHECK(info->headerFrames == 0);
    CHECK(info->fileFrames == 64);
    clock.store(5000);
    RecordingErrorTestAccess::passes(recorder);
    REQUIRE(failed.syncCalls.load() == 2);
    REQUIRE(healthy.syncCalls.load() == 2);
    info = audio::inspectWavStream(root / "failed.wav");
    REQUIRE(info);
    CHECK(info->headerFrames == 64);
    failed.failSync = true;
    clock.store(10000);
    RecordingErrorTestAccess::passes(recorder);
    WaitItem ready{wake.waitable(), kWaitRead};
    REQUIRE(waitFor(std::span(&ready, 1), -1) == 1);
    CHECK(wake.drain());
    const auto errors = recorder.takeErrors();
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].error.code == "file.sync");
    CHECK(errors[0].file == root / "failed.wav");
    CHECK(recorder.takeErrors().empty());
    recorder.capture(input, 1, 64, 64);
    RecordingErrorTestAccess::passes(recorder);
    const auto takes = recorder.finish();
    REQUIRE(takes.size() == 2);
    CHECK(takes[0].frames == 64);
    CHECK(takes[0].overflowFrames == 64);
    CHECK(takes[0].failure->code == "file.sync");
    CHECK(takes[1].frames == 128);
    CHECK(takes[1].error.empty());
    CHECK(failed.syncThread != std::this_thread::get_id());
    CHECK(healthy.syncThread != std::this_thread::get_id());
    REQUIRE(audio::readAudio(root / "healthy.wav"));
}

TEST_CASE("audio write failure wakes the model before stop and retains the physical prefix") {
    struct Root {
        fs::path path = fs::temp_directory_path() /
                        ("supple-record-live-error-" + std::to_string(test::processId()));
        Root() { REQUIRE(fs::create_directory(path)); }
        ~Root() { fs::remove_all(path); }
    } root;
    DummyBackend backend(
        {.mode = DummyBackend::Mode::Manual,
         .input = [](float* const* in, std::uint32_t channels, std::uint32_t n, std::int64_t) {
             for (std::uint32_t c = 0; c < channels; ++c) std::fill_n(in[c], n, .25f);
         }});
    audio::WavStreamWriterTestAccess::Fault fault{.bytes = 106};
    auto created = createApp({.workdir = root.path});
    auto& app = *created;
    const auto txn =
        requireValue(app.beginTransaction({cmd::Origin::Type::Test, "write-error", ""}, "Arm"));
    for (int channel = 0; channel < 2; ++channel) {
        model::Track track;
        track.name = channel == 0 ? "Failed" : "Healthy";
        track.parent = model::kMaster;
        track.record.armed = true;
        const auto id = app.txn().create(track);
        model::Route route;
        route.from.hwChannels = std::vector<int>{1};
        route.to.track = id;
        const auto input = app.txn().create(route);
        app.txn().modify<model::Track>(id, [&](auto& value) { value.record.input = input; });
        app.txn().modify<model::Track>(model::kMaster,
                                       [&](auto& value) { value.children.push_back(id); });
    }
    REQUIRE(app.commitTransaction(txn));
    REQUIRE(app.startEngine(backend, {.sampleRate = 48000, .blockSize = 128, .inputs = 1},
                            {.anticipative = false, .workers = 0}));
    REQUIRE(app.transport().record());
    RecordingErrorTestAccess::failNextAudioWrite(*app.engine(), fault);
    backend.run(2);
    RecordingErrorTestAccess::awaitError(*app.engine());
    app.tick();
    std::size_t errors = 0;
    for (const auto& [topic, payload] : app.takeEvents())
        if (topic == "record.error") {
            ++errors;
            REQUIRE(payload.find("code"));
            REQUIRE(payload.find("hint"));
            REQUIRE(payload.find("file"));
            CHECK(payload.find("code")->asString() == "file.write");
            CHECK_FALSE(payload.find("hint")->asString().empty());
            CHECK(payload.find("file")->asString().find("Failed-1.wav") != std::string::npos);
        }
    CHECK(errors == 1);
    CHECK(app.engine()->recording());
    backend.run(2);
    const auto stopped = requireValue(app.transport().stop());
    REQUIRE(stopped.recorded);
    REQUIRE(stopped.recorded->size() == 2);
    for (const auto& info : *stopped.recorded)
        if (info.file.find("Failed-1.wav") != std::string::npos) CHECK(info.lostFrames == 486);
    for (const auto& [topic, payload] : app.takeEvents()) {
        (void)payload;
        CHECK(topic != "record.error");
    }
    const auto failed = audio::readAudio(app.recordDir() / "Failed-1.wav");
    const auto healthy = audio::readAudio(app.recordDir() / "Healthy-1.wav");
    REQUIRE(failed);
    REQUIRE(healthy);
    CHECK(failed->channels[0] == std::vector<float>(26, .25f));
    CHECK(healthy->channels[0] == std::vector<float>(512, .25f));
    app.stopEngine();
}

TEST_CASE_FIXTURE(
    AppRig, "recording loop capacity warning reaches transport.stop and retained passes commit") {
    run("track.add", R"({"name":"Input"})");
    run("track.set", R"({"track":"tr_1","armed":true,"record_input":[1]})");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 64, .inputs = 1},
                             {.anticipative = false, .workers = 0}));
    struct EngineGuard {
        EngineApp& target;
        ~EngineGuard() { target.stopEngine(); }
    } stopEngine{*app};
    run("transport.loop", R"({"start_seconds":0,"end_seconds":0.0013333333333333333})");
    run("transport.record");
    // Hold the writer so the 4096-slot segment ring fills deterministically while the
    // 10-second audio ring (480,000 frames > 4097 * 64) absorbs input without IO overflow.
    RecordingErrorTestAccess::WriterStall stall(*app->engine());
    backend.run(4100);
    app->tick();
    std::size_t errors = 0;
    std::string errorFile;
    for (const auto& [topic, payload] : app->takeEvents()) {
        if (topic != "record.error") continue;
        ++errors;
        REQUIRE(payload.find("track"));
        REQUIRE(payload.find("file"));
        REQUIRE(payload.find("code"));
        REQUIRE(payload.find("path"));
        REQUIRE(payload.find("message"));
        REQUIRE(payload.find("hint"));
        CHECK(payload.find("track")->asString() == "tr_1");
        errorFile = payload.find("file")->asString();
        CHECK(errorFile.find("Input-1.wav") != std::string::npos);
        CHECK(payload.find("code")->asString() == "recording.loop_runs_full");
        CHECK(payload.find("path")->asString() == "/recording");
        CHECK_FALSE(payload.find("message")->asString().empty());
        CHECK_FALSE(payload.find("hint")->asString().empty());
    }
    CHECK(errors == 1);
    CHECK(app->engine()->recording());
    app->tick();
    for (const auto& [topic, payload] : app->takeEvents()) {
        (void)payload;
        CHECK(topic != "record.error");
    }
    stall.resume();
    auto stopped = run("transport.stop");
    REQUIRE(stopped["recorded"].size() == 1);
    auto info = stopped["recorded"].at(0);
    CHECK(info["lost_frames"].asInt() == 0);
    REQUIRE(info["warnings"].size() == 1);
    auto warning = info["warnings"].at(0);
    CHECK(warning["code"].asString() == "recording.loop_runs_full");
    CHECK(warning["path"].asString() == "/recording");
    CHECK_FALSE(warning["message"].asString().empty());
    CHECK_FALSE(warning["hint"].asString().empty());
    CHECK(warning["track"].asString() == "tr_1");
    CHECK(warning["file"].asString() == errorFile);
    CHECK(info["takes"].size() == 4097);
    CHECK(app->head().items.size() == 1);
    app->tick();
    for (const auto& [topic, payload] : app->takeEvents()) {
        (void)payload;
        CHECK(topic != "record.error");
    }
    app->stopEngine();
}

TEST_CASE("simultaneous recording names are distinct after ASCII case folding") {
    struct Root {
        fs::path path =
            fs::temp_directory_path() /
            ("supple-record-case-" + std::to_string(test::processId()) + "-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        Root() { REQUIRE(fs::create_directory(path)); }
        ~Root() { fs::remove_all(path); }
    } root;
    DummyBackend backend(
        {.mode = DummyBackend::Mode::Manual,
         .input = [](float* const* in, std::uint32_t channels, std::uint32_t frames, std::int64_t) {
             for (std::uint32_t c = 0; c < channels; ++c)
                 std::fill_n(in[c], frames, c == 0 ? .25f : -.5f);
         }});
    auto created = createApp({.workdir = root.path});
    auto& app = *created;
    auto txn =
        requireValue(app.beginTransaction({cmd::Origin::Type::Test, "record-case", ""}, "Arm"));
    for (int channel = 0; channel < 2; ++channel) {
        model::Track track;
        track.name = channel == 0 ? "Vocal" : "vocal";
        track.parent = model::kMaster;
        track.record.armed = true;
        const auto id = app.txn().create(track);
        model::Route route;
        route.from.hwChannels = std::vector<int>{channel + 1};
        route.to.track = id;
        const auto input = app.txn().create(route);
        app.txn().modify<model::Track>(id, [&](auto& value) { value.record.input = input; });
        app.txn().modify<model::Track>(model::kMaster,
                                       [&](auto& value) { value.children.push_back(id); });
    }
    REQUIRE(app.commitTransaction(txn));
    REQUIRE(app.startEngine(backend, {.sampleRate = 48000, .blockSize = 128, .inputs = 2},
                            {.anticipative = false, .workers = 0}));
    REQUIRE(app.transport().record());
    backend.run(4);
    REQUIRE(app.transport().stop());
    CHECK(fs::exists(app.recordDir() / "Vocal-1.wav"));
    CHECK(fs::exists(app.recordDir() / "vocal-2.wav"));
    const auto first = audio::readAudio(app.recordDir() / "Vocal-1.wav");
    const auto second = audio::readAudio(app.recordDir() / "vocal-2.wav");
    REQUIRE(first);
    REQUIRE(second);
    CHECK(first->frames() > 0);
    CHECK(first->channels[0] == std::vector<float>(first->frames(), .25f));
    CHECK(second->channels[0] == std::vector<float>(second->frames(), -.5f));
    app.stopEngine();
}

TEST_CASE("engine shutdown commits captured audio and MIDI to the session") {
    ProcessTempDir root{"supple-record-stop-"};
    auto created = createApp({.workdir = root.path});
    auto& app = *created;
    EngineRegistry registry;
    auto dispatcher = std::make_unique<cmd::Dispatcher>(registry, app);
    auto call = [&](std::string_view name, std::string_view args) {
        auto result = dispatcher->execute(
            {std::string(name), *json::parse(args), {cmd::Origin::Type::Test, "shutdown", ""}});
        REQUIRE(result);
    };
    call("track.add", R"({"name":"Audio"})");
    call("track.set", R"({"track":"tr_1","armed":true,"record_input":[1,2]})");
    call("track.add", R"({"name":"MIDI"})");
    call("track.set", R"({"track":"tr_2","armed":true,"record_midi":"*"})");
    DummyBackend backend(
        {.mode = DummyBackend::Mode::Manual,
         .input =
             [](float* const* in, std::uint32_t channels, std::uint32_t n, std::int64_t) {
                 for (std::uint32_t c = 0; c < channels; ++c) std::fill_n(in[c], n, 0.25f);
             },
         .midiPorts = {"Test keyboard"},
         .midi =
             [](std::vector<MidiInputEvent>& out, std::uint32_t n, std::int64_t frame) {
                 for (std::int64_t f = frame; f < frame + n; ++f) {
                     if (f != 256 && f != 768) continue;
                     MidiInputEvent event;
                     event.frame = static_cast<std::uint32_t>(f - frame);
                     event.size = 3;
                     event.bytes[0] = f == 256 ? 0x90 : 0x80;
                     event.bytes[1] = 60;
                     event.bytes[2] = f == 256 ? 100 : 0;
                     out.push_back(event);
                 }
             }});
    REQUIRE(app.startEngine(
        backend, {.sampleRate = 48000, .blockSize = 256, .inputs = 2, .midiInputs = true},
        {.anticipative = false, .workers = 0}));
    call("transport.record", "{}");
    backend.run(4);
    const auto before = app.head().version;
    SUBCASE("engine.stop command") { call("engine.stop", "{}"); }
    SUBCASE("dispatcher already gone during app teardown") {
        dispatcher.reset();
        app.stopEngine();
    }
    SUBCASE("engine already stopped by its owner") {
        app.engine()->stop();
        app.stopEngine();
    }
    CHECK(app.engine() == nullptr);
    REQUIRE(app.head().items.size() == 2);
    REQUIRE(app.head().media.size() == 1);
    REQUIRE(app.head().midi.size() == 1);
    const auto& audioSource = *app.head().media.begin()->value;
    auto audio = requireValue(audio::readAudio(audioSource.path));
    CHECK(audio.frames() == 1024);
    CHECK(audio.channels[0][256] == 0.25f);
    const auto& sequence = app.head().midi.begin()->value->sequence;
    REQUIRE(sequence.notes.size() == 1);
    CHECK(sequence.notes[0].pitch == 60);
    CHECK(app.head().version != before);
    REQUIRE(app.save("recorded.json"));
    auto reopened = requireValue(model::parseProject(model::serializeProject(app.head())));
    CHECK(reopened.midi.begin()->value->sequence.notes.size() == 1);
    REQUIRE(app.history().undo());
    CHECK(app.head().version == before);
    CHECK(app.head().items.empty());
}

TEST_CASE("MIDI sends: armed destinations record internal MIDI without a device or instrument") {
    ProcessTempDir root{"supple-midi-send-record-"};
    auto created = createApp({.workdir = root.path});
    auto& app = *created;
    EngineRegistry registry;
    cmd::Dispatcher dispatcher(registry, app);
    auto call = [&](const char* command, std::string_view args) {
        return requireValue(dispatcher.execute(
            {command, *json::parse(args), {cmd::Origin::Type::Test, "midi-send", ""}}));
    };
    call("track.add", R"({"name":"Source"})");
    call("track.add", R"({"name":"Recorder"})");
    call("item.add", R"({"track":"tr_1","notation":"voice a; 1: C4:e r:*"})");
    call("route.add", R"({"from":"tr_1","to":"tr_2","midi":{}})");
    call("track.set",
         R"({"track":"tr_2","armed":true,"monitor":"off","record_mode":"midi_overdub"})");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    REQUIRE(app.startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                            {.anticipative = false, .workers = 0}));
    call("transport.record", "{}");
    backend.run(96);
    call("transport.stop", "{}");
    app.stopEngine();
    const auto target = model::Id::parse("tr_2");
    std::size_t notes = 0;
    for (const auto& item : app.head().items) {
        if (item.value->track != *target || !item.value->activeTake) continue;
        const auto* take = app.head().takes.find(*item.value->activeTake);
        if (take && take->source)
            if (const auto* midi = app.head().midi.find(*take->source)) {
                notes += midi->sequence.notes.size();
                // Where the source plays it: the first beat, an eighth long
                // (one tick of tolerance for the beat conversion).
                const double ppq = midi->sequence.ppq;
                for (const auto& note : midi->sequence.notes) {
                    const double start =
                        item.value->position - take->startOffset + double(note.start) / ppq;
                    CHECK(std::abs(start) <= 1 / ppq);
                    CHECK(std::abs(double(note.length) / ppq - 0.5) <= 1 / ppq);
                    CHECK(note.pitch == 60);
                }
            }
    }
    CHECK(notes == 1);
}

namespace {
// Polls a recording's MIDI journal until it holds `events` events (the
// writer thread appends every few milliseconds), as a crash would find it.
std::optional<detail::MidiCapture> journalWith(const fs::path& file, std::size_t events) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    for (;;) {
        if (auto c = detail::readMidiJournal(file, file.parent_path());
            c && c->events.size() >= events)
            return *c;
        if (std::chrono::steady_clock::now() > deadline) return std::nullopt;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

void sameTake(const RecordedTake& a, const RecordedTake& b) {
    CHECK(a.track == b.track);
    CHECK(a.startSample == b.startSample);
    CHECK(a.frames == b.frames);
    CHECK(a.loop.start == b.loop.start);
    CHECK(a.loop.end == b.loop.end);
    REQUIRE(a.segments.size() == b.segments.size());
    for (std::size_t i = 0; i < a.segments.size(); ++i) {
        CHECK(a.segments[i].fileFrame == b.segments[i].fileFrame);
        CHECK(a.segments[i].timeline == b.segments[i].timeline);
    }
    CHECK(a.anchors == b.anchors);
    REQUIRE(a.midi.size() == b.midi.size());
    for (std::size_t i = 0; i < a.midi.size(); ++i) {
        CHECK(a.midi[i].timeline == b.midi[i].timeline);
        CHECK(a.midi[i].run == b.midi[i].run);
        CHECK(std::equal(a.midi[i].bytes, a.midi[i].bytes + 3, b.midi[i].bytes));
        CHECK(a.midi[i].route == b.midi[i].route);
        CHECK(a.midi[i].voice == b.midi[i].voice);
    }
}
}  // namespace

TEST_CASE("a MIDI take's journal places what stopping would commit, written off the audio thread") {
    // Capture(), captureMidi() and captureRoutedMidi() are the audio thread's
    // (SUPPLE_RT, checked under the rtsan preset): they only push to the rings
    // and publish how far capture got; the writer thread journals. A journal
    // read while recording places the take as finish() does, loop passes
    // included.
    const fs::path dir =
        fs::temp_directory_path() / ("supple-midi-journal-" + std::to_string(test::processId()));
    fs::remove_all(dir);
    const model::Id track{model::Kind::Track, 2}, route{model::Kind::Route, 1};
    RecordTarget target;
    target.track = track;
    const bool routed = GENERATE(false, true);
    target.midi = RecordTarget::Midi{1, 0, 0, routed, routed ? 40 : 0};
    target.file = dir / "Keys-1.midi.jsonl";
    detail::Recorder recorder({target}, 48000, 100, {1000, 1256, true});
    REQUIRE(recorder.open());
    auto note = [](std::uint32_t frame, std::uint8_t status, std::uint8_t pitch) {
        MidiInputEvent e;
        e.frame = frame;
        e.size = 3;
        e.bytes[0] = status;
        e.bytes[1] = pitch;
        e.bytes[2] = status == 0x90 ? 100 : 0;
        return e;
    };
    // Two loop passes over [1000, 1256): a note in each, one held over the
    // wrap; with routed input, a Note Out voice too.
    const MidiInputEvent first[] = {note(10, 0x90, 60), note(200, 0x80, 60), note(250, 0x90, 64)};
    const MidiInputEvent second[] = {note(5, 0x80, 64), note(30, 0x90, 67)};
    detail::RoutedMidiEvent voice;
    voice.frame = 20;
    voice.bytes[0] = 0x90;
    voice.bytes[1] = 72;
    voice.bytes[2] = 90;
    voice.route = route;
    voice.voice = 3;
    recorder.capture(nullptr, 0, 256, 1000);
    recorder.captureMidi(first, 0, 256);
    if (routed) recorder.captureRoutedMidi(track, {&voice, 1}, 256);
    recorder.capture(nullptr, 0, 256, 1000);  // the loop wrapped
    recorder.captureMidi(second, 0, 256);
    const std::size_t events = 5 + (routed ? 1 : 0);
    const auto crashed = journalWith(target.file, events);
    REQUIRE(crashed);
    const RecordedTake recovered = detail::placeMidi(*crashed);
    const auto takes = recorder.finish();
    REQUIRE(takes.size() == 1);
    const RecordedTake& stopped = takes.front();
    CHECK(stopped.file == target.file);
    CHECK(stopped.warnings.empty());
    CHECK(stopped.segments.size() == 2);  // two passes
    sameTake(recovered, stopped);
    // The journal stays (the app deletes it once a save holds the take), and
    // reads back as the whole take.
    auto after = requireValue(detail::readMidiJournal(target.file, dir));
    sameTake(detail::placeMidi(after), stopped);
    fs::remove_all(dir);
}

TEST_CASE("what followed another machine is placed alike by a stop, its journals and its sidecar") {
    ProcessTempDir root{"supple-journal-anchors-"};
    const model::Id track{model::Kind::Track, 1};
    RecordTarget audio{track, {0}, root.path / "take.wav", {}};
    RecordTarget midi;
    midi.track = track;
    midi.midi = RecordTarget::Midi{1, 0, 0, false, 0};
    midi.file = root.path / "take.midi.jsonl";
    constexpr std::int64_t kLatency = 100, kSeek = 96000;
    // Faster than the song's own speed for a second, slower for another, then elsewhere.
    const auto song = [](std::int64_t frame) {
        const auto f = double(frame);
        return frame >= kSeek   ? 400000 + (f - kSeek) * 0.99
               : frame >= 48000 ? 49200 + (f - 48000) * 0.99
                                : f * 1.025;
    };
    detail::Recorder recorder({audio, midi}, 48000, kLatency);
    REQUIRE(recorder.open());
    const std::array<float, 480> samples{};
    const float* in[]{samples.data()};
    std::vector<double> played;
    for (std::int64_t at = 0; at < 120000; at += 480) {
        const double speed = at < 48000 ? 1.025 : 0.99;
        recorder.capture(in, 1, 480, detail::SongSpan{song(at), song(at) + 480 * speed, true});
        if (at % 9600 == 4800) {
            const MidiInputEvent note{7, 0, 3, {0x90, 60, 100}};
            recorder.captureMidi({&note, 1}, 0, 480);
            played.push_back(song(at + 7 - kLatency));
        }
    }
    const auto crashed = journalWith(midi.file, played.size());
    REQUIRE(crashed);
    RecordingErrorTestAccess::passes(recorder);
    const auto prefix = requireValue(detail::readAudioJournal(audio.file, root.path));
    const auto takes = recorder.finish();
    REQUIRE(takes.size() == 2);
    const RecordedTake& notes = takes[0];
    const RecordedTake& sound = takes[1];
    sameTake(detail::placeMidi(*crashed), notes);
    REQUIRE(notes.midi.size() == played.size());
    for (std::size_t i = 0; i < played.size(); ++i)
        CHECK(std::abs(double(notes.midi[i].timeline) - played[i]) <= 13);  // 0.25 ms and a half
    // One run up to the seek, though the song never went one frame per frame, and three anchors
    // in it: its two speeds are straight. The run after the seek starts at one of its own.
    CHECK(sound.segments.size() == 2);
    CHECK(sound.anchors.size() == 4);
    const auto same = [&](const detail::RecordingInfo& info) {
        CHECK(info.anchors == sound.anchors);
        CHECK(info.frames == sound.frames);
        REQUIRE(info.segments.size() == sound.segments.size());
        CHECK(info.segments[1].fileFrame == sound.segments[1].fileFrame);
        CHECK(info.segments[1].timeline == sound.segments[1].timeline);
    };
    same(prefix);
    same(requireValue(detail::readAudioJournal(audio.file, root.path)));
    same(requireValue(detail::readSidecar(audio.file, root.path)));
    // What recovery or the hash job writes over it says the same.
    REQUIRE(detail::writeSidecar(audio.file, detail::recordingInfo(sound)));
    same(requireValue(detail::readSidecar(audio.file, root.path)));

    // A damaged anchor ends what a journal can be believed about, and a sidecar altogether.
    const auto text = requireValue(readTextFile(midi.file));
    REQUIRE(writeFileAtomic(midi.file, text + "{\"at\":[5,5]}\n{\"captured\":900000}\n"));
    bool torn = false;
    sameTake(detail::placeMidi(requireValue(detail::readMidiJournal(midi.file, root.path, &torn))),
             notes);
    CHECK(torn);
    auto backwards = detail::recordingInfo(sound);
    std::swap(backwards.anchors[0], backwards.anchors[1]);
    REQUIRE(detail::writeSidecar(audio.file, backwards));
    CHECK(requireError(detail::readSidecar(audio.file, root.path)).path == "/anchors/1");
}

TEST_CASE("a MIDI journal's torn or damaged tail is left out") {
    const fs::path dir = fs::temp_directory_path() /
                         ("supple-midi-journal-torn-" + std::to_string(test::processId()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    const std::string header =
        R"({"device":true,"latency":0,"loop":[0,0],"routed":false,"sample_rate":48000,)"
        R"("schema":"supple.midi-recording/1.0","shift":0,"start_sample":48000,"track":"tr_1"})"
        "\n";
    const fs::path file = dir / "Keys-1.midi.jsonl";
    bool torn = false;
    SUBCASE("a torn last line") {
        REQUIRE(writeFileAtomic(file, header + "[0,144,60,100]\n{\"captured\":256}\n[300,128,6"));
        auto c = requireValue(detail::readMidiJournal(file, dir, &torn));
        CHECK(torn);
        CHECK(c.events.size() == 1);
        CHECK(c.captured == 256);
    }
    SUBCASE("a damaged line: nothing after it is trusted") {
        REQUIRE(writeFileAtomic(file, header + "[0,144,60,100]\n[0,999,1,1]\n[10,128,60,0]\n"));
        auto c = requireValue(detail::readMidiJournal(file, dir, &torn));
        CHECK(torn);
        CHECK(c.events.size() == 1);
    }
    SUBCASE("no header") {
        REQUIRE(writeFileAtomic(file, "[0,144,60,100]\n"));
        auto c = requireError(detail::readMidiJournal(file, dir, &torn));
        CHECK(c.code == "record.journal");
    }
    fs::remove_all(dir);
}

TEST_CASE("a MIDI journal holds only what its writer writes: channel messages and bounded clocks") {
    // A data byte over 127 must not reach the project (it would save, then
    // not reopen), nor header clocks reach placement's arithmetic unbounded
    // (signed overflow).
    const fs::path dir = fs::temp_directory_path() /
                         ("supple-midi-journal-bounds-" + std::to_string(test::processId()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path file = dir / "Keys-1.midi.jsonl";
    const std::string huge = std::to_string(std::int64_t(1) << 62);
    auto header = [](std::string_view fields) {
        return std::string(R"({"schema":"supple.midi-recording/1.0","track":"tr_1",)") +
               std::string(fields) + "}\n";
    };
    const std::string device = header(
        R"("sample_rate":48000,"start_sample":48000,"latency":0,"device":true,"routed":false,)"
        R"("shift":0,"loop":[0,0])");
    const std::string routed = header(
        R"("sample_rate":48000,"start_sample":48000,"latency":0,"device":false,"routed":true,)"
        R"("shift":0,"loop":[0,0])");
    const std::string route = model::Id{model::Kind::Route, 1}.str();
    SUBCASE("a damaged event, run or count ends what is trusted") {
        struct Case {
            const std::string* head;
            std::string line;
        };
        const Case cases[] = {
            {&device, "[10,144,255,100]"},           // data byte over 127
            {&device, "[10,144,60,128]"},            // velocity over 127
            {&device, "[10,112,60,0]"},              // a data byte where the status goes
            {&device, "[10,248,0,0]"},               // system real-time: never captured
            {&device, "[10,240,0,0]"},               // system exclusive: never captured
            {&device, "[" + huge + ",144,60,100]"},  // beyond any timeline
            {&device, "{\"run\":[" + huge + ",0]}"},
            {&device, "{\"run\":[0," + huge + "]}"},
            {&device, "{\"captured\":" + huge + "}"},
            {&device, "[10,144,60,100,\"" + route + "\",1]"},  // a routed event, unrouted take
            {&routed, "[10,144,60,100]"},                      // a device event, no device
            {&routed, "[10,144,60,100,\"" + route + "\",-1]"},
            {&routed, "[10,144,60,100,\"" + route + "\",2147483648]"},
        };
        for (const Case& c : cases) {
            INFO(c.line);
            const std::string good =
                c.head == &device ? "[0,144,60,100]\n" : "[0,144,60,100,\"" + route + "\",1]\n";
            REQUIRE(writeFileAtomic(file, *c.head + good + c.line + "\n[20,128,60,0]\n"));
            bool torn = false;
            auto read = requireValue(detail::readMidiJournal(file, dir, &torn));
            CHECK(torn);
            CHECK(read.events.size() == 1);
            CHECK(read.captured == 0);
        }
    }
    SUBCASE("a damaged header is not a journal") {
        const std::string headers[] = {
            header(R"("sample_rate":48000,"start_sample":0,"latency":9223372036854775807,)"
                   R"("device":true,"routed":true,"shift":-9223372036854775808,"loop":[0,0])"),
            header(R"("sample_rate":48000,"start_sample":0,"latency":-1,"device":true,)"
                   R"("routed":false,"shift":0,"loop":[0,0])"),
            header(R"("sample_rate":48000,"start_sample":)" + huge +
                   R"(,"latency":0,"device":true,"routed":false,"shift":0,"loop":[0,0])"),
            header(R"("sample_rate":48000,"start_sample":0,"latency":0,"device":false,)"
                   R"("routed":true,"shift":)" +
                   huge + R"(,"loop":[0,0])"),
            header(R"("sample_rate":48000,"start_sample":0,"latency":0,"device":true,)"
                   R"("routed":false,"shift":0,"loop":[0,)" +
                   huge + "]"),
            header(R"("sample_rate":48000,"start_sample":0,"latency":0,"device":true,)"
                   R"("routed":false,"shift":0,"loop":[-5,10])"),
            header(R"("sample_rate":48000,"start_sample":0,"latency":0,"device":false,)"
                   R"("routed":false,"shift":0,"loop":[0,0])"),  // records nothing
        };
        for (const std::string& h : headers) {
            INFO(h);
            REQUIRE(writeFileAtomic(file, h + "[0,144,60,100]\n{\"captured\":1}\n"));
            auto read = requireError(detail::readMidiJournal(file, dir));
            CHECK(read.code == "record.journal");
        }
    }
    fs::remove_all(dir);
}

TEST_CASE("a MIDI take a crash interrupted comes back from its journal, and goes once saved") {
    // A MIDI take had no crash-recovery file; now its journal is offered by
    // project.recoverable and placed by project.recover as stop would have
    // committed it. Once a saved file holds the take, it goes.
    ProcessTempDir root{"supple-midi-crash-"};
    auto created = createApp({.workdir = root.path});
    auto& app = *created;
    EngineRegistry registry;
    cmd::Dispatcher dispatcher(registry, app);
    auto call = [&](std::string_view name, std::string_view args) {
        return requireValue(dispatcher.execute(
            {std::string(name), *json::parse(args), {cmd::Origin::Type::Test, "crash", ""}}));
    };
    call("track.add", R"({"name":"Keys"})");
    call("track.set", R"({"track":"tr_1","armed":true,"record_midi":"*"})");
    REQUIRE(app.save(root.path / "song" / "song.json"));  // what the crash leaves on disk
    DummyBackend backend(
        {.mode = DummyBackend::Mode::Manual,
         .midiPorts = {"Test keyboard"},
         .midi = [](std::vector<MidiInputEvent>& out, std::uint32_t n, std::int64_t frame) {
             for (std::int64_t f = frame; f < frame + n; ++f) {
                 if (f != 256 && f != 768) continue;
                 MidiInputEvent event;
                 event.frame = static_cast<std::uint32_t>(f - frame);
                 event.size = 3;
                 event.bytes[0] = f == 256 ? 0x90 : 0x80;
                 event.bytes[1] = 60;
                 event.bytes[2] = f == 256 ? 100 : 0;
                 out.push_back(event);
             }
         }});
    REQUIRE(app.startEngine(backend, {.sampleRate = 48000, .blockSize = 256, .midiInputs = true},
                            {.anticipative = false, .workers = 0}));
    call("transport.record", "{}");
    backend.run(4);
    const fs::path journal = app.recordDir() / "Keys-1.midi.jsonl";
    // As a crash would find it: written while recording, never finished.
    REQUIRE(journalWith(journal, 2));
    const std::string crashed = *readTextFile(journal);
    CHECK(app.recoverable().empty());  // recording now: not a leftover
    call("transport.stop", "{}");
    REQUIRE(app.head().midi.size() == 1);
    const auto stopped = app.head().midi.begin()->value->sequence;
    REQUIRE(stopped.notes.size() == 1);
    CHECK(fs::exists(journal));        // kept until a saved file holds the take
    CHECK(app.recoverable().empty());  // and not offered: the project has it

    SUBCASE("a crash before the save: offered and put back as stop committed it") {
        app.stopEngine();
        REQUIRE(app.open(root.path / "song" / "song.json"));  // as the next run opens it
        REQUIRE(writeFileAtomic(journal, crashed));
        auto listed = call("project.recoverable", "{}");
        REQUIRE(listed["recordings"].size() == 1);
        const json::Value& row = listed["recordings"].at(0);
        CHECK(row.find("file")->asString() == "rec/Keys-1.midi.jsonl");
        CHECK(row.find("midi_events")->asInt() == 2);
        CHECK(row.find("track")->asString() == "tr_1");
        auto recovered = call("project.recover", "{}");
        REQUIRE(recovered["recovered"].size() == 1);
        REQUIRE(app.head().midi.size() == 1);
        const auto& back = app.head().midi.begin()->value->sequence;
        REQUIRE(back.notes.size() == 1);
        CHECK(back.notes[0].pitch == stopped.notes[0].pitch);
        CHECK(back.notes[0].start == stopped.notes[0].start);
        CHECK(back.notes[0].length == stopped.notes[0].length);
        CHECK(app.recoverable().empty());
        REQUIRE(app.save(root.path / "song" / "song.json"));
        CHECK_FALSE(fs::exists(journal));
    }
    SUBCASE("saved: the journal goes") {
        REQUIRE(app.save(root.path / "song" / "song.json"));
        CHECK_FALSE(fs::exists(journal));
        app.stopEngine();
        REQUIRE(app.open(root.path / "song" / "song.json"));
        CHECK(app.recoverable().empty());
        CHECK(app.head().midi.size() == 1);
    }
    SUBCASE("not saved: the journal stays, offered on the next open") {
        app.stopEngine();
        REQUIRE(app.open(root.path / "song" / "song.json"));
        CHECK(fs::exists(journal));
        CHECK(app.recoverable().size() == 1);
    }
}

TEST_CASE("a recording keeps its project's folder: no save as into another while it runs") {
    // A save as during a recording would copy the journal's (and a WAV's)
    // first part to the new folder while the recorder goes on writing the old
    // one. As an untitled project's first save, it waits until the recording
    // stops.
    const fs::path dir =
        fs::temp_directory_path() / ("supple-midi-save-as-" + std::to_string(test::processId()));
    fs::remove_all(dir);
    {
        auto created = createApp({.workdir = dir});
        auto& app = *created;
        EngineRegistry registry;
        cmd::Dispatcher dispatcher(registry, app);
        auto call = [&](std::string_view name, std::string_view args) {
            return dispatcher.execute(
                {std::string(name), *json::parse(args), {cmd::Origin::Type::Test, "save-as", ""}});
        };
        REQUIRE(call("track.add", R"({"name":"Keys"})"));
        REQUIRE(call("track.set", R"({"track":"tr_1","armed":true,"record_midi":"*"})"));
        const fs::path first = dir / "first/song.json", second = dir / "second/song.json";
        REQUIRE(app.save(first));
        DummyBackend backend(
            {.mode = DummyBackend::Mode::Manual,
             .midiPorts = {"Keys"},
             .midi = [](std::vector<MidiInputEvent>& out, std::uint32_t n, std::int64_t frame) {
                 for (std::int64_t f = frame; f < frame + n; ++f) {
                     if (f != 0 && f != 256 && f != 1024 && f != 1280) continue;
                     MidiInputEvent e;
                     e.frame = static_cast<std::uint32_t>(f - frame);
                     e.size = 3;
                     e.bytes[0] = f == 0 || f == 1024 ? 0x90 : 0x80;
                     e.bytes[1] = f < 1024 ? 60 : 64;
                     e.bytes[2] = f == 0 || f == 1024 ? 100 : 0;
                     out.push_back(e);
                 }
             }});
        REQUIRE(app.startEngine(backend,
                                {.sampleRate = 48000, .blockSize = 256, .midiInputs = true},
                                {.anticipative = false, .workers = 0}));
        REQUIRE(call("transport.record", "{}"));
        backend.run(4);
        const fs::path journal = app.recordDir() / "Keys-1.midi.jsonl";
        REQUIRE(journalWith(journal, 2));
        auto refused =
            requireError(call("project.save", R"({"path":")" + second.generic_string() + R"("})"));
        CHECK(refused.code == "project.recording");
        CHECK_FALSE(refused.hint.empty());
        CHECK_FALSE(fs::exists(dir / "second"));
        CHECK(app.projectPath() == first);
        REQUIRE(app.save(first));  // in place: the recording's folder stays the project's
        backend.run(4);
        REQUIRE(call("transport.stop", "{}"));
        app.stopEngine();
        REQUIRE(app.head().midi.size() == 1);
        CHECK(app.head().midi.begin()->value->sequence.notes.size() == 2);
        REQUIRE(app.save(second));  // stopped: the save as copies the whole journal
        CHECK_FALSE(fs::exists(dir / "second/media/rec/Keys-1.midi.jsonl"));
        CHECK(fs::exists(journal));  // the first file does not hold the take
        REQUIRE(app.open(second));
        CHECK(app.head().midi.size() == 1);
        CHECK(app.recoverable().empty());
        REQUIRE(app.open(first));
        CHECK(app.head().midi.empty());
        CHECK(app.recoverable().size() == 1);
    }
    fs::remove_all(dir);
}

TEST_CASE("a journal this recording did not create is never the take's, nor deleted at save") {
    // A dangling link at the journal's name is refused by the exclusive
    // creation; the take must not name it as its journal, or the next save
    // would delete the link.
    const fs::path dir = fs::temp_directory_path() /
                         ("supple-midi-journal-owner-" + std::to_string(test::processId()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    SUBCASE("the recorder: a refused journal is not the take's file") {
        RecordTarget target;
        target.track = {model::Kind::Track, 1};
        target.midi = RecordTarget::Midi{1, 0, 0, false, 0};
        target.file = dir / "Keys-1.midi.jsonl";
        REQUIRE(writeFileAtomic(target.file, "someone else's"));
        detail::Recorder recorder({target}, 48000, 0);
        REQUIRE(recorder.open());
        MidiInputEvent on;
        on.size = 3;
        on.bytes[0] = 0x90;
        on.bytes[1] = 60;
        on.bytes[2] = 100;
        recorder.capture(nullptr, 0, 256, 0);
        recorder.captureMidi({&on, 1}, 0, 256);
        const auto takes = recorder.finish();
        REQUIRE(takes.size() == 1);
        CHECK(takes.front().file.empty());
        CHECK(std::any_of(takes.front().warnings.begin(), takes.front().warnings.end(),
                          [](const auto& w) { return w.code == "record.journal"; }));
        CHECK(*readTextFile(target.file) == "someone else's");
    }
    SUBCASE("the app: a dangling link at a journal's name survives recording and saving") {
        auto created = createApp({.workdir = dir});
        auto& app = *created;
        EngineRegistry registry;
        cmd::Dispatcher dispatcher(registry, app);
        auto call = [&](std::string_view name, std::string_view args) {
            auto result = dispatcher.execute(
                {std::string(name), *json::parse(args), {cmd::Origin::Type::Test, "owner", ""}});
            REQUIRE(result);
        };
        call("track.add", R"({"name":"Keys"})");
        call("track.set", R"({"track":"tr_1","armed":true,"record_midi":"*"})");
        const fs::path saved = dir / "song/song.json";
        REQUIRE(app.save(saved));
        fs::create_directories(app.recordDir());
        const fs::path link = app.recordDir() / "Keys-1.midi.jsonl";
        fs::create_symlink(dir / "absent-target", link);
        DummyBackend backend(
            {.mode = DummyBackend::Mode::Manual,
             .midiPorts = {"Keys"},
             .midi = [](std::vector<MidiInputEvent>& out, std::uint32_t n, std::int64_t frame) {
                 for (std::int64_t f = frame; f < frame + n; ++f) {
                     if (f != 0 && f != 256) continue;
                     MidiInputEvent e;
                     e.frame = static_cast<std::uint32_t>(f - frame);
                     e.size = 3;
                     e.bytes[0] = f == 0 ? 0x90 : 0x80;
                     e.bytes[1] = 60;
                     e.bytes[2] = f == 0 ? 100 : 0;
                     out.push_back(e);
                 }
             }});
        REQUIRE(app.startEngine(backend,
                                {.sampleRate = 48000, .blockSize = 256, .midiInputs = true},
                                {.anticipative = false, .workers = 0}));
        call("transport.record", "{}");
        backend.run(4);
        call("transport.stop", "{}");
        app.stopEngine();
        REQUIRE(app.head().midi.size() == 1);
        CHECK(fs::is_symlink(fs::symlink_status(link)));
        // The link takes the name: the take's journal is the next one.
        CHECK(fs::is_regular_file(fs::symlink_status(app.recordDir() / "Keys-2.midi.jsonl")));
        REQUIRE(app.save(saved));
        CHECK_FALSE(fs::exists(app.recordDir() / "Keys-2.midi.jsonl"));
        CHECK(fs::is_symlink(fs::symlink_status(link)));
        CHECK_FALSE(fs::exists(dir / "absent-target"));
        CHECK(app.recoverable().empty());  // the take's own journal went at the save
    }
    fs::remove_all(dir);
}

TEST_CASE("a MIDI take whose journal could not be created is written when it ends") {
    ProcessTempDir dir{"supple-midi-journal-late-", true};
    RecordTarget target;
    target.track = {model::Kind::Track, 1};
    target.midi = RecordTarget::Midi{1, 0, 0, false, 0};
    target.file = dir.path / "Keys-1.midi.jsonl";
    REQUIRE(writeFileAtomic(target.file, "in the way"));
    detail::Recorder recorder({target}, 48000, 32);
    REQUIRE(recorder.open());
    for (int block = 0; block < 2; ++block) {
        MidiInputEvent e{.size = 3, .bytes = {std::uint8_t(block ? 0x80 : 0x90), 60, 100}};
        recorder.capture(nullptr, 0, 256, 1000 + 256 * block);
        recorder.captureMidi({&e, 1}, 0, 256);
        RecordingErrorTestAccess::passes(recorder);
    }
    REQUIRE(fs::remove(target.file));
    const auto takes = recorder.finish();
    REQUIRE(takes.size() == 1);
    CHECK(takes[0].file == target.file);
    CHECK(takes[0].warnings.empty());
    REQUIRE(takes[0].midi.size() == 2);
    sameTake(detail::placeMidi(requireValue(detail::readMidiJournal(target.file, dir.path))),
             takes[0]);
}

TEST_CASE("audio crash recovery trusts journal runs and progress instead of flattening the WAV") {
    const fs::path root =
        fs::temp_directory_path() / ("supple-audio-placement-" + std::to_string(test::processId()));
    fs::remove_all(root);
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};
    auto created = createApp({.workdir = root});
    auto& app = *created;
    EngineRegistry registry;
    cmd::Dispatcher dispatcher(registry, app);
    REQUIRE(dispatcher.execute({"track.add",
                                *json::parse(R"({"name":"Audio"})"),
                                {cmd::Origin::Type::Test, "audio", ""}}));
    REQUIRE(app.save(root / "song.json"));
    const auto before = requireValue(readTextFile(root / "song.json"));
    const fs::path wav = app.recordDir() / "take.wav";
    fs::create_directories(wav.parent_path());
    audio::WavStreamWriter writer;
    REQUIRE(writer.open(wav, 48000, 1));
    std::array<float, 320> samples{};
    REQUIRE(writer.append(samples.data(), samples.size()));
    REQUIRE(writer.close());
    REQUIRE(detail::writeSidecar(wav, {model::Id{model::Kind::Track, 1}, 1000, 48000, {}, 0, 0}));
    fs::path journal = wav;
    journal.replace_extension(".audio.jsonl");
    REQUIRE(writeFileAtomic(journal,
                            "{\"schema\":\"supple.audio-recording/"
                            "1.0\",\"track\":\"tr_1\",\"sample_rate\":48000,\"start_sample\":1000,"
                            "\"latency\":0,\"channels\":1,\"loop\":[1000,1064]}\n"
                            "{\"run\":[64,1000]}\n{\"run\":[128,1000]}\n{\"run\":[192,1000]}\n"
                            "{\"captured\":256,\"frames\":256}\n{\"captured\":320,\"frames\":"));
    auto list = app.recoverable();
    REQUIRE(list.size() == 1);
    CHECK(list[0].seconds == doctest::Approx(256. / 48000));
    REQUIRE(app.transport().setPunch(
        {true, 100000. / 48000, 100100. / 48000}));  // legacy metadata has no punch
    auto recovered = requireValue(app.recover({}, std::nullopt));
    REQUIRE(recovered.size() == 1);
    CHECK(recovered.front().takes.size() == 4);
    CHECK(audio::inspectWavStream(wav)->fileFrames == 320);
    REQUIRE(app.save(root / "song.json"));
    CHECK_FALSE(fs::exists(journal));
    // A project saved before the take can still recover it after retirement.
    REQUIRE(writeFileAtomic(root / "before.json", before));
    auto reopened = requireValue(EngineApp::create({.workdir = root}));
    REQUIRE(reopened->open(root / "before.json"));
    list = reopened->recoverable();
    REQUIRE(list.size() == 1);
    CHECK(list[0].seconds == doctest::Approx(256. / 48000));
    auto again = requireValue(reopened->recover({}, std::nullopt));
    REQUIRE(again.size() == 1);
    CHECK(again.front().takes.size() == 4);
}

TEST_CASE_FIXTURE(AppRig, "a recording whose first audio write failed comes back by its sidecar") {
    run("track.add", R"({"name":"Vocal"})");
    REQUIRE(app->save(root.path / "song.json"));
    const fs::path wav = app->recordDir() / "Vocal-1.wav";
    {
        // The disk is full after 26 frames and a half, before anything is journaled.
        audio::WavStreamWriterTestAccess::Fault full{.bytes = 106};
        detail::Recorder recorder({{model::Id{model::Kind::Track, 1}, {0}, wav, {}}}, 48000, 0);
        REQUIRE(recorder.open());
        RecordingErrorTestAccess::failNextAudioWrite(recorder, full);
        std::array<float, 64> samples;
        samples.fill(.25f);
        const float* input[]{samples.data()};
        recorder.capture(input, 1, 64, 4800);
        const auto takes = recorder.finish();
        REQUIRE(takes.size() == 1);
        REQUIRE(takes[0].frames == 26);
    }
    REQUIRE(fs::file_size(detail::audioJournalPath(wav)) == 0);
    SUBCASE("the recording ended: its frames are in the sidecar") {
        REQUIRE(app->recoverable().size() == 1);
        const auto recovered = requireValue(app->recover({}, std::nullopt));
        REQUIRE(recovered.size() == 1);
        CHECK(recovered[0].seconds == doctest::Approx(26. / 48000));
        const model::Session s = app->head();
        REQUIRE(s.items.size() == 1);
        CHECK(s.items.begin()->value->position == doctest::Approx(0.2));  // beats: 0.1 s
    }
    SUBCASE("it did not end: nothing says how many frames to trust") {
        auto side = requireValue(detail::readSidecar(wav));
        side.frames.reset();
        REQUIRE(detail::writeSidecar(wav, side));
        std::vector<RecordingWarning> warnings;
        CHECK(app->recoverable(&warnings).empty());
        REQUIRE(warnings.size() == 1);
        CHECK(warnings[0].code == "record.journal");
    }
    SUBCASE("a journal that has a header is believed, whatever the sidecar says") {
        REQUIRE(writeFileAtomic(detail::audioJournalPath(wav), "damaged\n"));
        std::vector<RecordingWarning> warnings;
        CHECK(app->recoverable(&warnings).empty());
        REQUIRE(warnings.size() == 1);
        CHECK(warnings[0].code == "record.journal");
    }
}

TEST_CASE("audio recording publishes an append-only placement journal on its writer") {
    const fs::path root =
        fs::temp_directory_path() / ("supple-audio-journal-" + std::to_string(test::processId()));
    fs::remove_all(root);
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};
    RecordTarget target{model::Id{model::Kind::Track, 1}, {0}, root / "take.wav", {}};
    detail::Recorder recorder({target}, 48000, 8, {1000, 1064, true});
    REQUIRE(recorder.open());
    std::array<float, 64> samples{};
    const float* in[]{samples.data()};
    for (int i = 0; i != 4; ++i) {
        recorder.capture(in, 1, 64, 1000);
        RecordingErrorTestAccess::passes(recorder);
    }
    const auto takes = recorder.finish();
    REQUIRE(takes.size() == 1);
    const auto journal = root / "take.audio.jsonl";
    auto text = requireValue(readTextFile(journal));
    CHECK(text.find("supple.audio-recording/1.2") != std::string::npos);
    CHECK(text.find(R"({"run":[64,1000],"loop":[1000,1064]})") != std::string::npos);
    CHECK(text.find("\"frames\":256") != std::string::npos);
}

TEST_CASE("audio journal placement matches stop for loops seeks and rendered clocks") {
    const fs::path root = fs::temp_directory_path() /
                          ("supple-audio-journal-clocks-" + std::to_string(test::processId()));
    fs::remove_all(root);
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};
    const bool looping = GENERATE(false, true);
    const int mode = GENERATE(0, 1, 2, 3);
    CAPTURE(looping);
    CAPTURE(mode);
    RecordTarget target{model::Id{model::Kind::Track, 1}, {0}, root / "take.wav", {}};
    target.output = mode == 2;
    target.rackInput = mode == 3;
    target.outputShift = mode == 2 ? -8 : 24;
    detail::Recorder recorder({target}, 48000, 8,
                              looping ? LoopRange{1000, 1064, true} : LoopRange{});
    REQUIRE(recorder.open());
    std::array<float, 64> samples{};
    const float* input[]{samples.data()};
    detail::ProcessedInput processed{target.track, {samples.data(), samples.data()}, 16};
    for (int i = 0; i != 6; ++i) {
        // Two passes of [1000, 1064), then two of [1064, 1128); or a seek.
        if (looping && i == 2) recorder.setLoop({1064, 1128, true});
        const auto pos = looping ? (i < 2 ? 1000 : 1064) : (i < 2 ? 1000 + 64 * i : 2000 + 64 * i);
        recorder.capture(
            input, 1, 64, pos,
            mode ? std::span(&processed, 1) : std::span<const detail::ProcessedInput>{});
        RecordingErrorTestAccess::passes(recorder);
    }
    const auto prefix = requireValue(detail::readAudioJournal(target.file, root));
    REQUIRE(prefix.frames);
    CHECK(*prefix.frames > 0);
    const auto takes = recorder.finish();
    REQUIRE(takes.size() == 1);
    auto after = requireValue(detail::readAudioJournal(target.file, root));
    CHECK(*after.frames == takes[0].frames);
    CHECK(after.startSample == takes[0].startSample);
    CHECK(after.loopStart == takes[0].loop.start);
    CHECK(after.loopEnd == takes[0].loop.end);
    CHECK(takes[0].journal == detail::audioJournalPath(target.file));
    const auto side = requireValue(detail::readSidecar(target.file, root));
    CHECK(side.frames == after.frames);
    for (const auto& kept : {after.segments, side.segments}) {
        REQUIRE(kept.size() == takes[0].segments.size());
        for (std::size_t i = 0; i < kept.size(); ++i) {
            CHECK(kept[i].fileFrame == takes[0].segments[i].fileFrame);
            CHECK(kept[i].timeline == takes[0].segments[i].timeline);
            REQUIRE(kept[i].loop);
            CHECK(kept[i].loop == takes[0].segments[i].loop);
        }
    }
    std::vector<RecordedLoop> loops;
    for (const auto& run : takes[0].segments) loops.push_back(*run.loop);
    const RecordedLoop none, first{1000, 1064}, second{1064, 1128};
    if (looping)  // the pass on which the loop moved went on into the next one
        CHECK(loops == std::vector{none, first, second, second, second});
    else
        CHECK(loops == std::vector{none, none});
}

TEST_CASE("recordings from before the runs named their loops still read, as passes of their one") {
    const fs::path root =
        fs::temp_directory_path() / ("supple-old-runs-" + std::to_string(test::processId()));
    fs::remove_all(root);
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};
    fs::create_directories(root);
    // Two passes of [1000, 1064), then one from where the loop was moved to: only the first two
    // can be told apart from a seek.
    const RecordedLoop none, loop{1000, 1064};
    const std::vector<RecordedLoop> want{none, loop, none};
    const auto loopsOf = [](const std::vector<RecordedSegment>& runs) {
        std::vector<RecordedLoop> out;
        for (const auto& run : runs) out.push_back(run.loop.value_or(RecordedLoop{-1, -1}));
        return out;
    };
    const std::string runs = "{\"run\":[64,1000]}\n{\"run\":[128,2000]}\n";
    const std::string punch = R"("punch":{"enabled":false,"start":0,"end":0},)";
    for (const std::string version : {"1.0", "1.1"}) {
        CAPTURE(version);
        const std::string common =
            version + "\"," + (version == "1.1" ? punch : "") +
            R"("track":"tr_1","sample_rate":48000,"start_sample":1000,"latency":0,"loop":[1000,1064],)";
        const auto wav = root / "take.wav";
        REQUIRE(writeFileAtomic(detail::audioJournalPath(wav),
                                R"({"schema":"supple.audio-recording/)" + common +
                                    "\"channels\":1}\n" + runs +
                                    "{\"captured\":256,\"frames\":256}\n"));
        const auto audio = requireValue(detail::readAudioJournal(wav, root));
        CHECK(loopsOf(audio.segments) == want);
        CHECK(audio.loopStart == 1000);
        const auto midi = root / "take.midi.jsonl";
        REQUIRE(writeFileAtomic(midi, R"({"schema":"supple.midi-recording/)" + common +
                                          R"("device":true,"routed":false,"shift":0})"
                                          "\n" +
                                          runs + "{\"captured\":256}\n"));
        const auto placed = detail::placeMidi(requireValue(detail::readMidiJournal(midi, root)));
        CHECK(loopsOf(placed.segments) == want);
    }
    for (const std::string version : {"1.0", "1.1", "1.2"}) {
        CAPTURE(version);
        const auto wav = root / "side.wav";
        REQUIRE(writeFileAtomic(
            detail::sidecarPath(wav),
            R"({"schema":"supple.recording/)" + version + "\"," + (version == "1.2" ? punch : "") +
                R"("frames":192,"track":"tr_1","sample_rate":48000,"start_sample":1000,)"
                R"("segments":[[0,1000],[64,1000],[128,2000]],"loop":[1000,1064]})"));
        CHECK(loopsOf(requireValue(detail::readSidecar(wav, root)).segments) == want);
    }
    // A run that names no loop, or half of one, isn't what this version writes.
    detail::RecordingInfo info{model::Id{model::Kind::Track, 1}, 0, 48000,
                               {{0, 0, none}, {64, 0, loop}},    0, 0};
    REQUIRE(detail::writeSidecar(root / "side.wav", info));
    const auto text = requireValue(readTextFile(detail::sidecarPath(root / "side.wav")));
    CHECK(text.find("supple.recording/1.3") != std::string::npos);
    auto damaged = *json::parse(text);
    damaged["segments"] = *json::parse("[[0,0,0,0],[64,0,1064,1000]]");
    REQUIRE(writeFileAtomic(detail::sidecarPath(root / "side.wav"), json::writeCanonical(damaged)));
    CHECK(requireError(detail::readSidecar(root / "side.wav", root)).path == "/segments/1");
}

TEST_CASE("an audio journal creation failure wakes the model and isolates the failed target") {
    const fs::path root = fs::temp_directory_path() /
                          ("supple-audio-journal-error-" + std::to_string(test::processId()));
    fs::remove_all(root);
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};
    fs::create_directories(root);
    const auto bad = root / "failed.wav";
    const auto occupied = detail::audioJournalPath(bad);
    REQUIRE(writeFileAtomic(occupied, "another recording's metadata"));
    MainThreadWake wake;
    detail::Recorder recorder({{model::Id{model::Kind::Track, 1}, {0}, bad, {}},
                               {model::Id{model::Kind::Track, 2}, {0}, root / "healthy.wav", {}}},
                              48000, 0);
    recorder.setMainThreadWake(&wake);
    REQUIRE(recorder.open());
    const auto errors = recorder.takeErrors();
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].error.code == "record.journal");
    WaitItem ready{wake.waitable(), kWaitRead};
    REQUIRE(waitFor(std::span(&ready, 1), -1) == 1);
    CHECK(wake.drain());
    std::array<float, 64> samples{};
    const float* input[]{samples.data()};
    recorder.capture(input, 1, 64, 1000);
    RecordingErrorTestAccess::passes(recorder);
    const auto takes = recorder.finish();
    CHECK(takes[0].frames == 0);
    CHECK(takes[0].journal.empty());
    CHECK(takes[1].frames == 64);
    CHECK(takes[1].error.empty());
    CHECK(*readTextFile(occupied) == "another recording's metadata");
}

TEST_CASE("audio placement journals retire only owned durable save and autosave copies") {
    const int mode = GENERATE(0, 1, 2, 3);
    const bool anticipative = GENERATE(false, true);
    const fs::path root = fs::temp_directory_path() /
                          ("supple-audio-journal-save-" + std::to_string(test::processId()));
    fs::remove_all(root);
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    auto created =
        createApp({.workdir = root, .scratchDir = mode == 1 ? root / "scratch" : fs::path{}});
    auto& app = *created;
    app.setFixedClock(1'000'000);
    auto txn =
        requireValue(app.beginTransaction({cmd::Origin::Type::Test, "audio", ""}, "Audio target"));
    model::Track track;
    track.name = "Audio";
    track.parent = model::kMaster;
    track.record.armed = true;
    const auto id = app.txn().create(track);
    model::Route route;
    route.from.hwChannels = std::vector<int>{1};
    route.to.track = id;
    const auto input = app.txn().create(route);
    app.txn().modify<model::Track>(id, [&](auto& value) { value.record.input = input; });
    app.txn().modify<model::Track>(model::kMaster,
                                   [&](auto& value) { value.children.push_back(id); });
    REQUIRE(app.commitTransaction(txn));
    const auto first = root / "old" / "song.json";
    if (mode >= 2) REQUIRE(app.save(first));
    REQUIRE(app.startEngine(backend, {.sampleRate = 48000, .blockSize = 64, .inputs = 1},
                            {.anticipative = anticipative, .workers = anticipative ? 2 : 0}));
    REQUIRE(app.transport().record());
    if (anticipative)
        REQUIRE_MESSAGE(app.engine()->awaitRendered(192), "renderer watchdog aborted the test");
    backend.run(3);
    REQUIRE(app.transport().stop());
    app.stopEngine();
    const auto journal = app.recordDir() / "Audio-1.audio.jsonl";
    REQUIRE(fs::exists(journal));
    const auto side = requireValue(detail::readSidecar(app.recordDir() / "Audio-1.wav"));
    CHECK(side.frames == 192);
    if (mode == 3) {
        app.setFixedClock(1'060'000);
        tickAndAutosave(app);
        CHECK(fs::exists(app.autosaveDir() / "autosave-1.json"));
        CHECK_FALSE(fs::exists(journal));
    } else {
        const auto next = root / "new" / "song.json";
        REQUIRE(app.save(next));
        CHECK_FALSE(fs::exists(app.recordDir() / "Audio-1.audio.jsonl"));
        if (mode == 2)
            CHECK(fs::exists(journal));  // belongs to the older project
        else
            CHECK_FALSE(fs::exists(journal));
        REQUIRE(app.open(next));
        CHECK(app.head().media.size() == 1);
        CHECK(app.recoverable().empty());
        if (mode == 0) {
            REQUIRE(
                app.startEngine(backend, {.sampleRate = 48000, .blockSize = 64, .inputs = 1},
                                {.anticipative = anticipative, .workers = anticipative ? 2 : 0}));
            REQUIRE(app.transport().record());
            // Stopped before a block ran, the recording captured nothing, so the stop itself takes
            // its files away and the save has none to retire.
            const auto emptyJournal = app.recordDir() / "Audio-1.audio.jsonl";
            REQUIRE(fs::exists(emptyJournal));
            REQUIRE(app.transport().stop());
            app.stopEngine();
            CHECK_FALSE(fs::exists(emptyJournal));
            CHECK_FALSE(fs::exists(app.recordDir() / "Audio-1.wav"));
            REQUIRE(app.save(next));
            CHECK(app.recoverable().empty());
        }
        if (mode == 2) {
            REQUIRE(app.open(first));
            CHECK(app.head().media.empty());
            CHECK(app.recoverable().size() == 1);
        }
    }
}

TEST_CASE("audio journal validation bounds clocks and stops at a malformed progress record") {
    const fs::path root = fs::temp_directory_path() /
                          ("supple-audio-journal-bounds-" + std::to_string(test::processId()));
    fs::remove_all(root);
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};
    const auto wav = root / "take.wav";
    const auto journal = detail::audioJournalPath(wav);
    const std::string header =
        R"({"schema":"supple.audio-recording/1.0","track":"tr_1","sample_rate":48000,"start_sample":1000,"latency":8,"channels":2,"loop":[0,0]})"
        "\n";
    const std::string prefix = header + "{\"captured\":64,\"frames\":64}\n";
    for (const std::string bad :
         {"{\"captured\":128}\n", "{\"captured\":128,\"frames\":281474976710657}\n",
          "{\"captured\":32,\"frames\":128}\n", "[10,144,60,100]\n"}) {
        REQUIRE(writeFileAtomic(journal, prefix + bad + "{\"captured\":256,\"frames\":256}\n"));
        bool torn = false;
        const auto read = requireValue(detail::readAudioJournal(wav, root, &torn));
        CHECK(torn);
        CHECK(read.frames == 64);
    }
    auto invalid = header;
    invalid.replace(invalid.find("\"channels\":2"), 12, "\"channels\":0");
    REQUIRE(writeFileAtomic(journal, invalid));
    const auto read = requireError(detail::readAudioJournal(wav, root));
    CHECK(read.code == "record.journal");
    CHECK(read.path == "/0/channels");
}

TEST_CASE("recording recovery preserves the take punch instead of the current transport") {
    const bool anticipative = GENERATE(false, true);
    const int mode = GENERATE(0, 1, 2);  // live journal, stopped journal, retired sidecar
    const int recoveringPunch = GENERATE(0, 1, 2);
    const auto root =
        fs::temp_directory_path() / ("supple-recover-punch-" + std::to_string(test::processId()));
    fs::remove_all(root);
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};
    const bool failedFinalSidecar = mode == 2 && !anticipative && recoveringPunch == 0;
    std::atomic<bool> failSidecar{false};
    struct ResetSyncHook {
        ~ResetSyncHook() { setFileSyncHookForTesting({}); }
    } resetSyncHook;
    setFileSyncHookForTesting([&](const fs::path& path) {
        return !(failSidecar.load() && path.filename().string().ends_with(".rec.json"));
    });
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    auto created = requireValue(EngineApp::create({.workdir = root}));
    auto& app = *created;
    auto txn =
        requireValue(app.beginTransaction({cmd::Origin::Type::Test, "punch", ""}, "Audio target"));
    model::Track track;
    track.name = "Audio";
    track.parent = model::kMaster;
    track.record.armed = true;
    const auto id = app.txn().create(track);
    model::Route route;
    route.from.hwChannels = std::vector<int>{1};
    route.to.track = id;
    const auto input = app.txn().create(route);
    app.txn().modify<model::Track>(id, [&](auto& v) { v.record.input = input; });
    app.txn().modify<model::Track>(model::kMaster, [&](auto& v) { v.children.push_back(id); });
    REQUIRE(app.commitTransaction(txn));
    const auto before = root / "before.json";
    REQUIRE(app.save(before));
    REQUIRE(app.transport().setPunch({true, 64. / 48000, 448. / 48000}));
    REQUIRE(app.startEngine(backend, {.sampleRate = 48000, .blockSize = 128, .inputs = 1},
                            {.anticipative = anticipative, .workers = anticipative ? 2 : 0}));
    REQUIRE(app.transport().record());
    const auto refusedPunch = app.transport().setPunch(
        {true, 0, static_cast<double>(detail::kRecordingClockLimit + 1) / 48000});
    REQUIRE_FALSE(refusedPunch);
    CHECK(refusedPunch.error().code == "record.punch");
    CHECK_FALSE(refusedPunch.error().hint.empty());
    CHECK(app.transport().punch().end ==
          448. / 48000);  // failed edits change neither model nor recorder
    if (!anticipative && mode == 0 && recoveringPunch == 0) {
        EngineRegistry registry;
        cmd::Dispatcher dispatcher(registry, app);
        auto refused = requireError(
            dispatcher.execute({"transport.punch",
                                *json::parse(R"({"start_seconds":0.001,"end_seconds":0.001001})"),
                                {cmd::Origin::Type::Test, "punch", ""}}));
        CHECK(refused.code == "record.punch");
        CHECK(refused.path == "/args/end_seconds");
        CHECK(app.transport().punch().end == 448. / 48000);
    }

    if (anticipative) REQUIRE_MESSAGE(app.engine()->awaitRendered(512), "renderer watchdog abort");
    backend.run(2);
    REQUIRE(app.transport().setPunch(
        {true, 128. / 48000, 384. / 48000}));  // supported commit-time punch edit
    backend.run(2);
    RecordingErrorTestAccess::passes(*app.engine());
    fs::path recoveryBase = before;
    if (mode == 0) {
        // Snapshot the flushed live prefix without finalization or a sidecar.
        recoveryBase = root / "crashed" / "before.json";
        REQUIRE(writeFileAtomic(recoveryBase, *readTextFile(before)));
        const auto rec = recoveryBase.parent_path() / "media" / "rec";
        fs::create_directories(rec);
        fs::copy_file(app.recordDir() / "Audio-1.wav", rec / "Audio-1.wav");
        fs::copy_file(app.recordDir() / "Audio-1.audio.jsonl", rec / "Audio-1.audio.jsonl");
    }
    failSidecar.store(failedFinalSidecar);
    REQUIRE(app.transport().stop());
    app.stopEngine();
    failSidecar.store(false);
    REQUIRE(app.head().items.size() == 1);
    const auto normal = model::itemSpan(app.head(), *app.head().items.begin()->value);
    CHECK(normal.startSec == doctest::Approx(128. / 48000));
    CHECK(normal.endSec == doctest::Approx(384. / 48000));
    if (mode == 2) {
        REQUIRE(app.save(root / "after.json"));
        CHECK(fs::exists(app.recordDir() / "Audio-1.audio.jsonl") == failedFinalSidecar);
    }
    created.reset();
    auto reopened = createApp({.workdir = root});
    auto& recover = *reopened;
    REQUIRE(recover.open(recoveryBase));
    if (recoveringPunch == 1)
        REQUIRE(recover.transport().setPunch({true, 192. / 48000, 256. / 48000}));
    if (recoveringPunch == 2)
        REQUIRE(recover.transport().setPunch({true, 1024. / 48000, 2048. / 48000}));
    REQUIRE(recover.recoverable().size() == 1);
    const auto result = recover.recover({}, std::nullopt);
    REQUIRE(result);
    REQUIRE(recover.head().items.size() == 1);
    const auto placed = model::itemSpan(recover.head(), *recover.head().items.begin()->value);
    CHECK(placed.startSec == normal.startSec);
    CHECK(placed.endSec == normal.endSec);
    REQUIRE(recover.save(root / "recovered.json"));
    REQUIRE(recover.open(root / "recovered.json"));
    const auto loaded = model::itemSpan(recover.head(), *recover.head().items.begin()->value);
    CHECK(loaded.startSec == normal.startSec);
    CHECK(loaded.endSec == normal.endSec);
}

TEST_CASE("mixed recovered punches survive one undo step and record commit replay") {
    const auto root =
        fs::temp_directory_path() / ("supple-mixed-punch-" + std::to_string(test::processId()));
    fs::remove_all(root);
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};
    auto created = createApp({.workdir = root});
    auto& app = *created;
    auto txn = requireValue(app.beginTransaction({cmd::Origin::Type::Test, "mixed", ""}, "Track"));
    model::Track track;
    track.name = "Audio";
    track.parent = model::kMaster;
    const auto id = app.txn().create(track);
    app.txn().modify<model::Track>(model::kMaster, [&](auto& v) { v.children.push_back(id); });
    REQUIRE(app.commitTransaction(txn));
    REQUIRE(app.save(root / "before.json"));
    const auto base = app.head();
    fs::create_directories(app.recordDir());
    for (int i = 0; i < 2; ++i) {
        const auto wave = app.recordDir() / (i == 0 ? "A.wav" : "B.wav");
        audio::WavStreamWriter writer;
        REQUIRE(writer.open(wave, 48000, 1));
        std::array<float, 512> data{};
        REQUIRE(writer.append(data.data(), data.size()));
        REQUIRE(writer.close());
        const auto header = *json::parse(
            i == 0
                ? R"({"schema":"supple.audio-recording/1.1","track":"tr_1","sample_rate":48000,"start_sample":0,"latency":0,"channels":1,"loop":[0,0],"punch":{"enabled":true,"start":128,"end":384}})"
                : R"({"schema":"supple.audio-recording/1.1","track":"tr_1","sample_rate":48000,"start_sample":0,"latency":0,"channels":1,"loop":[0,0],"punch":{"enabled":true,"start":64,"end":256}})");
        REQUIRE(
            writeFileAtomic(detail::audioJournalPath(wave),
                            json::writeCompact(header) + "\n{\"captured\":512,\"frames\":512}\n"));
    }
    REQUIRE(app.transport().setPunch({true, 1, 2}));
    auto recovered = requireValue(app.recover({}, std::nullopt));
    REQUIRE(recovered.size() == 2);
    const auto* version = app.versions().version(app.head().version);
    REQUIRE(version);
    REQUIRE(version->txn.invocations.size() == 2);
    const auto invocations = version->txn.invocations;
    CHECK(invocations[0].args.find("punch")->find("start")->asDouble() == 128. / 48000);
    CHECK(invocations[1].args.find("punch")->find("start")->asDouble() == 64. / 48000);
    EngineRegistry registry;
    const auto replayed =
        requireValue(app.history().replay(registry, base, invocations, app.head().version + 1));
    REQUIRE(replayed.session.items.size() == 2);
    auto check = [&](const model::Session& session) {
        std::size_t i = 0;
        for (const auto& entry : session.items) {
            const auto span = model::itemSpan(session, *entry.value);
            CHECK(span.startSec == doctest::Approx((i == 0 ? 128. : 64.) / 48000));
            CHECK(span.endSec == doctest::Approx((i == 0 ? 384. : 256.) / 48000));
            ++i;
        }
    };
    check(app.head());
    check(replayed.session);
    REQUIRE(app.history().undo());
    CHECK(app.head().items.empty());
    REQUIRE(app.history().redo());
    check(app.head());
    REQUIRE(app.save(root / "after.json"));
    REQUIRE(app.open(root / "after.json"));
    check(app.head());
}

TEST_CASE(
    "journal and sidecar punch clocks are bounded and partial updates keep the old placement") {
    const auto root =
        fs::temp_directory_path() / ("supple-punch-clocks-" + std::to_string(test::processId()));
    fs::remove_all(root);
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};
    const auto wave = root / "take.wav";
    auto header = *json::parse(
        R"({"schema":"supple.audio-recording/1.1","track":"tr_1","sample_rate":48000,"start_sample":0,"latency":0,"channels":1,"loop":[0,0],"punch":{"enabled":true,"start":64,"end":192}})");
    const auto validPunch = *json::parse(R"({"enabled":true,"start":128,"end":224})");
    const std::vector<std::string> badPunches = {
        "null",
        R"({"enabled":1,"start":0,"end":10})",
        R"({"enabled":true,"start":-1,"end":10})",
        R"({"enabled":true,"start":1.5,"end":10})",
        R"({"enabled":true,"start":10,"end":10})",
        R"({"enabled":false,"start":0,"end":281474976710657})"};
    for (const bool midi : {false, true}) {
        auto h = header;
        auto journal = detail::audioJournalPath(wave);
        if (midi) {
            h["schema"] = "supple.midi-recording/1.1";
            h["device"] = true;
            h["routed"] = false;
            h["shift"] = 0;
            journal = root / "take.midi.jsonl";
        }
        auto read = [&](bool* torn = nullptr) -> Result<RecordedPunch> {
            if (midi) {
                auto c = detail::readMidiJournal(journal, root, torn);
                if (!c) return c.error();
                return c->punch;
            }
            auto info = detail::readAudioJournal(wave, root, torn);
            if (!info) return info.error();
            return *info->punch;
        };
        const auto good = json::writeCompact(h) + "\n{\"captured\":256,\"frames\":256,\"punch\":" +
                          json::writeCompact(validPunch) + "}\n";
        for (const auto& bad : badPunches) {
            auto damaged = h;
            damaged["punch"] = *json::parse(bad);
            REQUIRE(writeFileAtomic(journal, json::writeCompact(damaged) + "\n"));
            const auto rejected = requireError(read());
            CHECK(rejected.code == "record.journal");
            REQUIRE(writeFileAtomic(
                journal, good + "{\"captured\":512,\"frames\":512,\"punch\":" + bad + "}\n"));
            bool torn = false;
            const auto prefix = requireValue(read(&torn));
            CHECK(torn);
            CHECK(prefix == RecordedPunch{true, 128, 224});
            if (midi)
                CHECK(detail::readMidiJournal(journal, root)->captured == 256);
            else
                CHECK(detail::readAudioJournal(wave, root)->frames == 256);
        }
        REQUIRE(writeFileAtomic(journal, good + "{\"captured\":128,\"frames\":128,\"punch\":{"
                                                "\"enabled\":true,\"start\":8,\"end\":16}}\n"));
        const auto nonmonotonic = requireValue(read());
        CHECK(nonmonotonic == RecordedPunch{true, 128, 224});
        REQUIRE(writeFileAtomic(journal, good + "{\"captured\":512,\"punch\":"));
        bool torn = false;
        const auto prefix = requireValue(read(&torn));
        CHECK(torn);
        CHECK(prefix == RecordedPunch{true, 128, 224});
    }
    detail::RecordingInfo info{model::Id{model::Kind::Track, 1}, 0, 48000, {}, 0, 0};
    info.frames = 256;
    info.punch = RecordedPunch{true, 128, 224};
    REQUIRE(detail::writeSidecar(wave, info));
    const auto text = requireValue(readTextFile(detail::sidecarPath(wave)));
    const auto side = *json::parse(text);
    CHECK(side.find("schema")->asString() == "supple.recording/1.2");
    for (const auto& bad : badPunches) {
        auto damaged = side;
        damaged["punch"] = *json::parse(bad);
        REQUIRE(writeFileAtomic(detail::sidecarPath(wave), json::writeCanonical(damaged)));
        const auto rejected = requireError(detail::readSidecar(wave, root));
        CHECK(rejected.code == "record.sidecar");
        CHECK(rejected.path == "/punch");
    }
}

TEST_CASE("MIDI writer checkpoints punch-only changes without another captured frame") {
    const auto root =
        fs::temp_directory_path() / ("supple-midi-punch-" + std::to_string(test::processId()));
    fs::remove_all(root);
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};
    RecordTarget target;
    target.track = {model::Kind::Track, 1};
    target.midi = RecordTarget::Midi{1};
    target.file = root / "Keys.midi.jsonl";
    detail::Recorder recorder({target}, 48000, 0, {}, {true, 64, 192});
    REQUIRE(recorder.open());
    recorder.capture(nullptr, 0, 128, 0);
    MidiInputEvent event;
    event.frame = 72;
    event.size = 3;
    event.bytes[0] = 0x90;
    event.bytes[1] = 60;
    event.bytes[2] = 100;
    recorder.captureMidi(std::span(&event, 1), 0, 128);
    RecordingErrorTestAccess::passes(recorder);
    const auto before = requireValue(detail::readMidiJournal(target.file, root));
    CHECK(before.punch == RecordedPunch{true, 64, 192});
    CHECK(before.captured == 128);
    const auto refused = recorder.setPunch({true, 0, detail::kRecordingClockLimit + 1});
    REQUIRE_FALSE(refused);
    CHECK(refused.error().code == "record.punch");
    REQUIRE(recorder.setPunch({true, 32, 112}));
    RecordingErrorTestAccess::passes(recorder);
    const auto after = requireValue(detail::readMidiJournal(target.file, root));
    CHECK(after.punch == RecordedPunch{true, 32, 112});
    CHECK(after.captured == 128);
    const auto stopped = recorder.finish();
    REQUIRE(stopped.size() == 1);
    CHECK(stopped[0].punch == after.punch);
    CHECK(detail::placeMidi(after).punch == stopped[0].punch);
}

TEST_CASE("invalid recording punch is refused before creating take files") {
    const auto root = fs::temp_directory_path() /
                      ("supple-invalid-record-punch-" + std::to_string(test::processId()));
    fs::remove_all(root);
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};
    const auto wave = root / "take.wav";
    detail::Recorder recorder({{model::Id{model::Kind::Track, 1}, {0}, wave, {}}}, 48000, 0, {},
                              {true, 0, detail::kRecordingClockLimit + 1});
    const auto opened = recorder.open();
    CHECK_FALSE(opened);
    if (!opened) CHECK(opened.error().code == "record.punch");
    CHECK_FALSE(fs::exists(wave));
}

TEST_CASE("a recording that cannot start leaves no file behind and keeps what was there") {
    const auto root = fs::temp_directory_path() /
                      ("supple-rec-refused-" + std::to_string(supple::test::processId()));
    fs::remove_all(root);
    fs::create_directories(root);
    const auto taken = root / "taken.wav";
    REQUIRE(writeFileAtomic(taken, "someone's audio"));
    detail::Recorder recorder({{model::Id{model::Kind::Track, 1}, {0}, root / "free.wav", {}},
                               {model::Id{model::Kind::Track, 2}, {0}, taken, {}}},
                              48000, 0);
    CHECK_FALSE(recorder.open());
    CHECK(readTextFile(taken).value() == "someone's audio");
    CHECK(std::distance(fs::directory_iterator(root), fs::directory_iterator{}) == 1);
    fs::remove_all(root);
}
