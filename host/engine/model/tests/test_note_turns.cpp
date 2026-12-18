// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A note's own knob turns (schema 2.26): how they compare, save, reopen and are refused.
#include <doctest/doctest.h>
#include <supple/midi/midi.h>
#include <supple/model/project_file.h>
#include <supple/model/schemas.h>
#include <supple/model/session.h>
#include <supple/model/versions.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace supple;
using namespace supple::model;

namespace {

using KnobPtr = std::shared_ptr<const midi::Knob>;

constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kNan = std::numeric_limits<double>::quiet_NaN();
constexpr double kHuge = std::numeric_limits<double>::max();

// Every call makes a descriptor of its own, so equality cannot come from the pointer.
KnobPtr knob(std::string key, std::string name, double minimum = 0, double maximum = 1) {
    return std::make_shared<const midi::Knob>(
        midi::Knob{std::move(key), std::move(name), minimum, maximum});
}
KnobPtr ring() { return knob("ring", "Ring"); }
KnobPtr tone() { return knob("tone", "Tone", -4, 8); }

midi::Note note(std::int64_t start, std::vector<midi::Turn> turns = {}) {
    midi::Note n{start, 480, 0, 60, 100, 0};
    n.turns = std::move(turns);
    return n;
}

// `count` turns of different knobs, sorted by key.
std::vector<midi::Turn> manyTurns(int count) {
    std::vector<midi::Turn> turns;
    for (int i = 0; i < count; ++i) {
        const std::string suffix(1, static_cast<char>('a' + i));
        turns.push_back({knob("knob_" + suffix, "Knob " + suffix), (i + 1) / 16.0});
    }
    return turns;
}

midi::Sequence sequence(std::vector<midi::Note> notes) {
    midi::Sequence q;
    q.ppq = 960;
    q.length = 3840;
    q.notes = std::move(notes);
    return q;
}

json::Value parsed(const std::string& text) { return requireValue(json::parse(text)); }

struct Rig {
    Session s;
    Id midi;
};

// One track with one item, which plays a MIDI take of two plain notes.
Rig rig() {
    Rig r;
    EditTxn t(Session::create(), 1);
    Track track;
    track.parent = kMaster;
    const Id trackId = t.create(track);
    t.modify<Track>(kMaster, [&](Track& m) { m.children.push_back(trackId); });
    MidiSource source;
    source.sequence = sequence({note(0), note(960)});
    r.midi = t.create(source);
    Take take;
    take.source = r.midi;
    const Id takeId = t.create(take);
    Item item;
    item.track = trackId;
    item.length = 4;
    item.takes = {takeId};
    item.activeTake = takeId;
    t.create(item);
    r.s = requireValue(t.commit());
    return r;
}

Result<Session> withSequence(const Rig& r, midi::Sequence q) {
    EditTxn t(r.s, r.s.version + 1);
    t.modify<MidiSource>(r.midi, [&](MidiSource& m) { m.sequence = std::move(q); });
    return t.commit();
}
Result<Session> withTurns(const Rig& r, std::vector<midi::Turn> turns) {
    return withSequence(r, sequence({note(0, std::move(turns))}));
}
Result<Session> withBase(const Rig& r, midi::Sequence q) {
    EditTxn t(r.s, r.s.version + 1);
    t.modify<MidiSource>(r.midi, [&](MidiSource& m) { m.musicBase = std::move(q); });
    return t.commit();
}

const midi::Sequence& played(const Session& s, Id source) {
    const MidiSource* m = s.midi.find(source);
    REQUIRE(m);
    return m->sequence;
}

json::Value sequenceJson(const Session& s, Id source) {
    const json::Value doc = toJson(*s.midi.find(source));
    const json::Value* q = doc.find("sequence");
    REQUIRE(q);
    return *q;
}

// Opens the rig's project with `q` in place of one of its source's sequences.
Result<Session> open(const Rig& r, json::Value q, const char* member = "sequence",
                     std::vector<schema::Warning>* warnings = nullptr) {
    auto doc = projectToJson(r.s);
    doc["sources"]["midi"][r.midi.str()][member] = std::move(q);
    return projectFromJson(doc, warnings);
}

// The error itself, or any of the problems it collects, at or below `path`.
bool errorUnder(const Error& e, const std::string& path) {
    return e.path == path || e.path.rfind(path + "/", 0) == 0 ||
           std::any_of(e.details.begin(), e.details.end(),
                       [&](const Error& d) { return errorUnder(d, path); });
}

json::Value fileSequence(const std::string& knobs, const std::string& notes) {
    return parsed(R"({"ppq": 960, "length": 3840, "knobs": )" + knobs + R"(, "notes": )" + notes +
                  "}");
}

const std::string kRingJson = R"({"key": "ring", "name": "Ring", "min": 0, "max": 1})";
const std::string kToneJson = R"({"key": "tone", "name": "Tone", "min": -4, "max": 8})";

// One note with `cell` after its release velocity.
std::string noteWith(const std::string& cell) { return "[[0, 480, 1, 60, 100, 0, " + cell + "]]"; }

std::string utf8(const char* character, std::size_t count) {
    std::string out;
    for (std::size_t i = 0; i < count; ++i) out += character;
    return out;
}

struct BadKnob {
    const char* what;
    midi::Knob knob;
};
const std::vector<BadKnob>& badKnobs() {
    static const std::vector<BadKnob> cases = {
        {"empty key", {"", "Ring", 0, 1}},
        {"upper-case key", {"Ring", "Ring", 0, 1}},
        {"key with a space", {"ring level", "Ring", 0, 1}},
        {"key with a hyphen", {"ring-level", "Ring", 0, 1}},
        {"key starting with a digit", {"1ring", "Ring", 0, 1}},
        {"key outside ASCII", {"r\xc3\xafng", "Ring", 0, 1}},
        {"key of 64 bytes", {std::string(64, 'k'), "Ring", 0, 1}},
        {"empty name", {"ring", "", 0, 1}},
        {"name of 64 bytes", {"ring", std::string(64, 'n'), 0, 1}},
        {"name of 64 bytes in 32 characters", {"ring", utf8("\xc3\xa9", 32), 0, 1}},
        {"name on two lines", {"ring", "Ring\nlevel", 0, 1}},
        {"name with a carriage return", {"ring", "Ring\rlevel", 0, 1}},
        {"empty range", {"ring", "Ring", 1, 1}},
        {"reversed range", {"ring", "Ring", 1, 0}},
        {"range with no finite span", {"ring", "Ring", -kHuge, kHuge}},
    };
    return cases;
}

std::uint64_t retained(const Session& s) { return VersionStore(s).retainedBytes(); }

}  // namespace

TEST_CASE("note turns: knobs, turns and notes compare by value") {
    CHECK(*ring() == *ring());
    CHECK_FALSE(*ring() == *knob("ringing", "Ring"));
    CHECK_FALSE(*ring() == *knob("ring", "Ringing"));
    CHECK_FALSE(*ring() == *knob("ring", "Ring", -1, 1));
    CHECK_FALSE(*ring() == *knob("ring", "Ring", 0, 2));

    const midi::Turn turn{ring(), 0.5};
    const midi::Turn same{ring(), 0.5};
    REQUIRE(turn.knob != same.knob);  // two descriptors, one value
    CHECK(turn == same);
    CHECK_FALSE(turn == midi::Turn{ring(), 0.25});
    CHECK_FALSE(turn == midi::Turn{tone(), 0.5});

    CHECK(note(0).turns.empty());
    CHECK(note(0, {turn}) == note(0, {same}));
    CHECK_FALSE(note(0, {turn}) == note(0));
    CHECK_FALSE(note(0, {turn}) == note(0, {{ring(), 0.25}}));
    CHECK(sequence({note(0, {turn})}) == sequence({note(0, {same})}));
}

TEST_CASE("note turns: canonicalize sorts a note's turns by knob key") {
    const KnobPtr a = knob("attack", "Zed"), r = ring(), t = tone();
    auto q = sequence({note(0, {{t, 1}, {a, 0.5}, {r, -0.5}})});
    q.canonicalize();
    REQUIRE(q.notes.size() == 1);
    CHECK(q == sequence({note(0, {{a, 0.5}, {r, -0.5}, {t, 1}})}));
    const auto once = q;
    q.canonicalize();
    CHECK(q == once);
}

TEST_CASE("note turns: canonicalize keeps unisons that turn differently and merges equal ones") {
    // Seven notes that agree in all six plain fields.
    const std::vector<midi::Note> distinct = {
        note(0),
        note(0, {{ring(), 0.25}}),
        note(0, {{ring(), 0.5}}),
        note(0, {{tone(), 0.5}}),
        note(0, {{knob("ring", "Ring", 0, 2), 0.5}}),
        note(0, {{knob("ring", "Bell"), 0.5}}),
        note(0, {{ring(), 0.5}, {tone(), 0.5}}),
    };
    auto forward = sequence(distinct);
    forward.notes.push_back(note(0));
    forward.notes.push_back(note(0, {{ring(), 0.5}}));                 // another descriptor
    forward.notes.push_back(note(0, {{tone(), 0.5}, {ring(), 0.5}}));  // another order
    auto backward = forward;
    std::reverse(backward.notes.begin(), backward.notes.end());
    forward.canonicalize();
    backward.canonicalize();
    CHECK(forward.notes.size() == distinct.size());
    for (std::size_t i = 0; i < distinct.size(); ++i) {
        CAPTURE(i);
        CHECK(std::count(forward.notes.begin(), forward.notes.end(), distinct[i]) == 1);
    }
    CHECK(forward == backward);  // the order is the notes' own, not the input's
}

TEST_CASE("note turns: the six plain fields order notes before their turns do") {
    midi::Note low = note(0, {{tone(), 8}});
    low.pitch = 48;
    midi::Note soft = note(0, {{tone(), 8}});
    soft.velocity = 20;
    midi::Note released = note(0, {{ring(), -1}});
    released.offVelocity = 1;
    const midi::Note plain = note(0), late = note(960);
    auto q = sequence({late, released, plain, soft, low});
    q.canonicalize();
    CHECK(q == sequence({low, soft, plain, released, late}));
}

TEST_CASE("note turns: plain notes keep their form, and a 2.25 file opens unchanged") {
    const Rig r = rig();
    CHECK(kProjectSchema == "supple.project/2.28");
    const std::string bytes = serializeProject(r.s);
    CHECK(bytes.find("\"supple.project/2.28\"") != std::string::npos);
    const auto written = sequenceJson(r.s, r.midi);
    CHECK_FALSE(written.find("knobs"));
    CHECK(written == parsed(R"({"ppq": 960, "length": 3840,
        "notes": [[0, 480, 1, 60, 100, 0], [960, 480, 1, 60, 100, 0]]})"));

    auto doc = parsed(bytes);
    doc["schema"] = "supple.project/2.25";
    // A row may leave its release velocity out.
    doc["sources"]["midi"][r.midi.str()]["sequence"]["notes"] =
        parsed("[[0, 480, 1, 60, 100], [960, 480, 1, 60, 100, 0]]");
    std::vector<schema::Warning> warnings;
    const Session old = requireValue(projectFromJson(doc, &warnings));
    CHECK(warnings.empty());
    for (const auto& n : played(old, r.midi).notes) CHECK(n.turns.empty());
    CHECK(serializeProject(old) == bytes);
}

TEST_CASE("note turns: only turned notes gain a cell, and knobs are listed by first use") {
    const Rig r = rig();
    midi::Note last = note(1920, {{ring(), 1}});
    last.offVelocity = 64;
    // Equal descriptors behind different pointers are one knob in the file.
    const auto q = sequence(
        {note(0), note(480, {{tone(), -2.5}}), note(960, {{ring(), 0.5}, {tone(), 12}}), last});
    const Session s = requireValue(withSequence(r, q));
    // The second note's turns stay in key order though the file lists Tone first. A turned
    // note writes its release velocity even when it is zero, so the turns stay the 7th cell.
    const auto expected =
        fileSequence("[" + kToneJson + ", " + kRingJson + "]",
                     "[[0, 480, 1, 60, 100, 0], [480, 480, 1, 60, 100, 0, [[0, -2.5]]], "
                     "[960, 480, 1, 60, 100, 0, [[1, 0.5], [0, 12]]], "
                     "[1920, 480, 1, 60, 100, 64, [[1, 1]]]]");
    CHECK(sequenceJson(s, r.midi) == expected);

    const std::string bytes = serializeProject(s);
    std::vector<schema::Warning> warnings;
    const Session again = requireValue(parseProject(bytes, &warnings));
    CHECK(warnings.empty());
    CHECK(played(again, r.midi) == q);
    CHECK(serializeProject(again) == bytes);
}

TEST_CASE("note turns: notes read from a file share one descriptor per knob") {
    const Rig r = rig();
    const auto doc = fileSequence("[" + kRingJson + ", " + kToneJson + "]",
                                  "[[0, 480, 1, 60, 100, 0, [[0, 0.5], [1, 3]]], "
                                  "[960, 480, 1, 62, 100, 0, [[0, -1]]]]");
    std::vector<schema::Warning> warnings;
    const Session s = requireValue(open(r, doc, "sequence", &warnings));
    CHECK(warnings.empty());
    const auto& notes = played(s, r.midi).notes;
    REQUIRE(notes.size() == 2);
    REQUIRE(notes[0].turns.size() == 2);
    REQUIRE(notes[1].turns.size() == 1);
    REQUIRE(notes[0].turns[0].knob);
    CHECK(*notes[0].turns[0].knob == *ring());
    CHECK(notes[0].turns[0].amount == 0.5);
    CHECK(notes[0].turns[1] == midi::Turn{tone(), 3});
    CHECK(notes[1].turns[0] == midi::Turn{ring(), -1});
    CHECK(notes[0].turns[0].knob == notes[1].turns[0].knob);
    CHECK(sequenceJson(s, r.midi) == doc);
}

TEST_CASE("note turns: unisons that turn differently survive saving") {
    const Rig r = rig();
    auto q = sequence({note(0), note(0, {{ring(), 0.25}}), note(0, {{ring(), 0.5}})});
    q.canonicalize();
    REQUIRE(q.notes.size() == 3);
    const Session s = requireValue(withSequence(r, q));
    const Session again = requireValue(parseProject(serializeProject(s)));
    CHECK(played(again, r.midi) == q);
}

TEST_CASE("note turns: the code's own notes keep their turns beside the edited ones") {
    const Rig r = rig();
    const auto base = sequence({note(0, {{tone(), -1}}), note(960, {{ring(), 0.5}})});
    const Session s = requireValue(withBase(r, base));
    const auto source = toJson(*s.midi.find(r.midi));
    CHECK_FALSE(source.find("sequence")->find("knobs"));
    REQUIRE(source.find("music_base"));
    REQUIRE(source.find("music_base")->find("knobs"));
    CHECK(*source.find("music_base")->find("knobs") ==
          parsed("[" + kToneJson + ", " + kRingJson + "]"));
    const std::string bytes = serializeProject(s);
    const Session again = requireValue(parseProject(bytes));
    CHECK(played(again, r.midi) == played(r.s, r.midi));
    REQUIRE(again.midi.find(r.midi)->musicBase);
    CHECK(*again.midi.find(r.midi)->musicBase == base);
    CHECK(serializeProject(again) == bytes);

    // It is checked like the played notes, by an edit and by a file.
    CHECK_FALSE(withBase(r, sequence({note(0, {{nullptr, 0.5}})})));
    const std::string at = "/sources/midi/" + r.midi.str() + "/music_base";
    const auto bad = fileSequence("[" + kRingJson + "]", noteWith("[[1, 0.5]]"));
    CHECK(errorUnder(requireError(open(r, bad, "music_base")), at));
}

TEST_CASE("note turns: values at the edge of every rule are accepted and reopen exactly") {
    const Rig r = rig();
    const std::vector<std::vector<midi::Turn>> cases = {
        {{ring(), 1}},
        {{ring(), -1}},
        {{tone(), 12}},  // the span, beyond either end of the range
        {{tone(), -12}},
        {{ring(), 1e-300}},
        {{ring(), 0.1}},
        {{knob("k", "n"), 0.5}},
        {{knob("ring_2", "Ring 2"), 0.5}},
        {{knob(std::string(63, 'k'), std::string(63, 'n')), 0.5}},
        {{knob("ring", utf8("\xc3\xa9", 31) + "e"), 0.5}},  // 63 bytes
        {{knob("ring", "Ring", -kHuge / 2, kHuge / 2), kHuge}},
        manyTurns(8),
    };
    for (std::size_t i = 0; i < cases.size(); ++i) {
        CAPTURE(i);
        const auto q = sequence({note(0, cases[i])});
        const Session s = requireValue(withSequence(r, q));
        const std::string bytes = serializeProject(s);
        const Session again = requireValue(parseProject(bytes));
        CHECK(played(again, r.midi) == q);
        CHECK(serializeProject(again) == bytes);
    }
}

TEST_CASE("note turns: an edit refuses turns that break a rule") {
    const Rig r = rig();
    struct Bad {
        const char* what;
        std::vector<midi::Turn> turns;
    };
    for (const Bad& c : {
             Bad{"no knob", {{nullptr, 0.5}}},
             Bad{"no knob after a good turn", {{ring(), 0.5}, {nullptr, 0.5}}},
             Bad{"zero", {{ring(), 0.0}}},
             Bad{"negative zero", {{ring(), -0.0}}},
             Bad{"not a number", {{ring(), kNan}}},
             Bad{"infinite", {{ring(), kInf}}},
             Bad{"negative infinite", {{ring(), -kInf}}},
             Bad{"above the span", {{tone(), std::nextafter(12.0, 13.0)}}},
             Bad{"below the span", {{tone(), std::nextafter(-12.0, -13.0)}}},
             Bad{"out of order", {{tone(), 0.5}, {ring(), 0.5}}},
             Bad{"repeated knob", {{ring(), 0.25}, {ring(), 0.5}}},
             Bad{"repeated key", {{ring(), 0.5}, {knob("ring", "Bell", 0, 2), 0.5}}},
             Bad{"nine turns", manyTurns(9)},
         }) {
        CAPTURE(c.what);
        CHECK_FALSE(withTurns(r, c.turns));
        // The rules hold for every note, not only the first.
        CHECK_FALSE(withSequence(r, sequence({note(0), note(960, c.turns)})));
    }
    CHECK(withTurns(r, {{ring(), 0.5}, {tone(), 0.5}}));
}

TEST_CASE("note turns: an edit refuses a malformed knob") {
    const Rig r = rig();
    for (const BadKnob& c : badKnobs()) {
        CAPTURE(c.what);
        CHECK_FALSE(withTurns(r, {{std::make_shared<const midi::Knob>(c.knob), 0.5}}));
    }
    // A file cannot spell these.
    CHECK_FALSE(withTurns(r, {{knob("ring", "Ring", kNan, 1), 0.5}}));
    CHECK_FALSE(withTurns(r, {{knob("ring", "Ring", 0, kNan), 0.5}}));
    CHECK_FALSE(withTurns(r, {{knob("ring", "Ring", 0, kInf), 0.5}}));
    CHECK_FALSE(withTurns(r, {{knob("ring", "Ring", -kInf, 1), 0.5}}));
    CHECK_FALSE(withTurns(r, {{knob("ring", "Ring\xff"), 0.5}}));
    CHECK_FALSE(withTurns(r, {{knob("ring", "Ring\xc3"), 0.5}}));  // cut short
}

TEST_CASE("note turns: a file with a malformed knob does not open") {
    const Rig r = rig();
    const std::string at = "/sources/midi/" + r.midi.str() + "/sequence";
    const auto refused = [&](json::Value knobs) {
        auto q = fileSequence("[]", noteWith("[[0, 0.5]]"));
        q["knobs"] = std::move(knobs);
        CHECK(errorUnder(requireError(open(r, std::move(q))), at));
    };
    REQUIRE(open(r, fileSequence("[" + kRingJson + "]", noteWith("[[0, 0.5]]"))));
    for (const BadKnob& c : badKnobs()) {
        CAPTURE(c.what);
        const auto entry = json::Value::object({{"key", c.knob.key},
                                                {"name", c.knob.name},
                                                {"min", c.knob.minimum},
                                                {"max", c.knob.maximum}});
        auto knobs = json::Value::array();
        knobs.push_back(entry);
        refused(knobs);
        // One that no note turns is no reason to drop it quietly.
        auto unused = parsed("[" + kRingJson + "]");
        unused.push_back(entry);
        refused(unused);
    }
    for (const char* knobs : {
             R"(false)",
             R"("ring")",
             R"({"key": "ring", "name": "Ring", "min": 0, "max": 1})",
             R"(["ring"])",
             R"([null])",
             R"([["ring", "Ring", 0, 1]])",
             R"([{"name": "Ring", "min": 0, "max": 1}])",
             R"([{"key": "ring", "min": 0, "max": 1}])",
             R"([{"key": "ring", "name": "Ring", "max": 1}])",
             R"([{"key": "ring", "name": "Ring", "min": 0}])",
             R"([{"key": 1, "name": "Ring", "min": 0, "max": 1}])",
             R"([{"key": "ring", "name": 1, "min": 0, "max": 1}])",
             R"([{"key": "ring", "name": "Ring", "min": "0", "max": 1}])",
             R"([{"key": "ring", "name": "Ring", "min": 0, "max": null}])",
         }) {
        CAPTURE(knobs);
        refused(parsed(knobs));
    }
}

TEST_CASE("note turns: a file with malformed turns does not open") {
    const Rig r = rig();
    const std::string at = "/sources/midi/" + r.midi.str() + "/sequence";
    const std::string knobs = "[" + kRingJson + ", " + kToneJson + "]";
    const auto refused = [&](const json::Value& q) {
        CHECK(errorUnder(requireError(open(r, q)), at));
    };
    REQUIRE(open(r, fileSequence(knobs, noteWith("[[0, 0.5], [1, 12]]"))));
    for (const char* cell : {
             // An index past the last knob, before the first, or 0 only once narrowed.
             "[[2, 0.5]]",
             "[[-1, 0.5]]",
             "[[4294967296, 0.5]]",
             "[[9223372036854775807, 0.5]]",
             // Not an index.
             "[[0.5, 0.5]]",
             "[[\"0\", 0.5]]",
             "[[\"ring\", 0.5]]",
             "[[null, 0.5]]",
             // A repeated key, and a bad turn after a good one.
             "[[0, 0.25], [0, 0.5]]",
             "[[0, 0.5], [2, 0.5]]",
             // Amounts that are zero, beyond the span or no number.
             "[[0, 0]]",
             "[[0, 1.5]]",
             "[[0, -1.5]]",
             "[[1, 12.5]]",
             "[[0, \"0.5\"]]",
             "[[0, null]]",
             "[[0, true]]",
             // Turn lists must be nonempty and in key order.
             "[]",
             "[[1, 0.5], [0, 0.5]]",
             // The wrong shape.
             "[[0]]",
             "[[]]",
             "[[0, 0.5, 1]]",
             "[0, 0.5]",
             "[null]",
             "[{\"0\": 0.5}]",
             "{\"0\": 0.5}",
             "0.5",
             "\"ring\"",
             "null",
         }) {
        CAPTURE(cell);
        // Keep both descriptors used so the failure must be in this row.
        refused(fileSequence(knobs, std::string("[[0,480,1,60,100,0,[[0,1],[1,1]]],") +
                                        "[480,480,1,60,100,0," + cell + "]]"));
    }
    // Turns in the release velocity's place, and a cell after the turns.
    refused(fileSequence(knobs, "[[0, 480, 1, 60, 100, [[0, 0.5]]]]"));
    refused(fileSequence(knobs, noteWith("[[0, 0.5]], 0")));
    // A bad note after good ones is not left out.
    refused(fileSequence(knobs,
                         "[[0, 480, 1, 60, 100, 0], [480, 480, 1, 60, 100, 0, [[0, 0.5]]], "
                         "[960, 480, 1, 60, 100, 0, [[2, 0.5]]]]"));
    // Turns with no knobs to point at.
    refused(fileSequence("[]", noteWith("[[0, 0.5]]")));
    refused(parsed(R"({"ppq": 960, "length": 3840, "notes": )" + noteWith("[[0, 0.5]]") + "}"));
}

TEST_CASE("note turns: a file may hold eight turns on a note, not nine") {
    const Rig r = rig();
    const auto file = [](int count) {
        std::string knobs, cell;
        for (int i = 0; i < count; ++i) {
            const std::string suffix(1, static_cast<char>('a' + i));
            const std::string comma = i ? ", " : "";
            knobs += comma + R"({"key": "knob_)" + suffix + R"(", "name": "Knob )" + suffix +
                     R"(", "min": 0, "max": 1})";
            cell +=
                comma + "[" + std::to_string(i) + ", " + json::formatDouble((i + 1) / 16.0) + "]";
        }
        return fileSequence("[" + knobs + "]", noteWith("[" + cell + "]"));
    };
    const Session s = requireValue(open(r, file(8)));
    CHECK(played(s, r.midi) == sequence({note(0, manyTurns(8))}));
    CHECK(sequenceJson(s, r.midi) == file(8));
    CHECK(
        errorUnder(requireError(open(r, file(9))), "/sources/midi/" + r.midi.str() + "/sequence"));
}

TEST_CASE("note turns: an instrument key may refer to different sounds on different notes") {
    const auto r = rig();
    const auto a = knob("shape", "Shape", 0, 1);
    const auto b = knob("shape", "Shape", -2, 2);
    const auto q = sequence({note(0, {{a, .25}}), note(0, {{b, .25}})});
    auto s = requireValue(withSequence(r, q));
    CHECK(played(requireValue(parseProject(serializeProject(s))), r.midi) == q);
    CHECK_FALSE(withTurns(r, {{a, .25}, {b, .25}}));
    const auto duplicate = "[" + kRingJson + ", " + kRingJson + "]";
    CHECK_FALSE(open(
        r,
        fileSequence(duplicate, "[[0,480,1,60,100,0,[[0,0.5]]], [960,480,1,60,100,0,[[1,0.5]]]]")));
    CHECK_FALSE(
        open(r, fileSequence("[" + kRingJson + ", " + kToneJson + "]", noteWith("[[0,0.5]]"))));
}

TEST_CASE("note turns: history's budget counts turns and their knobs") {
    const Rig r = rig();
    const auto bytes = [&](std::vector<midi::Turn> turns) {
        return retained(requireValue(withTurns(r, std::move(turns))));
    };
    const auto plain = bytes({});
    const auto one = bytes(manyTurns(1));
    CHECK(one > plain);
    CHECK(bytes(manyTurns(8)) > one);
    // Text held by a descriptor counts too.
    CHECK(bytes({{knob(std::string(63, 'k'), std::string(63, 'n')), 0.5}}) >
          bytes({{knob("k", "n"), 0.5}}));
    const auto base = [&](std::vector<midi::Turn> turns) {
        return retained(requireValue(withBase(r, sequence({note(0, std::move(turns))}))));
    };
    CHECK(base(manyTurns(8)) > base({}));
}

TEST_CASE("note turns: undo and redo restore them, also after reopening with history") {
    const Rig r = rig();
    VersionStore vs(r.s);
    const auto turn = [&](double amount) {
        EditTxn t(*vs.head(), vs.nextVersion());
        t.modify<MidiSource>(
            r.midi, [&](MidiSource& m) { m.sequence.notes[0].turns = {{ring(), amount}}; });
        auto edited = requireValue(t.commit());
        REQUIRE(vs.commit(std::move(edited), {.label = "turn"}, t.changes(), t.created()));
    };
    const auto turns = [&](const VersionStore& store) {
        return played(*store.head(), r.midi).notes[0].turns;
    };
    const std::vector<midi::Turn> first = {{ring(), 0.25}}, second = {{ring(), 0.5}};
    turn(0.25);
    turn(0.5);
    const auto check = [&](VersionStore& store) {
        CHECK((turns(store) == second));
        REQUIRE(store.undo());
        CHECK((turns(store) == first));
        REQUIRE(store.undo());
        CHECK(turns(store).empty());
        REQUIRE(store.redo());
        CHECK((turns(store) == first));
        REQUIRE(store.redo());
        CHECK((turns(store) == second));
    };
    check(vs);
    const std::string bytes = serializeProjectFile(vs, true);
    OpenedProject opened = requireValue(parseProjectFile(bytes));
    CHECK_FALSE(opened.branchesDropped);
    check(opened.store);
    CHECK(serializeProjectFile(opened.store, true) == bytes);
}
