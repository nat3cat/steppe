// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// MIDI files with several parts: what midi.file says of them, and one part or each in the project.
#include <doctest/doctest.h>
#include <supple/base/files.h>
#include <supple/test/result.h>

#include <string>
#include <vector>

#include "app_rig.h"
#include "supple/model/schemas.h"
#include "supple/test/smf_files.h"

using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
using namespace app_test;

namespace {

struct Rig : AppRig {
    Rig() {
        REQUIRE(writeFileAtomic(band, smf_files::band()));
        REQUIRE(writeFileAtomic(channels, smf_files::channels()));
    }
    // `args` with `file` as its MIDI file.
    json::Value of(const fs::path& file, const char* args) {
        auto out = j(args);
        out["midi_file"] = file.string();
        return out;
    }
    std::vector<int> pitches(const json::Value& made) {
        const model::Session s = app->view();
        const json::Value* one = made.find("take");
        const std::string id = one ? one->asString() : made.find("takes")->at(0).asString();
        const auto* take = s.takes.find(*model::Id::parse(id));
        REQUIRE(take);
        std::vector<int> out;
        for (const auto& note : s.midi.find(*take->source)->sequence.notes)
            out.push_back(note.pitch);
        return out;
    }
    json::Value imported(json::Value args) {
        const auto job = run("item.import", std::move(args))["job"].asString();
        auto ended = run("job.wait", json::Value::object({{"job", job}, {"timeout_s", 30}}));
        INFO(requireValue(json::write(ended)));
        REQUIRE(ended["status"].asString() == "done");
        return std::move(ended["result"]);
    }
    // Imports `file` with `args`.
    json::Value imported(const fs::path& file, const char* args) {
        auto all = j(args);
        all["files"] = json::Value::array();
        all["files"].push_back(file.string());
        return imported(std::move(all));
    }
    // The tracks of the project with the pitches of their first item's notes.
    std::string song() {
        const model::Session s = app->view();
        std::string out;
        for (const auto& track : s.tracks) {
            if (track.value->type != model::StripType::Channel) continue;
            out += track.value->name + ":";
            for (const auto& item : s.items)
                if (item.value->track == track.id)
                    for (const auto& note :
                         s.midi.find(*s.takes.find(*item.value->activeTake)->source)
                             ->sequence.notes)
                        out += " " + std::to_string(note.pitch);
            out += "; ";
        }
        return out;
    }

    fs::path band = root.path / "band.mid", channels = root.path / "loop.mid";
};

using Pitches = std::vector<int>;

std::string text(const json::Value& value) { return json::writeCanonical(value); }

}  // namespace

TEST_CASE_FIXTURE(Rig, "midi.file tells a file's tracks, parts, tempos and metres") {
    const auto about = [&](const fs::path& file) {
        return run("midi.file", json::Value::object({{"path", file.string()}}));
    };
    CHECK(text(about(band)) == text(j(R"({"format": 1, "length": 7.0,
        "tracks": [{"index": 0, "name": "Song", "channels": [], "notes": 0},
                   {"index": 1, "name": "Bass", "channels": [2], "notes": 2},
                   {"index": 2, "name": "Drums", "channels": [10], "notes": 3}],
        "parts": [{"name": "Bass", "track": 1, "notes": 2},
                  {"name": "Drums", "track": 2, "notes": 3}],
        "tempos": [{"beat": 0.0, "bpm": 93.00004185001883}, {"beat": 6.0, "bpm": 120.0}],
        "meters": [{"beat": 0.0, "meter": "3/4"}, {"beat": 6.0, "meter": "4/4"}]})")));
    CHECK(about(channels)["parts"] ==
          j(R"([{"name": "Channel 2", "track": 0, "channel": 2, "notes": 1},
                {"name": "Channel 10", "track": 0, "channel": 10, "notes": 2}])"));
    // A name in Latin-1, as older programs write it, reaches JSON as text.
    const fs::path old = root.path / "old.mid";
    REQUIRE(writeFileAtomic(old, smf_files::file({smf_files::Track("Fl\xf6te").note(0, 1, 72)})));
    CHECK(*about(old)["parts"].at(0).find("name") == json::Value("Fl\xc3\xb6te"));
    CHECK(refusal("midi.file", R"({"path": "none.mid"})").path == "/args/path");
}

TEST_CASE_FIXTURE(Rig, "an item or a clip takes one track or channel of a MIDI file") {
    run("track.add", R"({"name": "Keys"})");
    run("scene.add");
    for (const char* command : {"item.add", "clip.add"}) {
        CAPTURE(command);
        const bool clip = command == std::string_view("clip.add");
        const auto pitchesOf = [&](const fs::path& file, const char* part = "{}") {
            auto args = of(file, part);
            args["track"] = "tr_1";
            if (clip) args["scene"] = "sc_1";
            auto made = run(command, std::move(args));
            const auto out = pitches(made);
            if (clip) run("clip.remove", json::Value::object({{"clip", made["clip"]}}));
            return out;
        };
        CHECK(pitchesOf(band) == Pitches{36, 40, 38, 36, 43});
        CHECK(pitchesOf(band, R"({"midi_track": 1})") == Pitches{40, 43});
        CHECK(pitchesOf(band, R"({"midi_track": 2})") == Pitches{36, 38, 36});
        CHECK(pitchesOf(channels, R"({"midi_channel": 2})") == Pitches{40});
        CHECK(pitchesOf(channels, R"({"midi_channel": 10})") == Pitches{36, 38});

        const auto refused = [&](json::Value args) {
            args["track"] = "tr_1";
            if (clip) args["scene"] = "sc_1";
            const Error error = refusal(command, std::move(args));
            return error.code + " " + error.path;
        };
        CHECK(refused(of(band, R"({"midi_track": 3})")) == "midi.track_range /args/midi_track");
        CHECK(refused(of(band, R"({"midi_channel": 17})")) == "command.invalid_args /args");
        CHECK(refused(j(R"({"notation": "voice x; 1: C2:w", "midi_channel": 2})")) ==
              (clip ? "clip.source /args/midi_channel" : "item.source /args/midi_channel"));
    }
}

TEST_CASE_FIXTURE(Rig, "a file whose tempo or metre is not the project's says so in words") {
    run("track.add", R"({"name": "Keys"})");
    const auto warnings = [&] {
        auto args = of(band, R"({"track": "tr_1"})");
        auto made = run("item.add", std::move(args));
        return made.find("warnings") ? made["warnings"] : json::Value::array();
    };
    CHECK(
        text(warnings()) ==
        text(j(R"(["the file's tempo (93 BPM) is not applied: its notes follow the project's tempo",
                "the file's metre (3/4) is not applied: the bars stay the project's"])")));
}

TEST_CASE_FIXTURE(Rig, "item.import makes a named track of each part, as one undo step") {
    run("track.add", R"({"name": "Keys"})");
    const auto files = [&](const char* others) {
        auto args = j(others);
        args["files"] = json::Value::array();
        args["files"].push_back(band.string());
        args["files"].push_back(channels.string());
        return args;
    };
    auto made = imported(files(R"({"track": "tr_1", "midi_parts": true})"));
    CHECK(song() == "Keys:; Bass: 40 43; Drums: 36 38 36; Channel 2: 40; Channel 10: 36 38; ");
    REQUIRE(made["items"].size() == 4);
    CHECK(*made["items"].at(1).find("part") == json::Value("Drums"));
    // Said once, not by every part.
    CHECK(made["warnings"].size() == 2);
    run("history.undo");
    CHECK(song() == "Keys:; ");
    // Without it a file stays one item, on the track that was named.
    imported(files(R"({"track": "tr_1"})"));
    CHECK(song() == "Keys: 36 40 38 36 43; loop: 40 36 38; ");
}

TEST_CASE_FIXTURE(Rig, "clip.import makes a named track of each part, with its clip in the scene") {
    run("track.add", R"({"name": "Keys"})");
    run("scene.add");
    auto args = j(R"({"track": "tr_1", "scene": "sc_1", "midi_parts": true})");
    args["files"] = json::Value::array();
    args["files"].push_back(band.string());
    const auto job = run("clip.import", std::move(args))["job"].asString();
    run("job.wait", json::Value::object({{"job", job}, {"timeout_s", 30}}));
    const model::Session s = app->view();
    std::string made;
    for (const auto& e : s.clips)
        made += s.tracks.find(e.value->track)->name + "/" + e.value->name + " " +
                e.value->scene.str() + "; ";
    CHECK(made == "Bass/Bass sc_1; Drums/Drums sc_1; ");
    run("history.undo");
    CHECK(song() == "Keys:; ");
}

TEST_CASE_FIXTURE(Rig, "item.import takes over the tempo and metre of a MIDI file") {
    run("tempo.set", R"({"points": [{"beat": 0, "bpm": 100}, {"beat": 9, "bpm": 90}]})");
    run("timesig.set", R"({"bar": 7, "meter": "7/8"})");
    const auto files = [&](const char* others) {
        auto args = j(others);
        args["files"] = json::Value::array();
        args["files"].push_back(band.string());
        return args;
    };
    auto made = imported(files(R"({"midi_parts": true, "midi_tempo": true})"));
    CHECK_FALSE(made.find("warnings"));
    const model::Session s = app->view();
    CHECK(s.timeMap->bpmAt(0) == doctest::Approx(93).epsilon(1e-6));
    CHECK(s.timeMap->bpmAt(9) == 120);
    CHECK(s.timeMap->meterAt(2) == time::MeterChange{1, 3, 4});
    CHECK(s.timeMap->meterAt(9) == time::MeterChange{3, 4, 4});
    run("history.undo");
    CHECK(app->view().timeMap->bpmAt(0) == 100);
    CHECK(app->view().timeMap->meterAt(7).numerator == 7);

    const auto refused = [&](json::Value args) {
        const Error error = refusal("item.import", std::move(args));
        return error.code + " " + error.path;
    };
    CHECK(refused(files(R"({"midi_tempo": true, "bar": 2})")) == "import.tempo /args/midi_tempo");
    CHECK(refused(j(R"({"files": ["take.wav"], "midi_tempo": true})")) ==
          "import.tempo /args/midi_tempo");
}

TEST_CASE_FIXTURE(Rig, "a MIDI file that repeats its metres in every track gives them once") {
    using smf_files::Track;
    const auto part = [](const char* name, int pitch) {
        return Track(name).meter(0, 4, 2).tempo(0, 500000).note(0, 1, pitch).meter(7, 3, 2);
    };
    const fs::path file = root.path / "repeats.mid";
    REQUIRE(writeFileAtomic(file, smf_files::file({part("A", 60), part("B", 64)})));
    const auto about = run("midi.file", json::Value::object({{"path", file.string()}}));
    CHECK(*about.find("meters") ==
          j(R"([{"beat": 0.0, "meter": "4/4"}, {"beat": 8.0, "meter": "3/4"}])"));
    CHECK(about.find("tempos")->size() == 1);
    imported(file, R"({"midi_tempo": true})");
    const model::Session s = app->view();
    REQUIRE(s.meters.size() == 2);
    CHECK(s.timeMap->meterAt(2) == time::MeterChange{1, 4, 4});
    CHECK(s.timeMap->meterAt(3) == time::MeterChange{3, 3, 4});
}

TEST_CASE_FIXTURE(Rig, "an import with the file's tempo still says what it leaves out") {
    using smf_files::Track;
    const fs::path file = root.path / "marked.mid";
    REQUIRE(writeFileAtomic(
        file, smf_files::file({Track("Keys").tempo(0, 600000).marker().note(0, 1, 60)})));
    SUBCASE("of the file") {
        const auto made = imported(file, R"({"midi_tempo": true})");
        REQUIRE(made.find("warnings"));
        CHECK(text(*made.find("warnings")) ==
              text(j(R"(["1 unsupported events in the file were skipped"])")));
        // The project has that tempo now, so it isn't one that the notes don't get.
        CHECK(text(*imported(file, R"({"track": "tr_1"})").find("warnings")) ==
              text(j(R"(["1 unsupported events in the file were skipped"])")));
    }
    SUBCASE("of the audio that no longer fits") {
        run("track.add", R"({"name": "Loop"})");
        audio::AudioData tone;
        tone.sampleRate = 48000;
        tone.channels.assign(1, std::vector<float>(48000, 0.1f));
        const fs::path loop = root.path / "loop.wav";
        REQUIRE(audio::writeWav(loop, tone));
        auto args = j(R"({"track": "tr_1", "position": 0})");
        args["audio_file"] = loop.string();
        run("item.add", std::move(args));
        const auto made = imported(file, R"({"midi_tempo": true})");
        REQUIRE(made.find("warnings"));
        const auto& said = made.find("warnings")->asArray();
        CHECK(std::ranges::any_of(said, [](const json::Value& w) {
            return w.isObject() && *w.find("code") == json::Value("tempo.audio");
        }));
    }
}

TEST_CASE_FIXTURE(Rig, "a part has what a track without notes sets up for its channel") {
    using smf_files::Track;
    const fs::path file = root.path / "setup.mid";
    REQUIRE(
        writeFileAtomic(file, smf_files::file({Track("Setup")
                                                   .program(0, 2, 33)
                                                   .control(0, 2, 7, 90)
                                                   .control(0, 10, 7, 80)
                                                   .control(0, 5, 7, 1)
                                                   .reset(),
                                               Track("Bass").control(0, 2, 10, 20).note(0, 2, 40),
                                               Track("Drums").note(0, 10, 36)})));
    const auto controls = [&](const json::Value& item) {
        const model::Session s = app->view();
        const auto* take = s.takes.find(*model::Id::parse(item.find("take")->asString()));
        std::string out;
        for (const auto& c : s.midi.find(*take->source)->sequence.controls)
            out += (c.kind == midi::ControlKind::ProgramChange ? "program "
                                                               : std::to_string(c.number) + " ") +
                   std::to_string(c.value) + "; ";
        return out;
    };
    const auto parts = imported(file, R"({"midi_parts": true})");
    REQUIRE(parts.find("items")->size() == 2);
    CHECK(controls(parts.find("items")->at(0)) == "7 90; 10 20; program 33; ");
    CHECK(controls(parts.find("items")->at(1)) == "7 80; ");
    // The reset and the volume of a channel nobody plays on.
    REQUIRE(parts.find("warnings"));
    CHECK(
        text(*parts.find("warnings")) ==
        text(j(
            R"(["2 controllers or system exclusive messages in the file are for none of its parts, and were left out. As one item it keeps them"])")));
    const auto whole = imported(file, "{}");
    CHECK(controls(whole.find("items")->at(0)) == "7 90; 10 20; 7 1; 7 80; program 33; ");
    CHECK_FALSE(whole.find("warnings"));
}
