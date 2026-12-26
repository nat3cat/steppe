// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// item.paste {version} reads items from one point in history and writes them at another. The
// version's names belong to the version: a merge may renumber what the paste makes, never what it
// read, and another branch's item with the same number is not the recording an answer heard.
#include <supple/test/result.h>

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "app_rig.h"
#include "supple/audio/audio_file.h"
#include "supple/model/schemas.h"

namespace {
using namespace app_test;
using json::Value;
using Names = std::vector<std::string>;

// What a score reads, and so what it makes: an echo of a recording, a note at the recording's
// level, or the notes of a MIDI part.
enum class Reads { Recording, Level, Part };

// Every phrase here holds one level. A note says it by its pitch.
constexpr const char* kEcho = "emit(sample(t), 0, 2, 1)";
constexpr const char* kFollow = R"lua(local _, peak = level(.1, .1)
note(0, 40 + math.floor(32 * peak + .5), 1, 90))lua";
constexpr const char* kReply = "note(part())";

const char* answerSource(Reads reads) {
    return reads == Reads::Recording ? kEcho : reads == Reads::Level ? kFollow : kReply;
}
bool midiLead(Reads reads) { return reads == Reads::Part; }
bool midiAnswer(Reads reads) { return reads != Reads::Recording; }
const char* bound(Reads reads) { return reads == Reads::Part ? "part" : "input"; }
const char* hashKey(Reads reads) { return reads == Reads::Part ? "hash" : "range_hash"; }

std::string phrase(bool midi, double level) {
    if (midi) return "note(0, " + std::to_string(static_cast<int>(40 + 32 * level)) + ", 1, 90)";
    return "emit(" + std::to_string(level) + ", 0, 2, 1)";
}

// The exact sound of an item: the recording's digest, or the notes.
struct Heard {
    std::string audio;
    midi::Sequence notes;
    bool operator==(const Heard&) const = default;
};

struct PasteRig : AppRig {
    static Value ref(const std::string& item) { return Value::object({{"item", item}}); }
    std::string addTrack(const char* name) {
        return run("track.add", Value::object({{"name", name}}))["track"].asString();
    }
    std::string write(const std::string& track, const std::string& source, double position = 0,
                      const char* key = "input", const std::string& lead = "none") {
        auto args = Value::object(
            {{"track", track}, {"position", position}, {"length", 2}, {"source", source}});
        args[key] = lead;
        return run("music.write", args)["item"].asString();
    }
    std::string answer(const std::string& track, Reads reads, const std::string& lead) {
        return write(track, answerSource(reads), 4, bound(reads), lead);
    }
    std::string addNotes(const std::string& track, const char* notation, double position = 0) {
        return run("item.add",
                   Value::object(
                       {{"track", track}, {"position", position}, {"notation", notation}}))["item"]
            .asString();
    }
    void play(const std::string& item, const std::string& source) {
        auto args = ref(item);
        args["source"] = source;
        run("music.write", args);
    }
    std::string paste(std::uint64_t version, const std::string& item, const std::string& track,
                      double position) {
        auto items = Value::array();
        items.push_back(Value::object({{"item", item}, {"track", track}, {"position", position}}));
        auto made =
            run("item.paste", Value::object({{"version", static_cast<std::int64_t>(version)},
                                             {"items", std::move(items)}}));
        REQUIRE(made["items"].size() == 1);
        return made["items"].at(0).asString();
    }
    void createBranch() { run("branch.create", R"({"name":"duet"})"); }
    void switchBranch(const char* name) { run("branch.switch", Value::object({{"name", name}})); }
    // Main has moved since the fork in every case here: the branch's steps must replay.
    Value replayMerge() {
        auto merged = run("branch.merge", R"({"from":"duet"})");
        CHECK_FALSE(merged["fast_forward"].asBool());
        CHECK_FALSE(merged["up_to_date"].asBool());
        return merged;
    }
    void reopen(bool history = true) {
        const auto path = (root.path / "song" / "song.json").string();
        run("project.save", Value::object({{"path", path}, {"history", history}}));
        CHECK_FALSE(run("project.open", Value::object({{"path", path}})).find("warnings"));
    }
    Value get(const std::string& item) { return run("music.get", ref(item)); }
    // The items music.list gives for a lead.
    Names readers(const char* key, const std::string& lead) {
        auto listed = run("music.list", Value::object({{key, lead}}));
        Names out;
        for (auto& row : listed["scores"].asArray()) out.push_back(row["item"].asString());
        CHECK(listed["total"].asInt() == static_cast<std::int64_t>(out.size()));
        std::sort(out.begin(), out.end());
        return out;
    }
    // Every guard comes from music.list, unless the caller offers another reading.
    Value refresh(Reads reads, const Names& targets, std::optional<std::string> reading = {}) {
        auto listed = run("music.list"), scores = Value::array();
        for (auto& row : listed["scores"].asArray()) {
            const auto item = row["item"].asString();
            if (std::find(targets.begin(), targets.end(), item) == targets.end()) continue;
            auto target = ref(item);
            target["expect_hash"] = row["recipe_hash"];
            if (const auto* notes = row.find("midi_hash")) target["expect_midi_hash"] = *notes;
            auto& info = row[bound(reads)];
            const auto* now = info.find("current_hash");
            const auto guard = reading ? *reading : (now ? *now : info[hashKey(reads)]).asString();
            target[reads == Reads::Part ? "expect_part_hash" : "expect_input_hash"] = guard;
            scores.push_back(std::move(target));
        }
        REQUIRE(scores.size() == targets.size());
        auto args = Value::object({{"scores", std::move(scores)}, {"dry_run", false}});
        args[reads == Reads::Part ? "refresh_part" : "refresh_input"] = true;
        return args;
    }

    static model::Id id(const std::string& text) {
        const auto parsed = model::Id::parse(text);
        REQUIRE_MESSAGE(parsed.has_value(), text);
        return *parsed;
    }
    model::Item item(const std::string& text) const {
        const auto* found = app->head().items.find(id(text));
        REQUIRE_MESSAGE(found, text);
        return *found;
    }
    model::Id source(const std::string& text) const {
        const auto active = item(text).activeTake;
        REQUIRE_MESSAGE(active.has_value(), text);
        const auto held = app->head().takes.find(*active)->source;
        REQUIRE_MESSAGE(held.has_value(), text);
        return *held;
    }
    fs::path recording(const std::string& text) const {
        const auto* media = app->head().media.find(source(text));
        REQUIRE_MESSAGE(media, text);
        fs::path file = media->path;
        if (file.is_relative()) file = app->mediaDir() / file;
        CHECK(requireValue(sha256File(file)) == media->hash);
        return file;
    }
    Heard heard(const std::string& text) const {
        if (const auto* notes = app->head().midi.find(source(text))) return {{}, notes->sequence};
        return {requireValue(sha256File(recording(text))), {}};
    }
    // The level a phrase holds, from its samples or its one note.
    double level(const std::string& text) const {
        if (const auto* notes = app->head().midi.find(source(text))) {
            REQUIRE(notes->sequence.notes.size() == 1);
            return (notes->sequence.notes[0].pitch - 40) / 32.;
        }
        const auto audio = requireValue(audio::readAudio(recording(text)));
        REQUIRE(audio.channels.at(0).size() > 4800);
        return static_cast<double>(audio.channels[0][4800]);
    }
};

// `id` as the merge's target knows it.
std::string mapped(const Value& merged, const std::string& id) {
    const auto* remapped = merged.find("remapped");
    REQUIRE(remapped);
    const auto* fresh = remapped->find(id);
    return fresh ? fresh->asString() : id;
}
}  // namespace

TEST_CASE_FIXTURE(PasteRig, "paste history: a merge pastes the item the branch copied") {
    bool music = false, reopened = false;
    std::size_t count = 3;
    SUBCASE("the first of three MIDI items") {}
    SUBCASE("the first of three scores") { music = true; }
    SUBCASE("the first of three scores, after a save and a reopen") { music = reopened = true; }
    SUBCASE("the only score") {
        music = true;
        count = 1;  // the copied version has no item by the number main gives this one
    }
    const char* const lines[]{"voice v; 1: C4:w", "voice v; 1: E4:w", "voice v; 1: G4:w"};
    createBranch();
    const auto track = addTrack("Duet");
    Names made;
    for (std::size_t i = 0; i < count; ++i) {
        const auto at = 4. * static_cast<double>(i);
        made.push_back(music ? write(track, phrase(false, .125 * static_cast<double>(i + 1)), at)
                             : addNotes(track, lines[i], at));
    }
    const auto copy = paste(app->head().version, made[0], track, 40);
    std::vector<Heard> before;
    for (const auto& name : made) before.push_back(heard(name));
    REQUIRE(heard(copy) == before[0]);
    if (count > 1) REQUIRE_FALSE(before[0] == before[1]);

    switchBranch("main");
    // The track's number is taken too. A paste still has to follow that one.
    const auto other = addTrack("Other");
    REQUIRE(other == track);
    const auto unrelated =
        music ? write(other, phrase(false, .75)) : addNotes(other, "voice v; 1: B4:w");
    REQUIRE(unrelated == made[0]);
    const auto kept = heard(unrelated);
    if (reopened) reopen();

    const auto merged = replayMerge();
    CHECK(app->head().items.size() == count + 2);
    const auto pasted = mapped(merged, copy);
    REQUIRE(mapped(merged, made[0]) != made[0]);
    for (std::size_t i = 0; i < count; ++i) CHECK(heard(mapped(merged, made[i])) == before[i]);
    auto isFirst = [&] {
        CHECK(heard(pasted) == before[0]);
        CHECK(item(pasted).position == doctest::Approx(40));
        CHECK(item(pasted).track == id(mapped(merged, track)));
        CHECK(item(pasted).track != id(other));
        if (music) CHECK(get(pasted)["recipe"]["source"].asString() == phrase(false, .125));
        CHECK(heard(unrelated) == kept);
        CHECK(item(unrelated).track == id(other));
    };
    isFirst();
    run("history.undo");
    CHECK_FALSE(app->head().items.contains(id(pasted)));
    run("history.redo");
    isFirst();
    switchBranch("duet");
    CHECK(heard(copy) == before[0]);
}

TEST_CASE_FIXTURE(PasteRig, "paste history: a branch still merges when main left what it copied") {
    bool undone = false;
    SUBCASE("main went on") {}
    SUBCASE("main undid it") { undone = true; }
    const auto track = addTrack("Band");
    const auto lead = write(track, phrase(false, .125));
    createBranch();
    switchBranch("main");
    play(lead, phrase(false, .25));
    const auto copied = app->head().version;
    const auto before = heard(lead);
    if (undone) run("history.undo");
    switchBranch("duet");
    const auto copy = paste(copied, lead, track, 40);
    REQUIRE(heard(copy) == before);
    switchBranch("main");
    play(lead, phrase(false, .5));
    // Saved as the interface saves, day after day.
    reopen(false);
    reopen(false);
    CHECK_FALSE(app->versions().canUndo());

    const auto pasted = mapped(replayMerge(), copy);
    CHECK(heard(pasted) == before);
    CHECK(item(pasted).position == doctest::Approx(40));
    CHECK(level(lead) == .5);
    // An undone merge can be made again. The item gets a new number then.
    run("history.undo");
    const auto again = mapped(replayMerge(), copy);
    CHECK(heard(again) == before);
    // Once merged, nothing needs what main left.
    reopen(false);
    CHECK_FALSE(app->versions().version(copied));
    CHECK(heard(again) == before);
}

TEST_CASE_FIXTURE(PasteRig, "paste history: main merges into a branch after what it copied left") {
    const auto track = addTrack("Band");
    const auto lead = write(track, phrase(false, .125));
    createBranch();
    switchBranch("duet");
    const auto own = write(track, phrase(false, .5), 20);
    switchBranch("main");
    play(lead, phrase(false, .25));
    const auto copied = app->head().version;
    const auto before = heard(lead);
    run("history.undo");
    const auto copy = paste(copied, lead, track, 40);
    REQUIRE(heard(copy) == before);
    play(copy, phrase(false, .75));
    // Saved as the interface saves, day after day.
    reopen(false);
    reopen(false);
    CHECK_FALSE(app->versions().canUndo());

    switchBranch("duet");
    const auto taken = [&] {
        auto merged = run("branch.merge", R"({"from":"main","into":"duet"})");
        CHECK_FALSE(merged["fast_forward"].asBool());
        return mapped(merged, copy);
    };
    CHECK(level(taken()) == .75);
    CHECK(level(lead) == .125);
    CHECK(level(own) == .5);
    run("history.undo");
    CHECK(level(taken()) == .75);

    // Without a branch that lacks the paste, nothing needs what main left.
    switchBranch("main");
    run("branch.delete", R"({"name":"duet"})");
    reopen(false);
    CHECK_FALSE(app->versions().version(copied));
    CHECK(level(copy) == .75);
}

TEST_CASE_FIXTURE(PasteRig, "paste history: merged copies of an answer keep the branch's lead") {
    auto reads = Reads::Recording;
    SUBCASE("an audio echo") {}
    SUBCASE("notes from a recording") { reads = Reads::Level; }
    SUBCASE("notes from a part") { reads = Reads::Part; }
    const auto band = addTrack("Band"), side = addTrack("Side");
    const auto reply = write(band, phrase(midiAnswer(reads), .125), 4);

    createBranch();
    const auto lead = write(band, phrase(midiLead(reads), .25));
    auto rewrite = ref(reply);
    rewrite["source"] = answerSource(reads);
    rewrite[bound(reads)] = lead;
    run("music.write", rewrite);
    const auto copy = paste(app->head().version, reply, band, 8);
    const auto before = heard(reply);
    REQUIRE(level(reply) == .25);
    const auto reading = get(reply)[bound(reads)][hashKey(reads)];

    switchBranch("main");
    const auto rival = write(side, phrase(midiLead(reads), .5));
    REQUIRE(rival == lead);
    const auto merged = replayMerge();
    const auto origin = mapped(merged, lead), pasted = mapped(merged, copy);
    REQUIRE(origin != rival);
    REQUIRE(mapped(merged, reply) == reply);
    Names both{reply, pasted};
    std::sort(both.begin(), both.end());
    auto follow = [&](const char* status) {
        for (const auto& name : both) {
            CAPTURE(name);
            auto score = get(name);
            CHECK(score[bound(reads)]["item"].asString() == origin);
            CHECK(score["recipe"][bound(reads)]["item"].asString() == origin);
            CHECK(score[bound(reads)]["status"].asString() == status);
        }
        CHECK(readers(bound(reads), origin) == both);
        CHECK(readers(bound(reads), rival).empty());
    };
    follow("current");
    for (const auto& name : both) {
        CHECK(heard(name) == before);
        CHECK(get(name)[bound(reads)][hashKey(reads)] == reading);
    }
    // Main's item is nobody's lead. A new take of the branch's reaches both.
    play(rival, phrase(midiLead(reads), .75));
    follow("current");
    play(origin, phrase(midiLead(reads), .375));
    follow("changed");
    for (const auto& name : both) CHECK(heard(name) == before);
    run("music.revise", refresh(reads, both));
    follow("current");
    for (const auto& name : both) CHECK(level(name) == .375);
    CHECK(level(rival) == .75);
}

TEST_CASE_FIXTURE(PasteRig, "paste history: another branch's item never becomes a pasted lead") {
    auto reads = Reads::Recording;
    bool rivalFirst = true;
    SUBCASE("an audio echo") {}
    SUBCASE("notes from a recording") { reads = Reads::Level; }
    SUBCASE("notes from a part") { reads = Reads::Part; }
    SUBCASE("an audio echo, before main reaches the number") { rivalFirst = false; }
    SUBCASE("notes from a part, before main reaches the number") {
        reads = Reads::Part;
        rivalFirst = false;
    }
    const auto track = addTrack("Band");
    createBranch();
    write(track, phrase(false, .125));
    const auto lead = write(track, phrase(midiLead(reads), .25));
    const auto reply = answer(track, reads, lead);
    const auto version = app->head().version;
    const auto before = heard(reply);
    const auto theirs = source(reply);
    REQUIRE(level(reply) == .25);
    auto made = get(reply);
    const auto saved = made[bound(reads)][hashKey(reads)].asString();

    switchBranch("main");
    std::string rival, pasted;
    if (rivalFirst) {
        write(track, phrase(false, .625));
        rival = write(track, phrase(midiLead(reads), .5));
        const auto extra = write(track, phrase(midiAnswer(reads), .75));
        REQUIRE(source(extra) == theirs);  // the recording's or the notes' number is taken too
        pasted = paste(version, reply, track, 8);
        CHECK(level(extra) == .75);
    } else {
        pasted = paste(version, reply, track, 8);  // main's first item
        rival = write(track, phrase(midiLead(reads), .5));
    }
    REQUIRE(rival == lead);
    auto check = Value::object({{"source", answerSource(reads)}, {"length", 2}});
    check[bound(reads)] = rival;
    const auto wrong = run("music.check", check)[bound(reads)][hashKey(reads)].asString();
    REQUIRE(wrong != saved);

    auto unrelated = [&] {
        CHECK(heard(pasted) == before);
        auto score = get(pasted);
        CHECK(score["recipe"]["source"] == made["recipe"]["source"]);
        CHECK(score["recipe"]["output_hash"] == made["recipe"]["output_hash"]);
        CHECK_FALSE(score["modified"].asBool());
        auto& info = score[bound(reads)];
        CHECK(info[hashKey(reads)].asString() == saved);
        // No origin, or one that is not here: main has no item this answer ever heard.
        if (const auto* named = info.find("item")) {
            CAPTURE(named->asString());
            CHECK_FALSE(app->head().items.contains(id(named->asString())));
        }
        if (const auto* status = info.find("status")) {
            CHECK(status->asString() != "current");
            CHECK(status->asString() != "changed");
        }
        CHECK_FALSE(info.find("current_hash"));
        const auto items = app->head().items;
        for (const auto& entry : items) CHECK(readers(bound(reads), entry.id.str()).empty());
        for (const auto& reading : {wrong, saved}) {
            const auto args = refresh(reads, {pasted}, reading);
            const auto head = app->head().version;
            CHECK_FALSE(refusal("music.revise", args).code.empty());
            CHECK(app->head().version == head);
        }
        CHECK(heard(pasted) == before);
    };
    unrelated();
    // What it read came along: the same code makes the same answer here.
    run("music.write", ref(pasted));
    unrelated();
    reopen();
    unrelated();
    CHECK(level(rival) == .5);
}

TEST_CASE_FIXTURE(PasteRig, "paste history: a pooled item does not join another branch's pool") {
    const auto track = addTrack("Keys");
    // An item whose notes a clip shares.
    auto pool = [&](const char* notation) {
        const auto made = addNotes(track, notation);
        const auto scene = run("scene.add")["id"].asString();
        run("clip.add",
            Value::object({{"track", track}, {"scene", scene}, {"item", made}, {"pooled", true}}));
        REQUIRE(app->head().midi.find(source(made))->pooled);
        return made;
    };
    createBranch();
    const auto copied = pool("voice v; 1: C4:w");
    const auto version = app->head().version;
    const auto before = heard(copied);
    const auto theirs = source(copied);

    switchBranch("main");
    const auto rival = pool("voice v; 1: G4:w");
    REQUIRE(rival == copied);
    REQUIRE(source(rival) == theirs);
    const auto kept = heard(rival);
    const auto pasted = paste(version, copied, track, 8);
    CHECK(source(pasted) != source(rival));
    CHECK(heard(pasted) == before);
    auto ops = ref(pasted);
    ops["ops"] = j(R"([{"op":"move","notes":[0],"semitones":2}])");
    run("midi.edit", ops);
    CHECK_FALSE(heard(pasted) == before);
    CHECK(heard(rival) == kept);
}

TEST_CASE_FIXTURE(PasteRig, "paste history: a lead from before the fork is still the lead") {
    auto reads = Reads::Recording;
    bool onMain = true;  // which side has the lead's new take
    SUBCASE("an audio echo") {}
    SUBCASE("notes from a recording") { reads = Reads::Level; }
    SUBCASE("notes from a part") { reads = Reads::Part; }
    SUBCASE("an audio echo of the branch's own take") { onMain = false; }
    const auto track = addTrack("Band");
    const auto lead = write(track, phrase(midiLead(reads), .25));
    createBranch();
    if (!onMain) play(lead, phrase(midiLead(reads), .5));
    const auto reply = answer(track, reads, lead);
    const auto version = app->head().version;
    const auto before = heard(reply);
    REQUIRE(level(reply) == (onMain ? .25 : .5));
    const auto saved = get(reply)[bound(reads)][hashKey(reads)];

    switchBranch("main");
    if (onMain) play(lead, phrase(midiLead(reads), .375));
    const auto rival = write(track, phrase(midiAnswer(reads), .75), 4);
    REQUIRE(rival == reply);
    const auto pasted = paste(version, reply, track, 8);
    CHECK(heard(pasted) == before);
    auto info = get(pasted)[bound(reads)];
    REQUIRE(info.find("item"));
    CHECK(info["item"].asString() == lead);
    CHECK(info["status"].asString() == "changed");
    CHECK(info[hashKey(reads)] == saved);
    CHECK(readers(bound(reads), lead) == Names{pasted});

    run("music.revise", refresh(reads, {pasted}));
    CHECK(level(pasted) == (onMain ? .375 : .25));
    CHECK(get(pasted)[bound(reads)]["status"].asString() == "current");
    CHECK(level(rival) == .75);
}

TEST_CASE_FIXTURE(PasteRig, "paste history: borrowed identities compose across two replay merges") {
    const auto track = addTrack("Keys");
    run("branch.create", R"({"name":"trio"})");
    createBranch();
    const auto lead = write(track, phrase(false, .25));
    const auto echo = answer(track, Reads::Recording, lead);
    const auto version = app->head().version;
    const auto first = paste(version, echo, track, 8);
    const auto before = heard(first);

    switchBranch("trio");
    write(track, phrase(false, .5));
    auto grouped = run("branch.merge", R"({"from":"duet","into":"trio"})");
    REQUIRE_FALSE(grouped["fast_forward"].asBool());
    const auto one = mapped(grouped, lead);
    const auto again = paste(version, echo, track, 12);
    auto current = get(again)["input"];
    REQUIRE(current.find("item"));
    CHECK(current["item"].asString() == one);
    CHECK(heard(again) == before);
    switchBranch("main");
    write(track, phrase(false, .625));
    write(track, phrase(false, .375), 2);
    reopen();
    auto full = run("branch.merge", R"({"from":"trio"})");
    auto two = mapped(full, one);
    CHECK(two != one);
    for (const auto& copy : {mapped(full, mapped(grouped, first)), mapped(full, again)}) {
        CHECK(heard(copy) == before);
        auto info = get(copy)["input"];
        REQUIRE(info.find("item"));
        CHECK(info["item"].asString() == two);
        CHECK(info["status"].asString() == "current");
    }
    // Even the original clipboard still corresponds after both merges.
    const auto last = paste(version, echo, track, 16);
    auto info = get(last)["input"];
    REQUIRE(info.find("item"));
    CHECK(info["item"].asString() == two);
    CHECK(heard(last) == before);
}

TEST_CASE_FIXTURE(
    PasteRig, "paste history: a shared pool stays linked only while it holds the copied notes") {
    const auto track = addTrack("Keys");
    const auto item1 = addNotes(track, "voice v; 1: C4:w");
    const auto scene = run("scene.add")["id"].asString();
    run("clip.add",
        Value::object({{"track", track}, {"scene", scene}, {"item", item1}, {"pooled", true}}));
    const auto version = app->head().version;
    const auto before = heard(item1);
    const auto early = paste(version, item1, track, 8);
    CHECK(source(early) == source(item1));
    run("midi.edit", Value::object({{"item", item1},
                                    {"ops", j(R"([{"op":"move","notes":[0],"semitones":2}])")}}));
    CHECK_FALSE(heard(early) == before);
    const auto late = paste(version, item1, track, 12);
    CHECK(heard(late) == before);
    CHECK(source(late) != source(item1));
    CHECK_FALSE(app->head().midi.find(source(late))->pooled);
}

TEST_CASE_FIXTURE(
    PasteRig, "paste history: a take effect never follows a different Mod Out with that number") {
    const auto track = addTrack("Drums");
    auto modulated = [&](const char* notes) {
        const auto made = addNotes(track, notes);
        const auto fx =
            run("fx.add", Value::object({{"take", item(made).activeTake->str()},
                                         {"plugin", "com.suppleaudio.test.gain"}}))["fx"];
        auto args = j(R"({"target":{"param":"gain"},"source":"lfo","depth":0.12})");
        args["target"]["fx"] = fx;
        run("modulate", args);
        return made;
    };
    createBranch();
    const auto original = modulated("voice v; 1: C4:w");
    const auto version = app->head().version;
    const auto exact = heard(original);
    const auto linked = paste(version, original, track, 8);
    CHECK(heard(linked) == exact);
    CHECK(app->head().modulations.size() == 2);
    switchBranch("main");
    modulated("voice v; 1: E4:w");
    REQUIRE(app->head().modulations.size() == 1);
    auto copied =
        run("item.paste",
            Value::object({{"version", static_cast<std::int64_t>(version)},
                           {"items", j(R"([{"item":"it_1","track":"tr_1","position":16}])")}}));
    CHECK(heard(copied["items"].at(0).asString()) == exact);
    CHECK(app->head().modulations.size() == 1);
    REQUIRE(copied.find("warnings"));
    CHECK(copied["warnings"].at(0).find("code")->asString() == "modulation.not_copied");
    CHECK(copied["warnings"].at(0).find("reason")->asString() == "source");
}

TEST_CASE_FIXTURE(PasteRig,
                  "paste history: a missing origin stays missing after a versioned paste") {
    auto reads = Reads::Recording;
    SUBCASE("recording") {}
    SUBCASE("MIDI part") { reads = Reads::Part; }
    const auto track = addTrack("Keys");
    const auto lead = write(track, phrase(midiLead(reads), .25));
    const auto reply = answer(track, reads, lead);
    run("item.remove", ref(lead));
    const auto missing = get(reply);
    const auto version = app->head().version;
    auto pasteMissing = [&](int beat) {
        const auto copy = paste(version, reply, track, beat);
        auto stored = get(copy);
        CHECK(stored["recipe_hash"] == *missing.find("recipe_hash"));
        CHECK(stored[bound(reads)] == *missing.find(bound(reads)));
        CHECK(stored[bound(reads)]["status"] == "missing");
    };
    pasteMissing(12);
    createBranch();
    write(track, phrase(false, .125));
    pasteMissing(16);
}

TEST_CASE_FIXTURE(PasteRig, "paste history: take an answer back to the branch its lead came from") {
    const auto track = addTrack("Keys");
    createBranch();
    const auto unrelated = write(track, phrase(false, .5));
    switchBranch("main");
    const auto lead = write(track, phrase(false, .25));
    REQUIRE(lead == unrelated);
    auto transfer = run("branch.merge", R"({"from":"main","into":"duet"})");
    const auto singer = mapped(transfer, lead);
    REQUIRE(singer != lead);
    switchBranch("duet");
    const auto echo = answer(track, Reads::Recording, singer);
    const auto other = answer(track, Reads::Recording, unrelated);
    const auto version = app->head().version;
    switchBranch("main");
    // Take the same number as the singer on duet.
    const auto rival = write(track, phrase(false, .125));
    REQUIRE(rival == singer);
    auto copy = paste(version, echo, track, 12);
    auto returned = get(copy)["input"];
    REQUIRE(returned.find("item"));
    CHECK(returned["item"] == lead);
    CHECK(returned["status"] == "current");
    auto separate = paste(version, other, track, 16);
    CHECK_FALSE(get(separate)["input"].find("item"));
    CHECK(level(copy) == .25);
    CHECK(level(separate) == .5);
    play(lead, phrase(false, .375));
    CHECK(get(copy)["input"]["status"] == "changed");
    CHECK_FALSE(get(separate)["input"].find("item"));
}
