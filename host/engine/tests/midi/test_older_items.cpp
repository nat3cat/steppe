// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Opening a project of a build that played only the controllers within a MIDI item: the items that
// begin or end with others now (docs/specs/midi.md, "The edges of an item").
#include <doctest/doctest.h>
#include <supple/base/files.h>
#include <supple/model/project_file.h>
#include <supple/model/schemas.h>
#include <supple/model/session_edits.h>
#include <supple/test/result.h>

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

#include "app_rig.h"
#include "project/saved_song.h"
#include "realtime/realtime_support.h"

using namespace supple;
using namespace supple::engine;
using namespace app_test;
using midi::ControlKind;
using model::Id;
using model::Kind;

namespace {
constexpr int kBeat = 960;
constexpr std::uint8_t kVolume = 7, kPedal = 64, kSostenuto = 66;

midi::Control cc(double beat, std::uint8_t number, int value) {
    return {static_cast<std::int64_t>(beat * kBeat), ControlKind::CC, 0, number, value};
}
// On the key that the source plays on every beat, half a beat long.
midi::Control pressure(double beat, int value) {
    return {static_cast<std::int64_t>(beat * kBeat), ControlKind::PolyPressure, 0, 60, value};
}

// Pieces of one source of eight beats on one track, each the item of its number.
struct Pieces {
    std::vector<midi::Control> controls;
    struct Piece {
        double position, length, offset;
        const char* name = "";
        bool mute = false, loop = false;
        std::vector<midi::Control> own = {};  // of a source of its own
        const char* plugin = nullptr;         // on its take
    };
    std::vector<Piece> pieces;

    model::Session session() const {
        model::EditTxn t(model::Session::create(), 1);
        const Id track = engine_fixture::addChannel(t);
        const auto source = [&](const std::vector<midi::Control>& moved) {
            model::MidiSource out;
            out.sequence.ppq = kBeat;
            out.sequence.length = 8 * kBeat;
            for (int beat = 0; beat < 8; ++beat)
                out.sequence.notes.push_back({beat * kBeat, kBeat / 2, 0, 60, 100, 0});
            out.sequence.controls = moved;
            out.sequence.canonicalize();
            return t.create(out);
        };
        const Id whole = source(controls);
        for (const Piece& piece : pieces) {
            model::Take take;
            take.source = piece.own.empty() ? whole : source(piece.own);
            take.startOffset = piece.offset;
            take.name = piece.name;
            if (piece.plugin) take.chain = {t.create(engine_fixture::fxOf(piece.plugin))};
            model::Item item;
            item.track = track;
            item.position = piece.position;
            item.length = piece.length;
            item.mute = piece.mute;
            item.loop = piece.loop;
            item.takes = {t.create(take)};
            item.activeTake = item.takes[0];
            t.create(item);
        }
        return requireValue(t.commit());
    }
};

struct Opened : AppRig {
    // What opening says of the items, one a line, with where it is.
    std::string warnings(const char* command, const std::string& args) {
        std::string out;
        const json::Value opened = run(command, args);
        if (const auto* list = opened.find("warnings"))
            for (const json::Value& w : list->asArray())
                if (*w.find("code") == "project.item_controllers")
                    out += w.find("path")->asString() + " " + w.find("message")->asString() + "\n";
        return out;
    }
    void write(const std::string& name, const model::VersionStore& store,
               const std::string& schema) {
        const std::string text = model::serializeProjectFile(store);
        auto song = requireValue(json::parse(text));
        song["schema"] = schema;
        saved_song::signMain(song);
        REQUIRE(writeFileAtomic(root.path / name, json::writeCompact(song)));
    }
    std::string open(const Pieces& pieces, const std::string& schema = "supple.project/2.24") {
        write("older.json", model::VersionStore(pieces.session()), schema);
        return warnings("project.open", R"({"path":"older.json"})");
    }
};

const std::string kOther =
    ". The version that saved this did not do that, so it can sound different from before\n";
std::string begins(const std::string& items) {
    return "/items " + items + " with the controllers that the source has moved before that place" +
           kOther;
}
std::string ends(const std::string& items) {
    return "/items " + items +
           " go at the end of a pedal, a bend or a pressure that the source holds longer" + kOther;
}
}  // namespace

TEST_CASE_FIXTURE(Opened, "opening an older project names the MIDI items that play other edges") {
    const std::vector<midi::Control> faded{cc(0, kVolume, 100), cc(2, kVolume, 0)};
    const std::vector<midi::Control> held{cc(1, kPedal, 127), cc(5, kPedal, 0)};
    struct Case {
        std::string what;
        Pieces song;
        std::string says;
    };
    const std::string first = begins("it_1, it_2 begin");
    const std::string both = first.substr(0, first.find(". The version")) + ", and " +
                             ends("it_1 lets").substr(std::string("/items ").size());
    std::vector<Pieces::Piece> many;
    std::string all = "it_1";
    for (int i = 0; i < 10; ++i) {
        many.push_back({4.0 * i, 1, 3.5});
        if (i > 0 && i < 8) all += ", it_" + std::to_string(i + 1);
    }
    const std::vector<Case> cases{
        {"a piece that was moved away",
         {faded, {{0, 3, 0}, {12, 5, 3, "Piano"}}},
         ""},  // the track still has what the first piece left
        {"a piece whose first part is gone",
         {faded, {{12, 5, 3, "Piano"}}},
         begins("it_1 (Piano) begins")},
        {"a piece that comes before the first",
         {faded, {{8, 3, 0}, {0, 5, 3}}},
         begins("it_2 begins")},
        {"an item that was split", {faded, {{0, 3, 0}, {3, 5, 3}}}, ""},
        {"one split under a held pedal", {held, {{0, 3, 0}, {3, 5, 3}}}, ""},
        {"one split under a pedal, moved apart",
         {held, {{0, 3, 0}, {12, 5, 3}}},
         ends("it_1 lets")},  // it was down for the second anyway
        {"an end that was trimmed under a pedal", {held, {{0, 3, 0}}}, ends("it_1 lets")},
        {"and the next item puts the pedal where it is",
         {held, {{0, 3, 0}, {3, 4, 0, "", false, false, {cc(0, kPedal, 64)}}}},
         ""},
        {"a pedal that its source leaves down", {{cc(1, kPedal, 127)}, {{0, 3, 0}}}, ""},
        {"controllers at rest", {held, {{0, 2, 6}}}, ""},
        {"controllers at rest where another item left the pedal down",
         {held, {{0, 2, 0, "", false, false, {cc(1, kPedal, 127)}}, {4, 2, 6}}},
         begins("it_2 begins")},
        {"a piece that sets it anew at its start",
         {{cc(0, kVolume, 100), cc(2, kVolume, 0), cc(3, kVolume, 90)}, {{4, 5, 3}}},
         ""},
        {"a muted piece", {faded, {{12, 5, 3, "", true}}}, ""},
        {"a piece with an instrument of its own, where it was",
         {faded, {{0, 3, 0}, {3, 5, 3, "", false, false, {}, "com.suppleaudio.test.synth"}}},
         begins("it_2 begins")},
        {"no controllers", {{}, {{0, 3, 0}, {12, 5, 3}}}, ""},
        {"a program",
         {{{0, ControlKind::ProgramChange, 0, 0, 12}}, {{0, 5, 3}}},
         begins("it_1 begins")},
        {"a loop whose pass begins as its source does",
         {held, {{0, 8, 0}, {8, 16, 0, "", false, true}}},
         ""},
        {"a loop that begins within a pass",
         {{cc(1, kVolume, 50)}, {{0, 8, 2, "", false, true}}},
         begins("it_1 begins")},
        {"a piece that begins in a note its source's pedal has caught",
         {{cc(1.25, kSostenuto, 127), cc(3, kSostenuto, 0)}, {{12, 4, 1.375}}},
         begins("it_1 begins")},
        {"in one that was struck under that pedal",
         {{cc(0.75, kSostenuto, 127), cc(3, kSostenuto, 0)}, {{0, 1.375, 0}, {1.375, 4, 1.375}}},
         ""},
        {"in one that is pressed", {{pressure(1.25, 90)}, {{12, 4, 1.375}}}, begins("it_1 begins")},
        {"in one that is pressed, where it was",  // it is struck again there, and had lost it
         {{pressure(1.25, 90)}, {{0, 1.375, 0}, {1.375, 4, 1.375}}},
         begins("it_2 begins")},
        {"behind one that was pressed", {{pressure(1.25, 90)}, {{12, 4, 1.75}}}, ""},
        {"in one whose pressure is gone",
         {{pressure(1.125, 90), pressure(1.25, 0)}, {{12, 4, 1.375}}},
         ""},
        {"many pieces", {faded, many}, begins(all + " and 2 more begin")},
        {"a piece moved apart, and one that ends under a pedal",
         {{cc(1, kVolume, 0), cc(4, kPedal, 127), cc(7, kPedal, 0)}, {{0, 3, 2}, {8, 2, 6}}},
         both},
    };
    for (const Case& c : cases) {
        CAPTURE(c.what);
        CHECK(open(c.song) == c.says);
        CHECK(open(c.song, "supple.project/2.32") == c.says);
        CHECK(open(c.song, std::string(model::kProjectSchema)) == "");
    }
}

TEST_CASE_FIXTURE(Opened, "a branch is named where main does not play the same edges") {
    enum class Without { Both, Branch, Main };  // the first piece, which the second needs
    const std::string message = begins("it_2 begins").substr(std::string("/items ").size());
    for (const auto& [without, says] :
         {std::pair{Without::Both, "/items " + message},
          {Without::Main, "/items " + message},
          {Without::Branch, "/branches/versions/2/state on the branch \"idea\": " + message}}) {
        CAPTURE(int(without));
        Pieces song{{cc(0, kVolume, 100), cc(2, kVolume, 0)}, {{0, 3, 0}, {3, 5, 3}}};
        model::VersionStore store(song.session());
        const auto remove = [&] {
            model::EditTxn t(*store.head(), store.nextVersion());
            model::removeItem(t, {Kind::Item, 1});
            auto changes = t.changes();
            REQUIRE(store.commit(requireValue(t.commit()), {"item.remove", "test", {}, {}},
                                 std::move(changes), {}));
        };
        if (without == Without::Both) remove();
        REQUIRE(store.createBranch("idea", "main"));
        if (without == Without::Branch) REQUIRE(store.switchBranch("idea"));
        if (without != Without::Both) remove();
        REQUIRE(store.switchBranch("main"));
        write("older.json", store, "supple.project/2.32");
        CHECK(warnings("project.open", R"({"path":"older.json"})") == says);
        REQUIRE(app->versions().branches().size() == 2);
    }
}

TEST_CASE_FIXTURE(Opened, "an autosave and a template of an older build name them too") {
    const Pieces song{{cc(0, kVolume, 100), cc(2, kVolume, 0)}, {{0, 5, 3}}};
    const std::string schema = "supple.project/2.32";
    CHECK(open(song, schema) == begins("it_1 begins"));
    const auto file = root.path / "older.json", folder = app->autosaveDir();
    std::filesystem::create_directories(folder);
    std::filesystem::copy_file(file, folder / "autosave-1.json");
    std::filesystem::last_write_time(
        folder / "autosave-1.json",
        std::filesystem::last_write_time(file) + std::chrono::seconds(10));
    CHECK(warnings("project.recover", R"({"autosave":true})") == begins("it_1 begins"));

    const json::Value saved = run("project.template.save", R"({"name":"Song"})");
    std::filesystem::copy_file(
        file, std::filesystem::path(saved.find("path")->asString()) / "project.json",
        std::filesystem::copy_options::overwrite_existing);
    CHECK(warnings("project.template.load", R"({"name":"Song"})") == begins("it_1 begins"));
}
