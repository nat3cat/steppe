// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Recording over the bus: what a pass becomes on the timeline.
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/base/files.h>
#include <supple/engine/app.h>
#include <supple/test/result.h>

#include <atomic>
#include <cmath>
#include <filesystem>

#include "app_rig.h"
#include "engine_test_access.h"
#include "recording/recorder.h"

using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
namespace fs = std::filesystem;
using namespace app_test;

TEST_CASE_FIXTURE(AppRig, "an LLM records a take over the bus, hears it back and undoes it") {
    run("batch", R"({"steps": [
        {"command": "track.add", "args": {"name": "Vocal"}, "as": "v"},
        {"command": "track.set", "args": {"track": "${v.track}", "armed": true, "record_input": [1, 2]}}]})");
    // A device whose inputs carry a 0.5 sine at 441 Hz.
    DummyBackend backend({.mode = DummyBackend::Mode::Manual,
                          .input = [](float* const* in, std::uint32_t channels, std::uint32_t n,
                                      std::int64_t frame) {
                              for (std::uint32_t c = 0; c < channels; ++c)
                                  for (std::uint32_t i = 0; i < n; ++i)
                                      in[c][i] =
                                          0.5f * static_cast<float>(std::sin(
                                                     2.0 * 3.14159265358979 * 441.0 *
                                                     static_cast<double>(frame + i) / 48000.0));
                          }});
    REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                             {.anticipative = false})
                .ok());
    auto started = run("transport.record");
    CHECK(started["recording"].asBool());
    backend.run(1);  // apply the queued transport command at the callback
    CHECK(run("transport.get")["playing"].asBool());
    backend.run(74);
    auto stopped = run("transport.stop");
    CHECK_FALSE(stopped["recording"].asBool());
    REQUIRE(stopped["recorded"].size() == 1);
    const json::Value& take = stopped["recorded"].at(0);
    CHECK(take.find("track")->asString() == "tr_1");
    CHECK(take.find("seconds")->asDouble() == doctest::Approx(0.4));
    CHECK(take.find("lost_frames")->asInt() == 0);
    CHECK(fs::exists(take.find("file")->asString()));
    CHECK(app->head().items.size() == 1);
    REQUIRE(app->head().media.size() == 1);  // hash completion covered below
    app->stopEngine();

    // The take plays back in a render: the sine, centred (-3 dB).
    auto mix = run("render.mix", R"({"name": "take", "end_beat": 0.5})");
    auto audio = requireValue(audio::readAudio(mix["path"].asString()));
    double peak = 0;
    for (float x : audio.channels[0]) peak = std::max(peak, std::fabs(double(x)));
    CHECK(peak == doctest::Approx(0.5).epsilon(0.01));

    // One version: undo removes the take.
    run("history.undo");
    CHECK(app->head().items.size() == 0);
}

TEST_CASE_FIXTURE(AppRig, "an LLM prints the mix onto the master over the bus") {
    run("batch", R"({"steps": [
        {"command": "track.add", "args": {"name": "Pad"}, "as": "t"},
        {"command": "fx.add", "args": {"track": "${t.track}", "plugin": "Test Sine"}},
        {"command": "item.add", "args": {"track": "${t.track}", "bar": 1, "notation": "voice pad; 1: C4:w"}},
        {"command": "track.set", "args": {"track": "tr_0", "armed": true}}]})");
    // A master records its output; inputs, monitoring and MIDI stay on channels.
    for (auto [args, path] : {std::pair{R"({"track": "tr_0", "monitor": "on"})", "/track"},
                              std::pair{R"({"track": "tr_0", "record_input": [1]})", "/track"},
                              std::pair{R"({"track": "tr_1", "lane_mute": true})", "/lane_mute"}}) {
        const auto refused = refusal("track.set", args);
        CHECK(refused.code == "track.strip_type");
        CHECK(refused.path == std::string("/args") + path);
        CHECK_FALSE(refused.hint.empty());
    }
    const auto midi =
        refusal("item.add", R"({"track": "tr_0", "bar": 1, "notation": "voice x; 1: C4:w"})");
    CHECK(midi.code == "track.strip_type");
    CHECK(midi.path == "/args/notation");
    json::Value listed = run("track.list", "{}");
    CHECK(listed["tracks"].at(0).find("armed")->asBool());
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    REQUIRE(
        app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256}, {.anticipative = false})
            .ok());
    CHECK(run("transport.record", "{}")["recording"].asBool());
    backend.run(75);
    json::Value stopped = run("transport.stop", "{}");
    REQUIRE(stopped["recorded"].size() == 1);
    const json::Value& take = stopped["recorded"].at(0);
    CHECK(take.find("track")->asString() == "tr_0");
    CHECK(take.find("lost_frames")->asInt() == 0);
    const model::Item* print = nullptr;
    for (const auto& e : app->head().items)
        if (e.value->track == model::kMaster) print = e.value.get();
    REQUIRE(print);
    app->stopEngine();
    // The print plays beside the live mix; the lane mute silences it alone.
    auto peakOf = [&](std::string_view args) {
        auto audio = requireValue(audio::readAudio(run("render.mix", args)["path"].asString()));
        double peak = 0;
        for (std::size_t i = 4800; i < 14400; ++i)
            peak = std::max(peak, std::fabs(double(audio.channels[0][i])));
        return peak;
    };
    const double both = peakOf(R"({"name": "both", "end_beat": 1})");
    run("track.set", R"({"track": "tr_0", "lane_mute": true})");
    const double live = peakOf(R"({"name": "live", "end_beat": 1})");
    CHECK(live > 0.05);
    CHECK(both == doctest::Approx(2 * live).epsilon(0.01));  // the print doubles the mix
    run("history.undo", "{}");                               // the lane mute
    run("history.undo", "{}");                               // the take
    for (const auto& e : app->head().items) CHECK(e.value->track != model::kMaster);
}

TEST_CASE("recording commits before hashing and completes without an undo step") {
    Root root;
    std::atomic<bool> entered{false}, release{false};
    std::atomic<int> completed{0}, startedJobs{0};
    std::atomic<bool> holdFinalizer{false}, finalizeRelease{false};
    AppOptions options;
    options.workdir = root.path;
    options.scratchDir = root.path / "scratch";
    options.pluginPath = {kFixture};
    options.jobStartedHook = [&] {
        const int number = startedJobs.fetch_add(1) + 1;
        startedJobs.notify_all();
        if (number == 1) {
            entered.store(true);
            entered.notify_one();
            release.wait(false);
        } else if (holdFinalizer.load()) {
            finalizeRelease.wait(false);
        }
    };
    options.jobFinishedHook = [&] {
        completed.fetch_add(1);
        completed.notify_all();
    };
    auto waitCompleted = [&](int count) {
        for (int value = completed.load(); value < count; value = completed.load())
            completed.wait(value);
    };
    // Release the barrier even if an assertion unwinds before the job is released.
    struct Release {
        std::atomic<bool>& flag;
        std::atomic<bool>& finalizer;
        ~Release() {
            flag.store(true);
            flag.notify_all();
            finalizer.store(true);
            finalizer.notify_all();
        }
    };
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    auto app = createApp(std::move(options), model::Project::linear());
    EngineRegistry registry;
    cmd::Dispatcher d(registry, *app);
    Release unblock{release, finalizeRelease};
    auto call = [&](std::string name, json::Value args = json::Value::object()) {
        return requireValue(d.execute({std::move(name), std::move(args), kTest}));
    };
    call("track.add", j(R"({"name":"Vocal"})"));
    call("track.set", j(R"({"track":"tr_1","armed":true,"record_input":[1]})"));
    REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256, .inputs = 1},
                             {.anticipative = false}));
    const auto before = app->versions().history().size();
    call("transport.record");
    backend.run(8);
    auto stopped = call("transport.stop");  // returns while worker is held
    entered.wait(false);
    REQUIRE(stopped["recorded"].size() == 1);
    REQUIRE(app->head().items.size() == 1);
    REQUIRE(app->head().media.size() == 1);
    CHECK(app->head().media.begin()->value->hash.empty());
    CHECK(app->versions().history().size() == before + 1);
    CHECK(app->versions().history(1).front()->txn.label == "record");
    const auto recordedVersion = app->head().version;
    const auto immutable = app->versions().pin(recordedVersion);
    const auto source = app->head().media.begin()->id;
    bool dropped = false, saveDuringFinalization = false;
    SUBCASE("hash reaches every stored version, including redo and other branches") {
        call("branch.create", j(R"({"name":"copy","switch":false})"));
        call("track.set", j(R"({"track":"tr_1","name":"Edited"})"));
        call("history.undo");  // redo references another version with the source
    }
    SUBCASE("undo before the job finishes drops the metadata") {
        call("history.undo");
        CHECK(app->head().items.empty());
        dropped = true;
    }
    SUBCASE("deleting the take drops the metadata even if its media source remains") {
        call("item.remove", j(R"({"item":"it_1"})"));
        REQUIRE(app->head().media.find(source));
        dropped = true;
    }
    SUBCASE("a first save before hashing relocates the file and writes a valid empty hash") {
        call("project.save", j(R"({"path":"saved/project.supple"})"));
        auto reopened = makeApp(root.path);
        cmd::Dispatcher reader(registry, *reopened);
        REQUIRE(reader.execute({"project.open", j(R"({"path":"saved/project.supple"})"), kTest}));
        CHECK(reopened->head().media.find(source)->hash.empty());
    }
    SUBCASE("a first save during sidecar finalization retries at the relocated path") {
        holdFinalizer.store(true);
        saveDuringFinalization = true;
    }
    SUBCASE("a replaced project drops the old completion") {
        release.store(true);
        release.notify_all();
        waitCompleted(1);
        call("project.new");
        dropped = true;
    }
    const auto history = app->versions().history().size();
    const auto next = app->versions().nextVersion();
    release.store(true);
    release.notify_all();
    waitCompleted(1);
    d.flushJobEvents();  // hash result schedules finalization if the source still exists
    if (saveDuringFinalization) {
        for (int value = startedJobs.load(); value < 2; value = startedJobs.load())
            startedJobs.wait(value);
        call("project.save", j(R"({"path":"saved/project.supple"})"));
        CHECK(app->head().media.find(source)->hash.empty());
        finalizeRelease.store(true);
        finalizeRelease.notify_all();
    }
    if (app->head().media.find(source)) {
        waitCompleted(2);
        d.flushJobEvents();
        if (saveDuringFinalization) {
            waitCompleted(3);
            d.flushJobEvents();
            CHECK_FALSE(fs::exists(root.path / "scratch"));
        }
    }
    CHECK(app->versions().history().size() == history);
    CHECK(app->versions().nextVersion() == next);
    if (!dropped) {
        const auto* media = app->head().media.find(source);
        const auto file = fs::path(media->path).is_absolute()
                              ? fs::path(media->path)
                              : app->projectDir() / app->head().project->mediaDir / media->path;
        const auto digest = requireValue(sha256File(file));
        CHECK(media->hash == digest);
        CHECK(app->versions().version(recordedVersion)->session->media.find(source)->hash ==
              digest);
        app->versions().forEachVersion([&](const model::Version& version) {
            if (const auto* stored = version.session->media.find(source))
                CHECK(stored->hash == digest);
        });
        auto side = requireValue(readTextFile(detail::sidecarPath(file)));
        CHECK(j(side)["hash"].asString() == digest);
        CHECK(immutable->media.find(source)->hash.empty());  // no reader mutation
        call("history.undo");
        CHECK(app->head().items.empty());
    } else {
        CHECK(app->head().items.empty());
        app->versions().forEachVersion([&](const model::Version& version) {
            if (const auto* stored = version.session->media.find(source))
                CHECK(stored->hash.empty());
        });
    }
    app->stopEngine();
}

TEST_CASE_FIXTURE(AppRig, "two armed tracks with one name record to two files") {
    run("batch", R"({"steps": [
        {"command": "track.add", "args": {"name": "Vocal"}, "as": "a"},
        {"command": "track.add", "args": {"name": "Vocal"}, "as": "b"},
        {"command": "track.set", "args": {"track": "${a.track}", "armed": true, "record_input": [1]}},
        {"command": "track.set", "args": {"track": "${b.track}", "armed": true, "record_input": [2]}}]})");
    DummyBackend backend(
        {.mode = DummyBackend::Mode::Manual,
         .input = [](float* const* in, std::uint32_t channels, std::uint32_t n, std::int64_t) {
             for (std::uint32_t c = 0; c < channels; ++c)
                 for (std::uint32_t i = 0; i < n; ++i) in[c][i] = c ? -0.5f : 0.25f;
         }});
    REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                             {.anticipative = false})
                .ok());
    run("transport.record");
    backend.run(38);
    auto stopped = run("transport.stop");
    app->stopEngine();
    REQUIRE(stopped["recorded"].size() == 2);
    const std::string f0 = stopped["recorded"].at(0).find("file")->asString();
    const std::string f1 = stopped["recorded"].at(1).find("file")->asString();
    CHECK(f0 != f1);
    for (const auto& [file, value] : {std::pair{f0, 0.25f}, std::pair{f1, -0.5f}}) {
        auto audio = requireValue(audio::readAudio(file));
        REQUIRE(audio.frames() > 1000);
        CHECK(audio.channels[0][500] == value);  // each file holds its own input
        CHECK(fs::exists(fs::path(file).replace_extension(".rec.json")));
    }
    // They were recorded together, and the project says so.
    std::set<std::string> recordings;
    for (const auto& e : app->head().media) recordings.insert(e.value->recording);
    CHECK(recordings.size() == 1);
    CHECK_FALSE(recordings.contains(""));
}

TEST_CASE_FIXTURE(AppRig,
                  "record again while a master records changes nothing it plays or records") {
    // The master holds an earlier print, silent while the master records.
    audio::AudioData print;
    print.sampleRate = 48000;
    print.channels.assign(2, std::vector<float>(48000, 0.25f));
    REQUIRE(audio::writeWav(root.path / "print.wav", print));
    auto add = j(R"({"track":"tr_0","bar":1})");
    add["audio_file"] = (root.path / "print.wav").string();
    run("item.add", std::move(add));
    run("track.set", R"({"track":"tr_0","armed":true})");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 48000});
    REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256},
                             {.anticipative = false}));
    const auto loudest = [](const std::vector<float>& samples) {
        float peak = 0;
        for (const float x : samples) peak = std::max(peak, std::fabs(x));
        return peak;
    };
    const auto play = [&] {
        for (int block = 0; block < 40; ++block) {
            backend.run(1);
            app->tick();
        }
    };
    run("transport.record");
    play();
    CHECK(refusal("transport.record", "{}").code == "record.running");
    play();
    auto stopped = run("transport.stop");
    app->stopEngine();
    REQUIRE(stopped["recorded"].size() == 1);
    CHECK(loudest(backend.capture().channels[0]) == 0.0f);
    const auto take =
        requireValue(audio::readAudio(stopped["recorded"].at(0).find("file")->asString()));
    CHECK(take.frames() > 15000);
    CHECK(loudest(take.channels[0]) == 0.0f);
}

TEST_CASE_FIXTURE(AppRig, "a stop that cannot move the position back still keeps the take") {
    run("track.add", R"({"name": "Vocal"})");
    run("track.set", R"({"track": "tr_1", "armed": true, "record_input": [1]})");
    run("transport.playrate.set", R"({"rate": 2})");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256, .inputs = 1},
                             {.anticipative = false}));
    run("transport.playrate.set", R"({"rate": 1})");  // recording needs it; plans stay prepared
    backend.run(4);
    run("transport.record");
    backend.run(40);
    EngineTestAccess::planQueueFull(*app->engine(), true);
    const auto stopped = d.execute({"transport.stop", j("{}"), kTest});
    REQUIRE_FALSE(stopped);
    CHECK(stopped.error().code == "playrate.busy");
    CHECK_FALSE(app->engine()->recording());
    CHECK(app->head().items.size() == 1);
    app->stopEngine();
}

TEST_CASE_FIXTURE(AppRig,
                  "an LLM loop-records over the bus: one item, a take per pass, punch trims it") {
    run("batch", R"({"steps": [
        {"command": "track.add", "args": {"name": "Vocal"}, "as": "v"},
        {"command": "track.set", "args": {"track": "${v.track}", "armed": true, "record_input": [1]}}]})");
    // Loop beats 1..2 (0.5 s .. 1 s at 120 BPM), set before the engine runs.
    auto loop = run("transport.loop", R"({"start_beat": 1, "end_beat": 2})");
    CHECK(loop["enabled"].asBool());
    CHECK(loop["start_seconds"].asDouble() == 0.5);
    const auto bad = refusal("transport.loop", R"({"start_beat": 2, "end_beat": 1})");
    CHECK(bad.code == "transport.range");

    DummyBackend backend(
        {.mode = DummyBackend::Mode::Manual,
         .input = [](float* const* in, std::uint32_t channels, std::uint32_t n, std::int64_t) {
             for (std::uint32_t c = 0; c < channels; ++c)
                 for (std::uint32_t i = 0; i < n; ++i) in[c][i] = 0.25f;
         }});
    REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256, .inputs = 2},
                             {.anticipative = false})
                .ok());
    run("transport.seek", R"({"seconds": 0.5})");
    auto got = run("transport.get");
    CHECK(got["loop"].find("enabled")->asBool());
    run("transport.record");
    backend.run(244);  // two whole passes and a bit
    auto stopped = run("transport.stop");
    REQUIRE(stopped["recorded"].size() == 1);
    const json::Value& rec = stopped["recorded"].at(0);
    const std::size_t passes = rec.find("takes")->size();
    CHECK(passes == 3);  // two whole passes and one partial
    CHECK(rec.find("seconds")->asDouble() == doctest::Approx(0.5));
    const model::Session s = app->head();
    REQUIRE(s.items.size() == 1);
    const model::Item& item = *s.items.begin()->value;
    CHECK(item.position == doctest::Approx(1.0));
    CHECK(item.length == doctest::Approx(1.0));
    REQUIRE(item.takes.size() == passes);
    for (std::size_t k = 0; k < passes; ++k)  // pass k starts k * 0.5 s into the file
        CHECK(s.takes.find(item.takes[k])->startOffset == doctest::Approx(0.5 * double(k)));
    // The newest whole pass is active: the last, or the one before it when
    // the stop cut the last one short.
    const std::string active = rec.find("take")->asString();
    CHECK((active == rec.find("takes")->at(passes - 1).asString() ||
           active == rec.find("takes")->at(passes - 2).asString()));
    CHECK(item.activeTake->str() == active);

    // With a punch range, the same kind of recording keeps 0.6 s .. 0.8 s.
    run("history.undo");
    run("transport.punch", R"({"start_seconds": 0.6, "end_seconds": 0.8})");
    run("transport.seek", R"({"seconds": 0.5})");
    run("transport.record");
    backend.run(150);
    auto punched = run("transport.stop");
    app->stopEngine();
    REQUIRE(punched["recorded"].size() == 1);
    CHECK(punched["recorded"].at(0).find("seconds")->asDouble() == doctest::Approx(0.2));
    const model::Session p = app->head();
    REQUIRE(p.items.size() == 1);
    const model::Item& pi = *p.items.begin()->value;
    CHECK(pi.position == doctest::Approx(1.2));  // 0.6 s
    const model::Take* first = p.takes.find(pi.takes[0]);
    CHECK(first->startOffset == doctest::Approx(0.1));  // 0.1 s into the first pass
}

TEST_CASE_FIXTURE(AppRig,
                  "an LLM records a MIDI performance over the bus and reads it back as notes") {
    run("batch", R"({"steps": [
        {"command": "track.add", "args": {"name": "Keys"}, "as": "k"},
        {"command": "fx.add", "args": {"track": "${k.track}", "plugin": "com.suppleaudio.test.sine"}},
        {"command": "track.set", "args": {"track": "${k.track}", "armed": true, "record_midi": "*", "midi_channel": 1}}]})");
    const model::Session armed = app->head();
    const model::Route* route =
        armed.routes.find(*armed.tracks.find(model::Id{model::Kind::Track, 1})->record.input);
    REQUIRE(route);
    CHECK(route->from.midiDevice == std::optional<std::string>("*"));
    CHECK(route->midi->fromChannel == 1);
    // A keyboard: every 24000 device frames (0.5 s) a note on, off 12000 later.
    DummyBackend backend(
        {.mode = DummyBackend::Mode::Manual,
         .midiPorts = {"USB Keyboard"},
         .midi = [](std::vector<MidiInputEvent>& out, std::uint32_t n, std::int64_t frame) {
             for (std::int64_t f = frame; f < frame + n; ++f) {
                 if (f % 12000 != 0) continue;
                 MidiInputEvent m;
                 m.frame = static_cast<std::uint32_t>(f - frame);
                 m.size = 3;
                 const bool on = f % 24000 == 0;
                 m.bytes[0] = on ? 0x90 : 0x80;
                 m.bytes[1] = 60;
                 m.bytes[2] = on ? 100 : 0;
                 out.push_back(m);
             }
         }});
    REQUIRE(
        app->startEngine(backend,
                         {.sampleRate = 48000, .blockSize = 256, .inputs = 2, .midiInputs = true},
                         {.anticipative = false})
            .ok());
    run("transport.record");
    backend.run(263);
    auto stopped = run("transport.stop");
    app->stopEngine();
    REQUIRE(stopped["recorded"].size() == 1);
    const std::string itemId = stopped["recorded"].at(0).find("item")->asString();
    const model::Session s = app->head();
    const model::Item& item = *s.items.find(*model::Id::parse(itemId));
    const model::Take& take = *s.takes.find(*item.activeTake);
    REQUIRE(take.source);
    const midi::Sequence& seq = s.midi.find(*take.source)->sequence;
    REQUIRE(seq.notes.size() >= 2);
    for (std::size_t i = 0; i < seq.notes.size(); ++i) {
        CHECK(seq.notes[i].pitch == 60);
        CHECK(seq.notes[i].velocity == 100);
        if (i + 1 < seq.notes.size()) {
            CHECK(seq.notes[i].length == 480);                          // half a beat
            CHECK(seq.notes[i + 1].start - seq.notes[i].start == 960);  // one beat apart
        }
    }
    // Read back as notation.
    auto text = run("midi.get", std::string(R"({"item": ")") + itemId + R"("})");
    CHECK(text["text"].asString().find("C4") != std::string::npos);
}

TEST_CASE_FIXTURE(AppRig, "a recorded key pressure stays with the note it was played for") {
    // A tick is 25 frames here. The key is struck again within the tick in which it was pressed
    // and let go, twice; the second note is too short to have a tick of its own.
    run("track.add", R"({"name":"Keys"})");
    RecordedTake r;
    r.track = {model::Kind::Track, 1};
    r.begins = 0;
    r.isMidi = true;
    r.sampleRate = 48000;
    r.frames = 48000;
    r.segments = {{0, 0}};
    r.midi = {{0, 0, {0x90, 60, 100}},    {24001, 0, {0xa0, 60, 20}}, {24002, 0, {0x80, 60, 0}},
              {24003, 0, {0x90, 60, 90}}, {24004, 0, {0xa0, 60, 30}}, {24005, 0, {0x80, 60, 0}},
              {24006, 0, {0x90, 60, 80}}, {24007, 0, {0xa0, 60, 40}}, {36000, 0, {0x80, 60, 0}},
              {36000, 0, {0xa0, 60, 50}}, {36000, 0, {0x90, 60, 70}}, {47000, 0, {0x80, 60, 0}}};
    REQUIRE(app->commitTakes({r}));
    const midi::Sequence& seq = app->head().midi.begin()->value->sequence;
    CHECK(seq.notes.size() == 4);
    CHECK(seq.controls ==
          std::vector<midi::Control>{{959, midi::ControlKind::PolyPressure, 0, 60, 20},
                                     {960, midi::ControlKind::PolyPressure, 0, 60, 40},
                                     {1440, midi::ControlKind::PolyPressure, 0, 60, 50}});
}

TEST_CASE_FIXTURE(AppRig, "recorded MIDI notes are clipped at punch and overdub item edges") {
    run("batch", R"({"steps":[
        {"command":"track.add","args":{"name":"Keys"},"as":"k"},
        {"command":"fx.add","args":{"track":"${k.track}","plugin":"com.suppleaudio.test.sine"}}]})");
    const model::Id track{model::Kind::Track, 1};
    RecordedTake r;
    r.track = track;
    r.isMidi = true;
    r.sampleRate = 48000;
    r.frames = 48000;
    r.segments = {{0, 0}};
    r.midi = {{9600, 0, {0x90, 72, 100}}, {38400, 0, {0x80, 72, 0}}};
    REQUIRE(app->transport().setPunch({true, 0.4, 0.6}));
    REQUIRE(app->commitTakes({r}));
    const auto& punched = app->head();
    REQUIRE(punched.items.size() == 1);
    const model::Item& item = *punched.items.begin()->value;
    const midi::Sequence& seq =
        punched.midi.find(*punched.takes.find(*item.activeTake)->source)->sequence;
    REQUIRE(seq.notes.size() == 1);
    CHECK(seq.notes[0].start == 0);
    CHECK(seq.notes[0].length == 384);  // 0.2 seconds at 120 bpm and 960 PPQ
    auto rendered = requireValue(app->renderMix({.startSeconds = 0, .endSeconds = 0.8}));
    const auto& audio = rendered.audio.channels[0];
    double during = 0, before = 0, after = 0;
    for (std::size_t i = 0; i < audio.size(); ++i) {
        const double v = std::fabs(double(audio[i]));
        if (i < 19200)
            before = std::max(before, v);
        else if (i < 28800)
            during = std::max(during, v);
        else
            after = std::max(after, v);
    }
    CHECK(before == 0.0);
    CHECK(during > 0.1);
    CHECK(after == 0.0);

    auto overdub = makeApp(root.path / "overdub");
    cmd::Dispatcher overdubBus(registry, *overdub);
    auto setup = overdubBus.execute({"batch", j(R"({"steps":[
        {"command":"track.add","args":{"name":"Keys"},"as":"k"},
        {"command":"item.add","args":{"track":"${k.track}","bar":1,"notation":"voice v; 1: C4:w"}},
        {"command":"track.set","args":{"track":"${k.track}","record_mode":"midi_overdub"}}]})"),
                                     kTest});
    REQUIRE(setup);
    RecordedTake edge;
    edge.track = track;
    edge.isMidi = true;
    edge.sampleRate = 48000;
    edge.frames = 144000;
    edge.segments = {{0, 0}};
    edge.midi = {{91200, 0, {0x90, 74, 100}}, {105600, 0, {0x80, 74, 0}}};
    REQUIRE(overdub->commitTakes({edge}));
    const auto& merged = overdub->head();
    REQUIRE(merged.items.size() == 1);
    const model::Item& oldItem = *merged.items.begin()->value;
    const midi::Sequence& notes =
        merged.midi.find(*merged.takes.find(*oldItem.activeTake)->source)->sequence;
    const auto clipped = std::find_if(notes.notes.begin(), notes.notes.end(),
                                      [](const midi::Note& n) { return n.pitch == 74; });
    REQUIRE(clipped != notes.notes.end());
    CHECK(clipped->start == 3648);
    CHECK(clipped->length == 192);
}

TEST_CASE_FIXTURE(AppRig, "a dense MIDI recording goes in, and with it the rest of the pass") {
    run("track.add", R"({"name":"Keys"})");
    run("track.add", R"({"name":"Voice"})");
    // Twenty minutes of an expressive controller, a thousand events a second.
    RecordedTake keys;
    keys.track = {model::Kind::Track, 1};
    keys.isMidi = true;
    keys.sampleRate = 48000;
    keys.frames = std::int64_t{48000} * 1200;
    keys.segments = {{0, 0}};
    for (std::int64_t at = 0; at < keys.frames; at += 48)
        keys.midi.push_back({at, 0, {0xd0, static_cast<std::uint8_t>(at / 48 % 128), 0}});
    RecordedTake voice;
    voice.track = {model::Kind::Track, 2};
    voice.file = root.path / "voice.wav";
    voice.sampleRate = 48000;
    voice.frames = 480;
    voice.segments = {{0, 0}};
    audio::AudioData sound;
    sound.sampleRate = 48000;
    sound.channels = {std::vector<float>(480)};
    REQUIRE(audio::writeWav(voice.file, sound));

    REQUIRE(requireValue(app->commitTakes({keys, voice})).size() == 2);
    REQUIRE(app->head().items.size() == 2);
    CHECK(app->head().midi.begin()->value->sequence.controls.size() == 1'200'000);
    CHECK(app->head().media.size() == 1);
}

TEST_CASE_FIXTURE(AppRig, "an overdub that a loop would repeat too often is an item beside it") {
    run("batch", R"({"steps": [
        {"command": "track.add", "args": {"name": "Keys"}},
        {"command": "track.add", "args": {"name": "Voice"}},
        {"command": "item.add", "args": {"track": "tr_1", "bar": 1, "notation": "voice v; 1: C3:w"}},
        {"command": "item.set", "args": {"item": "it_1", "loop": true, "length": 1200}},
        {"command": "track.set", "args": {"track": "tr_1", "record_mode": "midi_overdub"}}]})");
    const model::Session before = app->head();
    // Ten minutes, at 120 BPM as long as the item: a bar that repeats 300 times.
    const auto keys = [](int each, int seconds = 600) {
        RecordedTake r;
        r.track = {model::Kind::Track, 1};
        r.isMidi = true;
        r.sampleRate = 48000;
        r.frames = std::int64_t{48000} * seconds;
        r.segments = {{0, 0}};
        for (std::int64_t at = 0; at < r.frames; at += each)
            r.midi.push_back({at, 0, {0xd0, static_cast<std::uint8_t>(at / each % 128), 0}});
        return r;
    };
    RecordedTake voice;
    voice.track = {model::Kind::Track, 2};
    voice.file = root.path / "voice.wav";
    voice.sampleRate = 48000;
    voice.frames = 480;
    voice.segments = {{0, 0}};
    audio::AudioData sound;
    sound.sampleRate = 48000;
    sound.channels = {std::vector<float>(480)};
    REQUIRE(audio::writeWav(voice.file, sound));

    // Aftertouch, a hundred a second: 60,000 events, 18 million repeated.
    const auto done = requireValue(app->commitTakes({keys(480), voice}));
    REQUIRE(done.size() == 2);
    REQUIRE(done[0].warnings.size() == 1);
    CHECK(done[0].warnings[0].code == "record.loop_kept");
    CHECK(done[1].warnings.empty());
    const model::Session& s = app->head();
    CHECK(s.items.size() == 3);
    CHECK(*s.items.find({model::Kind::Item, 1}) == *before.items.find({model::Kind::Item, 1}));
    const model::Item& own = *s.items.find(*model::Id::parse(done[0].item));
    CHECK(own.takes.size() == 1);
    CHECK_FALSE(own.loop);
    CHECK(s.midi.find(*s.takes.find(*own.activeTake)->source)->sequence.controls.size() == 60'000);
    CHECK(s.media.size() == 1);
    CHECK(s.midi.size() == before.midi.size() + 1);  // nothing is left of the merge

    // With a jump of a second half way, each part is an item.
    run("history.undo");
    RecordedTake jumped = keys(480, 598);
    const std::int64_t half = jumped.frames / 2;
    jumped.segments.push_back({half, half + 48000});
    for (auto& event : jumped.midi)
        if (event.timeline >= half) event.timeline += 48000, event.run = 1;
    const auto parts = requireValue(app->commitTakes({jumped}));
    REQUIRE(parts.size() == 2);
    for (const auto& part : parts) {
        CHECK(part.warnings.at(0).code == "record.loop_kept");
        CHECK(part.seconds == 299);
    }
    CHECK(app->head().items.size() == 3);

    // Two passes of the transport's loop are one take there too.
    const auto sequence = [&](const RecordedInfo& info) -> const midi::Sequence& {
        const model::Take& take = *app->head().takes.find(*model::Id::parse(info.take));
        return app->head().midi.find(*take.source)->sequence;
    };
    run("history.undo");
    RecordedTake passes = keys(480, 1200);
    passes.loop = {0, passes.frames / 2};
    passes.segments = {{0, 0, RecordedLoop{}}, {passes.loop.end, 0, passes.loop}};
    for (auto& event : passes.midi)
        if (event.timeline >= passes.loop.end) event.timeline -= passes.loop.end, event.run = 1;
    const auto layered = requireValue(app->commitTakes({passes}));
    REQUIRE(layered.size() == 1);
    CHECK(layered[0].warnings.at(0).code == "record.loop_kept");
    CHECK(layered[0].takes.size() == 1);
    CHECK(sequence(layered[0]).controls.size() == 120'000);

    // A note rings on past the end of the looping item.
    run("history.undo");
    RecordedTake ringing = keys(480, 599);
    ringing.frames += 96000;
    ringing.midi.push_back({std::int64_t{48000} * 599, 0, {0x90, 64, 100}});
    ringing.midi.push_back({ringing.frames, 0, {0x80, 64, 0}});
    const auto rung = requireValue(app->commitTakes({ringing}));
    REQUIRE(rung.size() == 1);
    CHECK(rung[0].warnings.at(0).code == "record.loop_kept");
    CHECK(rung[0].seconds == 601);
    REQUIRE(sequence(rung[0]).notes.size() == 1);
    CHECK(sequence(rung[0]).notes[0].length == 4 * sequence(rung[0]).ppq);

    // What the loop can repeat goes into it as before.
    run("history.undo");
    const auto merged = requireValue(app->commitTakes({keys(48000)}));
    REQUIRE(merged.size() == 1);
    CHECK(merged[0].warnings.empty());
    CHECK(merged[0].item == "it_1");
    CHECK(app->head().items.size() == 1);
}

TEST_CASE_FIXTURE(
    AppRig, "midi_overdub never merges into an item whose take follows: the notes are a new item") {
    run("batch", R"({"steps": [
        {"command": "track.add", "args": {"name": "Keys"}, "as": "k"},
        {"command": "item.add", "args": {"track": "${k.track}", "bar": 1, "notation": "voice v; 1: C3:w"}},
        {"command": "track.set", "args": {"track": "${k.track}", "record_mode": "midi_overdub"}}]})");
    run("key.set", R"({"at": 0, "tonic": "Eb", "scale": "major"})");
    run("take.set", R"({"take": "tk_1", "context": "1: key C major ~:w", "follow": "key"})");
    const model::Session before = app->head();
    RecordedTake played;
    played.track = model::Id{model::Kind::Track, 1};
    played.isMidi = true;
    played.sampleRate = 48000;
    played.frames = 144000;
    played.segments = {{0, 0}};
    played.midi = {{48000, 0, {0x90, 74, 100}}, {72000, 0, {0x80, 74, 0}}};
    auto recorded = requireValue(app->commitTakes({played}));
    const model::Session& s = app->head();
    REQUIRE(s.items.size() == 2);  // the played notes are an item of their own
    // The following item is as it was: its notes, take and follow.
    const model::Item& old = *s.items.find(model::Id{model::Kind::Item, 1});
    CHECK(old.takes.size() == 1);
    CHECK(s.takes.find(*old.activeTake)->follow == model::ClipFollow::Key);
    CHECK(s.midi.find(*s.takes.find(*old.activeTake)->source)->sequence ==
          before.midi.find(*before.takes.find(*old.activeTake)->source)->sequence);
    // The new item follows nothing and holds no context, and says why it is not merged.
    const model::Item& fresh = *s.items.find(model::Id{model::Kind::Item, 2});
    const model::Take& take = *s.takes.find(*fresh.activeTake);
    CHECK(take.follow == model::ClipFollow::None);
    CHECK(take.context.empty());
    REQUIRE(recorded.size() == 1);
    REQUIRE_FALSE(recorded[0].warnings.empty());
    CHECK(recorded[0].warnings.at(0).code == "record.follow_kept");
    // A track whose item does not follow still merges (the case above).
}

TEST_CASE_FIXTURE(AppRig,
                  "midi_overdub merges a performance into the item under it, as a new take") {
    // Four bars of a bass line on beat 1 of each bar (at 120 BPM a bar is 2 s).
    run("batch", R"({"steps": [
        {"command": "track.add", "args": {"name": "Keys"}, "as": "k"},
        {"command": "fx.add", "args": {"track": "${k.track}", "plugin": "com.suppleaudio.test.sine"}},
        {"command": "item.add", "args": {"track": "${k.track}", "bar": 1, "notation": "voice v; 1: C3:w | C3:w | C3:w | C3:w"}},
        {"command": "track.set", "args": {"track": "${k.track}", "armed": true, "record_midi": "*", "record_mode": "midi_overdub"}}]})");
    run("take.set", R"({"take":"tk_1","playrate":2})");
    run("fx.add", R"({"take":"tk_1","plugin":"Test Gain"})");
    run("env.add", R"({"fx":"fx_2","param":"gain","points":[{"beat":0,"value":-6}]})");
    const model::Session before = app->head();
    REQUIRE(before.items.size() == 1);
    const model::Id item = before.items.begin()->id;
    const model::Id oldTake = *before.items.begin()->value->activeTake;
    const std::size_t oldNotes =
        before.midi.find(*before.takes.find(oldTake)->source)->sequence.notes.size();
    DummyBackend backend(
        {.mode = DummyBackend::Mode::Manual,
         .midiPorts = {"Keyboard"},
         .midi = [](std::vector<MidiInputEvent>& out, std::uint32_t n, std::int64_t frame) {
             for (std::int64_t f = frame; f < frame + n; ++f) {
                 if (f % 12000 != 0) continue;
                 MidiInputEvent m;
                 m.frame = static_cast<std::uint32_t>(f - frame);
                 m.size = 3;
                 const bool on = f % 24000 == 0;
                 m.bytes[0] = on ? 0x90 : 0x80;
                 m.bytes[1] = 72;
                 m.bytes[2] = on ? 90 : 0;
                 out.push_back(m);
             }
         }});
    REQUIRE(
        app->startEngine(backend,
                         {.sampleRate = 48000, .blockSize = 256, .inputs = 2, .midiInputs = true},
                         {.anticipative = false})
            .ok());
    run("transport.record");
    backend.run(225);  // exactly 1.2 s at 48 kHz/256, no clock criterion
    auto stopped = run("transport.stop");
    app->stopEngine();
    REQUIRE(stopped["recorded"].size() == 1);
    CHECK(stopped["recorded"].at(0).find("item")->asString() == item.str());  // no new item
    const model::Session s = app->head();
    CHECK(s.items.size() == 1);
    const model::Item& it = *s.items.find(item);
    REQUIRE(it.takes.size() == 2);
    CHECK(it.takes[0] == oldTake);  // the old take stays
    const midi::Sequence& merged = s.midi.find(*s.takes.find(*it.activeTake)->source)->sequence;
    std::size_t c5 = 0, c3 = 0;
    for (const midi::Note& n : merged.notes) (n.pitch == 72 ? c5 : c3) += 1;
    CHECK(c3 == oldNotes);
    CHECK(c5 >= 2);
    for (const auto& note : merged.notes)
        if (note.pitch == 72 && note.start == 0) CHECK(note.length == 960);
    const auto* fresh = s.takes.find(*it.activeTake);
    REQUIRE(fresh->chain.size() == 1);
    CHECK(fresh->chain[0] != before.takes.find(oldTake)->chain[0]);
    CHECK(s.envelopes.size() == before.envelopes.size() + 1);
    run("history.undo");
    CHECK(app->head().items.find(item)->takes.size() == 1);
}
