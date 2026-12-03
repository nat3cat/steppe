// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Listening renders for agents (ADR-0105, engine.md §3): render.audition,
// the bar and marker map in render results, preview and include_audio.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>

#include <supple/audio/audio_file.h>
#include <supple/engine/app.h>

#include "../../../tests/file_platform.h"
#include "render_commands.h"

using namespace supple;
using namespace supple::engine;
namespace fs = std::filesystem;

namespace {
struct Workdir {
    fs::path path =
        fs::temp_directory_path() / ("supple-engine-audition-" + std::to_string(test::processId()));
    Workdir() {
        fs::remove_all(path);
        fs::create_directories(path);
    }
    ~Workdir() { fs::remove_all(path); }
};

const cmd::Origin kOrigin{cmd::Origin::Type::Test, "audition", ""};
json::Value j(std::string_view text) { return json::parse(text).value(); }

struct Rig {
    Workdir dir;
    std::unique_ptr<EngineApp> app;
    cmd::Registry registry;
    std::unique_ptr<cmd::Dispatcher> bus;
    Rig() {
        AppOptions options;
        options.workdir = dir.path;
        options.pluginPath = {FIXTURE_CLAP_PATH};
        auto created = EngineApp::create(options, model::Project::linear());
        REQUIRE(created);
        app = std::move(*created);
        registerEngineCommands(registry);
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
    }
    json::Value run(std::string name, std::string_view args) {
        auto result = bus->execute({std::move(name), j(args), kOrigin});
        REQUIRE_MESSAGE(result, (result ? std::string() : result.error().toString()));
        return *result;
    }
    Error fails(std::string name, std::string_view args) {
        auto result = bus->execute({std::move(name), j(args), kOrigin});
        REQUIRE_FALSE(result);
        CHECK_FALSE(result.error().hint.empty());
        return result.error();
    }
    // tr_1 "One" sounds in bar 1 (beats 0-2), tr_2 "Two" in bar 2 (beats 4-6).
    void song() {
        run("project.set", R"({"name":"Song"})");
        run("track.add", R"({"name":"One"})");
        run("fx.add", R"({"track":"tr_1","plugin":"Test Sine"})");
        run("item.add", R"({"track":"tr_1","position":0,"length":2,"notation":"1: C4:h r:h"})");
        run("track.add", R"({"name":"Two"})");
        run("fx.add", R"({"track":"tr_2","plugin":"Test Sine"})");
        run("item.add", R"({"track":"tr_2","position":4,"length":2,"notation":"1: E4:h r:h"})");
    }
};

// The peak of channel 0 over [from, to) seconds.
double peakIn(const audio::AudioData& data, double from, double to) {
    const auto first = static_cast<std::size_t>(std::max(0.0, from * data.sampleRate));
    const auto last =
        std::min(data.frames(), static_cast<std::size_t>(std::max(0.0, to * data.sampleRate)));
    double max = 0;
    for (std::size_t i = first; i < last; ++i)
        max = std::max(max, std::fabs(double(data.channels[0][i])));
    return max;
}

bool soloOn(EngineApp& app, std::string_view track) {
    const auto id = model::Id::parse(track);
    REQUIRE(id);
    const auto* t = app.head().tracks.find(*id);
    REQUIRE(t);
    return t->solo == model::Solo::On;
}
}  // namespace

TEST_CASE("render.audition renders bars with a temporary solo and leaves the session alone") {
    Rig r;
    r.song();
    // A solo in the session: the audition's own solo replaces it, in its copy only.
    r.run("track.set", R"({"track":"tr_1","solo":"on"})");
    const auto version = r.app->head().version;
    const auto history = r.run("history.list", "{}");

    auto second = r.run("render.audition", R"({"start_bar":2,"bars":1,"solo":["tr_2"],
        "preview":false,"include_audio":false})");
    CHECK(second["format"] == "wav");
    CHECK(second["seconds"].asDouble() == doctest::Approx(2.0));  // one 4/4 bar at 120 bpm
    CHECK(second["range"] == j(R"({"start_bar":2,"bars":1,"start_beat":4,"end_beat":8})"));
    CHECK(second["solo"] == j(R"(["tr_2"])"));
    CHECK(second["bars"].asArray()[0] == j(R"({"bar":2,"time_s":0,"meter":"4/4"})"));
    CHECK(second["bars"].asArray()[1] == j(R"({"bar":3,"time_s":2})"));
    CHECK(second.find("inline_audio") == nullptr);
    const fs::path path = second["path"].asString();
    CHECK(path.parent_path().filename() == "auditions");
    CHECK(path.filename() == second["render"].asString() + ".wav");
    auto heard = audio::readAudio(path);
    REQUIRE(heard);
    CHECK(heard->channelCount() == 2);
    CHECK(peakIn(*heard, 0, 1) > 0.1);  // tr_2, though tr_1 is soloed in the session

    // Bar 1 with tr_2 soloed is silent: tr_1 plays only there.
    auto first = r.run("render.audition",
                       R"({"bars":1,"solo":["tr_2"],"preview":false,"include_audio":false})");
    auto silent = audio::readAudio(first["path"].asString());
    REQUIRE(silent);
    CHECK(peakIn(*silent, 0, 2) < 1e-4);
    // Beats work as well; with no solo, the session's own solo applies.
    auto beats = r.run("render.audition", R"({"start_beat":0,"end_beat":2,"preview":false})");
    CHECK(beats["range"] == j(R"({"start_beat":0,"end_beat":2})"));
    CHECK(beats["seconds"].asDouble() == doctest::Approx(1.0));

    // No edit, no undo step, the session's solo kept.
    CHECK(r.app->head().version == version);
    CHECK(r.run("history.list", "{}") == history);
    CHECK(soloOn(*r.app, "tr_1"));
    CHECK_FALSE(soloOn(*r.app, "tr_2"));
    // Its id is a render id like any other.
    auto analysis = r.run("analyze.render", "{\"render\":\"" + second["render"].asString() + "\"}");
    CHECK(analysis.isObject());
}

TEST_CASE("render.audition previews are small MP3s named in inline_audio") {
    Rig r;
    r.song();
    auto preview = r.run("render.audition", R"({"bars":2})");
    CHECK(preview["format"] == "mp3");
    const fs::path mp3 = preview["path"].asString();
    CHECK(mp3.extension() == ".mp3");
    REQUIRE(preview["inline_audio"].size() == 1);
    auto audio = preview["inline_audio"].asArray()[0];
    CHECK(audio["path"] == preview["path"]);
    CHECK(audio["mime_type"] == "audio/mpeg");
    CHECK(audio["bytes"].asInt() == static_cast<std::int64_t>(fs::file_size(mp3)));

    auto full = r.run("render.audition", R"({"bars":2,"preview":false})");
    CHECK(full["inline_audio"].asArray()[0]["mime_type"] == "audio/wav");
    CHECK(fs::file_size(mp3) * 4 < fs::file_size(full["path"].asString()));
}

TEST_CASE("render.audition stitches A, silence and B with their timestamps") {
    Rig r;
    r.song();
    auto before = r.run("render.mix", R"({"name":"before","end_beat":4})");
    const auto v1 = r.app->head().version;
    r.run("track.set", R"({"track":"tr_1","mute":true})");

    auto ab = r.run("render.audition",
                    "{\"bars\":1,\"preview\":false,\"include_audio\":false,\"gap_s\":0.5,"
                    "\"before\":{\"version\":" +
                        std::to_string(v1) + "}}");
    CHECK(ab["a_range_s"] == j("[0,2]"));
    CHECK(ab["silence_s"] == j("[2,2.5]"));
    CHECK(ab["b_range_s"] == j("[2.5,4.5]"));
    CHECK(ab["seconds"].asDouble() == doctest::Approx(4.5));
    CHECK(ab["a"]["source"]["version"].asInt() == static_cast<std::int64_t>(v1));
    CHECK(ab["b"]["source"]["branch"] == "main");
    CHECK(ab["a"]["bars"].asArray()[0] == j(R"({"bar":1,"time_s":0,"meter":"4/4"})"));
    CHECK(ab["b"]["bars"].asArray()[0] == j(R"({"bar":1,"time_s":2.5,"meter":"4/4"})"));
    CHECK(ab.find("bars") == nullptr);
    auto heard = audio::readAudio(ab["path"].asString());
    REQUIRE(heard);
    CHECK(peakIn(*heard, 0, 0.9) > 0.1);  // A: tr_1 before the mute
    CHECK(peakIn(*heard, 2, 2.5) < 1e-4);
    CHECK(peakIn(*heard, 2.5, 4.5) < 1e-4);  // B: muted

    // A render as A, with a comparison.
    auto file = r.run("render.audition",
                      "{\"bars\":1,\"preview\":false,\"include_audio\":false,\"gap_s\":1,"
                      "\"analyze\":\"summary\",\"before\":{\"render\":\"" +
                          before["render"].asString() + "\"}}");
    CHECK(file["a_range_s"] == j("[0,2]"));
    CHECK(file["silence_s"] == j("[2,3]"));
    CHECK(file["b_range_s"] == j("[3,5]"));
    CHECK(file["a"]["source"]["render"] == before["render"]);
    CHECK(file["a"].find("bars") == nullptr);
    CHECK(file["a"]["analysis"].isObject());
    CHECK(file["b"]["analysis"].isObject());
    CHECK(file["comparison"]["summary"].isString());

    // Errors.
    CHECK(r.fails("render.audition", R"({"before":{"version":1,"branch":"main"}})").path ==
          "/args/before");
    CHECK(r.fails("render.audition", R"({"start_bar":1,"end_beat":4})").code == "render.args");
    CHECK(r.fails("render.audition", R"({"solo":["tr_9"]})").path == "/args/solo/0");
    CHECK(r.fails("render.audition", R"({"before":{"render":"rd_99"}})").path ==
          "/args/before/render");
    CHECK(r.fails("render.audition", R"({"start_bar":40})").code == "render.empty");
}

TEST_CASE("render results map bars and markers across tempo and meter changes") {
    Rig r;
    r.song();
    // 4/4 at 120 bpm, then 3/4 from bar 3 (beat 8) at 60 bpm.
    r.run("tempo.set", R"({"points":[{"beat":0,"bpm":120},{"beat":8,"bpm":60}]})");
    r.run("timesig.set", R"({"bar":3,"meter":"3/4"})");
    r.run("marker.add", R"({"pos":9,"name":"Hook"})");
    r.run("marker.add", R"({"pos":2,"name":"Verse"})");

    auto mix = r.run("render.mix", R"({"name":"map","end_beat":14})");
    CHECK(mix["seconds"].asDouble() == doctest::Approx(10.0));
    auto bars = mix["bars"].asArray();
    REQUIRE(bars.size() == 5);
    CHECK(bars[0] == j(R"({"bar":1,"time_s":0,"meter":"4/4"})"));
    CHECK(bars[1] == j(R"({"bar":2,"time_s":2})"));
    CHECK(bars[2] == j(R"({"bar":3,"time_s":4,"meter":"3/4"})"));
    CHECK(bars[3] == j(R"({"bar":4,"time_s":7})"));
    CHECK(bars[4] == j(R"({"bar":5,"time_s":10})"));
    auto markers = mix["markers"].asArray();
    REQUIRE(markers.size() == 2);
    CHECK(markers[0]["name"] == "Verse");
    CHECK(markers[0]["bar"] == 1);
    CHECK(markers[0]["beat"] == 3.0);
    CHECK(markers[0]["time_s"] == 1.0);
    CHECK(markers[1]["name"] == "Hook");
    CHECK(markers[1]["bar"] == 3);
    CHECK(markers[1]["beat"] == 2.0);
    CHECK(markers[1]["time_s"] == 5.0);
    CHECK(mix.find("bars_approximate") == nullptr);

    // A range: times from the file's first sample, bars counted in 3/4.
    auto later = r.run("render.mix", R"({"name":"later","start_beat":8,"end_beat":14})");
    CHECK(later["bars"].asArray()[0] == j(R"({"bar":3,"time_s":0,"meter":"3/4"})"));
    CHECK(later["markers"].size() == 1);
    CHECK(later["markers"].asArray()[0]["time_s"] == 1.0);
    auto audition = r.run("render.audition", R"({"start_bar":3,"bars":2,"preview":false})");
    CHECK(audition["seconds"].asDouble() == doctest::Approx(6.0));
    CHECK(audition["range"]["start_beat"] == 8.0);
    CHECK(audition["range"]["end_beat"] == 14.0);
    CHECK(audition["bars"] == later["bars"]);
    CHECK(audition["markers"] == later["markers"]);
    // Stems carry the map on each file.
    auto stems = r.run("render.stems", R"({"end_beat":14})");
    for (auto file : stems["files"].asArray()) CHECK(file["bars"] == mix["bars"]);
}

TEST_CASE("render include_audio and preview on render.mix and render.stems") {
    Rig r;
    r.song();
    auto mix = r.run("render.mix", R"({"name":"p","end_beat":4,"preview":true,
        "include_audio":true})");
    CHECK(fs::path(mix["path"].asString()).extension() == ".mp3");
    REQUIRE(mix["inline_audio"].size() == 1);
    auto attached = mix["inline_audio"].asArray()[0];
    CHECK(attached["path"] == mix["path"]);
    CHECK(attached["mime_type"] == "audio/mpeg");
    auto plain = r.run("render.mix", R"({"name":"q","end_beat":4})");
    CHECK(plain.find("inline_audio") == nullptr);

    CHECK(r.fails("render.mix", R"({"preview":true,"format":"wav"})").code == "render.args");
    auto job = r.fails("render.mix", R"({"include_audio":true,"job":true})");
    CHECK(job.code == "render.args");
    CHECK(job.path == "/args/include_audio");

    // More files than a result attaches: the rest are named, with a warning.
    for (int i = 0; i < 8; ++i)
        r.run("track.add", "{\"name\":\"Extra " + std::to_string(i) + "\"}");
    auto stems = r.run("render.stems", R"({"end_beat":1,"preview":true,"include_audio":true})");
    const auto files = stems["files"].size();
    REQUIRE(files == 10);
    CHECK(stems["inline_audio"].size() == 8);
    REQUIRE(stems["inline_audio_omitted"].size() == 2);
    CHECK(stems["inline_audio_omitted"].asArray()[0]["reason"] == "too_many");
    bool warned = false;
    for (auto warning : stems["warnings"].asArray())
        warned =
            warned || (warning["code"] == "render.inline_audio" && warning["reason"] == "too_many");
    CHECK(warned);
}
