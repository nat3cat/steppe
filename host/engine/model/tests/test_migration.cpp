// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Files as earlier builds saved them, one small project per era, each with what that era wrote
// differently or first.
#include <doctest/doctest.h>
#include <supple/product.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <set>
#include <string>
#include <vector>

#include "supple/base/sha256.h"
#include "supple/model/project_file.h"
#include "supple/model/schemas.h"
#include "supple/model/session_edits.h"
#include "supple/model/stretched_together.h"
#include "supple/model/versions.h"

using namespace supple;
using namespace supple::model;

namespace {
// A project document with `sections`, at 60 bpm in 4/4 (every build wrote a tempo map).
std::string file(const std::string& minor, const std::string& sections) {
    return R"({"schema":"supple.project/2.)" + minor + R"(",
        "tempo":{"points":{"tp_1":{"beat":0,"bpm":60}},
                 "meters":{"ts_1":{"bar":1,"numerator":4,"denominator":4}}},)" +
           sections + "}";
}

// Opens `text`, and checks that what this build saves of it opens as the same project.
Session opened(const std::string& text, std::vector<schema::Warning>* warnings = nullptr) {
    const Session s = requireValue(parseProject(text, warnings));
    const std::string saved = serializeProject(s);
    CHECK(json::parse(saved)->find("schema")->asString() == kProjectSchema);
    std::vector<schema::Warning> again;
    const Session reopened = requireValue(parseProject(saved, &again));
    CHECK(serializeProject(reopened) == saved);
    CHECK(again.empty());
    return s;
}

// The same sections with tr_1, the only track under tr_0, frozen. `print` is the next media id.
std::string frozen(std::string sections, int print = 2) {
    const std::string source = "\"md_" + std::to_string(print) + '"';
    const auto replace = [&](std::string_view from, const std::string& to) {
        const std::size_t at = sections.find(from);
        REQUIRE(at != std::string::npos);
        sections.replace(at, from.size(), to);
    };
    replace(R"("parent":"tr_0"})", R"("parent":"tr_0","freeze":{"source":)" + source + R"(,
        "content_frames":48000,"tail_frames":0,"latency_frames":0,"dependency_hash":"sha256:)" +
                                       std::string(64, '1') + R"("}})");
    replace("\"md\":" + std::to_string(print), "\"md\":" + std::to_string(print + 1));
    replace(R"("media":{)", R"("media":{)" + source + R"(:{"path":"print.wav","hash":"sha256:)" +
                                std::string(64, '2') + R"(","format":"wav",
        "sample_rate":48000,"channels":2,"frames":48000},)");
    return sections;
}

bool warned(const std::vector<schema::Warning>& warnings, std::string_view code) {
    return std::any_of(warnings.begin(), warnings.end(),
                       [&](const auto& w) { return w.code == code; });
}
}  // namespace

TEST_CASE("a 2.1 file's own groups are kept among the extensions") {
    std::vector<schema::Warning> warnings;
    const Session s = opened(file("1", R"(
        "project":{"name":"Old","masters":["tr_0"],"next_ids":{"tp":2,"ts":2,"tr":1,"gr":2}},
        "groups":{"gr_7":{"colour":"red"}},
        "tracks":{"tr_0":{"name":"Master","type":"master"}})"),
                             &warnings);
    CHECK(s.groups.empty());
    CHECK(s.next[Kind::Group] == 8);
    CHECK(s.extraSections->find("extensions")->find("legacy_track_groups")->find("gr_7"));
    CHECK(warned(warnings, "project.groups_legacy"));
}

TEST_CASE("a 2.6 file: a chain keeps its MIDI at the instrument, and a track one input") {
    std::vector<schema::Warning> warnings;
    const Session s = opened(file("6", R"(
        "project":{"name":"2.6","masters":["tr_0"],"console9":false,
                   "next_ids":{"tp":2,"ts":2,"tr":3,"fx":4,"sd":3}},
        "tracks":{
          "tr_0":{"name":"Master","type":"master","children":["tr_1","tr_2"]},
          "tr_1":{"name":"Keys","type":"channel","parent":"tr_0","chain":["fx_1","fx_2"]},
          "tr_2":{"name":"Voice","type":"channel","parent":"tr_0","chain":["fx_3"],
                  "record":{"armed":false,"input":"sd_1","midi_input":"sd_2","monitor":"on",
                            "mode":"input"}}},
        "fx":{
          "fx_1":{"plugin":{"format":"clap","id":"a","name":"A"}},
          "fx_2":{"plugin":{"format":"clap","id":"b","name":"B"}},
          "fx_3":{"plugin":{"format":"clap","id":"c","name":"C"}}},
        "routes":{
          "sd_1":{"from":{"hw_channels":[1]},"to":{"track":"tr_2"}},
          "sd_2":{"from":{"midi_device":"*"},"to":{"track":"tr_2"},
                  "midi":{"from_channel":0,"to_channel":0}}})"),
                             &warnings);
    CHECK(s.project->consoleEncode == ConsoleAlgorithm::None);
    CHECK(s.project->consoleDecode == ConsoleAlgorithm::None);
    CHECK(s.tracks.find({Kind::Track, 1})->chainMidi == ChainMidi::Instrument);
    CHECK(s.tracks.find({Kind::Track, 2})->chainMidi != ChainMidi::Instrument);
    // An instrument's track keeps the keyboard.
    const auto& record = s.tracks.find({Kind::Track, 2})->record;
    CHECK(record.input == Id{Kind::Route, 2});
    CHECK(record.midiInput == Id{Kind::Route, 2});
    CHECK_FALSE(s.routes.contains({Kind::Route, 1}));
    CHECK(warned(warnings, "project.input_conflict"));
}

TEST_CASE(
    "a file from before pan laws keeps the balance it was mixed with, and says it is louder") {
    const auto mix = [](const std::string& project, bool strips) {
        return R"("project":{"name":"Mix","masters":["tr_0"],)" + project +
               R"("next_ids":{"tp":2,"ts":2,"tr":3}},
        "tracks":{"tr_0":{"name":"Master","type":"master")" +
               (strips ? R"(,"children":["tr_1"]},
                  "tr_1":{"name":"Drums","type":"buss","parent":"tr_0","children":["tr_2"]},
                  "tr_2":{"name":"Kick","type":"channel","parent":"tr_1","pan":-40}})"
                       : "}}");
    };
    std::vector<schema::Warning> warnings;
    for (const std::string minor : {"0", "1", "8"}) {
        CAPTURE(minor);
        warnings.clear();
        CHECK(opened(file(minor, mix("", true)), &warnings).project->panLaw == PanLaw{-3, false});
        CHECK(warned(warnings, "project.levels"));
        // What sums nothing sounds as it did.
        warnings.clear();
        CHECK(opened(file(minor, mix("", false)), &warnings).project->panLaw == PanLaw{});
        CHECK(warnings.empty());
    }
    // Later files say which law they were mixed with, or used the present default.
    warnings.clear();
    CHECK(opened(file("9", mix("", true)), &warnings).project->panLaw == PanLaw{});
    CHECK(opened(file("9", mix(R"("pan_law":{"db":-4.5,"boost":true},)", true)), &warnings)
              .project->panLaw == PanLaw{-4.5, true});
    CHECK_FALSE(warned(warnings, "project.levels"));
}

TEST_CASE("a take panned before pans were a balance plays each side as loud as it did") {
    const auto song = [](const std::string& take, const std::string& envelopes) {
        return R"("project":{"name":"Mix","masters":["tr_0"],
                   "next_ids":{"tp":2,"ts":2,"tr":2,"it":2,"tk":2,"md":2,"en":2}},
        "tracks":{"tr_0":{"name":"Master","type":"master","children":["tr_1"]},
                  "tr_1":{"name":"Voice","type":"channel","parent":"tr_0"}},
        "items":{"it_1":{"track":"tr_1","position":0,"length":4,"takes":["tk_1"],
                         "active_take":"tk_1"}},
        "takes":{"tk_1":{"source":"md_1")" +
               take + R"(}},
        "sources":{"media":{"md_1":{"path":"a.wav","hash":"","format":"wav","sample_rate":48000,"channels":2,
                                    "frames":96000}}})" +
               envelopes;
    };
    const Id id{Kind::Take, 1};
    std::vector<schema::Warning> warnings;
    for (const double pan : {-100., -50., -1., 30., 50., 100.}) {
        CAPTURE(pan);
        const Session s =
            opened(file("8", song(R"(,"gain_db":-6,"pan":)" + std::to_string(pan), "")), &warnings);
        const Take& take = *s.takes.find(id);
        // The sides as they were, and as a balance has them.
        const double was = (1 + std::abs(pan) / 100) * std::numbers::pi / 4;
        const double level = std::pow(10, (take.gainDb + 6) / 20);
        CHECK(level == doctest::Approx(std::sin(was)));
        CHECK(level * std::cos(std::abs(take.pan) / 100 * std::numbers::pi / 2) ==
              doctest::Approx(std::cos(was)));
        CHECK((take.pan < 0) == (pan < 0));
    }
    CHECK_FALSE(warned(warnings, "project.take_pan"));
    CHECK(opened(file("8", song(R"(,"gain_db":-6)", ""))).takes.find(id)->gainDb == -6);
    CHECK(opened(file("9", song(R"(,"pan":50)", ""))).takes.find(id)->pan == 50);
    // Silence is as low as a level goes, and next to the middle is the middle.
    CHECK(opened(file("8", song(R"(,"gain_db":-150,"pan":50)", ""))).takes.find(id)->gainDb ==
          kSilenceDb);
    CHECK(opened(file("8", song(R"(,"pan":1e-15)", ""))).takes.find(id)->pan == doctest::Approx(0));
    (void)opened(file("8", song("", R"(,"envelopes":{"en_1":{
        "target":{"object":"tk_1","param":"pan"},
        "points":[{"pos":0,"value":-50},{"pos":4,"value":50}]}})")),
                 &warnings);
    CHECK(warned(warnings, "project.take_pan"));
    CHECK(std::any_of(warnings.begin(), warnings.end(), [](const schema::Warning& w) {
        return w.code == "project.take_pan" && w.message.find("tk_1") != std::string::npos;
    }));
}

TEST_CASE("a 2.18 file: a clip effect's envelope moves into the clip's own time") {
    const Session s = opened(file("18", R"(
        "project":{"name":"2.18","masters":["tr_0"],
                   "next_ids":{"tp":2,"ts":2,"tr":2,"fx":2,"tk":2,"mi":2,"en":2,"sc":2,"cl":2}},
        "tracks":{"tr_0":{"name":"Master","type":"master","children":["tr_1"]},
                  "tr_1":{"name":"Loop","type":"channel","parent":"tr_0"}},
        "fx":{"fx_1":{"plugin":{"format":"clap","id":"a","name":"A"}}},
        "takes":{"tk_1":{"source":"mi_1","chain":["fx_1"]}},
        "sources":{"midi":{"mi_1":{"sequence":{"ppq":960,"length":3840,"notes":[]}}}},
        "envelopes":{"en_1":{"target":{"object":"fx_1","param":"gain"},"timebase":"time",
                             "points":[{"pos":2,"value":1}]}},
        "scenes":{"sc_1":{"name":"A","order":0}},
        "clips":{"cl_1":{"track":"tr_1","scene":"sc_1","kind":"midi","takes":["tk_1"],
                         "active_take":"tk_1","length":4}})"));
    const Envelope& env = *s.envelopes.find({Kind::Envelope, 1});
    CHECK(env.timebase == Timebase::Beats);
    CHECK(env.points.at(0).pos == doctest::Approx(s.timeMap->beatAt(2.0)));
}

TEST_CASE("a 2.23 file: the console switch reads as both of its stages") {
    for (const bool on : {true, false}) {
        CAPTURE(on);
        const Session s = opened(
            file("23", std::string(R"("project":{"name":"2.23","masters":["tr_0"],"console9":)") +
                           (on ? "true" : "false") + R"(,"next_ids":{"tp":2,"ts":2,"tr":1}},
        "tracks":{"tr_0":{"name":"Master","type":"master"}})"));
        const auto stage = on ? ConsoleAlgorithm::Console9 : ConsoleAlgorithm::None;
        CHECK(s.project->consoleEncode == stage);
        CHECK(s.project->consoleDecode == stage);
    }
}

TEST_CASE("files of 2.24, 2.27 and 2.29 open as they were saved") {
    for (const std::string minor : {"24", "27", "29"}) {
        CAPTURE(minor);
        std::vector<schema::Warning> warnings;
        const Session s = opened(file(minor, R"(
        "project":{"name":"Song","masters":["tr_0"],"console_encode":"none",
                   "next_ids":{"tp":2,"ts":2,"tr":2,"it":2,"tk":2,"mi":2,"en":3}},
        "tracks":{"tr_0":{"name":"Master","type":"master","children":["tr_1"]},
                  "tr_1":{"name":"Bass","type":"channel","parent":"tr_0"}},
        "items":{"it_1":{"track":"tr_1","position":0,"length":4,"takes":["tk_1"],"active_take":"tk_1"}},
        "takes":{"tk_1":{"source":"mi_1"}},
        "sources":{"midi":{"mi_1":{"sequence":{"ppq":960,"length":3840,"notes":[[0,960,1,36,110,0]]}}}},
        "envelopes":{"en_1":{"target":{"object":"tr_1","param":"volume"},"mode":"trim"},
                     "en_2":{"target":{"object":"tr_1","param":"pan"},"mode":"latch_preview"}})"),
                                 &warnings);
        CHECK(warnings.empty());
        CHECK(s.project->consoleEncode == ConsoleAlgorithm::None);
        CHECK(s.midi.find({Kind::Midi, 1})->sequence.notes.size() == 1);
        CHECK(s.envelopes.find({Kind::Envelope, 1})->mode == EnvMode::Read);
        CHECK(s.envelopes.find({Kind::Envelope, 2})->mode == EnvMode::Latch);
    }
}

TEST_CASE("a 2.29 file: its racks play their cables as they come, and a newer one says so") {
    const std::string rack = R"(
        "project":{"name":"Song","masters":["tr_0"],
                   "next_ids":{"tp":2,"ts":2,"tr":2,"rk":3,"mo":2}},
        "tracks":{"tr_0":{"name":"Master","type":"master","children":["tr_1"]},
                  "tr_1":{"name":"Keys","type":"channel","parent":"tr_0"}},
        "racks":{"rk_1":{"track":"tr_1","name":"Before"}%},
        "modules":{"mo_1":{"rack":"rk_1","type":"vca"}})";
    const auto with = [&](const std::string& minor, const std::string& more) {
        std::string text = rack;
        std::vector<schema::Warning> warnings;
        const Session s = opened(file(minor, text.replace(text.find('%'), 1, more)), &warnings);
        CHECK(warnings.empty());
        return s;
    };
    const Session old = with("29", "");
    CHECK_FALSE(old.racks.find({Kind::Rack, 1})->align);
    CHECK(serializeProject(old).find("\"align\"") == std::string::npos);
    const Session now = with("30", R"(,"rk_2":{"track":"tr_1","name":"New","align":true})");
    CHECK_FALSE(now.racks.find({Kind::Rack, 1})->align);
    CHECK(now.racks.find({Kind::Rack, 2})->align);
    CHECK(requireValue(parseProject(serializeProject(now))).racks.find({Kind::Rack, 2})->align);
}

TEST_CASE("a project keeps the quality plug-ins render at, and an older one has none") {
    const auto project = [](const std::string& minor, const std::string& render) {
        return opened(file(minor, R"("project":{"name":"Song","masters":["tr_0"],"render":{)" +
                                      render + R"(},"next_ids":{"tp":2,"ts":2,"tr":1}},
        "tracks":{"tr_0":{"name":"Master","type":"master"}})"));
    };
    CHECK(project("31", R"("tail_s":2,"plugin_quality":"export")")
              .project->render.find("plugin_quality")
              ->asString() == "export");
    const Session old = project("29", R"("tail_s":2)");
    CHECK(old.project->render.find("tail_s"));
    CHECK_FALSE(old.project->render.find("plugin_quality"));
}

TEST_CASE("a channel set to record its output records its input") {
    const Session s = opened(file("6", R"(
        "project":{"name":"Old","masters":["tr_0"],"next_ids":{"tp":2,"ts":2,"tr":2}},
        "tracks":{"tr_0":{"name":"Master","type":"master","children":["tr_1"]},
                  "tr_1":{"name":"Vocal","type":"channel","parent":"tr_0",
                          "record":{"armed":true,"monitor":"off","mode":"output"}}})"));
    const Track& vocal = *s.tracks.find({Kind::Track, 1});
    CHECK(vocal.record.armed);
    CHECK(vocal.record.mode == RecordMode::Input);
}

TEST_CASE("a 1.x file is refused, saying what opens") {
    const auto refused =
        requireError(parseProject(R"({"schema":"supple.project/1.7","project":{},"tracks":{}})"));
    CHECK(refused.code == "project.version");
    CHECK(refused.hint.find("supple.project/2.0") != std::string::npos);
}

TEST_CASE("a 2.31 file: what a loop didn't play of a warp is gone, and it sounds as it did") {
    const auto sections = R"(
        "project":{"name":"Warp","masters":["tr_0"],
                   "next_ids":{"tp":2,"ts":2,"tr":2,"tk":4,"md":2,"it":3}},
        "tracks":{"tr_0":{"name":"Master","type":"master","children":["tr_1"]},
                  "tr_1":{"name":"Drums","type":"channel","parent":"tr_0"}},
        "items":{"it_1":{"track":"tr_1","position":0,"length":8,"loop":true,
                         "takes":["tk_1","tk_2"],"active_take":"tk_1"},
                 "it_2":{"track":"tr_1","position":8,"length":2,
                         "takes":["tk_3"],"active_take":"tk_3"}},
        "takes":{"tk_1":{"name":"Break","source":"md_1","start_offset":0.1,
                         "stretch_markers":[{"source_pos":0.1,"item_pos":0},
                                            {"source_pos":0.6,"item_pos":0.4}]},
                 "tk_2":{"source":"md_1","preserve_pitch":false,
                         "stretch_markers":[{"source_pos":0,"item_pos":0}]},
                 "tk_3":{"source":"md_1",
                         "stretch_markers":[{"source_pos":0,"item_pos":0},
                                            {"source_pos":0.6,"item_pos":0.5}]}},
        "sources":{"media":{"md_1":{"path":"a.wav","hash":"","format":"wav",
                                    "sample_rate":48000,"channels":1,"frames":96000}}})";
    const auto markers = [](const Session& s, std::uint32_t take) {
        return s.takes.find({Kind::Take, take})->stretchMarkers.size();
    };
    std::vector<schema::Warning> warnings;
    const Session old = opened(file("31", sections), &warnings);
    CHECK(markers(old, 1) == 0);
    CHECK(old.takes.find({Kind::Take, 1})->startOffset == .1);
    CHECK(markers(old, 3) == 2);
    REQUIRE(warnings.size() == 2);
    CHECK(warnings[0].code == "project.loop_unwarped");
    CHECK(warnings[0].path == "/takes/tk_1/stretch_markers");
    CHECK(warnings[0].message.find("Break") != std::string::npos);
    // A frozen track plays its print, which was made without them.
    warnings.clear();
    const Session printed = opened(file("31", frozen(sections)), &warnings);
    CHECK(printed.tracks.find({Kind::Track, 1})->freeze);
    CHECK(markers(printed, 1) == 0);
    CHECK(warned(warnings, "project.loop_unwarped"));
    // Later a loop has them because it plays them, but a take whose pitch follows its speed didn't.
    warnings.clear();
    const Session loops = opened(file("32", sections), &warnings);
    CHECK(markers(loops, 1) == 2);
    CHECK(markers(loops, 2) == 0);
    CHECK(markers(loops, 3) == 2);
    REQUIRE(warnings.size() == 1);
    CHECK(warnings[0].code == "project.tape_unwarped");
    CHECK(warnings[0].path == "/takes/tk_2/stretch_markers");
    warnings.clear();
    const Session now = opened(file("33", sections), &warnings);
    CHECK(markers(now, 1) == 2);
    CHECK(markers(now, 2) == 1);
    CHECK(warnings.empty());
}

TEST_CASE("a 2.31 file: a warped take that was cut is stretched as it was") {
    // Two takes: from the start of the map, and the part from `at` seconds on.
    const auto cut = [](const char* second, const char* at, const char* peers = "") {
        const auto take = [&](const char* source, const std::string& from) {
            return R"({"source":")" + std::string(source) + R"(","start_offset":)" + from +
                   R"(,"stretch_markers":[{"source_pos":0,"item_pos":-)" + from +
                   R"(},{"source_pos":1,"item_pos":)" + std::to_string(1.2 - std::stod(from)) +
                   "}]" + peers + "}";
        };
        const auto media = [](const char* path) {
            return R"({"path":")" + std::string(path) + R"(","hash":"","format":"wav",
                "sample_rate":48000,"channels":1,"frames":96000})";
        };
        const std::string sections =
            R"("project":{"name":"Cut","masters":["tr_0"],
                "next_ids":{"tp":2,"ts":2,"tr":2,"tk":3,"md":3,"it":3}},
            "tracks":{"tr_0":{"name":"Master","type":"master","children":["tr_1"]},
                      "tr_1":{"name":"Drums","type":"channel","parent":"tr_0"}},
            "items":{"it_1":{"track":"tr_1","position":0,"length":2,"takes":["tk_1"],
                             "active_take":"tk_1"},
                     "it_2":{"track":"tr_1","position":)" +
            std::string(*peers ? "0" : "2") + R"(,"length":2,"takes":["tk_2"],
                             "active_take":"tk_2"}},
            "takes":{"tk_1":)" +
            take("md_1", "0") + R"(,"tk_2":)" + take(second, at) +
            R"(},"sources":{"media":{"md_1":)" + media("a.wav") + R"(,"md_2":)" + media("b.wav") +
            "}}";
        return sections;
    };
    const auto recordings = [](const Session& s) {
        std::vector<std::string> out;
        for (const auto& e : s.media) out.push_back(e.value->recording);
        return out;
    };
    using Names = std::vector<std::string>;
    std::vector<schema::Warning> warnings;
    const auto older = [&](const std::string& sections) {
        return opened(file("31", sections), &warnings);
    };
    const Session old = older(cut("md_1", "0.6"));
    CHECK(recordings(old) == Names{"unknown", ""});
    CHECK(StretchedTogether(old).with(Id{Kind::Take, 1}).size() == 1);
    const std::string saved = serializeProject(old);
    CHECK(serializeProject(requireValue(parseProject(saved))) == saved);
    // Whole takes sound the same anyhow, and what is cut from now on is one.
    CHECK(recordings(older(cut("md_1", "0"))) == Names{"", ""});
    CHECK(recordings(older(cut("md_2", "0"))) == Names{"", ""});
    CHECK(recordings(older(cut("md_2", "0", R"(,"warp_peers":["tk_1","tk_2"])"))) == Names{"", ""});
    CHECK(recordings(older(cut("md_2", "0.6"))) == Names{"", "unknown"});
    // A bundle is known by its files too from now on, also one on a track that plays its print.
    const auto bundle = cut("md_2", "0", R"(,"warp_peers":["tk_1","tk_2"])");
    const Session peers = older(bundle);
    const Id tk1{Kind::Take, 1}, md2{Kind::Media, 2};
    CHECK(peers.takes.find(tk1)->warpedWith == std::vector<StretchedFile>{{md2}});
    EditTxn t(peers, peers.version + 1);
    removeItem(t, {Kind::Item, 2});
    const Session left = requireValue(t.commit());
    CHECK(StretchedTogether(left).of(tk1).files == StretchedTogether(peers).of(tk1).files);
    const Session frozenPeers = older(frozen(bundle, 3));
    CHECK(frozenPeers.tracks.find({Kind::Track, 1})->freeze);
    CHECK(frozenPeers.takes.find(tk1)->warpedWith.size() == 1);
    CHECK(warnings.empty());
    CHECK(recordings(opened(file("32", cut("md_1", "0.6")), &warnings)) == Names{"", ""});
}

TEST_CASE("an older file says what it lost on a branch, and names the branch") {
    const auto sections = R"(
        "project":{"name":"Warp","masters":["tr_0"],
                   "next_ids":{"tp":2,"ts":2,"tr":2,"tk":2,"md":2,"it":2}},
        "tracks":{"tr_0":{"name":"Master","type":"master","children":["tr_1"]},
                  "tr_1":{"name":"Drums","type":"channel","parent":"tr_0"}},
        "items":{"it_1":{"track":"tr_1","position":0,"length":8,"takes":["tk_1"],
                         "active_take":"tk_1"}},
        "takes":{"tk_1":{"name":"Break","source":"md_1",
                         "stretch_markers":[{"source_pos":0,"item_pos":0},
                                            {"source_pos":0.6,"item_pos":0.4}]}},
        "sources":{"media":{"md_1":{"path":"a.wav","hash":"","format":"wav",
                                    "sample_rate":48000,"channels":1,"frames":96000}}})";
    VersionStore vs(opened(file("31", sections)));
    const auto edit = [&](const char* label, const auto& change) {
        EditTxn t(*vs.head(), vs.nextVersion());
        change(t);
        auto changes = t.changes();
        auto session = requireValue(t.commit());
        requireValue(
            vs.commit(std::move(session), {label, "test", {}, {}}, std::move(changes), {}));
    };
    const auto loop = [](EditTxn& t) {
        t.modify<Item>({Kind::Item, 1}, [](Item& item) { item.loop = true; });
    };
    for (const char* branch : {"idea", "other", "same"}) {
        REQUIRE(vs.createBranch(branch, "main"));
        REQUIRE(vs.switchBranch(branch));
        if (std::string_view(branch) == "same") break;
        edit("loop", loop);
        // What a branch went through on its way is nobody's loss.
        if (std::string_view(branch) == "other")
            edit("no loop", [](EditTxn& t) {
                t.modify<Item>({Kind::Item, 1}, [](Item& item) { item.loop = false; });
            });
        REQUIRE(vs.switchBranch("main"));
    }
    const auto lost = [&] {
        auto saved = requireValue(json::parse(serializeProjectFile(vs)));
        saved["schema"] = "supple.project/2.31";
        json::Value main = saved;
        main.asObject().erase("branches");
        saved["branches"]["main_hash"] = "sha256:" + sha256Hex(json::writeCanonical(main));
        std::vector<schema::Warning> warnings;
        const auto back = requireValue(projectFileFromJson(saved, &warnings));
        REQUIRE_FALSE(back.branchesDropped);
        CHECK(back.store.head("idea")->takes.find({Kind::Take, 1})->stretchMarkers.empty());
        REQUIRE(warnings.size() == 1);
        return warnings.front();
    };
    const auto one = lost();
    CHECK(one.code == "project.loop_unwarped");
    CHECK(one.message.find("\"idea\"") != std::string::npos);
    CHECK(one.message.find("Break") != std::string::npos);
    CHECK(one.path.starts_with("/branches/versions/"));
    // Main lost the same: that is said once.
    REQUIRE(vs.switchBranch("main"));
    edit("loop", loop);
    CHECK(lost().path == "/takes/tk_1/stretch_markers");
}

TEST_CASE("a 2.32 file: a gain that MIDI didn't have is gone, and it sounds as it did") {
    const auto sections = R"(
        "project":{"name":"Gain","masters":["tr_0"],
                   "next_ids":{"tp":2,"ts":2,"tr":2,"tk":8,"md":2,"mi":7,"it":5,"fx":2,"sc":2,
                               "cl":2}},
        "tracks":{"tr_0":{"name":"Master","type":"master","children":["tr_1"]},
                  "tr_1":{"name":"Keys","type":"channel","parent":"tr_0"}},
        "items":{"it_1":{"track":"tr_1","position":0,"length":4,"gain_db":-6,
                         "takes":["tk_1"],"active_take":"tk_1"},
                 "it_2":{"track":"tr_1","position":4,"length":4,"gain_db":-6,
                         "takes":["tk_2"],"active_take":"tk_2"},
                 "it_3":{"track":"tr_1","position":8,"length":4,"gain_db":-6,
                         "takes":["tk_3","tk_4"],"active_take":"tk_4"},
                 "it_4":{"track":"tr_1","position":12,"length":4,
                         "takes":["tk_5"],"active_take":"tk_5"}},
        "scenes":{"sc_1":{"name":"A","order":0}},
        "clips":{"cl_1":{"track":"tr_1","scene":"sc_1","kind":"midi","length":4,"gain_db":3,
                         "takes":["tk_6"],"active_take":"tk_6"}},
        "takes":{"tk_1":{"source":"mi_1","gain_db":2},
                 "tk_2":{"source":"mi_2","gain_db":2,"chain":["fx_1"]},
                 "tk_3":{"source":"md_1","gain_db":2},
                 "tk_4":{"source":"mi_3"},
                 "tk_5":{"source":"mi_4"},
                 "tk_6":{"source":"mi_5"}},
        "fx":{"fx_1":{"plugin":{"format":"clap","id":"a.synth","name":"Synth"}}},
        "sources":{"media":{"md_1":{"path":"a.wav","hash":"","format":"wav",
                                    "sample_rate":48000,"channels":1,"frames":96000}},
                   "midi":{"mi_1":{"sequence":{"ppq":960,"length":3840,"notes":[]}},
                           "mi_2":{"sequence":{"ppq":960,"length":3840,"notes":[]}},
                           "mi_3":{"sequence":{"ppq":960,"length":3840,"notes":[]}},
                           "mi_4":{"sequence":{"ppq":960,"length":3840,"notes":[]}},
                           "mi_5":{"sequence":{"ppq":960,"length":3840,"notes":[]}}}})";
    const auto item = [](const Session& s, std::uint32_t n) {
        return s.items.find({Kind::Item, n})->gainDb;
    };
    const auto take = [](const Session& s, std::uint32_t n) {
        return s.takes.find({Kind::Take, n})->gainDb;
    };
    std::vector<schema::Warning> warnings;
    const Session old = opened(file("32", sections), &warnings);
    CHECK(item(old, 1) == 0);
    CHECK(take(old, 1) == 0);
    CHECK(item(old, 2) == -6);  // its own instrument was heard with both
    CHECK(take(old, 2) == 2);
    CHECK(item(old, 3) == 0);  // the audio beside the MIDI was heard at -4 dB
    CHECK(take(old, 3) == -4);
    CHECK(take(old, 4) == 0);
    CHECK(old.clips.find({Kind::Clip, 1})->gainDb == 0);
    REQUIRE(warnings.size() == 4);
    CHECK(warnings[0].code == "project.midi_gain");
    CHECK(warnings[0].path == "/items/it_1/gain_db");
    CHECK(warnings[1].path == "/items/it_2/gain_db");  // unless Synth plays no notes
    CHECK(warnings[1].message.find("Synth") != std::string::npos);
    CHECK(warnings[3].path == "/clips/cl_1/gain_db");
    // A frozen track plays its print, which was made without it.
    warnings.clear();
    const Session printed = opened(file("32", frozen(sections)), &warnings);
    CHECK(printed.tracks.find({Kind::Track, 1})->freeze);
    CHECK(item(printed, 1) == 0);
    CHECK(warned(warnings, "project.midi_gain"));
    warnings.clear();
    const Session now = opened(file("33", sections), &warnings);
    CHECK(item(now, 1) == -6);
    CHECK(warnings.empty());
}

TEST_CASE("a 2.32 file: a send that audio items did not reach stays silent") {
    const auto sections = R"(
        "project":{"name":"Sends","masters":["tr_0"],
                   "next_ids":{"tp":2,"ts":2,"tr":5,"tk":4,"md":2,"it":4,"sd":7}},
        "tracks":{"tr_0":{"name":"Master","type":"master","children":["tr_1","tr_2","tr_3","tr_4"]},
                  "tr_1":{"name":"Bass","type":"channel","parent":"tr_0"},
                  "tr_2":{"name":"Voice","type":"channel","parent":"tr_0",
                          "record":{"armed":true,"monitor":"off","mode":"input"}},
                  "tr_3":{"name":"Empty","type":"channel","parent":"tr_0"},
                  "tr_4":{"name":"Room","type":"buss","parent":"tr_0"}},
        "items":{"it_1":{"track":"tr_1","position":0,"length":4,
                         "takes":["tk_1"],"active_take":"tk_1"},
                 "it_2":{"track":"tr_2","position":0,"length":4,
                         "takes":["tk_2"],"active_take":"tk_2"}},
        "takes":{"tk_1":{"source":"md_1"},"tk_2":{"source":"md_1"}},
        "sources":{"media":{"md_1":{"path":"a.wav","hash":"","format":"wav",
                                    "sample_rate":48000,"channels":1,"frames":96000}}},
        "routes":{
            "sd_1":{"from":{"track":"tr_1"},"to":{"track":"tr_4"},"tap":"pre_fx"},
            "sd_2":{"from":{"track":"tr_1"},"to":{"track":"tr_4"},"tap":"pre_fader"},
            "sd_3":{"from":{"track":"tr_2"},"to":{"track":"tr_4"},"tap":"pre_fx"},
            "sd_4":{"from":{"track":"tr_3"},"to":{"track":"tr_4"},"tap":"pre_fx"},
            "sd_5":{"from":{"track":"tr_1"},"to":{"track":"tr_4"},"tap":"pre_fx","mute":true}})";
    const auto muted = [](const Session& s) {
        std::string out;
        for (const auto& e : s.routes) out += e.value->mute ? 'm' : '.';
        return out;
    };
    std::vector<schema::Warning> warnings;
    const Session old = opened(file("32", sections), &warnings);
    CHECK(muted(old) == "m...m");
    REQUIRE(warnings.size() == 2);
    CHECK(warnings[0].code == "project.pre_fx");
    CHECK(warnings[0].path == "/routes/sd_1/mute");
    CHECK(warnings[1].path == "/routes/sd_3/tap");  // what it carried is heard, so it goes on
    warnings.clear();
    CHECK(muted(opened(file("33", sections), &warnings)) == "....m");
    CHECK(warnings.empty());
}

namespace {
// tr_1, a channel that plays an audio item, and what `more` adds beside its bus tr_2 and the
// channel tr_3, where an item plays over a keyboard that is recorded.
std::string sendsBeforeFx(const std::string& routes, const std::string& more = "") {
    return R"(
        "project":{"name":"Sends","masters":["tr_0"],
                   "next_ids":{"tp":2,"ts":2,"tr":4,"tk":4,"md":2,"mi":2,"it":4,"sd":9,
                               "fx":9,"en":9,"ai":9}},
        "tracks":{"tr_0":{"name":"Master","type":"master","children":["tr_1","tr_2","tr_3"]},
                  "tr_1":{"name":"Bass","type":"channel","parent":"tr_0","channels":4},
                  "tr_2":{"name":"Room","type":"buss","parent":"tr_0"},
                  "tr_3":{"name":"Voice","type":"channel","parent":"tr_0","channels":4,
                          "chain":["fx_3"],
                          "record":{"armed":true,"monitor":"off","mode":"input"}}},
        "fx":{"fx_3":{"plugin":{"format":"clap","id":"org.example.wide"}}},
        "items":{"it_1":{"track":"tr_1","position":0,"length":4,
                         "takes":["tk_1"],"active_take":"tk_1"},
                 "it_3":{"track":"tr_3","position":0,"length":4,
                         "takes":["tk_3"],"active_take":"tk_3"}},
        "takes":{"tk_1":{"source":"md_1"},"tk_3":{"source":"md_1"}},
        "sources":{"media":{"md_1":{"path":"a.wav","hash":"","format":"wav",
                                    "sample_rate":48000,"channels":1,"frames":96000}}})" +
           more + R"(,"routes":{)" + routes + "}";
}

const Route& route(const Session& s, std::uint32_t n) {
    const Route* found = s.routes.find({Kind::Route, n});
    REQUIRE(found);
    return *found;
}
}  // namespace

TEST_CASE("a 2.32 file: a send before the effects took the channels past the pair behind them") {
    const auto sections = sendsBeforeFx(R"(
        "sd_1":{"from":{"track":"tr_1"},"to":{"track":"tr_2"},"tap":"pre_fx",
                "channels":{"from":[3,4],"to":[1,2]}},
        "sd_2":{"from":{"track":"tr_1"},"to":{"track":"tr_2"},"tap":"pre_fx",
                "channels":{"from":[1,3,4],"to":[1,1,2]}},
        "sd_3":{"from":{"track":"tr_3"},"to":{"track":"tr_2"},"tap":"pre_fx",
                "channels":{"from":[1,3],"to":[1,2]}},
        "sd_4":{"from":{"track":"tr_1"},"to":{"track":"tr_2"},"tap":"pre_fx","mute":true,
                "channels":{"from":[3],"to":[1]}},
        "sd_5":{"from":{"track":"tr_1"},"to":{"track":"tr_2"},"tap":"pre_fx",
                "channels":{"from":[1,2],"to":[2,1]}})");
    std::vector<schema::Warning> warnings;
    const Session old = opened(file("32", sections), &warnings);
    // What it carried is what a send before the fader does.
    CHECK(route(old, 1).tap == Tap::PreFader);
    CHECK_FALSE(route(old, 1).mute);
    CHECK(route(old, 1).channels == ChannelMap{{3, 4}, {1, 2}});
    CHECK(route(old, 4).tap == Tap::PreFader);
    CHECK(route(old, 4).mute);
    // The pair was silent, so only the others were heard.
    CHECK(route(old, 2).tap == Tap::PreFader);
    CHECK_FALSE(route(old, 2).mute);
    CHECK(route(old, 2).channels == ChannelMap{{3, 4}, {1, 2}});
    // Both were heard, and one send takes them at one place.
    CHECK(route(old, 3).tap == Tap::PreFx);
    CHECK_FALSE(route(old, 3).mute);
    CHECK(route(old, 3).channels == ChannelMap{{1, 3}, {1, 2}});
    CHECK(route(old, 5).mute);
    std::vector<std::string> paths;
    for (const auto& w : warnings) {
        CHECK(w.code == "project.pre_fx");
        paths.push_back(w.path);
    }
    CHECK(paths == std::vector<std::string>{"/routes/sd_2/channels", "/routes/sd_3/channels",
                                            "/routes/sd_3/tap", "/routes/sd_5/mute"});
    warnings.clear();
    const Session now = opened(file("33", sections), &warnings);
    for (const std::uint32_t n : {1u, 2u, 3u, 4u}) CHECK(route(now, n).tap == Tap::PreFx);
    CHECK(route(now, 2).channels == ChannelMap{{1, 3, 4}, {1, 1, 2}});
    CHECK(warnings.empty());
}

TEST_CASE("a 2.32 file: a send that a take's own instrument did not reach stays silent") {
    const auto sections = [](const std::string& plugin) {
        std::string s = sendsBeforeFx(
            R"("sd_1":{"from":{"track":"tr_1"},"to":{"track":"tr_2"},"tap":"pre_fx"})");
        const auto replace = [&](const std::string& from, const std::string& to) {
            const auto at = s.find(from);
            REQUIRE(at != std::string::npos);
            s.replace(at, from.size(), to);
        };
        replace(R"("tk_1":{"source":"md_1"})", R"("tk_1":{"source":"mi_1","chain":["fx_1"]})");
        replace(R"("fx":{)", R"("fx":{"fx_1":{"plugin":{"format":"clap","id":")" + plugin +
                                 R"(","name":"Voices"}},)");
        replace(R"("sources":{)",
                R"("sources":{"midi":{"mi_1":{"sequence":{"ppq":960,"length":3840,"notes":[]}}},)");
        return s;
    };
    const std::string own = std::string(product::kVendorId) + '.';
    std::vector<schema::Warning> warnings;
    CHECK(route(opened(file("32", sections(own + "strata")), &warnings), 1).mute);
    REQUIRE(warnings.size() == 1);
    CHECK(warnings[0].path == "/routes/sd_1/mute");
    // An effect plays no notes, so there is nothing that the send lacked.
    warnings.clear();
    CHECK_FALSE(route(opened(file("32", sections(own + "gain")), &warnings), 1).mute);
    CHECK_FALSE(warned(warnings, "project.pre_fx"));
    // Of another maker's plug-in it isn't known.
    warnings.clear();
    CHECK_FALSE(route(opened(file("32", sections("org.example.voices")), &warnings), 1).mute);
    REQUIRE(warned(warnings, "project.pre_fx"));
    CHECK(warnings.back().path == "/routes/sd_1/tap");
    CHECK(warnings.back().message.find("Voices") != std::string::npos);
    warnings.clear();
    CHECK_FALSE(route(opened(file("33", sections(own + "strata")), &warnings), 1).mute);
    CHECK(warnings.empty());
}

TEST_CASE("a 2.32 file: a send that was silent stays so where its mute is drawn") {
    const auto send = [](int n, const char* mute) {
        return "\"sd_" + std::to_string(n) +
               R"(":{"from":{"track":"tr_1"},"to":{"track":"tr_2"},"tap":"pre_fx","mute":)" + mute +
               "}";
    };
    const auto drawn = [](int n, const char* active, const char* points) {
        return "\"en_" + std::to_string(n) + R"(":{"target":{"object":"sd_)" + std::to_string(n) +
               R"(","param":"mute"},"timebase":"beats","active":)" + active + R"(,"points":[)" +
               points + "]}";
    };
    const auto sections = sendsBeforeFx(
        send(1, "false") + "," + send(2, "true") + "," + send(3, "true") + "," + send(4, "true") +
            "," + send(5, "true"),
        R"(,"envelopes":{)" + drawn(1, "true", R"({"pos":0,"value":1},{"pos":2,"value":0})") + "," +
            drawn(2, "true", R"({"pos":0,"value":0})") + "," +
            drawn(3, "false", R"({"pos":0,"value":0})") + "," +
            drawn(4, "true", R"({"pos":0,"value":1})") + "," + drawn(5, "true", "") +
            R"(},"automation_items":{"ai_1":{"envelope":"en_5","position":1,"length":1,
                "source_length":1,"points":[{"pos":0,"value":0}]}})");
    const auto playing = [](const Session& s) {
        std::string out;
        for (const auto& e : s.envelopes) out += e.value->active ? 'p' : '.';
        return out;
    };
    std::vector<schema::Warning> warnings;
    const Session old = opened(file("32", sections), &warnings);
    for (const auto& e : old.routes) CHECK(e.value->mute);
    // Off where it opened the send; the curve stays, to be turned on again.
    CHECK(playing(old) == "...p.");
    CHECK(old.envelopes.find({Kind::Envelope, 1})->points.size() == 2);
    std::vector<std::string> paths;
    for (const auto& w : warnings) {
        CHECK(w.code == "project.pre_fx");
        paths.push_back(w.path);
    }
    CHECK(paths ==
          std::vector<std::string>{"/routes/sd_1/mute", "/routes/sd_2/mute", "/routes/sd_5/mute"});
    CHECK(warnings[0].message.find("en_1") != std::string::npos);
    warnings.clear();
    CHECK(playing(opened(file("33", sections), &warnings)) == "pp.pp");
    CHECK(warnings.empty());
}

TEST_CASE("a 2.32 file: a gain is heard with a take's own instrument, not with its effects") {
    struct Gains {
        double item, midi, audio;
        std::vector<schema::Warning> warnings;
    };
    // An audio take and a MIDI take with these plug-ins on one item.
    const auto gains = [](const std::string& plugins, double itemGain = -6) {
        std::string chain, fx;
        int n = 0;
        for (std::size_t at = 0; at < plugins.size();) {
            const auto end = std::min(plugins.find(' ', at), plugins.size());
            std::string id = plugins.substr(at, end - at), offline;
            if (id.starts_with('-')) offline = R"(,"offline":true)", id.erase(0, 1);
            const auto name = "\"fx_" + std::to_string(++n) + '"';
            chain += (n > 1 ? "," : "") + name;
            fx += (n > 1 ? "," : "") + name + R"(:{"plugin":{"format":"clap","id":")" + id + "\"}" +
                  offline + "}";
            at = end + 1;
        }
        Gains out;
        const Session s = opened(file("32", R"(
            "project":{"name":"Gain","masters":["tr_0"],
                       "next_ids":{"tp":2,"ts":2,"tr":2,"tk":3,"md":2,"mi":2,"it":2,"fx":9}},
            "tracks":{"tr_0":{"name":"Master","type":"master","children":["tr_1"]},
                      "tr_1":{"name":"Keys","type":"channel","parent":"tr_0"}},
            "items":{"it_1":{"track":"tr_1","position":0,"length":4,"gain_db":)" +
                                                std::to_string(itemGain) + R"(,
                             "takes":["tk_1","tk_2"],"active_take":"tk_1"}},
            "takes":{"tk_1":{"source":"mi_1","gain_db":2,"chain":[)" +
                                                chain +
                                                R"(]},
                     "tk_2":{"source":"md_1"}},
            "fx":{)" + fx + R"(},
            "sources":{"media":{"md_1":{"path":"a.wav","hash":"","format":"wav",
                                        "sample_rate":48000,"channels":1,"frames":96000}},
                       "midi":{"mi_1":{"sequence":{"ppq":960,"length":3840,"notes":[]}}}})"),
                                 &out.warnings);
        out.item = s.items.find({Kind::Item, 1})->gainDb;
        out.midi = s.takes.find({Kind::Take, 1})->gainDb;
        out.audio = s.takes.find({Kind::Take, 2})->gainDb;
        return out;
    };
    // Its own effects take no notes, so the track's instrument played them, without a gain.
    // An instrument that is offline doesn't play them either.
    for (const char* chain :
         {"com.suppleaudio.kestrel", "com.suppleaudio.yarrow com.suppleaudio.gain",
          "-com.suppleaudio.marram", "-some.plugin com.suppleaudio.wren"}) {
        INFO(chain);
        const Gains g = gains(chain);
        CHECK(g.item == 0);
        CHECK(g.midi == 0);
        CHECK(g.audio == -6);
        REQUIRE(g.warnings.size() == 1);
        CHECK(g.warnings[0].path == "/items/it_1/gain_db");
        CHECK(g.warnings[0].message.starts_with("removed"));
    }
    // Known instruments: nothing changes, and there is nothing to say.
    for (const char* chain :
         {"com.suppleaudio.marram", "com.suppleaudio.kestrel com.suppleaudio.dew",
          "some.plugin com.suppleaudio.music.0123456789abcdef0123456789abcdef"}) {
        INFO(chain);
        const Gains g = gains(chain);
        CHECK(g.item == -6);
        CHECK(g.midi == 2);
        CHECK(g.audio == 0);
        CHECK(g.warnings.empty());
    }
    // Nothing in the file says whether this one plays notes.
    const Gains unknown = gains("com.suppleaudio.kestrel some.plugin");
    CHECK(unknown.item == -6);
    CHECK(unknown.midi == 2);
    REQUIRE(unknown.warnings.size() == 1);
    CHECK(unknown.warnings[0].code == "project.midi_gain");
    CHECK(unknown.warnings[0].path == "/items/it_1/gain_db");
    CHECK(unknown.warnings[0].message.starts_with("kept"));
    CHECK(unknown.warnings[0].message.find("some.plugin") != std::string::npos);
    // A gain that comes to nothing changes nothing.
    CHECK(gains("some.plugin", -2).warnings.empty());
}

TEST_CASE("a 2.32 file: an own value is known where an envelope had moved it in a saved state") {
    const std::string hash = "sha256:" + std::string(64, 'a');
    const auto effect = [&](const char* plugin) {
        return R"({"plugin":{"format":"clap","id":")" + std::string(plugin) + R"("},"state":")" +
               hash + R"(","params":{"0":0.5,"4294967295":0.25}})";
    };
    const auto envelope = [](const char* on, const char* active, const char* points) {
        return R"({"target":{"object":")" + std::string(on) +
               R"(","param":"4294967295"},"timebase":"beats","active":)" + active +
               R"(,"points":[)" + points + "]}";
    };
    const std::string sections = R"(
        "project":{"name":"Own","masters":["tr_0"],
                   "next_ids":{"tp":2,"ts":2,"tr":2,"fx":4,"en":4}},
        "tracks":{"tr_0":{"name":"Master","type":"master","children":["tr_1"]},
                  "tr_1":{"name":"Keys","type":"channel","parent":"tr_0",
                          "chain":["fx_1","fx_2","fx_3"]}},
        "fx":{"fx_1":)" + effect("a") +
                                 R"(,"fx_2":)" + effect("b") + R"(,"fx_3":)" + effect("c") + R"(},
        "envelopes":{"en_1":)" + envelope("fx_1", "true", R"({"pos":0,"value":0.75})") +
                                 R"(,"en_2":)" +
                                 envelope("fx_2", "false", R"({"pos":0,"value":0.75})") +
                                 R"(,"en_3":)" + envelope("fx_3", "true", "") + R"(},
        "sources":{"blobs":{")" + hash +
                                 R"(":"AAAA"}})";
    const auto displaced = [](const Session& s, std::uint32_t fx) {
        return s.fx.find({Kind::Fx, fx})->displaced;
    };
    const Session old = opened(file("32", sections));
    CHECK(displaced(old, 1) == std::set<std::uint32_t>{4294967295});
    CHECK(old.fx.find({Kind::Fx, 1})->params.at(4294967295) == .25);
    // Neither of these moves anything: the state is the sound.
    CHECK(displaced(old, 2).empty());
    CHECK(displaced(old, 3).empty());
    // This build says it where it is so.
    CHECK(displaced(opened(file("33", sections)), 1).empty());
}
