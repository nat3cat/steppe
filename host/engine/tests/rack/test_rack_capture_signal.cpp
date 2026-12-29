// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// rack.capture with `port` (docs/specs/music-racks.md#capture): an output's samples, audio or CV,
// as a project-rate, sample-aligned, mono float audio item that music input (buffer.input) reads.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <mutex>
#include <vector>

#include "../../../../tests/file_platform.h"
#include "engine_fixture.h"
#include "supple/audio/audio_file.h"
#include "supple/engine/app.h"
#include "supple/json/write.h"
#include "supple/model/schemas.h"
#include "supple/time/timeline.h"

using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;

namespace {

const cmd::Origin origin{cmd::Origin::Type::Test, "rack-capture-signal", ""};

// A constant 0.25 on its output.
const char* const kLevel = R"(#include <supple/script.h>

struct Level : Module {
    static constexpr ModuleInfo info = {.name = "Level", .id = "com.example.level",
                                        .vendor = "Example", .description = "A constant."};
    Output out = audioOut("Out");

    void process(int frames) {
        for (int i = 0; i < frames; ++i) out[0][i] = 0.25;
    }
};
)";

struct Fixture {
    std::filesystem::path dir = supple::test::uniqueTempDir("rack-capture-signal-");
    EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    explicit Fixture(AppOptions options = {}) {
        std::filesystem::create_directories(dir);
        options.workdir = dir;
        options.pluginPath = {FIXTURE_CLAP_PATH};
        app = createApp(options);
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
    }
    ~Fixture() {
        bus.reset();
        app.reset();
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    Result<json::Value> call(std::string name, const json::Value& args) {
        return bus->execute({std::move(name), args, origin});
    }
    Result<json::Value> ask(std::string name, std::string_view text) {
        return call(std::move(name), requireValue(json::parse(text)));
    }
    json::Value run(std::string name, std::string_view text = "{}") {
        return requireValue(ask(std::move(name), text));
    }
    // tr_1 (the rack's home, rk_1 with Out mo_1 and Notes mo_2) and tr_2, an empty channel.
    void rack() {
        run("track.add");
        run("track.add");
        run("rack.add", R"({"track":"tr_1"})");
        run("module.add", R"({"rack":"rk_1","type":"notes"})");
    }
    const model::MediaSource& media(json::Value result) {
        const auto* m = app->head().media.find(*model::Id::parse(result["source"].asString()));
        REQUIRE(m != nullptr);
        return *m;
    }
    std::filesystem::path file(const model::MediaSource& m) {
        std::filesystem::path p = m.path;
        return p.is_relative() ? app->mediaDir() / p : p;
    }
    audio::AudioData samples(json::Value result) {
        return requireValue(audio::readAudio(file(media(result))));
    }
};

// No pending capture file is left in the media folder.
bool noPending(EngineApp& app) {
    std::error_code ec;
    const auto pending = app.mediaDir() / ".pending";
    return !std::filesystem::exists(pending, ec) || std::filesystem::is_empty(pending, ec);
}

// The WAV files anywhere in the media folder.
std::size_t wavCount(EngineApp& app) {
    std::size_t wavs = 0;
    std::error_code ec;
    if (std::filesystem::exists(app.mediaDir(), ec))
        for (const auto& entry : std::filesystem::recursive_directory_iterator(app.mediaDir(), ec))
            wavs += entry.path().extension() == ".wav";
    return wavs;
}

}  // namespace

TEST_CASE("rack.capture port: inside a batch or script the file lives and dies with its commit") {
    const char* capture = R"({"command":"rack.capture","args":{"rack":"rk_1","port":"mo_2.pitch",
        "track":"tr_2","beats":2,"notes":"voice v; 1: C4:h r:h"}})";
    SUBCASE("a later step fails: the batch rolls back and the file goes") {
        Fixture f;
        f.rack();
        const auto version = f.app->head().version;
        auto failed = f.ask("batch", std::string(R"({"steps":[)") + capture +
                                         R"(,{"command":"track.set","args":{"track":"tr_9"}}]})");
        REQUIRE_FALSE(failed);
        CHECK(failed.error().code == "batch.step_failed");
        CHECK(failed.error().path == "/steps/1");
        CHECK(f.app->head().version == version);
        CHECK(f.app->head().items.empty());
        CHECK(wavCount(*f.app) == 0);
        CHECK(noPending(*f.app));
    }
    SUBCASE("a script's q.batch fails after it: the batch rolls back and the file goes") {
        Fixture f;
        f.app->attachCommands(*f.bus);
        f.rack();
        auto failed = f.call(
            "script.run",
            json::Value::object({{"code",
                                  "q.batch('capture', function()\n"
                                  "  q.rack.capture{rack='rk_1', port='mo_2.pitch', track='tr_2', "
                                  "beats=2, notes='voice v; 1: C4:h r:h'}\n"
                                  "  error('stop')\nend)"}}));
        REQUIRE_FALSE(failed);
        CHECK(failed.error().message.find("stop") != std::string::npos);
        CHECK(f.app->head().items.empty());
        CHECK(wavCount(*f.app) == 0);
        CHECK(noPending(*f.app));
    }
    SUBCASE("the batch commits: one undo step, and undo and redo keep the file") {
        Fixture f;
        f.rack();
        auto done = f.run("batch", std::string(R"({"steps":[)") + capture +
                                       R"(,{"command":"track.set","args":{"track":"tr_2",
                                       "name":"Captured"}}]})");
        auto r = done["results"].at(0);
        const auto path = f.file(f.media(r));
        CHECK(std::filesystem::exists(path));
        CHECK(wavCount(*f.app) == 1);
        f.run("history.undo");
        CHECK(f.app->head().items.empty());
        CHECK(std::filesystem::exists(path));
        f.run("history.redo");
        CHECK(f.app->head().items.size() == 1);
        CHECK(std::filesystem::exists(path));
        CHECK(noPending(*f.app));
    }
    SUBCASE("onRollback: a savepoint restore runs what came after it, a commit drops the rest") {
        Fixture f;
        std::vector<int> ran;
        auto id = requireValue(f.app->beginTransaction(origin, "test"));
        f.app->history().onRollback([&] { ran.push_back(1); });
        auto restore = requireValue(f.app->invocationSavepoint());
        f.app->history().onRollback([&] { ran.push_back(2); });
        f.app->history().onRollback([&] { ran.push_back(3); });
        REQUIRE(restore());
        CHECK(ran == std::vector<int>{3, 2});
        REQUIRE(f.app->commitTransaction(id));
        CHECK(ran == std::vector<int>{3, 2});
        id = requireValue(f.app->beginTransaction(origin, "test"));
        f.app->history().onRollback([&] { ran.push_back(4); });
        REQUIRE(f.app->rollbackTransaction(id));
        CHECK(ran == std::vector<int>{3, 2, 4});
        f.app->history().onRollback([&] { ran.push_back(5); });  // no transaction: ignored
        CHECK(ran == std::vector<int>{3, 2, 4});
    }
}

TEST_CASE("rack.capture port: an audio output becomes a project-rate float item, frame for frame") {
    Fixture f;
    f.rack();
    requireValue(
        f.call("module.write", json::Value::object({{"name", "level"}, {"source", kLevel}})));
    f.run("module.add", R"({"rack":"rk_1","type":"com.example.level"})");  // mo_3
    const auto modules = f.app->head().modules.size();
    const auto tracks = f.app->head().tracks.size();
    auto r = f.run("rack.capture",
                   R"({"rack":"rk_1","port":"mo_3.out","track":"tr_2","beats":4,"at":2})");
    CHECK(r["signal"].asString() == "audio");
    CHECK(r["channels"].asInt() == 1);
    CHECK(r["position"].asDouble() == 2);
    CHECK(r["peak"].asDouble() == doctest::Approx(0.25));
    CHECK_FALSE(r.find("notes"));
    const double rate = f.app->head().project->sampleRate;
    CHECK(r["sample_rate"].asDouble() == rate);
    const auto& s = f.app->head();
    const std::int64_t frames = time::samplesAt(s.timeMap->secondsAt(4), rate);
    CHECK(r["frames"].asInt() == frames);
    // The rack and the track list are not changed: the listening channel was the copy's.
    CHECK(s.modules.size() == modules);
    CHECK(s.tracks.size() == tracks);
    const auto& m = f.media(r);
    CHECK(m.sampleRate == rate);
    CHECK(m.channels == 1);
    CHECK(m.frames == frames);
    CHECK(m.format == "wav");
    CHECK_FALSE(m.hash.empty());
    auto info = requireValue(audio::inspect(f.file(m)));
    CHECK(info.floatSamples);
    auto data = f.samples(r);
    REQUIRE(data.frames() == static_cast<std::size_t>(frames));
    bool exact = true;
    for (float x : data.channels[0]) exact &= x == 0.25f;
    CHECK(exact);
    // Placed on the destination's sample grid at `at`.
    const auto* item = s.items.find(*model::Id::parse(r["item"].asString()));
    REQUIRE(item != nullptr);
    CHECK(item->track == model::Id{model::Kind::Track, 2});
    const auto span = model::itemSpan(s, *item);
    CHECK(span.startSec * rate == doctest::Approx(time::samplesAt(s.timeMap->secondsAt(2), rate)));
    CHECK((span.endSec - span.startSec) * rate == doctest::Approx(static_cast<double>(frames)));
    CHECK(noPending(*f.app));

    // One undo step takes the item away and redo brings the same file back.
    const auto path = f.file(m);
    f.run("history.undo");
    CHECK(f.app->head().items.empty());
    CHECK(f.app->head().media.empty());
    CHECK(std::filesystem::exists(path));
    f.run("history.redo");
    REQUIRE(f.app->head().items.size() == 1);
    CHECK(f.app->head().media.begin()->value->hash == m.hash);
}

TEST_CASE("rack.capture port: CV and gate outputs keep their values, and music input reads them") {
    Fixture f;
    f.rack();
    const char* notes = R"("notes":"voice v; 1: C4:h E4:h")";
    auto pitch = f.run("rack.capture", std::string(R"({"rack":"rk_1","port":"mo_2.pitch",)") +
                                           R"("track":"tr_2","beats":4,)" + notes + "}");
    CHECK(pitch["signal"].asString() == "pitch");
    const auto values = f.samples(pitch);
    const std::size_t frames = values.frames();
    REQUIRE(frames > 4);
    // C4 is 0 and E4 a third of an octave; no curve, gain or pan touches the value.
    CHECK(values.channels[0][frames / 4] == 0.f);
    CHECK(values.channels[0][3 * frames / 4] == doctest::Approx(4.0 / 12).epsilon(1e-6));

    auto gate = f.run("rack.capture", std::string(R"({"rack":"rk_1","port":"mo_2.gate",)") +
                                          R"("track":"tr_2","beats":4,"at":8,)" + notes + "}");
    CHECK(gate["signal"].asString() == "gate");
    CHECK(gate["peak"].asDouble() == 1.0);
    const auto g = f.samples(gate);
    CHECK(g.channels[0][frames / 4] == 1.f);

    // The item is music input as it stands: buffer.input reads every frame at the project rate.
    auto check =
        json::Value::object({{"input", gate["item"]},
                             {"source",
                              "local x = buffer.input() report('n', #x) report('rate', x:rate()) "
                              "report('peak', x:peak())"}});
    auto info = f.run("music.check", json::writeCompact(check));
    CHECK(json::writeCompact(info["report"]["n"]).find(std::to_string(frames)) !=
          std::string::npos);
    CHECK(json::writeCompact(info["report"]["rate"])
              .find(std::to_string(static_cast<int>(f.app->head().project->sampleRate))) !=
          std::string::npos);
}

TEST_CASE("rack.capture port: the master playrate does not change the samples") {
    Fixture f;
    f.rack();
    const char* args =
        R"({"rack":"rk_1","port":"mo_2.pitch","track":"tr_2","beats":2,"notes":"voice v; 1: C4:q G4:q r:h"})";
    const auto unity = f.media(f.run("rack.capture", args)).hash;
    f.run("history.undo");
    f.run("transport.playrate.set", R"({"rate": 0.5})");
    CHECK(f.media(f.run("rack.capture", args)).hash == unity);
}

TEST_CASE("rack.capture port: arguments choose one kind of capture") {
    Fixture f;
    f.rack();
    auto both = requireError(f.ask(
        "rack.capture",
        R"({"rack":"rk_1","port":"mo_2.pitch","pitch":"mo_2.pitch","gate":"mo_2.gate","track":"tr_2"})"));
    CHECK(both.code == "rack.capture_ports");
    auto neither = requireError(f.ask("rack.capture", R"({"rack":"rk_1","track":"tr_2"})"));
    CHECK(neither.code == "rack.capture_ports");
    auto half = requireError(
        f.ask("rack.capture", R"({"rack":"rk_1","pitch":"mo_2.pitch","track":"tr_2"})"));
    CHECK(half.code == "rack.capture_ports");
    auto quantized = requireError(f.ask(
        "rack.capture", R"({"rack":"rk_1","port":"mo_2.gate","quantize":0.25,"track":"tr_2"})"));
    CHECK(quantized.code == "rack.capture_ports");
    auto input =
        requireError(f.ask("rack.capture", R"({"rack":"rk_1","port":"mo_1.l","track":"tr_2"})"));
    CHECK(input.code == "rack.port");
    CHECK(input.path == "/args/port");
    // 1024 beats at 120 bpm is 512 s: more than buffer.input reads at once.
    auto size = requireError(
        f.ask("rack.capture", R"({"rack":"rk_1","port":"mo_2.gate","beats":1024,"track":"tr_2"})"));
    CHECK(size.code == "rack.capture_size");
    // Audio may go on the master, which takes audio items.
    auto master =
        f.run("rack.capture", R"({"rack":"rk_1","port":"mo_2.gate","beats":1,"track":"tr_0"})");
    CHECK(f.app->head().items.find(*model::Id::parse(master["item"].asString()))->track ==
          model::kMaster);
    CHECK(f.app->head().modules.size() == 2);
}

TEST_CASE(
    "rack.capture port: async matches sync, and a cancelled or stale capture leaves nothing") {
    // 0: complete; 1: cancel while rendering; 2: cancel before adoption; 3: rack changed;
    // 4: destination removed.
    for (int change = 0; change <= 4; ++change) {
        CAPTURE(change);
        std::mutex mutex;
        std::condition_variable cv;
        bool entered = false, release = false, finished = false;
        AppOptions options;
        options.jobStartedHook = [&] {
            std::unique_lock lock(mutex);
            entered = true;
            cv.notify_all();
            cv.wait(lock, [&] { return release; });
        };
        options.jobFinishedHook = [&] {
            std::lock_guard lock(mutex);
            finished = true;
            cv.notify_all();
        };
        Fixture f(options);
        struct Unblock {
            std::mutex& mutex;
            std::condition_variable& cv;
            bool& release;
            ~Unblock() {
                std::lock_guard lock(mutex);
                release = true;
                cv.notify_all();
            }
        } unblock{mutex, cv, release};
        f.rack();
        const char* text =
            R"({"rack":"rk_1","port":"mo_2.pitch","track":"tr_2","beats":2,"notes":"voice v; 1: C4:q G4:q r:h"})";
        Fixture sync;
        sync.rack();
        auto expected = sync.run("rack.capture", text);
        auto args = requireValue(json::parse(text));
        args["async"] = true;
        const auto version = f.app->head().version;
        auto job = requireValue(f.call("rack.capture", args));
        REQUIRE(job.find("job"));
        CHECK(f.app->head().version == version);
        {
            std::unique_lock lock(mutex);
            cv.wait(lock, [&] { return entered; });
        }
        if (change == 1) REQUIRE(f.bus->jobs().cancel(job["job"].asString()));
        if (change == 3) f.run("module.set", R"({"module":"mo_2","params":{"voices":4}})");
        if (change == 4) f.run("track.remove", R"({"track":"tr_2"})");
        const auto versionBefore = f.app->head().version;
        {
            std::lock_guard lock(mutex);
            release = true;
            cv.notify_all();
        }
        {
            std::unique_lock lock(mutex);
            cv.wait(lock, [&] { return finished; });
        }
        if (change == 2) REQUIRE(f.bus->jobs().cancel(job["job"].asString()));
        f.bus->flushJobEvents();
        auto state = requireValue(f.bus->jobs().status(job["job"].asString()));
        if (change == 0) {
            REQUIRE(state["status"].asString() == "done");
            auto& actual = state["result"];
            // The same samples as a synchronous capture; ids and fields alike.
            CHECK(f.media(actual).hash == sync.media(expected).hash);
            CHECK(actual["item"] == expected["item"]);
            CHECK(actual["frames"] == expected["frames"]);
            f.run("history.undo");
            CHECK(f.app->head().items.empty());
        } else {
            CHECK(f.app->head().items.empty());
            CHECK(f.app->head().media.empty());
            CHECK(f.app->head().version == versionBefore);
            CHECK(state["status"].asString() ==
                  (change == 1 || change == 2 ? "cancelled" : "failed"));
            if (change >= 3) CHECK(state["error"]["code"].asString() == "rack.capture_stale");
            // What the render wrote is gone.
            std::size_t wavs = 0;
            std::error_code ec;
            if (std::filesystem::exists(f.app->mediaDir(), ec))
                for (const auto& entry :
                     std::filesystem::recursive_directory_iterator(f.app->mediaDir(), ec))
                    wavs += entry.path().extension() == ".wav";
            CHECK(wavs == 0);
        }
        CHECK(noPending(*f.app));
    }
}

TEST_CASE("rack.capture: signal and note captures align behind latent stock modules") {
    Fixture f;
    f.rack();
    // Single-voice Notes so Imprint.in's voice average keeps full gate amplitude (1.0).
    f.run("module.set", R"({"module":"mo_2","params":{"voices":1}})");
    // Signal capture through Imprint.dry (128 samples at 48 kHz) matches un-delayed Notes.gate
    // frame for frame because listenForSamples runs through PDC.
    f.run("module.add", R"({"rack":"rk_1","type":"imprint"})");
    f.run("cable.add", R"({"from":"mo_2.gate","to":"mo_3.in"})");
    const char* notes = "voice v; 1: C4:q r:q G4:q r:q";
    auto directArgs = json::Value::object({{"rack", "rk_1"},
                                           {"port", "mo_2.gate"},
                                           {"track", "tr_2"},
                                           {"beats", 4},
                                           {"notes", notes}});
    auto delayedArgs = json::Value::object({{"rack", "rk_1"},
                                            {"port", "mo_3.dry"},
                                            {"track", "tr_2"},
                                            {"beats", 4},
                                            {"notes", notes}});
    auto direct = f.run("rack.capture", json::writeCanonical(directArgs));
    auto delayed = f.run("rack.capture", json::writeCanonical(delayedArgs));
    const auto a = f.samples(direct).channels.at(0);
    const auto b = f.samples(delayed).channels.at(0);
    REQUIRE(a.size() == b.size());
    for (std::size_t i = 0; i < a.size(); ++i)
        CHECK(double(b[i]) == doctest::Approx(double(a[i])).epsilon(1e-5));

    // Note capture behind Imprint.dry (128 samples) aligns with the un-delayed note times.
    auto noteDirectArgs = json::Value::object({{"rack", "rk_1"},
                                               {"pitch", "mo_2.pitch"},
                                               {"gate", "mo_2.gate"},
                                               {"track", "tr_2"},
                                               {"beats", 4},
                                               {"notes", notes}});
    auto noteDelayedArgs = json::Value::object({{"rack", "rk_1"},
                                                {"pitch", "mo_2.pitch"},
                                                {"gate", "mo_3.dry"},
                                                {"track", "tr_2"},
                                                {"beats", 4},
                                                {"notes", notes}});
    auto noteDirect = f.run("rack.capture", json::writeCanonical(noteDirectArgs));
    auto noteDelayed = f.run("rack.capture", json::writeCanonical(noteDelayedArgs));
    auto notesOf = [&](const json::Value& res) {
        const auto itemId = *model::Id::parse(res.find("item")->asString());
        const auto& item = *f.app->head().items.find(itemId);
        const auto& take = *f.app->head().takes.find(*item.activeTake);
        return f.app->head().midi.find(*take.source)->sequence.notes;
    };
    const auto expectedNotes = notesOf(noteDirect);
    const auto gotNotes = notesOf(noteDelayed);
    REQUIRE(gotNotes.size() == expectedNotes.size());
    for (std::size_t i = 0; i < expectedNotes.size(); ++i) {
        CHECK(gotNotes[i].start == expectedNotes[i].start);
        CHECK(gotNotes[i].length == expectedNotes[i].length);
        CHECK(gotNotes[i].pitch == expectedNotes[i].pitch);
    }
}
