// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Prepared audio is kept over an edit only if what is prepared anew would be the same: so the key
// of a preparation names all that it reads.
#include <supple/test/result.h>

#include "disk/slow_disk.h"
#include "launcher/clip_player_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

namespace {

struct Song : Project {
    std::string file;
    Song(double fileRate, double seconds, double bpm) {
        const auto path = root / "noise.wav";
        REQUIRE(audio::writeWav(path, disk_audio::noise(seconds, 1, 3, fileRate),
                                {.format = audio::SampleFormat::Float32}));
        file = path.string();
        run("tempo.set", R"({"points": [{"beat": 0, "bpm": )" + std::to_string(bpm) + "}]}");
    }
    void speed(const std::string& take, double rate, bool keep) {
        runArgs("take.set", json::Value::object(
                                {{"take", take}, {"playrate", rate}, {"preserve_pitch", keep}}));
    }
    // In beats.
    void item(const std::string& number, double at, double length, double rate = 1,
              bool keep = false, bool loop = false) {
        runArgs("item.add",
                json::Value::object({{"track", "tr_1"}, {"audio_file", file}, {"position", at}}));
        speed("tk_" + number, rate, keep);
        runArgs("item.set", json::Value::object(
                                {{"item", "it_" + number}, {"loop", loop}, {"length", length}}));
    }
    // In seconds.
    void clip(double length, double loop, double rate, bool keep) {
        runArgs("clip.add",
                json::Value::object({{"track", "tr_1"}, {"scene", "sc_1"}, {"audio_file", file}}));
        speed(takeOf(*this, "cl_1"), rate, keep);
        runArgs(
            "clip.set",
            json::Value::object(
                {{"clip", "cl_1"},
                 {"length", length},
                 {"loop", json::Value::object({{"on", true}, {"start", 0}, {"length", loop}})}}));
    }
    void move(const std::string& item, double to) {
        runArgs("item.move", json::Value::object({{"item", item}, {"position", to}}));
    }
    std::vector<float> with(MediaCache& media, double seconds, std::vector<LaunchLogEntry> log) {
        InstancePool pool = makePool();
        OfflineSettings settings;
        settings.endSeconds = seconds;
        settings.projectDir = app->projectDir();
        settings.track = id("tr_1");
        settings.tap = model::Tap::PreFader;
        settings.launches = std::move(log);
        settings.media = &media;
        return requireValue(renderOffline(app->head(), pool, settings)).audio.channels[0];
    }
    // What `edit` makes is heard alike from a cache that held what was there before it, and from
    // a new one.
    template <typename Edit>
    void edited(double seconds, Edit&& edit, const std::vector<LaunchLogEntry>& log = {}) {
        MediaCache kept, fresh;
        const auto before = with(kept, seconds, log);
        edit();
        const auto after = with(kept, seconds, log), want = with(fresh, seconds, log);
        REQUIRE(after.size() == want.size());
        std::size_t differ = 0;
        for (std::size_t i = 0; i < want.size(); ++i) differ += after[i] != want[i];
        CHECK(differ == 0);
        CHECK(before != want);
    }
};

}  // namespace

TEST_CASE("items that meet are heard as they are prepared anew, wherever they are moved") {
    struct Move {
        double bpm, from, length;
    };
    // By a sixteenth, whereupon the first of them lasts another number of frames, but as long.
    for (const auto& [bpm, from, length] : std::vector<Move>{
             {97, 1, 2}, {97, 4.5, 2}, {93.5, 2.75, 4}, {93.5, 4.75, 4}, {87, 2.5, 4}, {87, .5, 4}})
        for (const bool keep : {false, true}) {
            CAPTURE(bpm);
            CAPTURE(from);
            CAPTURE(keep);
            Song p(44100, keep ? .5 : 3, bpm);
            p.item("1", from, keep ? 2 * length : length, keep ? .7 : 1, keep, keep);
            if (keep)
                p.runArgs("item.split",
                          json::Value::object({{"item", "it_1"}, {"at", from + length}}));
            else
                p.item("2", from + length, length);
            p.edited((from + 2 * length + 1) * 60 / bpm, [&] {
                p.move("it_2", from + length + .25);
                p.move("it_1", from + .25);
            });
        }
}

TEST_CASE("items that meet are heard as they are prepared anew when one of them changes") {
    for (const auto& [command, args] : std::vector<std::pair<std::string, std::string>>{
             {"item.set", R"({"item": "it_2", "fade_in": 0.1})"},
             {"item.set", R"({"item": "it_1", "fade_out": 0.2})"},
             {"item.set", R"({"item": "it_1", "mute": true})"},
             {"take.set", R"({"take": "tk_2", "playrate": 1.1, "preserve_pitch": false})"},
             {"take.set", R"({"take": "tk_1", "start_offset": 0.1})"},
             {"item.set", R"({"item": "it_1", "loop": true})"},
             {"item.set", R"({"item": "it_1", "length": 1.5})"},
             {"item.remove", R"({"item": "it_1"})"}}) {
        CAPTURE(command);
        CAPTURE(args);
        Song p(44100, .9, 120);
        p.item("1", 0, 2);
        p.item("2", 2, 2);
        p.edited(2.5, [&] { p.run(command, args); });
    }
}

TEST_CASE("a clip is heard as it is prepared anew when it or the playrate changes") {
    const std::vector<LaunchLogEntry> log{launch(0, "cl_1")};
    // Two passes of whole frames in a period, or one and a half.
    const auto cases = std::vector<std::tuple<std::string, std::string, double, bool>>{
        {"transport.playrate.set", R"({"rate": 1.25, "preserve_pitch": true})", 1.25, true},
        {"clip.set", R"({"clip": "cl_1", "fade_in": 0.1})", .9375, false},
        {"clip.set", R"({"clip": "cl_1", "fade_out": 0.1})", .9375, false},
        {"clip.set", R"({"clip": "cl_1", "length": 1.75})", .9375, false},
        {"clip.set", R"({"clip": "cl_1", "length": 1.75})", .9375, true},
        {"clip.set", R"({"clip": "cl_1", "mode": "once"})", .9375, false},
        {"clip.set", R"({"clip": "cl_1", "mode": "once"})", .9375, true},
    };
    for (const auto& [command, args, period, keep] : cases) {
        CAPTURE(command);
        CAPTURE(args);
        CAPTURE(keep);
        Song p(48000, .5, 120);
        p.clip(period, .625, .8, keep);
        p.edited(5, [&] { p.run(command, args); }, log);
    }
}
