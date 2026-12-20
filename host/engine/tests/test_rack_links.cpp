// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Linked rack captures (rack.md §7.4, ADR-0156, rack-capture.md): rack.capture {link: true}
// keeps what renders the take again, notes or a port's samples; the listing says stale, edited,
// missing or current and what consumes the take; refresh is explicit, guarded, one undo step and
// never renders on replay; detach keeps the take; the link survives save and reopen.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <set>

#include "../../../tests/file_platform.h"
#include "engine_fixture.h"
#include "supple/engine/app.h"
#include "supple/json/write.h"
#include "supple/model/schemas.h"

using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;

namespace {

const cmd::Origin origin{cmd::Origin::Type::Test, "rack-links", ""};

struct Fixture {
    std::filesystem::path dir = supple::test::uniqueTempDir("rack-links-");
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
    json::Value run(std::string name, std::string_view text = "{}") {
        auto args = requireValue(json::parse(text));
        return requireValue(call(std::move(name), args));
    }
    // tr_1 "Synth" with rk_1 (mo_1 its Out, mo_2 Notes), tr_2 "Keys".
    void rack() {
        run("track.add", R"({"name": "Synth"})");
        run("track.add", R"({"name": "Keys"})");
        run("rack.add", R"({"track": "tr_1"})");
        run("module.add", R"({"rack": "rk_1", "type": "notes"})");
    }
    // The rack's notes from beat 0 for 4 beats, linked, as an item at `at` on `track`.
    json::Value capture(const char* track = "tr_2", double at = 8) {
        auto args = requireValue(json::parse(R"({"rack": "rk_1", "pitch": "mo_2.pitch",
            "gate": "mo_2.gate", "velocity": "mo_2.velocity", "beats": 4, "quantize": 0.25,
            "notes": "voice v; 1: C4:q E4:q r:h", "link": true})"));
        args["track"] = track;
        args["at"] = at;
        return requireValue(call("rack.capture", args));
    }
    // The rack's Notes pitch as samples from beat 0 for 4 beats, linked, as an audio item.
    json::Value captureSignal(const char* track = "tr_2", double at = 8) {
        auto args = requireValue(json::parse(R"({"rack": "rk_1", "port": "mo_2.pitch",
            "beats": 4, "notes": "voice v; 1: C4:q E4:q r:h", "link": true})"));
        args["track"] = track;
        args["at"] = at;
        return requireValue(call("rack.capture", args));
    }
    const model::MediaSource& mediaOf(model::Id take) {
        return *app->head().media.find(*app->head().takes.find(take)->source);
    }
    std::filesystem::path file(const model::MediaSource& m) {
        std::filesystem::path p = m.path;
        return p.is_relative() ? app->mediaDir() / p : p;
    }
    // The WAV files anywhere in the media folder, and whether a pending one is left.
    std::size_t wavs() {
        std::size_t n = 0;
        std::error_code ec;
        if (std::filesystem::exists(app->mediaDir(), ec))
            for (const auto& e : std::filesystem::recursive_directory_iterator(app->mediaDir(), ec))
                n += e.path().extension() == ".wav";
        return n;
    }
    bool noPending() {
        std::error_code ec;
        const auto pending = app->mediaDir() / ".rack-capture-pending";
        return !std::filesystem::exists(pending, ec) || std::filesystem::is_empty(pending, ec);
    }
    std::vector<json::Value> links(std::string_view args = "{}") {
        const auto rows = run("rack.capture.links", args)["links"].asArray();
        return {rows.begin(), rows.end()};
    }
    // A MIDI item on `track` from beat `at`, holding `pitch` for two beats.
    model::Id held(model::Id track, double at, int pitch) {
        auto tx = requireValue(app->beginTransaction(origin, "Held note"));
        model::MidiSource midi;
        midi.sequence.length = 3840;
        midi.sequence.notes = {{0, 1920, 0, static_cast<std::uint8_t>(pitch), 96, 0}};
        model::Take take;
        take.source = app->txn().create(midi);
        const auto tk = app->txn().create(take);
        model::Item item;
        item.track = track;
        item.position = at;
        item.length = 4;
        item.timebase = model::ItemTimebase::Beats;
        item.takes = {tk};
        item.activeTake = tk;
        const auto id = app->txn().create(item);
        REQUIRE(app->commitTransaction(tx));
        return id;
    }
    // Edit a note of the take's notes by hand.
    void edit(model::Id take) {
        auto tx = requireValue(app->beginTransaction(origin, "Hand edit"));
        const auto source = *app->head().takes.find(take)->source;
        app->txn().modify<model::MidiSource>(
            source, [](model::MidiSource& m) { m.sequence.notes[0].pitch = 72; });
        REQUIRE(app->commitTransaction(tx));
    }
    const model::MidiSource& notesOf(model::Id take) {
        return *app->head().midi.find(*app->head().takes.find(take)->source);
    }
    std::set<int> pitches(model::Id take) {
        std::set<int> out;
        for (const auto& n : notesOf(take).sequence.notes) out.insert(n.pitch);
        return out;
    }
};

model::Id id(const json::Value& v) { return *model::Id::parse(v.asString()); }

}  // namespace

TEST_CASE("rack capture link: a linked capture keeps its arguments and reads current") {
    Fixture f;
    f.rack();
    auto r = f.capture();
    CHECK(r["linked"].asBool());
    CHECK(f.run("session.describe")["text"].asString().find("linked capture rk_1") !=
          std::string::npos);
    const auto take = id(r["take"]);
    const auto& kept = f.app->head().takes.find(take)->rackCapture;
    REQUIRE(kept);
    const auto* link = &*kept;
    CHECK(link->kind == "midi");
    CHECK(link->rack == model::Id{model::Kind::Rack, 1});
    CHECK(link->ports.at("pitch") == "mo_2.pitch");
    CHECK(link->ports.at("gate") == "mo_2.gate");
    CHECK(link->ports.at("velocity") == "mo_2.velocity");
    CHECK(link->fromBeat == 0);
    CHECK(link->beats == 4);
    CHECK(link->quantize == 0.25);
    CHECK(link->notes == "voice v; 1: C4:q E4:q r:h");
    CHECK(f.pitches(take) == std::set<int>{60, 64});
    auto rows = f.links();
    REQUIRE(rows.size() == 1u);
    CHECK(rows[0]["take"].asString() == take.str());
    CHECK(rows[0]["item"].asString() == r["item"].asString());
    CHECK(rows[0]["track"].asString() == "tr_2");
    CHECK(rows[0]["status"].asString() == "current");
    CHECK_FALSE(rows[0]["stale"].asBool());
    CHECK_FALSE(rows[0]["edited"].asBool());
    CHECK(rows[0]["changed"].size() == 0);
    CHECK(f.links(R"({"rack": "rk_2"})").size() == 0);
    CHECK(f.links(R"({"track": "tr_1"})").size() == 0);
    // Without link the capture keeps nothing, and the result is the same but for linked.
    auto plain = f.run("rack.capture", R"({"rack": "rk_1", "pitch": "mo_2.pitch",
        "gate": "mo_2.gate", "track": "tr_2", "beats": 4, "at": 16})");
    CHECK_FALSE(plain.find("linked"));
    CHECK_FALSE(f.app->head().takes.find(id(plain["take"]))->rackCapture);
    CHECK(f.links().size() == 1);
    // The capture is one undo step, link and all.
    f.run("history.undo");
    f.run("history.undo");
    CHECK(f.links().size() == 0);
}

TEST_CASE("rack capture link: the fingerprints name what changed, and unrelated edits do not") {
    Fixture f;
    f.rack();
    const auto take = id(f.capture()["take"]);
    auto changed = [&] {
        auto row = f.links()[0];
        std::set<std::string> out;
        for (const auto& c : row["changed"].asArray()) out.insert(c.asString());
        CHECK(row["stale"].asBool() == !out.empty());
        return out;
    };
    f.run("module.set", R"({"module":"mo_2","label":"Keys","x":120,"y":240})");
    // Unrelated: a fader, a new track, the item moved, another item elsewhere.
    f.run("track.set", R"({"track": "tr_2", "volume_db": -6})");
    f.run("track.add");
    f.run("item.set", R"({"item": "it_1", "position": 12})");
    f.held({model::Kind::Track, 2}, 0, 70);
    f.held({model::Kind::Track, 1}, 8, 70);  // the Notes track, after the window
    CHECK(changed().empty());
    CHECK(f.links()[0]["status"].asString() == "current");
    SUBCASE("the rack") {
        f.run("module.add", R"({"rack": "rk_1", "type": "vca"})");
        CHECK(changed() == std::set<std::string>{"rack"});
        CHECK(f.links()[0]["status"].asString() == "stale");
    }
    SUBCASE("a cable") {
        f.run("cable.add", R"({"from": "mo_2.gate", "to": "mo_1.l"})");
        CHECK(changed() == std::set<std::string>{"rack"});
    }
    SUBCASE("automation") {
        auto tx = requireValue(f.app->beginTransaction(origin, "Automation"));
        model::Envelope env;
        env.target = {{model::Kind::Module, 2}, "voices"};
        env.points = {{0, 4}};
        f.app->txn().create(env);
        REQUIRE(f.app->commitTransaction(tx));
        CHECK(changed() == std::set<std::string>{"automation"});
    }
    SUBCASE("timing") {
        f.run("tempo.set", R"({"points": [{"beat": 0, "bpm": 90}]})");
        CHECK(changed() == std::set<std::string>{"timing"});
    }
    SUBCASE("the master playrate") {
        f.run("transport.playrate.set", R"({"rate": 0.5})");
        CHECK(changed() == std::set<std::string>{"timing"});
    }
    SUBCASE("what the rack hears") {
        f.held({model::Kind::Track, 1}, 0, 67);
        CHECK(changed() == std::set<std::string>{"inputs"});
    }
    SUBCASE("a route into an In module") {
        f.run("track.add");
        f.run("module.add", R"({"rack": "rk_1", "type": "in"})");
        CHECK(changed() == std::set<std::string>{"rack"});
        f.run("rack.capture.refresh", R"({"item": "it_1"})");
        CHECK(changed().empty());
        auto tx = requireValue(f.app->beginTransaction(origin, "Route"));
        model::Route route;
        route.from.track = model::Id{model::Kind::Track, 3};
        route.to.module = model::Id{model::Kind::Module, 3};
        f.app->txn().create(route);
        REQUIRE(f.app->commitTransaction(tx));
        CHECK(changed() == std::set<std::string>{"inputs"});
    }
    SUBCASE("hand edits are edited, not stale") {
        f.edit(take);
        CHECK(changed().empty());
        CHECK(f.links()[0]["edited"].asBool());
        CHECK(f.links()[0]["status"].asString() == "edited");
    }
}

TEST_CASE("rack capture link: refresh renders again in one undo step and reads current") {
    Fixture f;
    f.rack();
    auto r = f.capture();
    const auto take = id(r["take"]), item = id(r["item"]);
    const auto before = f.notesOf(take);
    const auto oldSource = *f.app->head().takes.find(take)->source;
    // A refresh of a current link renders the same notes.
    auto same = f.run("rack.capture.refresh", R"({"item": "it_1"})");
    CHECK(same["take"].asString() == take.str());
    CHECK(f.notesOf(take).sequence == before.sequence);
    f.run("history.undo");
    // The rack now hears a held G4 too: the link is stale, and a refresh hears it.
    f.held({model::Kind::Track, 1}, 0, 67);
    CHECK(f.links()[0]["status"].asString() == "stale");
    auto done = f.run("rack.capture.refresh", R"({"take": "tk_1"})");
    CHECK(done["item"].asString() == item.str());
    CHECK(f.pitches(take) == std::set<int>{60, 64, 67});
    CHECK(f.links()[0]["status"].asString() == "current");
    CHECK(f.app->head().items.find(item)->position == 8);
    CHECK(f.app->head().items.find(item)->length == 4);
    // The notes it replaced are gone (nothing else played them); undo brings them back.
    CHECK_FALSE(f.app->head().midi.contains(oldSource));
    f.run("history.undo");
    CHECK(f.notesOf(take).sequence == before.sequence);
    CHECK(*f.app->head().takes.find(take)->source == oldSource);
    CHECK(f.links()[0]["status"].asString() == "stale");
    f.run("history.redo");
    CHECK(f.pitches(take) == std::set<int>{60, 64, 67});
    CHECK(f.links()[0]["status"].asString() == "current");
}

TEST_CASE("rack capture link: hand edits are protected; discard or detach is explicit") {
    Fixture f;
    f.rack();
    const auto take = id(f.capture()["take"]);
    f.held({model::Kind::Track, 1}, 0, 67);
    f.edit(take);
    const auto edited = f.notesOf(take).sequence;
    auto refused = requireError(f.call("rack.capture.refresh", *json::parse(R"({"item":"it_1"})")));
    CHECK(refused.code == "rack.capture_edited");
    CHECK(refused.path == "/args/discard_edits");
    CHECK_FALSE(refused.hint.empty());
    CHECK(f.notesOf(take).sequence == edited);
    SUBCASE("discard") {
        auto done = f.run("rack.capture.refresh", R"({"item": "it_1", "discard_edits": true})");
        CHECK(done["discarded_edits"].asBool());
        CHECK(f.pitches(take) == std::set<int>{60, 64, 67});
        CHECK(f.links()[0]["status"].asString() == "current");
        f.run("history.undo");
        CHECK(f.notesOf(take).sequence == edited);
    }
    SUBCASE("detach") {
        f.run("rack.capture.detach", R"({"item": "it_1"})");
        CHECK_FALSE(f.app->head().takes.find(take)->rackCapture);
        CHECK(f.notesOf(take).sequence == edited);
        CHECK(f.links().size() == 0);
        auto none =
            requireError(f.call("rack.capture.refresh", *json::parse(R"({"item":"it_1"})")));
        CHECK(none.code == "rack.capture_missing");
        auto again =
            requireError(f.call("rack.capture.detach", *json::parse(R"({"item":"it_1"})")));
        CHECK(again.code == "rack.capture_missing");
        f.run("history.undo");
        REQUIRE(f.app->head().takes.find(take)->rackCapture);
        CHECK(f.links()[0]["status"].asString() == "edited");
    }
    SUBCASE("a locked item") {
        f.run("item.set", R"({"item": "it_1", "locked": true})");
        auto locked = requireError(f.call("rack.capture.refresh",
                                          *json::parse(R"({"item":"it_1","discard_edits":true})")));
        CHECK(locked.code == "item.locked");
        CHECK(
            requireError(f.call("rack.capture.detach", *json::parse(R"({"item":"it_1"})"))).code ==
            "item.locked");
    }
}

TEST_CASE("rack capture link: expect_hash guards a refresh, a gone rack or port is missing") {
    Fixture f;
    f.rack();
    f.capture();
    const auto seen = f.links()[0]["state_hash"].asString();
    f.held({model::Kind::Track, 1}, 0, 67);
    const auto now = f.links()[0]["state_hash"].asString();
    CHECK(now != seen);
    auto args = json::Value::object({{"item", "it_1"}, {"expect_hash", seen}});
    auto refused = requireError(f.call("rack.capture.refresh", args));
    CHECK(refused.code == "rack.capture_stale");
    args["expect_hash"] = now;
    REQUIRE(f.call("rack.capture.refresh", args));
    // A gone port, then a gone rack: missing, and refresh cannot render.
    f.run("module.remove", R"({"module": "mo_2"})");
    auto row = f.links()[0];
    CHECK(row["status"].asString() == "missing");
    CHECK(row["missing"].asString().find("mo_2.") != std::string::npos);
    auto broken = requireError(f.call("rack.capture.refresh", *json::parse(R"({"item":"it_1"})")));
    CHECK(broken.code == "rack.capture_broken");
    f.run("rack.remove", R"({"rack": "rk_1"})");
    row = f.links(R"({"rack": "rk_1"})")[0];
    CHECK(row["status"].asString() == "missing");
    CHECK(requireError(f.call("rack.capture.refresh", *json::parse(R"({"item":"it_1"})"))).code ==
          "rack.capture_broken");
    // The notes stay playable and detach still works.
    f.run("rack.capture.detach", R"({"item": "it_1"})");
    CHECK(f.links().size() == 0);
}

TEST_CASE("rack capture link: a take on the track its rack hears never hears itself") {
    Fixture f;
    f.rack();
    // Printed onto the Notes track inside the window it rendered.
    auto r = f.capture("tr_1", 0);
    const auto take = id(r["take"]);
    const auto before = f.notesOf(take).sequence;
    CHECK(f.links()[0]["status"].asString() == "current");
    f.run("rack.capture.refresh", R"({"item": "it_1"})");
    CHECK(f.notesOf(take).sequence == before);
    CHECK(f.links()[0]["status"].asString() == "current");
}

TEST_CASE("rack capture link: another copy on the input track is reported before refresh") {
    Fixture f;
    f.rack();
    f.capture("tr_1", 0);
    f.run("item.duplicate", R"({"item":"it_1"})");
    f.run("item.set", R"({"item":"it_2","position":1})");
    auto links = f.links();
    REQUIRE(links.size() == 2);
    CHECK(links[0].find("warning"));
    CHECK(links[1].find("warning"));
    f.run("item.set", R"({"item":"it_2","mute":true})");
    CHECK_FALSE(f.links()[0].find("warning"));
}

TEST_CASE("rack capture link: save and reopen keep the link and its fingerprints") {
    Fixture f;
    f.rack();
    f.capture();
    f.held({model::Kind::Track, 1}, 0, 67);
    auto before = f.links();
    CHECK(before[0]["status"].asString() == "stale");
    auto where = json::Value::object({{"path", (f.dir / "linked.json").string()}});
    REQUIRE(f.call("project.save", where));
    f.run("project.new");
    CHECK(f.links().size() == 0);
    REQUIRE(f.call("project.open", where));
    auto after = f.links();
    REQUIRE(after.size() == before.size());
    CHECK(json::writeCompact(after[0]) == json::writeCompact(before[0]));
    f.run("rack.capture.refresh", R"({"item": "it_1"})");
    CHECK(f.links()[0]["status"].asString() == "current");
    REQUIRE(f.call("project.save", where));
    REQUIRE(f.call("project.open", where));
    CHECK(f.links()[0]["status"].asString() == "current");
}

TEST_CASE("rack capture link: a duplicate is a second consumer of the same rack") {
    Fixture f;
    f.rack();
    f.capture();
    f.run("item.duplicate", R"({"item": "it_1"})");
    auto rows = f.links(R"({"rack": "rk_1"})");
    REQUIRE(rows.size() == 2);
    CHECK(rows[0]["status"].asString() == "current");
    CHECK(rows[1]["status"].asString() == "current");
    CHECK(rows[0]["take"].asString() != rows[1]["take"].asString());
}

TEST_CASE(
    "rack capture link: an async refresh matches the sync one and fails when the state "
    "changes") {
    for (int change = 0; change <= 2; ++change) {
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
        const auto take = id(f.capture()["take"]);
        f.held({model::Kind::Track, 1}, 0, 67);
        auto job = f.run("rack.capture.refresh", R"({"item": "it_1", "async": true})");
        {
            std::unique_lock lock(mutex);
            cv.wait(lock, [&] { return entered; });
        }
        if (change == 1) f.run("module.add", R"({"rack": "rk_1", "type": "vca"})");
        if (change == 2) f.edit(take);
        const auto version = f.app->head().version;
        {
            std::lock_guard lock(mutex);
            release = true;
            cv.notify_all();
        }
        {
            std::unique_lock lock(mutex);
            cv.wait(lock, [&] { return finished; });
        }
        f.bus->flushJobEvents();
        auto state = requireValue(f.bus->jobs().status(job["job"].asString()));
        if (change == 0) {
            REQUIRE(state["status"].asString() == "done");
            CHECK(f.pitches(take) == std::set<int>{60, 64, 67});
            CHECK(f.links()[0]["status"].asString() == "current");
            f.run("history.undo");
            CHECK(f.pitches(take) == std::set<int>{60, 64});
        } else {
            CHECK(state["status"].asString() == "failed");
            CHECK(state["error"]["code"].asString() ==
                  (change == 1 ? "rack.capture_stale" : "rack.capture_edited"));
            CHECK(f.app->head().version == version);
        }
    }
}

TEST_CASE("rack capture link: async refresh refuses a transaction; sync joins a batch") {
    Fixture f;
    f.rack();
    f.capture();
    f.held({model::Kind::Track, 1}, 0, 67);
    auto args = json::Value::object({{"steps", json::Value::array()}});
    args["steps"].push_back(
        json::Value::object({{"command", "rack.capture.refresh"},
                             {"args", json::Value::object({{"item", "it_1"}, {"async", true}})}}));
    const auto refused = requireError(f.call("batch", args));
    REQUIRE_FALSE(refused.details.empty());
    CHECK(refused.details[0].code == "batch.not_transactional");
    args["steps"].asArray()[0]["args"]["async"] = false;
    REQUIRE(f.call("batch", args));
    CHECK(f.links()[0]["status"].asString() == "current");
}

TEST_CASE("rack capture link: changing a custom module's code marks the performance stale") {
    Fixture f;
    f.rack();
    auto install = [&](int pitch) {
        std::string program = R"(#include <supple/script.h>
struct LinkedPulse : Module {
    static constexpr ModuleInfo info = {.name = "Pulse", .id = "com.example.pulse", .vendor = "Example", .description = "Play a pulse."};
    Output pitch = pitchOut("Pitch");
    Output gate = gateOut("Gate");
    void process(int frames) {
        for (int i = 0; i < frames; ++i) {
            gate[0][i] = 1;
            pitch[0][i] = )" + std::to_string(pitch) +
                              R"(;
        }
    }
};
)";
        auto out = requireValue(
            f.call("module.write", json::Value::object({{"name", "pulse"}, {"source", program}})));
        INFO(json::writeCompact(out));
        REQUIRE(out["ok"] == true);
    };
    install(0);
    f.run("module.add", R"({"rack":"rk_1","type":"com.example.pulse"})");
    auto captured = f.run(
        "rack.capture",
        R"({"rack":"rk_1","track":"tr_2","pitch":"mo_3.pitch","gate":"mo_3.gate","beats":1,"link":true})");
    auto before = f.links().at(0);
    CHECK(before["status"] == "current");
    install(1);
    auto after = f.links().at(0);
    REQUIRE(after["status"] == "stale");
    CHECK(after["state_hash"] != before["state_hash"]);
    requireValue(f.call(
        "rack.capture.refresh",
        json::Value::object({{"take", captured["take"]}, {"expect_hash", after["state_hash"]}})));
    CHECK(f.pitches(id(captured["take"])) == std::set<int>{72});
}

TEST_CASE("rack capture link: a linked port capture keeps its port and its file's hash") {
    Fixture f;
    f.rack();
    auto r = f.captureSignal();
    CHECK(r["linked"].asBool());
    CHECK(r["signal"].asString() == "pitch");
    const auto take = id(r["take"]);
    const auto& kept = f.app->head().takes.find(take)->rackCapture;
    REQUIRE(kept);
    CHECK(kept->kind == "audio");
    CHECK(kept->ports == std::map<std::string, std::string>{{"audio", "mo_2.pitch"}});
    CHECK(kept->beats == 4);
    CHECK_FALSE(kept->quantize);
    CHECK(kept->notes == "voice v; 1: C4:q E4:q r:h");
    CHECK(kept->outputHash == f.mediaOf(take).hash);
    auto rows = f.links();
    REQUIRE(rows.size() == 1u);
    CHECK(rows[0]["kind"].asString() == "audio");
    CHECK(rows[0]["status"].asString() == "current");
    CHECK(rows[0]["ports"]["audio"].asString() == "mo_2.pitch");
    // Without link nothing is kept; with pitch, gate or quantize, port is still refused.
    auto plain = f.run("rack.capture", R"({"rack": "rk_1", "port": "mo_2.gate",
        "track": "tr_2", "beats": 2, "at": 16})");
    CHECK_FALSE(plain.find("linked"));
    CHECK_FALSE(f.app->head().takes.find(id(plain["take"]))->rackCapture);
    CHECK(requireError(f.call("rack.capture", *json::parse(R"({"rack": "rk_1",
        "port": "mo_2.gate", "quantize": 0.25, "track": "tr_2", "link": true})")))
              .code == "rack.capture_ports");
    CHECK(f.links().size() == 1);
    // One undo step, link and all; the file stays for redo.
    const auto path = f.file(f.mediaOf(take));
    f.run("history.undo");
    f.run("history.undo");
    CHECK(f.links().size() == 0);
    CHECK(std::filesystem::exists(path));
}

TEST_CASE("rack capture link: an audio refresh writes a new file into the same take") {
    Fixture f;
    f.rack();
    auto r = f.captureSignal();
    const auto take = id(r["take"]), item = id(r["item"]);
    const auto before = f.mediaOf(take);
    const auto oldSource = *f.app->head().takes.find(take)->source;
    const auto position = f.app->head().items.find(item)->position;
    const auto length = f.app->head().items.find(item)->length;
    // The rack now hears a held G4: stale inputs, and a refresh hears it.
    f.held({model::Kind::Track, 1}, 0, 67);
    auto row = f.links()[0];
    CHECK(row["status"].asString() == "stale");
    CHECK(row["changed"].at(0).asString() == "inputs");
    const auto files = f.wavs();
    auto done = f.run("rack.capture.refresh", R"({"item": "it_1"})");
    CHECK(done["take"].asString() == take.str());
    CHECK(done["item"].asString() == item.str());
    CHECK(done["signal"].asString() == "pitch");
    CHECK(done["frames"].asInt() == before.frames);
    const auto after = f.mediaOf(take);
    CHECK(after.hash != before.hash);
    CHECK(f.app->head().takes.find(take)->rackCapture->outputHash == after.hash);
    CHECK(f.links()[0]["status"].asString() == "current");
    CHECK(f.app->head().items.find(item)->position == position);
    CHECK(f.app->head().items.find(item)->length == length);
    CHECK(f.wavs() == files + 1);
    CHECK(std::filesystem::exists(f.file(before)));
    CHECK(f.noPending());
    // Undo gives the take its first file back, and redo the second.
    f.run("history.undo");
    CHECK(*f.app->head().takes.find(take)->source == oldSource);
    CHECK(f.mediaOf(take).hash == before.hash);
    CHECK(f.links()[0]["status"].asString() == "stale");
    f.run("history.redo");
    CHECK(f.mediaOf(take).hash == after.hash);
    CHECK(f.links()[0]["status"].asString() == "current");
    CHECK(f.wavs() == files + 1);
}

TEST_CASE("rack capture link: an audio refresh's redo reads its file and never renders") {
    Fixture f;
    f.rack();
    const auto take = id(f.captureSignal()["take"]);
    f.held({model::Kind::Track, 1}, 0, 67);
    f.run("rack.capture.refresh", R"({"item": "it_1"})");
    const auto refreshed = f.mediaOf(take);
    const auto files = f.wavs();
    f.run("history.undo");
    f.run("history.redo");
    CHECK(f.mediaOf(take).hash == refreshed.hash);
    CHECK(f.mediaOf(take).path == refreshed.path);
    CHECK(f.wavs() == files);
    CHECK(f.links()[0]["status"].asString() == "current");
    // The edit log holds the file's reference: the internal commit replays from its arguments
    // alone, and refuses a file that is no longer the one the refresh wrote.
    const auto head = f.app->head();
    auto commit = json::Value::object({{"take", take.str()},
                                       {"media", model::toJson(refreshed)},
                                       {"link", model::toJson(*head.takes.find(take)->rackCapture)},
                                       {"expect", f.links()[0]["state_hash"]},
                                       {"voices", std::int64_t{0}},
                                       {"peak", 0.0},
                                       {"discarded", false},
                                       {"warnings", json::Value::array()}});
    std::filesystem::remove(f.file(refreshed));
    auto gone = requireError(f.call("rack.capture.refresh.commit", commit));
    CHECK(gone.code == "rack.capture_media");
    CHECK(f.wavs() == files - 1);
}

TEST_CASE("rack capture link: an audio take whose samples changed is protected") {
    Fixture f;
    f.rack();
    const auto take = id(f.captureSignal()["take"]);
    f.held({model::Kind::Track, 1}, 0, 67);
    // Replace the take's samples by hand: another file, as a consolidate or relink would.
    auto tx = requireValue(f.app->beginTransaction(origin, "Replace"));
    auto other = f.mediaOf(take);
    other.hash = "sha256:" + std::string(64, '0');
    const auto replaced = f.app->txn().create(other);
    f.app->txn().modify<model::Take>(take, [&](model::Take& t) { t.source = replaced; });
    REQUIRE(f.app->commitTransaction(tx));
    CHECK(f.links()[0]["status"].asString() == "edited");
    auto refused = requireError(f.call("rack.capture.refresh", *json::parse(R"({"item":"it_1"})")));
    CHECK(refused.code == "rack.capture_edited");
    CHECK(refused.path == "/args/discard_edits");
    CHECK(*f.app->head().takes.find(take)->source == replaced);
    SUBCASE("discard") {
        auto done = f.run("rack.capture.refresh", R"({"item": "it_1", "discard_edits": true})");
        CHECK(done["discarded_edits"].asBool());
        CHECK(f.links()[0]["status"].asString() == "current");
        f.run("history.undo");
        CHECK(*f.app->head().takes.find(take)->source == replaced);
    }
    SUBCASE("detach") {
        f.run("rack.capture.detach", R"({"item": "it_1"})");
        CHECK_FALSE(f.app->head().takes.find(take)->rackCapture);
        CHECK(*f.app->head().takes.find(take)->source == replaced);
        CHECK(f.links().size() == 0);
    }
}

TEST_CASE(
    "rack capture link: an audio refresh in a batch or script that rolls back leaves no file") {
    const char* refresh = R"({"command":"rack.capture.refresh","args":{"item":"it_1"}})";
    SUBCASE("a later batch step fails") {
        Fixture f;
        f.rack();
        const auto take = id(f.captureSignal()["take"]);
        f.held({model::Kind::Track, 1}, 0, 67);
        const auto source = *f.app->head().takes.find(take)->source;
        const auto version = f.app->head().version;
        const auto files = f.wavs();
        auto failed =
            f.call("batch", *json::parse(std::string(R"({"steps":[)") + refresh +
                                         R"(,{"command":"track.set","args":{"track":"tr_9"}}]})"));
        REQUIRE_FALSE(failed);
        CHECK(failed.error().code == "batch.step_failed");
        CHECK(f.app->head().version == version);
        CHECK(*f.app->head().takes.find(take)->source == source);
        CHECK(f.wavs() == files);
        CHECK(f.noPending());
        CHECK(f.links()[0]["status"].asString() == "stale");
    }
    SUBCASE("a script's q.batch fails after it") {
        Fixture f;
        f.app->attachCommands(*f.bus);
        f.rack();
        f.captureSignal();
        f.held({model::Kind::Track, 1}, 0, 67);
        const auto files = f.wavs();
        auto failed =
            f.call("script.run", json::Value::object({{"code",
                                                       "q.batch('refresh', function()\n"
                                                       "  q.rack.capture.refresh{item='it_1'}\n"
                                                       "  error('stop')\nend)"}}));
        REQUIRE_FALSE(failed);
        CHECK(f.wavs() == files);
        CHECK(f.noPending());
    }
    SUBCASE("the batch commits: the file stays through undo and redo") {
        Fixture f;
        f.rack();
        const auto take = id(f.captureSignal()["take"]);
        f.held({model::Kind::Track, 1}, 0, 67);
        const auto files = f.wavs();
        REQUIRE(f.call("batch", *json::parse(std::string(R"({"steps":[)") + refresh + "]}")));
        const auto path = f.file(f.mediaOf(take));
        CHECK(f.wavs() == files + 1);
        f.run("history.undo");
        CHECK(std::filesystem::exists(path));
        f.run("history.redo");
        CHECK(f.file(f.mediaOf(take)) == path);
        CHECK(f.links()[0]["status"].asString() == "current");
        CHECK(f.noPending());
    }
}

TEST_CASE("rack capture link: an async audio refresh publishes once, or leaves nothing") {
    for (int change = 0; change <= 1; ++change) {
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
        const auto take = id(f.captureSignal()["take"]);
        f.held({model::Kind::Track, 1}, 0, 67);
        const auto files = f.wavs();
        auto job = f.run("rack.capture.refresh", R"({"item": "it_1", "async": true})");
        {
            std::unique_lock lock(mutex);
            cv.wait(lock, [&] { return entered; });
        }
        if (change == 1) f.run("module.add", R"({"rack": "rk_1", "type": "vca"})");
        const auto version = f.app->head().version;
        {
            std::lock_guard lock(mutex);
            release = true;
            cv.notify_all();
        }
        {
            std::unique_lock lock(mutex);
            cv.wait(lock, [&] { return finished; });
        }
        f.bus->flushJobEvents();
        auto state = requireValue(f.bus->jobs().status(job["job"].asString()));
        if (change == 0) {
            REQUIRE(state["status"].asString() == "done");
            CHECK(f.links()[0]["status"].asString() == "current");
            CHECK(f.wavs() == files + 1);
            CHECK(f.app->head().takes.find(take)->rackCapture->outputHash == f.mediaOf(take).hash);
        } else {
            CHECK(state["status"].asString() == "failed");
            CHECK(state["error"]["code"].asString() == "rack.capture_stale");
            CHECK(f.app->head().version == version);
            CHECK(f.wavs() == files);
        }
        CHECK(f.noPending());
    }
}

TEST_CASE("rack capture link: the listing names the take's consumers, MIDI and audio") {
    Fixture f;
    f.rack();
    // MIDI onto the Notes track: rk_1's Notes module plays it, and a score reads it as a part.
    auto notes = f.capture("tr_1", 8);
    f.run("music.write", R"x({"part": "it_1", "source": "note(part())", "new_track": true})x");
    auto via = [](json::Value row, const char* kind) {
        std::vector<json::Value> out;
        for (const auto& c : row["consumers"].asArray())
            if (c.find("via")->asString() == kind) out.push_back(c);
        return out;
    };
    auto row = f.links()[0];
    REQUIRE(via(row, "notes").size() == 1);
    CHECK(via(row, "notes")[0]["rack"].asString() == "rk_1");
    CHECK(via(row, "notes")[0]["module"].asString() == "mo_2");
    REQUIRE(via(row, "music_part").size() == 1);
    CHECK(via(row, "music_part")[0]["status"].asString() == "current");
    CHECK(via(row, "music_input").empty());
    // Audio on tr_2: a score reads it as input; an In module hears tr_2 through a route.
    auto audio = f.captureSignal("tr_2", 16);
    f.run("music.write",
          json::writeCompact(json::Value::object({{"input", audio["item"]},
                                                  {"source", "emit(sample(t),0,1,1)"},
                                                  {"length", 1},
                                                  {"new_track", true}})));
    f.run("module.add", R"({"rack": "rk_1", "type": "in"})");
    auto tx = requireValue(f.app->beginTransaction(origin, "Route"));
    model::Route route;
    route.from.track = model::Id{model::Kind::Track, 2};
    route.to.module = model::Id{model::Kind::Module, 3};
    f.app->txn().create(route);
    REQUIRE(f.app->commitTransaction(tx));
    auto rows = f.links(R"({"track": "tr_2"})");
    REQUIRE(rows.size() == 1);
    REQUIRE(via(rows[0], "music_input").size() == 1);
    CHECK(via(rows[0], "music_input")[0]["status"].asString() == "current");
    REQUIRE(via(rows[0], "route").size() == 1);
    CHECK(via(rows[0], "route")[0]["module"].asString() == "mo_3");
    CHECK(via(rows[0], "notes").empty());
    // A refresh changes the take, not its consumers: the score's input now reads changed.
    f.held({model::Kind::Track, 1}, 0, 67);
    f.run("rack.capture.refresh",
          json::writeCompact(json::Value::object({{"item", audio["item"]}})));
    rows = f.links(R"({"track": "tr_2"})");
    CHECK(via(rows[0], "music_input")[0]["status"].asString() == "changed");
    f.run("rack.capture.refresh",
          json::writeCompact(json::Value::object({{"item", notes["item"]}})));
    CHECK(via(f.links(R"({"track": "tr_1"})")[0], "music_part")[0]["status"].asString() ==
          "changed");
}

TEST_CASE("rack capture link: merge remaps ports and replays a refresh across id collisions") {
    Fixture f;
    f.rack();
    f.run("branch.create", R"({"name":"print"})");
    f.run("module.add", R"({"rack":"rk_1","type":"notes"})");
    auto capture = f.run(
        "rack.capture",
        R"({"rack":"rk_1","pitch":"mo_3.pitch","gate":"mo_3.gate","beats":4,"notes":"voice v; 1: C4:q E4:q r:h","track":"tr_2","link":true})");
    requireValue(f.call("rack.capture.refresh", json::Value::object({{"take", capture["take"]}})));
    f.run("branch.switch", R"({"name":"main"})");
    f.run("module.add", R"({"rack":"rk_1","type":"vca"})");
    f.capture("tr_2", 12);
    f.run("branch.merge", R"({"from":"print"})");
    auto rows = f.links();
    REQUIRE(rows.size() == 2);
    const auto take = id(rows[0]["take"]);
    const auto& link = *f.app->head().takes.find(take)->rackCapture;
    CHECK(link.ports.at("pitch") == "mo_4.pitch");
    CHECK(link.ports.at("gate") == "mo_4.gate");
    requireValue(f.call("rack.capture.refresh", json::Value::object({{"take", take.str()}})));
    CHECK(f.pitches(take) == std::set<int>{60, 64});
}
