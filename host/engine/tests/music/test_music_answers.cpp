// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// An answer keeps the recording it was written against and remembers which item that was. A new
// lead only marks its answers as changed. They follow it when somebody asks, all or none.
#include <filesystem>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "music/music_fixture.h"
#include "music/music_jobs.h"
#include "supple/audio/audio_file.h"

namespace {
using namespace supple;
using namespace music_fixture;
namespace fs = std::filesystem;
using Ids = std::vector<std::string>;
using Found = std::set<std::string>;
using Notes = std::vector<std::pair<int, int>>;  // pitch, velocity
using Levels = std::vector<double>;

// Two beats at 120 bpm are 48000 frames. The levels are exact in binary, so each kind of answer
// shows which lead it heard.
constexpr const char* kQuiet = "emit(.25, 0, 2, 1)";
constexpr const char* kLoud = "emit(.5, 0, 2, 1)";
constexpr const char* kEcho = "emit(sample(t), 0, 2, 1)";
// Hears the lead and plays the same two notes whatever its level.
constexpr const char* kPickup = R"lua(local _, peak = level(.1, .1)
assert(peak > .2)
note(0, 60, 1, 90) note(1, 62, 1, 90))lua";
constexpr const char* kDuck = R"lua(local _, peak = level(.1, .1)
curve(0, -8 * peak) curve(1, -8 * peak))lua";
constexpr const char* kSung = R"lua(for _, n in ipairs(part()) do
    emit(sample(t), n.beat, n.duration, 1)
end)lua";

struct AnswerRig : Rig {
    using Rig::Rig;

    Result<Value> send(const std::string& command, const Value& args) {
        return bus->execute({command, args, origin});
    }
    Value ask(const std::string& command, const Value& args = Value::object()) {
        INFO(command);
        return requireValue(send(command, args));
    }
    static Value ref(const std::string& target) {
        return Value::object({{target.starts_with("ai_") ? "automation_item" : "item", target}});
    }
    static Value with(Value args, const char* key, Value value) {
        args[key] = std::move(value);
        return args;
    }

    // --- the song ---------------------------------------------------------------------------
    static Value score(const char* source, const std::string& from = "none") {
        return Value::object(
            {{"new_track", true}, {"length", 2}, {"source", source}, {"input", from}});
    }
    std::string write(const Value& args) { return ask("music.write", args)["item"].asString(); }
    void play(const std::string& lead, const char* source) {
        ask("music.write", with(ref(lead), "source", source));
    }
    void trim(const std::string& lead, double length) {
        ask("item.set", with(ref(lead), "length", length));
    }
    // An audio echo, a MIDI pickup and a fader, each on its own track. The fader chose the lead.
    // The echo borrowed the fader's recording and the pickup borrowed the echo's.
    Ids answers(const std::string& lead) {
        const auto track = run("track.add", R"({"name":"Pad"})")["track"];
        auto lane =
            requireValue(json::parse(R"({"param":"volume","points":[{"beat":0,"value":0}]})"));
        lane["track"] = track;
        const auto fader =
            ask("music.automate", Value::object({{"env", ask("env.add", lane)["env"]},
                                                 {"length", 2},
                                                 {"source", kDuck},
                                                 {"input", lead}}))["automation_item"]
                .asString();
        const auto echo = write(score(kEcho, "saved:" + fader));
        const auto pickup = write(score(kPickup, "saved:" + get(echo)["take"].asString()));
        return {echo, pickup, fader};
    }
    void edit(const std::string& item, const char* ops) {
        ask("midi.edit", with(ref(item), "ops", requireValue(json::parse(ops))));
    }
    void reopen() {
        const auto path = (dir.path / "song" / "song.json").string();
        ask("project.save", Value::object({{"path", path}, {"history", true}}));
        CHECK_FALSE(ask("project.open", Value::object({{"path", path}})).find("warnings"));
    }

    // --- what an answer says about its input ------------------------------------------------
    Value get(const std::string& target) { return ask("music.get", ref(target)); }
    std::vector<Value> read(const Ids& targets) {
        std::vector<Value> out;
        for (const auto& target : targets) out.push_back(get(target));
        return out;
    }
    // Everything but the comparison with the live item.
    std::vector<Value> saved(const Ids& targets) {
        auto out = read(targets);
        for (auto& row : out) row.asObject().erase("input");
        return out;
    }
    static Value facts(const Value& row) {
        const auto* bound = row.find("input");
        REQUIRE(bound);
        auto out = Value::object();
        for (const char* key : {"hash", "first_frame", "frames", "range_hash", "item", "status",
                                "current_hash", "notice"})
            if (const auto* value = bound->find(key)) out[key] = *value;
        return out;
    }
    Value input(const std::string& target) { return facts(get(target)); }
    // The lead as a new score would hear it now.
    Value live(const std::string& lead) {
        auto args = score(kEcho, lead);
        args.asObject().erase("new_track");
        return facts(ask("music.check", args));
    }
    Found found(const Value& filter) {
        auto listed = ask("music.list", filter);
        Found out;
        for (auto& row : listed["scores"].asArray()) {
            const auto name = row[row.find("item") ? "item" : "automation_item"].asString();
            CHECK(out.insert(name).second);
            CHECK(facts(row) == input(name));
        }
        CHECK(listed["total"].asInt() == static_cast<std::int64_t>(out.size()));
        return out;
    }
    static Value reading(const std::string& lead) { return Value::object({{"input", lead}}); }

    // --- revisions --------------------------------------------------------------------------
    // Every guard comes from music.list, as a caller following a new lead would read them.
    Value refresh(const Ids& targets) {
        auto listed = run("music.list");
        auto scores = Value::array();
        for (const auto& target : targets) {
            auto guarded = ref(target);
            for (auto& row : listed["scores"].asArray()) {
                const auto* name = row.find(guarded.asObject().begin()->key);
                if (!name || *name != target) continue;
                guarded["expect_hash"] = row["recipe_hash"];
                if (const auto* midi = row.find("midi_hash")) guarded["expect_midi_hash"] = *midi;
                // A lead that cannot be read now has none. Offer the saved one.
                const auto* now = row["input"].find("current_hash");
                guarded["expect_input_hash"] = now ? *now : row["input"]["range_hash"];
            }
            REQUIRE_MESSAGE(guarded.find("expect_hash"), target);
            scores.push_back(std::move(guarded));
        }
        return Value::object({{"scores", std::move(scores)}, {"refresh_input", true}});
    }
    // Run something that must leave the project and its media folder alone.
    Result<Value> still(const std::string& command, const Value& args) {
        const auto version = app->head().version;
        const auto files = media();
        auto result = send(command, args);
        CHECK(app->head().version == version);
        CHECK(media() == files);
        return result;
    }
    Value dry(const Value& args) {
        auto result = requireValue(still("music.revise", args));
        CHECK(result["written"] == 0);
        REQUIRE(result["scores"].size() == args.find("scores")->size());
        return result;
    }
    Value revise(const Value& args) {
        auto result = ask("music.revise", with(args, "dry_run", false));
        CHECK(result["ready"] == true);
        REQUIRE(result["scores"].size() == args.find("scores")->size());
        return result;
    }
    // Refused at this row, with nothing moved and no file left behind.
    Error refused(const Value& args, int index) {
        auto error = requireError(still("music.revise", with(args, "dry_run", false)));
        INFO(error.path);
        CHECK(error.path.find("/scores/" + std::to_string(index)) != std::string::npos);
        return error;
    }

    // --- what is heard ----------------------------------------------------------------------
    double sound(const std::string& item, std::size_t frame = 4800) {
        auto played = ask("music.preview", with(ref(item), "preview", false));
        const auto audio = requireValue(audio::readAudio(played["path"].asString()));
        REQUIRE(audio.channels.at(0).size() > frame);
        return static_cast<double>(audio.channels[0][frame]);
    }
    static model::Id id(const std::string& text) {
        const auto parsed = model::Id::parse(text);
        REQUIRE_MESSAGE(parsed.has_value(), text);
        return *parsed;
    }
    Notes notes(const std::string& item) const {
        const auto& song = app->head();
        const auto* it = song.items.find(id(item));
        REQUIRE(it);
        REQUIRE(it->activeTake.has_value());
        const auto* midi = song.midi.find(*song.takes.find(*it->activeTake)->source);
        REQUIRE(midi);
        Notes out;
        for (const auto& n : midi->sequence.notes) out.emplace_back(n.pitch, n.velocity);
        return out;
    }
    Levels levels(const std::string& drawing) const {
        const auto* ai = app->head().autoItems.find(id(drawing));
        REQUIRE(ai);
        Levels out;
        for (const auto& p : ai->points) out.push_back(p.value);
        return out;
    }
    Found media() const {
        Found out;
        std::error_code ec;
        for (const auto& file : fs::directory_iterator(app->mediaDir(), ec))
            out.insert(file.path().filename().string());
        return out;
    }
};

TEST_CASE_FIXTURE(AnswerRig, "music answers: a new lead reaches an echo, a pickup and a fader") {
    const auto lead = write(score(kQuiet));
    const auto song = answers(lead);
    const auto &echo = song[0], &pickup = song[1], &fader = song[2];
    auto first = live(lead);
    CHECK(first["hash"] == get(lead)["recipe"]["output_hash"]);
    CHECK(first["item"] == lead);
    CHECK(first["frames"] == 48000);
    CHECK(first["range_hash"].asString().starts_with("sha256:"));
    CHECK(first["status"] == "current");
    for (const auto& answer : song) {
        CAPTURE(answer);
        CHECK(input(answer) == first);
        CHECK(first["current_hash"] == first["range_hash"]);
        CHECK(get(answer)["recipe"]["input"]["item"] == lead);
    }
    edit(pickup, R"([{"op":"velocity","notes":[1],"velocity":40}])");
    const Notes byHand{{60, 90}, {62, 40}};
    REQUIRE(notes(pickup) == byHand);
    const auto written = saved(song);

    play(lead, kLoud);
    auto now = live(lead);
    REQUIRE(now["range_hash"] != first["range_hash"]);
    CHECK(found(reading(lead)) == Found(song.begin(), song.end()));
    for (const auto& answer : song) {
        CAPTURE(answer);
        auto heard = input(answer);
        CHECK(heard["status"] == "changed");
        CHECK(heard["range_hash"] == first["range_hash"]);
        CHECK(heard["current_hash"] == now["range_hash"]);
    }
    CHECK(saved(song) == written);
    // Generating an answer again is not a request for the new lead.
    ask("music.write", ref(echo));
    ask("music.automate", ref(fader));
    CHECK(input(echo)["status"] == "changed");
    CHECK(input(fader)["status"] == "changed");
    CHECK(sound(echo) == .25);
    CHECK(levels(fader) == Levels{-2, -2});

    bool reopened = false;
    SUBCASE("live") {}
    SUBCASE("saved and reopened before the undo and the redo") { reopened = true; }
    const auto before = read(song);
    const auto played = get(lead);
    const auto args = refresh(song);
    auto planned = dry(args);
    CHECK(planned["ready"] == true);
    for (const auto& row : planned["scores"].asArray()) CHECK_FALSE(row.find("error"));
    CHECK(read(song) == before);

    auto made = revise(args);
    const auto after = read(song);
    for (std::size_t i = 0; i < song.size(); ++i) {
        CAPTURE(song[i]);
        auto score = after[i], was = before[i];
        CHECK(facts(score) == now);
        CHECK(score["recipe"]["source"] == was["recipe"]["source"]);
        CHECK(score["recipe_hash"] == *made["scores"].at(i).find("recipe_hash"));
        // The pickup is written as before. Only the recording behind it is new.
        CHECK((score["recipe"]["output_hash"] == was["recipe"]["output_hash"]) == (i == 1));
    }
    CHECK(sound(echo) == .5);
    CHECK(levels(fader) == Levels{-4, -4});
    CHECK(notes(pickup) == byHand);
    CHECK(get(pickup)["modified"] == true);
    CHECK(get(lead) == played);

    if (reopened) reopen();
    run("history.undo");
    CHECK(read(song) == before);
    CHECK(levels(fader) == Levels{-2, -2});
    CHECK(sound(echo) == .25);
    if (reopened) reopen();
    run("history.redo");
    CHECK(read(song) == after);
    CHECK(notes(pickup) == byHand);
    CHECK(sound(echo) == .5);
}

TEST_CASE_FIXTURE(AnswerRig, "music answers: a trim is a new reading of the same recording") {
    const auto lead = write(score(kQuiet));
    const auto song = answers(lead);
    const auto whole = input(song[0]);
    trim(lead, 1);
    auto now = live(lead);
    CHECK(now["hash"] == *whole.find("hash"));
    CHECK(now["frames"] == 24000);
    CHECK(now["range_hash"] != *whole.find("range_hash"));
    for (const auto& answer : song) {
        CAPTURE(answer);
        auto heard = input(answer);
        CHECK(heard["status"] == "changed");
        CHECK(heard["frames"] == 48000);
        CHECK(heard["range_hash"] == *whole.find("range_hash"));
        CHECK(heard["current_hash"] == now["range_hash"]);
    }
    run("history.undo");
    CHECK(input(song[0]) == whole);
    run("history.redo");

    auto args = refresh(song);
    int row = 1;
    bool stale = true;
    SUBCASE("one guard names the reading before the trim") {
        args["scores"].asArray()[1]["expect_input_hash"] = *whole.find("range_hash");
        auto planned = dry(args);
        CHECK(planned["ready"] == false);
        CHECK_FALSE(planned["scores"].at(0).find("error"));
        const auto* error = planned["scores"].at(1).find("error");
        REQUIRE(error);
        CHECK(*error->find("code") == "music.stale");
        CHECK_FALSE(planned["scores"].at(2).find("error"));
    }
    SUBCASE("the lead is trimmed again after the guards were read") {
        trim(lead, 1.5);
        row = 0;
    }
    SUBCASE("one guard is missing") {
        args["scores"].asArray()[1].asObject().erase("expect_input_hash");
        stale = false;
    }
    const auto before = read(song);
    const auto error = refused(args, row);
    if (stale) CHECK(error.code == "music.stale");
    CHECK(read(song) == before);

    trim(lead, 1);
    revise(refresh(song));
    for (const auto& answer : song) CHECK(input(answer) == now);
    CHECK(sound(song[0], 4800) == .25);
    CHECK(sound(song[0], 36000) == 0);  // past the trimmed end
}

TEST_CASE_FIXTURE(AnswerRig, "music answers: one score chooses a lead again under a guard") {
    const auto lead = write(score(kQuiet));
    const auto song = answers(lead);
    const auto old = input(song[0])["range_hash"];
    trim(lead, 1);
    const auto now = live(lead);
    const auto fresh = *now.find("range_hash");
    auto check = Value::object({{"input", lead}, {"source", kEcho}, {"length", 2}});
    CHECK(requireError(send("music.check", with(check, "expect_input_hash", old))).code ==
          "music.stale");
    CHECK(facts(ask("music.check", with(check, "expect_input_hash", fresh))) == now);
    for (const std::size_t i : {0u, 2u}) {
        CAPTURE(song[i]);
        const char* command = i == 2 ? "music.automate" : "music.write";
        const auto args = with(ref(song[i]), "input", lead);
        const auto before = get(song[i]);
        CHECK(requireError(still(command, with(args, "expect_input_hash", old))).code ==
              "music.stale");
        CHECK(get(song[i]) == before);
        ask(command, with(args, "expect_input_hash", fresh));
        CHECK(input(song[i]) == now);
    }
    CHECK(input(song[1])["status"] == "changed");  // nobody asked the pickup
}

TEST_CASE_FIXTURE(AnswerRig, "music answers: find readers by lead, part, kind and track") {
    const auto lead = write(score(kQuiet)), other = write(score(kLoud));
    const auto song = answers(lead);
    const auto solo = write(score(kEcho, other));
    const auto part = run("item.add", R"({"track":"tr_1","position":0,
                            "notation":"voice v; 1: C4:q D4:q E4:q F4:q"})")["item"]
                          .asString();
    const auto sung = write(with(with(score(kSung, lead), "part", part), "length", 4));
    auto filter = [&](const std::string& from, const char* key, const Value& value) {
        return found(with(reading(from), key, value));
    };
    CHECK(found(reading(lead)) == Found{song[0], song[1], song[2], sung});
    CHECK(found(reading(other)) == Found{solo});
    CHECK(found(reading("it_999")).empty());
    CHECK(filter(lead, "kind", "audio") == Found{song[0], sung});
    CHECK(filter(lead, "kind", "midi") == Found{song[1]});
    CHECK(filter(lead, "kind", "automation") == Found{song[2]});
    CHECK(filter(lead, "track", get(sung)["track"]) == Found{sung});
    CHECK(filter(lead, "part", part) == Found{sung});
    CHECK(filter(other, "part", part).empty());

    // The two bindings are brought up to date separately or together.
    play(lead, kLoud);
    edit(part, R"([{"op":"move","notes":[0],"semitones":-2}])");
    const auto before = get(sung);
    auto args = refresh({sung});
    revise(args);
    CHECK(input(sung)["status"] == "current");
    CHECK(get(sung)["part"]["status"] == "changed");
    run("history.undo");
    CHECK(get(sung) == before);
    args["refresh_part"] = true;
    auto listed = ask("music.list", with(reading(lead), "part", part));
    args["scores"].asArray()[0]["expect_part_hash"] =
        *listed["scores"].at(0).find("part")->find("current_hash");
    revise(args);
    CHECK(input(sung)["status"] == "current");
    CHECK(get(sung)["part"]["status"] == "current");
}

TEST_CASE_FIXTURE(AnswerRig, "music answers: a lead that is gone can still be heard and found") {
    const auto lead = write(score(kQuiet));
    const auto song = answers(lead);
    const auto bound = input(song[0]);
    const auto written = saved(song);
    const char* status = "missing";
    SUBCASE("removed") { ask("item.remove", ref(lead)); }
    SUBCASE("now a MIDI take") {
        play(lead, "note(0, 60, 1)");
        status = "unavailable";
    }
    for (const bool reopened : {false, true}) {
        CAPTURE(reopened);
        if (reopened) reopen();
        CHECK(found(reading(lead)) == Found(song.begin(), song.end()));
        for (const auto& answer : song) {
            CAPTURE(answer);
            auto heard = input(answer);
            CHECK(heard["status"] == status);
            CHECK_FALSE(heard.find("current_hash"));
            CHECK(heard["item"] == lead);
            CHECK(heard["range_hash"] == *bound.find("range_hash"));
        }
        CHECK(saved(song) == written);
        CHECK(sound(song[0]) == .25);
    }
    CHECK(refused(refresh(song), 0).path.ends_with("/scores/0/expect_input_hash"));
    ask("music.write", ref(song[0]));  // the saved recording is enough to generate it again
    CHECK(get(song[0])["recipe"] == *written[0].find("recipe"));
    run("history.undo");
    run("history.undo");
    CHECK(input(song[0]) == bound);
}

TEST_CASE_FIXTURE(AnswerRig,
                  "music answers: changed playback timing is visible through an update") {
    const auto lead = write(score(kQuiet));
    const auto song = answers(lead);
    auto take = get(lead)["take"];
    CHECK_FALSE(input(song.front()).find("notice"));
    ask("take.set", Value::object({{"take", take}, {"playrate", 2}}));
    ask("item.set", with(ref(lead), "length", 1));
    auto timing = input(song.front());
    CHECK(timing["status"] == "current");
    REQUIRE(timing.find("notice"));
    CHECK(timing["notice"].asString().find("original recording") != std::string::npos);
    for (bool check : {true, false}) {
        auto change = refresh(song);
        auto result = check ? dry(change) : revise(change);
        REQUIRE(result["ready"] == true);
        for (auto& row : result["scores"].asArray())
            CHECK(row["input"]["notice"] == timing["notice"]);
    }
}

TEST_CASE_FIXTURE(AnswerRig, "music answers: sampling the same item again is an explicit write") {
    const auto lead = write(score(kQuiet));
    auto resample = with(with(ref(lead), "source", "emit(sample(t)*.5,0,2,1)"), "input", lead);
    ask("music.write", resample);
    CHECK(sound(lead) == .125);
    auto error = refused(refresh({lead}), 0);
    CHECK(error.hint.find("music.write") != std::string::npos);
    CHECK(error.path.ends_with("/scores/0/expect_input_hash"));
    ask("music.write", resample);
    CHECK(sound(lead) == .0625);
}

TEST_CASE_FIXTURE(AnswerRig,
                  "music answers: count the players still waiting after a group change") {
    const auto lead = write(score(kQuiet));
    const auto echo = write(score(kEcho, lead));
    const auto part = write(score("local _,p = level(0,.1) note(0,40+p*16,1,74)", lead));
    const auto dual = write(with(score(kSung, echo), "part", part));
    const auto band = answers(echo);
    play(lead, kLoud);
    auto result = revise(refresh({echo, part}));
    CHECK(result["pending_answers"] == 4);
    CHECK(input(dual)["status"] == "changed");
    CHECK(get(dual)["part"]["status"] == "changed");
    for (const auto& id : band) CHECK(input(id)["status"] == "changed");

    // Revising the same leads without changing their sound again still
    // reports the old answers. No one heard the new performance for us.
    CHECK(revise(refresh({echo, part}))["pending_answers"] == 4);
    CHECK(revise(refresh(band))["pending_answers"] == 0);
    CHECK(revise(refresh({echo, part}))["pending_answers"] == 1);
}

TEST_CASE_FIXTURE(AnswerRig, "music answers: a chain always reads an explicit saved performance") {
    const auto original = write(score(kQuiet));
    constexpr const char* line = R"lua(local amount=control("Amount",1,0,1)
emit(sample(t),0,2,amount))lua";
    const auto first = write(score(line, original));
    const auto second = write(score(line, first));
    const auto joint = refresh({first, second});
    CHECK_FALSE(dry(joint)["ready"].asBool());
    CHECK(refused(joint, 1).code == "music.input");
    auto change = with(joint, "refresh_input", false);
    change["controls"] = Value::object({{"Amount", .5}});
    CHECK(refused(change, 0).code == "music.input");
    for (auto& row : change["scores"].asArray()) row.asObject().erase("expect_input_hash");

    auto checked = dry(change);
    REQUIRE(checked["ready"] == true);
    auto proposed = checked["scores"].at(1);
    CHECK_FALSE(checked.find("pending_answers"));
    CHECK(proposed["input"]["status"] == "pending");
    CHECK_FALSE(proposed["input"].find("current_hash"));
    auto done = revise(change);
    CHECK(done["pending_answers"] == 1);
    auto actual = done["scores"].at(1);
    CHECK(actual["input"]["status"] == "changed");
    CHECK(actual["input"] == get(second)["input"]);
    CHECK(sound(second) == .125);
    CHECK(revise(refresh({second}))["pending_answers"] == 0);
    CHECK(sound(second) == .0625);
}

TEST_CASE_FIXTURE(AnswerRig,
                  "music answers: a guard checks the interval being read, including a saved one") {
    const auto lead = write(score(kQuiet));
    const auto echo = write(score(kEcho, lead));
    auto saved = get(echo);
    play(lead, kLoud);
    auto borrowed = score(kEcho, "saved:" + saved["take"].asString());
    auto guard = saved["input"]["range_hash"];
    auto current = live(lead)["range_hash"];
    auto retry = with(borrowed, "expect_input_hash", current);
    CHECK(requireError(still("music.write", retry)).code == "music.stale");
    CHECK(requireError(still("music.check", with(ref(echo), "expect_input_hash", current))).code ==
          "music.stale");
    CHECK(requireError(still("music.check", with(ref(lead), "expect_input_hash", guard))).code ==
          "music.input");
    auto copy = write(with(borrowed, "expect_input_hash", guard));
    CHECK(get(copy)["input"]["status"] == "changed");
    CHECK(sound(copy) == .25);
    revise(refresh({copy}));
    CHECK(sound(copy) == .5);
}

TEST_CASE("music answers: a finished job follows the lead it was shown or changes nothing") {
    for (const std::string change : {"mixer", "move", "trim", "take", "remove"}) {
        CAPTURE(change);
        music_fixture::PendingJobs queued;
        AnswerRig r(queued.options());
        music_fixture::PendingJobs::Hold hold{queued};
        const auto lead = r.write(AnswerRig::score(kQuiet));
        const auto song = r.answers(lead);
        r.play(lead, kLoud);
        const auto before = r.saved(song);
        const auto files = r.media();
        auto args = r.refresh(song);
        args["dry_run"] = false;
        args["job"] = true;
        const auto job = r.ask("music.revise", args)["job"].asString();
        hold.finish();
        if (change == "mixer") r.run("track.set", R"({"track":"tr_1","volume_db":-6})");
        // Elsewhere in the song it is still the same audio.
        if (change == "move") r.ask("item.move", r.with(r.ref(lead), "position", 8));
        if (change == "trim") r.trim(lead, 1);
        if (change == "take") r.play(lead, kQuiet);
        if (change == "remove") r.ask("item.remove", r.ref(lead));
        r.bus->flushJobEvents();
        auto state = requireValue(r.bus->jobs().status(job));
        INFO(json::writeCompact(state));
        if (change == "mixer" || change == "move") {
            REQUIRE(state["status"] == "done");
            for (const auto& answer : song) CHECK(r.input(answer)["status"] == "current");
            CHECK(r.sound(song[0]) == .5);
            r.run("history.undo");
        } else {
            CHECK(state["status"] == "failed");
            CHECK(state["error"]["code"] == "music.stale");
            CHECK(r.media() == files);
        }
        CHECK(r.saved(song) == before);
    }
}

}  // namespace
