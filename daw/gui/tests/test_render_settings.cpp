// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The render dialog's settings and replies, without a window: what typing in a
// field does, what the project gets, and how the files are listed.
#include <doctest/doctest.h>

#include <string>

#include "render/render_replies.h"
#include "render/render_settings.h"
#include "supple/json/get.h"
#include "supple/json/parse.h"
#include "supple/model/session.h"

using namespace supple;
using gui::RenderSettings;

namespace {

// render.settings' answer for a project that owns its tail; the format is the
// user's default.
RenderSettings opened() {
    RenderSettings s;
    s.load(*json::parse(R"({"effective":{"source":"mix","bounds":"project","tail_s":2.0,
        "pattern":"{project}","outputs":[{"format":"wav","bit_depth":24}],
        "normalize":{"mode":"none","target":-14.0},"trim":{"threshold_db":-60.0},
        "sample_rate":48000,"channels":2},
        "from":{"tail_s":"project","outputs":"default","bounds":"built_in"}})"),
           false);
    return s;
}

const model::Session kSession;

}  // namespace

TEST_CASE("render settings: the project gets what it owns, and what is edited") {
    RenderSettings s = opened();
    CHECK_FALSE(s.changed());
    CHECK(s.project() == *json::parse(R"({"tail_s":2.0})"));
    CHECK(s.fromDefault("outputs"));
    CHECK_FALSE(s.fromDefault("tail_s"));
    CHECK_FALSE(s.type("render.tail", "2", kSession));
    CHECK_FALSE(s.changed());  // the same value
    s.type("render.tail", "3.5", kSession);
    CHECK(s.changed());
    s.set("trim", "end", true);
    CHECK(s.project() ==
          *json::parse(R"({"tail_s":3.5,"trim":{"threshold_db":-60.0,"end":true}})"));
    s.written();
    CHECK_FALSE(s.changed());
    s.set("plugin_quality", "export");
    CHECK(json::text(s.project(), "plugin_quality") == "export");
    s.written();
    // Metadata goes when its last member does.
    s.type("render.meta.title", "Tide", kSession);
    CHECK(json::text(*s.effective().find("metadata"), "title") == "Tide");
    s.type("render.meta.title", "", kSession);
    CHECK_FALSE(s.effective().find("metadata"));
}

TEST_CASE("render settings: tracks and regions go on under their new ids, and only those") {
    RenderSettings s;
    s.load(*json::parse(R"({"effective":{"masters":["tr_0","tr_2","tr_4"],
        "stems":{"mode":"isolated","tracks":["tr_2","tr_4"]},"pattern":"tr_2",
        "matrix":{"project":["tr_2"],"rg_1":["tr_4"],"rg_2":["tr_2","tr_3"]}},
        "from":{"masters":"project","stems":"project","matrix":"project"}})"),
           false);
    // tr_2 and rg_2 are called otherwise, tr_4 isn't here.
    const auto now = [](model::Id id) -> std::optional<model::Id> {
        if (id == *model::Id::parse("tr_2")) return model::Id::parse("tr_7");
        if (id == *model::Id::parse("rg_2")) return model::Id::parse("rg_5");
        if (id == *model::Id::parse("tr_4")) return std::nullopt;
        return id;
    };
    s.rename(now);
    CHECK(s.effective() == *json::parse(R"({"masters":["tr_0","tr_7"],
        "stems":{"mode":"isolated","tracks":["tr_7"]},"pattern":"tr_2",
        "matrix":{"project":["tr_7"],"rg_5":["tr_7","tr_3"]}})"));
    CHECK_FALSE(s.changed());  // the project's own settings were renamed as well
    // None of the ticked ones is here: still none is ticked, not all of them.
    s.rename([](model::Id) { return std::nullopt; });
    CHECK(s.effective() ==
          *json::parse(R"({"stems":{"mode":"isolated","tracks":[]},"pattern":"tr_2"})"));
}

TEST_CASE("render settings: a field that cannot be used says so in its own words, and keeps it") {
    RenderSettings s = opened();
    s.type("render.tail", "700", kSession);
    CHECK(s.problem() == "Tail: use 0 to 600 s");
    CHECK(json::number(s.effective(), "tail_s") == 2.0);
    CHECK(s.shown("render.tail", "2") == "700");  // what was typed stays to be corrected
    s.type("render.tail", "two", kSession);
    CHECK(s.problem() == "Tail: enter a number");
    s.type("render.tail", "", kSession);  // back to the default
    CHECK_FALSE(s.problem());
    CHECK(json::number(s.effective(), "tail_s") == 0.0);
    s.type("render.sample_rate", "44100.5", kSession);
    CHECK(s.problem() == "Sample rate: use 8000 to 384000 Hz");
    s.forget("render.sample_rate");
    CHECK_FALSE(s.problem());
    s.type("render.meta.track_number", "0", kSession);
    CHECK(s.problem() == "Track number: use 1 to 9999");
    s.type("render.meta.track_number", "7", kSession);
    CHECK(json::integer(*s.effective().find("metadata"), "track_number") == 7);
    s.type("render.limit", "-1", kSession);
    CHECK(json::number(s.effective(), "limit_true_peak_db") == -1.0);
    s.type("render.limit", "", kSession);
    CHECK_FALSE(s.effective().find("limit_true_peak_db"));
}

TEST_CASE("render settings: each source keeps a file name, and each output its own format") {
    RenderSettings s = opened();
    s.setPattern("{project} mix");
    s.setSource(RenderSettings::Source::Stems);
    CHECK(s.pattern() == "{project}");
    s.setPattern("{track}");
    s.setSource(RenderSettings::Source::Master);
    CHECK(s.pattern() == "{project} mix");
    s.addOutput();
    CHECK(s.tab() == 1);
    CHECK(s.type("render.format", "vorbis", kSession));  // other controls
    CHECK_FALSE(s.type("render.vorbis_quality", "7", kSession));
    CHECK(json::text(s.output(0), "format") == "wav");
    CHECK(s.output() == *json::parse(R"({"format":"vorbis","vorbis_quality":7.0})"));
    CHECK(s.type("render.format", "flac", kSession));
    CHECK(s.output() == *json::parse(R"({"format":"flac"})"));  // the quality went with it
    s.removeOutput(1);
    CHECK(s.outputs() == 1);
    CHECK(s.tab() == 0);
}

TEST_CASE("render replies: the files to write, and those written, a line each") {
    const auto preview = gui::renderPreview(*json::parse(
        R"({"files":[{"path":"/r/a.wav","seconds":12.0,"exists":true,"outputs":[{"format":"wav"},
        {"format":"mp3"}]},{"path":"/r/b.wav","seconds":3.0,"skip":true,"exists":true,
        "outputs":[{"format":"wav"}]}]})"));
    CHECK(preview.lines ==
          "a.wav  (12.00 s)  WAV + MP3  exists\nb.wav  (3.00 s)  WAV  exists: skipped");
    CHECK(preview.files == 1);
    CHECK(gui::renderPreview(json::Value::object()).lines == "no files");

    const auto mix = gui::renderedFiles(*json::parse(
        R"({"path":"/r/a.wav","seconds":12.0,"analysis":{"loudness":{"integrated_lufs":-14.2,
        "true_peak_dbtp":-1.0}},"outputs":[{"path":"/r/a.mp3","checks":{"true_peak":{"ok":false,
        "measured":-0.2}}}]})"));
    CHECK(mix.lines == "a.wav  (12.00 s)  -14.2 LUFS  -1.0 dBTP\n    a.mp3  FAIL -0.2 dBTP");
    CHECK(mix.paths == std::vector<std::string>{"/r/a.wav"});
    // The first output is the file itself: it is one line, with what its check measured.
    const auto pair = gui::renderedFiles(*json::parse(
        R"({"files":[{"path":"/r/a.wav","seconds":2.0,"analysis":{"loudness":{
        "integrated_lufs":-14.2,"true_peak_dbtp":-1.0}},"outputs":[{"path":"/r/a.wav","checks":{
        "loudness":{"ok":true,"measured":-14.1}}},{"path":"/r/a.mp3"}]}]})"));
    CHECK(pair.lines == "a.wav  (2.00 s)  ok -14.1 LUFS  -1.0 dBTP\n    a.mp3");
    CHECK(pair.paths == std::vector<std::string>{"/r/a.wav"});
    const auto queue = gui::renderedFiles(*json::parse(
        R"({"renders":[{"files":[{"path":"/r/a.wav","seconds":1.0}],
        "skipped":[{"path":"/r/c.wav","reason":"exists"}]},
        {"files":[{"path":"/r/b.wav","seconds":2.0}]}]})"));
    CHECK(queue.lines == "a.wav  (1.00 s)\nb.wav  (2.00 s)\nc.wav  skipped (exists)");
    CHECK(queue.files.size() == 2);
}
