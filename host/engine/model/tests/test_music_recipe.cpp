// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A take's or an automation item's music recipe (schema 2.25): the code it was rendered from.
#include <doctest/doctest.h>
#include <supple/model/project_file.h>
#include <supple/model/schemas.h>
#include <supple/model/session.h>
#include <supple/model/versions.h>
#include <supple/test/result.h>

#include <algorithm>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace supple;
using namespace supple::model;

namespace {

const std::string kHash = "sha256:" + std::string(64, 'a');

MusicRecipe recipe() {
    MusicRecipe r;
    r.source = "-- tr_1\nreturn note(60)\n";
    r.seed = 42;
    r.length = 5.25;
    r.controls = {{"tr_1", 0.5, 0, 1, 0.75, false}, {"cutoff", -2, -4, 8, 8, true}};
    r.outputHash = kHash;
    return r;
}

struct Rig {
    Session s;
    Id midi, midiTake, audioTake, clipTake, autoItem;
};

// An item with a MIDI take and one with an audio take, a MIDI clip, and an automation item.
Rig rig() {
    Rig r;
    EditTxn t(Session::create(), 1);
    Track tr;
    tr.parent = kMaster;
    const Id track = t.create(tr);
    t.modify<Track>(kMaster, [&](Track& m) { m.children.push_back(track); });
    const auto take = [&](Id source) {
        Take tk;
        tk.source = source;
        return t.create(tk);
    };
    MidiSource notes;
    notes.sequence.ppq = 960;
    notes.sequence.length = 3840;
    notes.sequence.notes = {{0, 480, 0, 60, 100, 0}};
    r.midi = t.create(notes);
    r.midiTake = take(r.midi);
    r.audioTake = take(t.create(MediaSource{"a.wav", "", "wav", 48000, 1, 48000}));
    r.clipTake = take(t.create(notes));
    for (Id id : {r.midiTake, r.audioTake}) {
        Item item;
        item.track = track;
        item.length = 4;
        item.takes = {id};
        item.activeTake = id;
        t.create(item);
    }
    Clip clip;
    clip.track = track;
    clip.scene = t.create(Scene{"Verse", "", 0});
    clip.takes = {r.clipTake};
    clip.activeTake = r.clipTake;
    clip.length = 4;
    t.create(clip);
    Envelope lane;
    lane.target = {track, "volume"};
    AutomationItem automation;
    automation.envelope = t.create(lane);
    automation.points = {{0.0, 0.0}, {2.0, -6.0}};
    r.autoItem = t.create(automation);
    r.s = requireValue(t.commit());
    return r;
}

// `owner` is a take or an automation item.
Result<Session> withMusic(const Session& s, Id owner, std::optional<MusicRecipe> music) {
    EditTxn t(s, s.version + 1);
    const auto set = [&](auto& x) { x.music = std::move(music); };
    if (owner.kind == Kind::AutoItem)
        t.modify<AutomationItem>(owner, set);
    else
        t.modify<Take>(owner, set);
    return t.commit();
}

// The code's notes, unlike the rig's own: every kind of event a sequence holds.
midi::Sequence originalNotes() {
    midi::Sequence q;
    q.ppq = 960;
    q.length = 1920;
    q.notes = {{0, 240, 0, 67, 90, 0}, {480, 240, 1, 72, 80, 12}};
    q.controls = {{0, midi::ControlKind::CC, 0, 1, 64}};
    q.sysex = {{960, {0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7}}};
    return q;
}

constexpr Id kGone{Kind::Item, 999};  // no item of the rig's

// A saved performance at every edge the rules allow: chords, a note that ends with the part,
// all kinds of control, and two values in a row for one controller on one tick.
MusicPart performance() {
    using midi::ControlKind;
    MusicPart p;
    p.item = kGone;
    p.ignoredSysex = 2;
    p.ignoredTurns = 3;
    p.sequence.length = 3840;
    p.sequence.notes = {{0, 480, 0, 60, 100, 0},
                        {0, 1, 0, 64, 1, 127},
                        {0, 1, 1, 64, 1, 127},
                        {3839, 1, 15, 127, 127, 33}};
    p.sequence.controls = {
        {0, ControlKind::CC, 0, 64, 127},           {0, ControlKind::CC, 0, 64, 0},
        {0, ControlKind::ProgramChange, 0, 0, 5},   {0, ControlKind::ChannelPressure, 0, 0, 127},
        {0, ControlKind::PolyPressure, 0, 60, 80},  {0, ControlKind::PitchBend, 0, 0, -8192},
        {3839, ControlKind::PitchBend, 15, 0, 8191}};
    return p;
}

MusicRecipe partRecipe() {
    MusicRecipe r = recipe();
    r.part = performance();
    return r;
}

std::function<void(MusicRecipe&)> onPart(std::function<void(MusicPart&)> edit) {
    return [edit = std::move(edit)](MusicRecipe& r) {
        r.part = performance();
        edit(*r.part);
    };
}

Result<Session> withBase(const Session& s, Id source, std::optional<midi::Sequence> base) {
    EditTxn t(s, s.version + 1);
    t.modify<MidiSource>(source, [&](MidiSource& m) { m.musicBase = std::move(base); });
    return t.commit();
}

// The error itself, or any of the problems it collects, at `path`.
bool errorAt(const Error& e, const std::string& path) {
    return e.path == path || std::any_of(e.details.begin(), e.details.end(),
                                         [&](const Error& d) { return errorAt(d, path); });
}

std::string utf8(const char* character, std::size_t count) {
    std::string out;
    for (std::size_t i = 0; i < count; ++i) out += character;
    return out;
}

struct BadRecipe {
    const char* what;
    const char* path;
    std::function<void(MusicRecipe&)> edit;
};
const std::vector<BadRecipe>& badRecipes() {
    static const std::vector<BadRecipe> cases = {
        {"empty language", "/language", [](auto& r) { r.language.clear(); }},
        {"long language", "/language", [](auto& r) { r.language.assign(65, 'x'); }},
        {"long language in bytes", "/language", [](auto& r) { r.language = utf8("\xc3\xa9", 33); }},
        {"empty source", "/source", [](auto& r) { r.source.clear(); }},
        {"long source", "/source", [](auto& r) { r.source.assign(65537, 'x'); }},
        {"long source in bytes", "/source", [](auto& r) { r.source = utf8("\xc3\xa9", 32769); }},
        {"NUL in source", "/source", [](auto& r) { r.source.push_back('\0'); }},
        {"negative input offset", "/input/first_frame",
         [](auto& r) { r.input = MusicInput{kHash, -1, 1}; }},
        {"missing input length", "/input/frames",
         [](auto& r) { r.input = MusicInput{kHash, 0, 0}; }},
        {"long input", "/input/frames", [](auto& r) { r.input = MusicInput{kHash, 0, 12000001}; }},
        {"recording from a track", "/input/item",
         [](auto& r) { r.input = MusicInput{kHash, 0, 1, kMaster}; }},
        {"input path", "/input/hash", [](auto& r) { r.input = MusicInput{"voice.wav", 0, 1}; }},
        {"negative origin", "/origin", [](auto& r) { r.origin = -1; }},
        {"tempo before beat zero", "/tempo/0/beat", [](auto& r) { r.tempo = {{-1, 120, false}}; }},
        {"tempo without origin", "/tempo/0/beat", [](auto& r) { r.tempo = {{2, 120, false}}; }},
        {"tempo at same beat", "/tempo/1/beat",
         [](auto& r) { r.tempo = {{0, 120, true}, {0, 95, false}}; }},
        {"empty profile", "/profile", [](auto& r) { r.profile.clear(); }},
        {"capital profile", "/profile", [](auto& r) { r.profile = "Background"; }},
        {"spaced profile", "/profile", [](auto& r) { r.profile = "back ground"; }},
        {"long profile", "/profile", [](auto& r) { r.profile.assign(33, 'x'); }},
        {"negative seed", "/seed", [](auto& r) { r.seed = -1; }},
        {"no length", "/length", [](auto& r) { r.length = 0; }},
        {"long length", "/length", [](auto& r) { r.length = 4096.5; }},
        {"no hash", "/output_hash", [](auto& r) { r.outputHash.clear(); }},
        {"upper-case hash", "/output_hash",
         [](auto& r) { r.outputHash = "sha256:" + std::string(64, 'A'); }},
        {"short hash", "/output_hash", [](auto& r) { r.outputHash.pop_back(); }},
        {"bare hash", "/output_hash", [](auto& r) { r.outputHash = std::string(71, 'a'); }},
        {"too many controls", "/controls",
         [](auto& r) {
             r.controls.clear();
             for (int i = 0; i < 65; ++i) r.controls.push_back({"c" + std::to_string(i)});
         }},
        {"empty name", "/controls/1/name", [](auto& r) { r.controls[1].name.clear(); }},
        {"long name in bytes", "/controls/1/name",
         [](auto& r) { r.controls[1].name = utf8("\xc3\xa9", 33); }},
        {"NUL in name", "/controls/1/name", [](auto& r) { r.controls[1].name.push_back('\0'); }},
        {"repeated name", "/controls/1/name",
         [](auto& r) { r.controls[1].name = r.controls[0].name; }},
        {"empty range", "/controls/1",
         [](auto& r) { r.controls[1].minimum = r.controls[1].maximum; }},
        {"initial below", "/controls/1/initial", [](auto& r) { r.controls[1].initial = -5; }},
        {"value above", "/controls/1/value", [](auto& r) { r.controls[1].value = 9; }},
        {"part from a track", "/part/item", onPart([](auto& p) { p.item = kMaster; })},
        {"part from no item", "/part/item", onPart([](auto& p) { p.item->n = 0; })},
        {"negative ignored sysex", "/part/ignored_sysex",
         onPart([](auto& p) { p.ignoredSysex = -1; })},
        {"negative ignored turns", "/part/ignored_turns",
         onPart([](auto& p) { p.ignoredTurns = -1; })},
        {"turned note in a part", "/part/sequence/notes/0", onPart([](auto& p) {
             const midi::Knob mouth{"mouth", "Mouth", 0, 1};
             p.sequence.notes[0].turns = {{std::make_shared<const midi::Knob>(mouth), 0.25}};
         })},
        {"part at another resolution", "/part/sequence/ppq",
         onPart([](auto& p) { p.sequence.ppq = 480; })},
        {"part without length", "/part/sequence/length",
         onPart([](auto& p) { p.sequence.length = 0; })},
        {"part of negative length", "/part/sequence/length",
         onPart([](auto& p) { p.sequence.length = -1; })},
        {"long part", "/part/sequence/length",
         onPart([](auto& p) { p.sequence.length = 4096 * 960 + 1; })},
        {"sysex in a part", "/part/sequence/sysex",
         onPart([](auto& p) { p.sequence.sysex = originalNotes().sysex; })},
        {"too many notes", "/part/sequence/notes", onPart([](auto& p) {
             p.sequence.length = 4097;
             p.sequence.notes.clear();
             for (int i = 0; i < 4097; ++i) p.sequence.notes.push_back({i, 1, 0, 60, 100, 0});
         })},
        {"too many part controls", "/part/sequence/controls", onPart([](auto& p) {
             p.sequence.length = 4097;
             p.sequence.notes.clear();
             p.sequence.controls.clear();
             for (int i = 0; i < 4097; ++i)
                 p.sequence.controls.push_back({i, midi::ControlKind::CC, 0, 1, 0});
         })},
        {"note of no length", "/part/sequence/notes/0",
         onPart([](auto& p) { p.sequence.notes[0].length = 0; })},
        {"note past the end", "/part/sequence/notes/3",
         onPart([](auto& p) { p.sequence.notes[3].length = 2; })},
        {"note at the end", "/part/sequence/notes/3",
         onPart([](auto& p) { p.sequence.notes[3].start = 3840; })},
        {"unsorted notes", "/part/sequence/notes/1",
         onPart([](auto& p) { std::swap(p.sequence.notes[0], p.sequence.notes[1]); })},
        {"unsorted channels", "/part/sequence/notes/2",
         onPart([](auto& p) { std::swap(p.sequence.notes[1], p.sequence.notes[2]); })},
        {"repeated note", "/part/sequence/notes/1",
         onPart([](auto& p) { p.sequence.notes[1] = p.sequence.notes[0]; })},
        {"control at the end", "/part/sequence/controls/6",
         onPart([](auto& p) { p.sequence.controls[6].tick = 3840; })},
        {"unsorted controls", "/part/sequence/controls/3",
         onPart([](auto& p) { std::swap(p.sequence.controls[2], p.sequence.controls[3]); })},
        {"repeated control", "/part/sequence/controls/1",
         onPart([](auto& p) { p.sequence.controls[1] = p.sequence.controls[0]; })},
        {"numbered program", "/part/sequence/controls/2",
         onPart([](auto& p) { p.sequence.controls[2].number = 1; })},
        {"numbered pressure", "/part/sequence/controls/3",
         onPart([](auto& p) { p.sequence.controls[3].number = 1; })},
        {"numbered bend", "/part/sequence/controls/5",
         onPart([](auto& p) { p.sequence.controls[5].number = 1; })},
    };
    return cases;
}

}  // namespace

TEST_CASE("music recipe: an object without one writes no member, and a 2.24 file opens unchanged") {
    const Rig r = rig();
    const std::string bytes = serializeProject(r.s);
    CHECK(bytes.find("\"supple.project/2.29\"") != std::string::npos);
    CHECK(bytes.find("\"music\"") == std::string::npos);
    auto doc = json::parse(bytes).value();
    doc["schema"] = "supple.project/2.24";
    std::vector<schema::Warning> warnings;
    const Session old = requireValue(projectFromJson(doc, &warnings));
    CHECK(warnings.empty());
    for (const auto& e : old.takes) CHECK_FALSE(e.value->music);
    REQUIRE(old.autoItems.find(r.autoItem));
    CHECK_FALSE(old.autoItems.find(r.autoItem)->music);
    CHECK(serializeProject(old) == bytes);
}

TEST_CASE("music recipe: MIDI, audio and clip takes save, reopen and serialize the same") {
    const Rig r = rig();
    Session s = r.s;
    for (Id take : {r.midiTake, r.audioTake, r.clipTake})
        s = requireValue(withMusic(s, take, recipe()));
    const std::string bytes = serializeProject(s);
    std::vector<schema::Warning> warnings;
    const Session again = requireValue(parseProject(bytes, &warnings));
    CHECK(warnings.empty());
    for (Id take : {r.midiTake, r.audioTake, r.clipTake}) {
        REQUIRE(again.takes.find(take)->music);
        CHECK(*again.takes.find(take)->music == recipe());
    }
    CHECK(serializeProject(again) == bytes);
    const auto expected = json::parse(R"({
        "language": "lua/1", "source": "-- tr_1\nreturn note(60)\n", "seed": 42, "length": 5.25,
        "controls": [
            {"name": "tr_1", "initial": 0.5, "minimum": 0, "maximum": 1, "value": 0.75},
            {"name": "cutoff", "initial": -2, "minimum": -4, "maximum": 8, "value": 8,
             "signal": true}],
        "output_hash": ")" + kHash + "\"}")
                              .value();
    CHECK(toJson(recipe()) == expected);
}

TEST_CASE(
    "music recipe: an audio input and the original tempo survive independently of media IDs") {
    auto r = recipe();
    r.input = MusicInput{kHash, 3200000042LL, 12000000};
    r.origin = 7.25;
    r.tempo = {{0, 100, false}, {7, 105, true}, {15, 125, false}};
    auto encoded = toJson(r);
    CHECK(encoded["input"]["first_frame"].asInt() == 3200000042LL);
    CHECK(requireValue(schemaOf<MusicRecipe>().decode(encoded)) == r);
    CHECK_FALSE(encoded["input"].find("item"));
    r.input->item = kGone;
    encoded = toJson(r);
    CHECK(encoded["input"]["item"] == kGone.str());
    CHECK(requireValue(schemaOf<MusicRecipe>().decode(encoded)) == r);
    // Cache-only project opens must remain possible with missing material.
    auto f = rig();
    const auto s = requireValue(withMusic(f.s, f.midiTake, r));
    CHECK(s.takes.find(f.midiTake)->music == r);
}

TEST_CASE("music recipe: defaults are written, and filled in when absent") {
    MusicRecipe plain;
    plain.source = "x";
    plain.outputHash = kHash;
    const auto written = toJson(plain);
    for (const char* key : {"language", "source", "seed", "length", "output_hash"})
        CHECK(written.find(key));
    CHECK_FALSE(written.find("controls"));
    auto sparse = json::Value::object({{"source", "x"}, {"output_hash", kHash}});
    CHECK(requireValue(schemaOf<MusicRecipe>().decode(sparse)) == plain);
    for (const char* key : {"source", "output_hash"}) {
        CAPTURE(key);
        auto missing = sparse;
        missing.asObject().erase(key);
        CHECK(
            errorAt(requireError(schemaOf<MusicRecipe>().decode(missing)), std::string("/") + key));
    }
}

TEST_CASE("music recipe: the limits themselves are valid") {
    MusicRecipe r = recipe();
    r.language = std::string(64, 'x');  // a language this build does not know
    r.source = utf8("\xc3\xa9", 32768);
    r.seed = std::numeric_limits<int>::max();
    r.length = 4096;
    r.controls.clear();
    for (int i = 0; i < 64; ++i) r.controls.push_back({"c" + std::to_string(i)});
    r.controls[0] = {std::string(64, 'n'), -1, -1, 1, 1, true};
    const Rig base = rig();
    const Session s = requireValue(withMusic(base.s, base.midiTake, r));
    const Session again = requireValue(parseProject(serializeProject(s)));
    CHECK(again.takes.find(base.midiTake)->music == r);
    r.seed = 0;
    CHECK(withMusic(base.s, base.midiTake, r));
}

TEST_CASE("music recipe: a commit refuses a recipe against the rules") {
    const Rig r = rig();
    const auto refused = [&](const MusicRecipe& bad, const std::string& path) {
        for (const auto& [owner, map] :
             {std::pair{r.midiTake, "/takes/"}, std::pair{r.autoItem, "/automation_items/"}}) {
            const Error e = requireError(withMusic(r.s, owner, bad));
            CHECK(e.code == "model.invariant");
            CHECK(errorAt(e, map + owner.str() + "/music" + path));
        }
    };
    for (const auto& c : badRecipes()) {
        CAPTURE(c.what);
        MusicRecipe bad = recipe();
        c.edit(bad);
        refused(bad, c.path);
    }
    // What JSON cannot carry: these would not reopen as they were.
    MusicRecipe bad = recipe();
    bad.source = "\xff";
    refused(bad, "/source");
    bad = recipe();
    bad.controls[0].name = "\xc3";
    refused(bad, "/controls/0/name");
    for (const double v :
         {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
        bad = recipe();
        bad.length = v;
        refused(bad, "/length");
        bad = recipe();
        bad.controls[0].maximum = v;
        refused(bad, "/controls/0");
        bad = recipe();
        bad.controls[0].value = v;
        refused(bad, "/controls/0/value");
    }
}

TEST_CASE("music recipe: a file refuses a recipe against the rules, at its member") {
    const Rig r = rig();
    const std::string at = "/takes/" + r.audioTake.str() + "/music";
    const auto open = [&](json::Value music) {
        auto doc = projectToJson(r.s);
        doc["takes"][r.audioTake.str()]["music"] = std::move(music);
        return parseProject(json::writeCanonical(doc));
    };
    for (const auto& c : badRecipes()) {
        CAPTURE(c.what);
        MusicRecipe bad = recipe();
        c.edit(bad);
        CHECK(errorAt(requireError(open(toJson(bad))), at + c.path));
    }
    auto wrong = toJson(recipe());
    wrong["seed"] = 2147483648.0;
    CHECK(errorAt(requireError(open(wrong)), at + "/seed"));
    wrong["seed"] = 1.5;
    CHECK(errorAt(requireError(open(wrong)), at + "/seed"));
    CHECK(errorAt(requireError(open("return 1")), at));
    CHECK(open(toJson(recipe())));
}

TEST_CASE("music recipe: a profile saves only when it is not interactive (2.28)") {
    // Interactive, as every earlier recipe was written, adds no member: the
    // encoding of an older recipe, and so its recipe_hash, does not change.
    CHECK_FALSE(toJson(recipe()).find("profile"));
    auto sparse = toJson(recipe());
    CHECK(requireValue(schemaOf<MusicRecipe>().decode(sparse)).profile == "interactive");
    sparse["profile"] = "interactive";
    CHECK(requireValue(schemaOf<MusicRecipe>().decode(sparse)) == recipe());
    const Rig r = rig();
    // A known larger profile, and one a later build may add, which is kept as written.
    for (const char* name : {"background", "extended", "overnight-2"}) {
        CAPTURE(name);
        MusicRecipe profiled = recipe();
        profiled.profile = name;
        CHECK(toJson(profiled)["profile"] == name);
        Session s = r.s;
        for (Id owner : {r.midiTake, r.audioTake, r.autoItem})
            s = requireValue(withMusic(s, owner, profiled));
        const std::string bytes = serializeProject(s);
        CHECK(bytes.find("\"supple.project/2.29\"") != std::string::npos);
        std::vector<schema::Warning> warnings;
        const Session again = requireValue(parseProject(bytes, &warnings));
        CHECK(warnings.empty());
        CHECK(again.takes.find(r.audioTake)->music == profiled);
        CHECK(again.autoItems.find(r.autoItem)->music == profiled);
        CHECK(serializeProject(again) == bytes);
    }
    // A 2.27 file has no profile and opens unchanged.
    const Session plain = requireValue(withMusic(r.s, r.audioTake, recipe()));
    auto doc = projectToJson(plain);
    doc["schema"] = "supple.project/2.27";
    std::vector<schema::Warning> warnings;
    const Session old = requireValue(projectFromJson(doc, &warnings));
    CHECK(warnings.empty());
    CHECK(old.takes.find(r.audioTake)->music->profile == "interactive");
    CHECK(serializeProject(old) == serializeProject(plain));
}

TEST_CASE("music recipe: editing the notes keeps the recipe and its hash") {
    const Rig r = rig();
    const Session s = requireValue(withMusic(r.s, r.midiTake, recipe()));
    EditTxn t(s, 3);
    t.modify<MidiSource>(r.midi, [](MidiSource& m) { m.sequence.notes[0].pitch = 64; });
    const Session edited = requireValue(t.commit());
    CHECK(edited.takes.find(r.midiTake)->music == recipe());
    const Session again = requireValue(parseProject(serializeProject(edited)));
    CHECK(again.takes.find(r.midiTake)->music == recipe());
}

TEST_CASE("music base: a MIDI source without one writes no member, and opens without one") {
    const Rig r = rig();
    const std::string bytes = serializeProject(r.s);
    CHECK(bytes.find("\"music_base\"") == std::string::npos);
    CHECK_FALSE(toJson(MidiSource{}).find("music_base"));
    for (const char* version :
         {"supple.project/2.24", "supple.project/2.25", "supple.project/2.26",
          "supple.project/2.27", "supple.project/2.28", "supple.project/2.29"}) {
        CAPTURE(version);
        auto doc = json::parse(bytes).value();
        doc["schema"] = version;
        std::vector<schema::Warning> warnings;
        const Session old = requireValue(projectFromJson(doc, &warnings));
        CHECK(warnings.empty());
        for (const auto& e : old.midi) CHECK_FALSE(e.value->musicBase);
        CHECK(serializeProject(old) == bytes);
    }
}

TEST_CASE("music base: the code's notes save and reopen beside the edited ones") {
    const Rig r = rig();
    const midi::Sequence played = r.s.midi.find(r.midi)->sequence;
    REQUIRE(played != originalNotes());
    // With a recipe on the take or without: the model requires no owner to agree.
    for (const Session& start : {r.s, requireValue(withMusic(r.s, r.midiTake, recipe()))}) {
        const Session s = requireValue(withBase(start, r.midi, originalNotes()));
        const std::string bytes = serializeProject(s);
        std::vector<schema::Warning> warnings;
        const Session again = requireValue(parseProject(bytes, &warnings));
        CHECK(warnings.empty());
        REQUIRE(again.midi.find(r.midi));
        CHECK(again.midi.find(r.midi)->sequence == played);
        CHECK(again.midi.find(r.midi)->musicBase == originalNotes());
        CHECK(again.takes.find(r.midiTake)->music == start.takes.find(r.midiTake)->music);
        CHECK(serializeProject(again) == bytes);

        // It has the form of `sequence`, and taking it away restores the file.
        MidiSource original;
        original.sequence = originalNotes();
        const auto expected = toJson(original);
        const auto written = toJson(*s.midi.find(r.midi));
        REQUIRE(written.find("music_base"));
        CHECK(*written.find("music_base") == *expected.find("sequence"));
        const Session cleared = requireValue(withBase(s, r.midi, std::nullopt));
        CHECK(serializeProject(cleared) == serializeProject(start));
    }
}

TEST_CASE("music base: a file refuses a malformed one at its member") {
    const Rig r = rig();
    const std::string at = "/sources/midi/" + r.midi.str() + "/music_base";
    const auto open = [&](json::Value base) {
        auto doc = projectToJson(r.s);
        doc["sources"]["midi"][r.midi.str()]["music_base"] = std::move(base);
        return parseProject(json::writeCanonical(doc));
    };
    struct Bad {
        const char* text;
        const char* path;
    };
    for (const Bad& c : {Bad{R"("notes")", ""}, Bad{R"([])", ""}, Bad{R"({"ppq": 0})", "/ppq"},
                         Bad{R"({"length": -1})", "/length"}, Bad{R"({"notes": {}})", "/notes"},
                         Bad{R"({"notes": [[0, 480, 1]]})", "/notes/0"},
                         Bad{R"({"notes": [[0, 480, 1, 128, 100]]})", "/notes/0/3"},
                         Bad{R"({"controls": [[0, "knob", 1, 1, 1]]})", "/controls/0/1"},
                         Bad{R"({"sysex": [[0, "F0 01"]]})", "/sysex/0/1"}}) {
        CAPTURE(c.text);
        CHECK(errorAt(requireError(open(json::parse(c.text).value())), at + c.path));
    }
    CHECK(open(
        json::parse(R"({"ppq": 960, "length": 480, "notes": [[0, 480, 1, 60, 100]]})").value()));
}

TEST_CASE("music base: history's budget counts its events") {
    const Rig r = rig();
    const midi::Sequence base = originalNotes();
    const Session s = requireValue(withBase(r.s, r.midi, base));
    const auto heap = base.notes.size() * sizeof(midi::Note) +
                      base.controls.size() * sizeof(midi::Control) +
                      base.sysex.size() * sizeof(midi::Sysex) + base.sysex[0].bytes.size();
    CHECK(VersionStore(s).retainedBytes() == VersionStore(r.s).retainedBytes() + heap);
    // An empty one is inside the source itself.
    const Session empty = requireValue(withBase(r.s, r.midi, midi::Sequence{}));
    CHECK(VersionStore(empty).retainedBytes() == VersionStore(r.s).retainedBytes());
}

TEST_CASE("music recipe: an automation item saves one, and keeps it through a hand edit") {
    const Rig r = rig();
    MusicRecipe held = recipe();
    held.input = MusicInput{kHash, 12, 48000};
    const Session s = requireValue(withMusic(r.s, r.autoItem, held));
    CHECK(VersionStore(s).retainedBytes() >=
          VersionStore(r.s).retainedBytes() + held.source.size());  // the budget counts the code

    EditTxn t(s, s.version + 1);
    t.modify<AutomationItem>(r.autoItem, [](AutomationItem& x) {
        x.sourceLength = 3;
        x.points[1].value = -12;
    });
    for (const Session& saved : {s, requireValue(t.commit())}) {
        const std::string bytes = serializeProject(saved);
        std::vector<schema::Warning> warnings;
        const Session again = requireValue(parseProject(bytes, &warnings));
        CHECK(warnings.empty());
        REQUIRE(again.autoItems.find(r.autoItem));
        CHECK(again.autoItems.find(r.autoItem)->music == held);
        CHECK(serializeProject(again) == bytes);
    }

    // A file refuses a bad one at its member, as it does a take's.
    auto doc = projectToJson(s);
    doc["automation_items"][r.autoItem.str()]["music"]["controls"].asArray()[1]["name"] = "tr_1";
    CHECK(errorAt(requireError(parseProject(json::writeCanonical(doc))),
                  "/automation_items/" + r.autoItem.str() + "/music/controls/1/name"));
}

TEST_CASE("music recipe: history, branches and ID remaps keep it") {
    const Rig r = rig();
    VersionStore vs(r.s);
    const auto bytes = vs.retainedBytes();
    REQUIRE(vs.createBranch("code", "main"));
    REQUIRE(vs.switchBranch("code"));
    MusicRecipe large = recipe();
    large.source.assign(65536, 'x');
    EditTxn t(*vs.head(), vs.nextVersion());
    t.modify<Take>(r.midiTake, [&](Take& x) { x.music = large; });
    auto changes = t.changes();
    Session next = requireValue(t.commit());
    const auto diffs = diff(r.s, next);
    REQUIRE(diffs.size() == 1);
    CHECK(diffs[0].fields == std::vector<std::string>{"music"});
    REQUIRE(vs.commit(std::move(next), {"music", "test", {}, {}}, std::move(changes), {}));
    CHECK(vs.retainedBytes() >= bytes + large.source.size());  // the budget counts the code

    const auto opened = requireValue(parseProjectFile(serializeProjectFile(vs)));
    CHECK_FALSE(opened.branchesDropped);
    CHECK_FALSE(opened.store.head("main")->takes.find(r.midiTake)->music);
    CHECK(opened.store.head("code")->takes.find(r.midiTake)->music == large);

    // A merge rewrites IDs; a control or code that reads like one is text.
    const std::map<Id, Id> remap{{*Id::parse("tr_1"), *Id::parse("tr_9")}};
    CHECK(remapIds(toJson(recipe()), schemaOf<MusicRecipe>().jsonSchema(), remap) ==
          toJson(recipe()));
}

TEST_CASE("music part: a take and an automation item save one whose item is gone") {
    const Rig r = rig();
    REQUIRE_FALSE(r.s.items.find(kGone));
    const MusicRecipe held = partRecipe();
    midi::Sequence canonical = held.part->sequence;
    canonical.canonicalize();
    REQUIRE(canonical == held.part->sequence);
    Session s = r.s;
    for (Id owner : {r.midiTake, r.audioTake, r.clipTake, r.autoItem})
        s = requireValue(withMusic(s, owner, held));
    const std::string bytes = serializeProject(s);
    std::vector<schema::Warning> warnings;
    const Session again = requireValue(parseProject(bytes, &warnings));
    CHECK(warnings.empty());
    for (Id take : {r.midiTake, r.audioTake, r.clipTake})
        CHECK(again.takes.find(take)->music == held);
    CHECK(again.autoItems.find(r.autoItem)->music == held);
    CHECK(serializeProject(again) == bytes);

    const auto written = toJson(held);
    REQUIRE(written.find("part"));
    const auto expected = json::parse(R"({
        "item": "it_999",
        "sequence": {
            "ppq": 960, "length": 3840,
            "notes": [[0, 480, 1, 60, 100, 0], [0, 1, 1, 64, 1, 127], [0, 1, 2, 64, 1, 127],
                      [3839, 1, 16, 127, 127, 33]],
            "controls": [[0, "cc", 1, 64, 127], [0, "cc", 1, 64, 0], [0, "program", 1, 0, 5],
                         [0, "pressure", 1, 0, 127], [0, "poly", 1, 60, 80],
                         [0, "bend", 1, 0, -8192], [3839, "bend", 16, 0, 8191]]},
        "ignored_sysex": 2, "ignored_turns": 3})")
                              .value();
    CHECK(*written.find("part") == expected);
}

TEST_CASE("music part: absent members, and the limits themselves") {
    CHECK_FALSE(toJson(recipe()).find("part"));
    CHECK_FALSE(requireValue(schemaOf<MusicRecipe>().decode(toJson(recipe()))).part);

    MusicRecipe plain = partRecipe();
    plain.part->ignoredSysex = 0;
    plain.part->ignoredTurns = 0;
    const auto written = toJson(plain);
    REQUIRE(written.find("part"));
    CHECK_FALSE(written.find("part")->find("ignored_sysex"));
    CHECK_FALSE(written.find("part")->find("ignored_turns"));
    CHECK(requireValue(schemaOf<MusicRecipe>().decode(written)) == plain);
    auto detached = written;
    detached["part"].asObject().erase("item");
    plain.part->item.reset();
    CHECK(requireValue(schemaOf<MusicRecipe>().decode(detached)) == plain);
    CHECK(toJson(plain) == detached);
    detached["part"].asObject().erase("sequence");
    CHECK(errorAt(requireError(schemaOf<MusicRecipe>().decode(detached)), "/part/sequence"));

    const Rig r = rig();
    MusicRecipe silent = partRecipe();
    silent.part->sequence = {};
    silent.part->sequence.length = 1;
    MusicRecipe full = silent;
    full.part->sequence.length = 4096 * 960;
    for (int i = 0; i < 4096; ++i) {
        full.part->sequence.notes.push_back({i * 960, 960, 0, 60, 100, 0});
        full.part->sequence.controls.push_back({i * 960, midi::ControlKind::CC, 0, 1, i % 128});
    }
    for (const MusicRecipe& held : {silent, full}) {
        const Session s = requireValue(withMusic(r.s, r.midiTake, held));
        const Session again = requireValue(parseProject(serializeProject(s)));
        CHECK(again.takes.find(r.midiTake)->music == held);
    }
}

TEST_CASE("music part: a commit refuses an event no MIDI message can carry") {
    const Rig r = rig();
    const auto most = std::numeric_limits<std::int64_t>::max();
    const auto refused = [&](const MusicPart& bad, const std::string& path) {
        MusicRecipe held = recipe();
        held.part = bad;
        for (const auto& [owner, map] :
             {std::pair{r.midiTake, "/takes/"}, std::pair{r.autoItem, "/automation_items/"}}) {
            const Error e = requireError(withMusic(r.s, owner, held));
            CHECK(e.code == "model.invariant");
            CHECK(errorAt(e, map + owner.str() + "/music/part/sequence" + path));
        }
    };
    const std::vector<std::function<void(midi::Note&)>> notes = {
        [](auto& n) { n.start = -1; },       [=](auto& n) { n.start = most; },
        [](auto& n) { n.length = -1; },      [=](auto& n) { n.length = most; },
        [](auto& n) { n.channel = 16; },     [](auto& n) { n.pitch = 128; },
        [](auto& n) { n.velocity = 0; },     [](auto& n) { n.velocity = 128; },
        [](auto& n) { n.offVelocity = 128; }};
    for (std::size_t i = 0; i < notes.size(); ++i) {
        CAPTURE(i);
        MusicPart bad = performance();
        notes[i](bad.sequence.notes[0]);
        refused(bad, "/notes/0");
    }
    // The control at `index` of the performance has the kind each case is about.
    struct BadControl {
        std::size_t index;
        std::function<void(midi::Control&)> edit;
    };
    const std::vector<BadControl> controls = {
        {0, [](auto& c) { c.tick = -1; }},
        {0, [=](auto& c) { c.tick = most; }},
        {0, [](auto& c) { c.channel = 16; }},
        {0, [](auto& c) { c.kind = static_cast<midi::ControlKind>(5); }},
        {0, [](auto& c) { c.number = 128; }},
        {0, [](auto& c) { c.value = 128; }},
        {0, [](auto& c) { c.value = -1; }},
        {2, [](auto& c) { c.value = 128; }},
        {3, [](auto& c) { c.value = -1; }},
        {4, [](auto& c) { c.number = 128; }},
        {4, [](auto& c) { c.value = 128; }},
        {5, [](auto& c) { c.value = -8193; }},
        {6, [](auto& c) { c.value = 8192; }}};
    for (std::size_t i = 0; i < controls.size(); ++i) {
        CAPTURE(i);
        MusicPart bad = performance();
        controls[i].edit(bad.sequence.controls[controls[i].index]);
        refused(bad, "/controls/" + std::to_string(controls[i].index));
    }
}

TEST_CASE("music part: a file refuses a malformed one at its member") {
    const Rig r = rig();
    const auto refused = [&](const char* text, const std::string& path) {
        CAPTURE(text);
        auto music = toJson(recipe());
        music["part"] = json::parse(text).value();
        auto doc = projectToJson(r.s);
        doc["takes"][r.midiTake.str()]["music"] = music;
        CHECK(errorAt(requireError(parseProject(json::writeCanonical(doc))),
                      "/takes/" + r.midiTake.str() + "/music/part" + path));
        doc = projectToJson(r.s);
        doc["automation_items"][r.autoItem.str()]["music"] = music;
        CHECK(errorAt(requireError(parseProject(json::writeCanonical(doc))),
                      "/automation_items/" + r.autoItem.str() + "/music/part" + path));
    };
    refused(R"("it_1")", "");
    refused(R"({"item": "bass.mid", "sequence": {"length": 960}})", "/item");
    refused(R"({"item": 1, "sequence": {"length": 960}})", "/item");
    refused(R"({"item": "it_1", "sequence": []})", "/sequence");
    refused(R"({"item": "it_1", "sequence": {}})", "/sequence/length");
    refused(R"({"item": "it_1", "sequence": {"length": 960}, "ignored_sysex": 0.5})",
            "/ignored_sysex");
    refused(R"({"item": "it_1", "sequence": {"length": 960}, "ignored_turns": 0.5})",
            "/ignored_turns");
    refused(R"({"item": "it_1", "sequence": {"length": 960, "notes": [[0, 1, 17, 60, 1]]}})",
            "/sequence/notes/0/2");
    refused(R"({"item": "it_1", "sequence": {"length": 960, "notes": [[0, 1, 1, 60, 0]]}})",
            "/sequence/notes/0/4");
    refused(R"({"item": "it_1", "sequence": {"length": 960, "controls": [[0, "knob", 1, 1, 1]]}})",
            "/sequence/controls/0/1");
    refused(
        R"({"item": "it_1", "sequence": {"length": 960, "controls": [[0, "bend", 1, 0, 8192]]}})",
        "/sequence/controls/0/4");
}

TEST_CASE("music part: history counts its events, and branches and ID remaps keep it") {
    const Rig r = rig();
    const MusicRecipe held = partRecipe();
    const auto heap = held.part->sequence.notes.size() * sizeof(midi::Note) +
                      held.part->sequence.controls.size() * sizeof(midi::Control);
    for (Id owner : {r.midiTake, r.autoItem}) {
        const Session without = requireValue(withMusic(r.s, owner, recipe()));
        const Session with = requireValue(withMusic(r.s, owner, held));
        CHECK(VersionStore(with).retainedBytes() == VersionStore(without).retainedBytes() + heap);
    }

    VersionStore vs(r.s);
    REQUIRE(vs.createBranch("part", "main"));
    REQUIRE(vs.switchBranch("part"));
    EditTxn t(*vs.head(), vs.nextVersion());
    t.modify<Take>(r.midiTake, [&](Take& x) { x.music = held; });
    t.modify<AutomationItem>(r.autoItem, [&](AutomationItem& x) { x.music = held; });
    auto changes = t.changes();
    Session next = requireValue(t.commit());
    REQUIRE(vs.commit(std::move(next), {"music", "test", {}, {}}, std::move(changes), {}));
    const auto opened = requireValue(parseProjectFile(serializeProjectFile(vs)));
    CHECK_FALSE(opened.branchesDropped);
    CHECK_FALSE(opened.store.head("main")->takes.find(r.midiTake)->music);
    CHECK(opened.store.head("part")->takes.find(r.midiTake)->music == held);
    CHECK(opened.store.head("part")->autoItems.find(r.autoItem)->music == held);

    // A branch replay follows the origin to its new ID, and changes nothing else.
    const Id moved{Kind::Item, 1234};
    const std::map<Id, Id> remap{{kGone, moved}};
    MusicRecipe expected = held;
    expected.part->item = moved;
    CHECK(remapIds(toJson(held), schemaOf<MusicRecipe>().jsonSchema(), remap) == toJson(expected));
    const auto onTake = [](const MusicRecipe& music) {
        Take take;
        take.music = music;
        return toJson(take);
    };
    CHECK(remapIds(onTake(held), schemaOf<Take>().jsonSchema(), remap) == onTake(expected));
}
