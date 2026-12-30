// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A capture under a pitch-keeping master playrate (ADR-0097): it runs over
// launched audio, take FX clips and switches that cut arrangement audio, and
// its render (performance: "captured", as_heard) is what played, bit for bit,
// on both executors. launch.commit lays it with launch.commit.stretched
// naming the tracks whose audio its items cannot play back exactly, and
// without it where none was stretched. Its own ctest entry.
#include <supple/audio/audio_file.h>

#include "launcher/clip_player_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

namespace {

constexpr std::uint32_t kBlock = 128;
constexpr std::int64_t kBar = 128000;  // a bar at 0.75: 96000 song samples

std::vector<float> leftOf(json::Value rendered) {
    auto audio = audio::readAudio(rendered["path"].asString());
    REQUIRE(audio);
    return audio->channels[0];
}

// An audio clip on tr_2 in sc_2 (the ramp, 0.75 s) through two latent gains
// on its take: cl_3.
void chainedClip(Project& p) {
    auto args = j(R"({"track": "tr_2", "scene": "sc_2"})");
    args["audio_file"] = p.ramp("chained.wav", 48000).string();
    const std::string clip = p.runArgs("clip.add", args)["clip"].asString();
    REQUIRE(clip == "cl_3");
    p.run("clip.set", R"({"clip": "cl_3", "length": 0.75})");
    auto fx = j(R"({"plugin": "com.suppleaudio.test.gain"})");
    fx["take"] = takeOf(p, "cl_3");
    for (const char* gain : {"-6", "0"}) {
        auto patch = j(R"({"patch": {"params": {"latency": "short"}}})");
        patch["fx"] = p.runArgs("fx.add", fx)["fx"].asString();
        patch["patch"]["params"]["gain"] = std::stod(gain);
        p.runArgs("fx.patch.merge", patch);
    }
}

std::vector<std::string> codes(const json::Value& answer) {
    std::vector<std::string> out;
    if (const json::Value* w = answer.find("warnings"))
        for (const auto& e : w->asArray()) out.push_back(e.find("code")->asString());
    return out;
}

bool has(const std::vector<std::string>& list, const std::string& code) {
    return std::find(list.begin(), list.end(), code) != list.end();
}

struct Press {
    const char* command;
    const char* args;
};

// Captured from stop at 0.75 (`pitch`), each press made one bar after the
// last switch: the render of the capture against what played, and the
// commit's answer.
json::Value captureAndRender(Project& p, const EngineOptions& options, bool pitch,
                             const std::vector<Press>& presses) {
    json::Value set = j(R"({"rate": 0.75})");
    set["preserve_pitch"] = pitch;
    p.runArgs("transport.playrate.set", set);
    const std::int64_t length = kBar * std::int64_t(presses.size() + 2);
    AppLive live(p, options, kBlock, length + 48000);
    p.run("launch.capture", R"({"on": true})");
    REQUIRE(p.app->transport().play());
    live.until(20 * kBlock);
    for (std::size_t k = 0; k < presses.size(); ++k) {
        INFO("press " << k << ": " << presses[k].command << " " << presses[k].args);
        p.run(presses[k].command, presses[k].args);  // on bar k + 2
        live.until(kBar * std::int64_t(k + 1) + 8000);
        // It runs on: no end of its own, whatever was launched or cut.
        json::Value state = p.run("launch.state", "{}");
        CHECK(state["capturing"].asBool());
        CHECK_FALSE(state.find("capture_ends"));
    }
    live.until(kBar * std::int64_t(presses.size() + 1) + 8000);
    const json::Value off = p.run("launch.capture", R"({"on": false})");
    CHECK_FALSE(off.find("warnings"));
    live.until(live.cycles * kBlock + 40 * kBlock);
    json::Value dry = p.run("render.dry-run", R"({"performance": "captured"})");
    CHECK(dry["as_heard"].asBool());
    CHECK(dry["performance"]["launches"].size() == presses.size());
    json::Value rendered =
        p.run("render.mix", R"({"performance": "captured", "as_heard": true, "bit_depth": 32,
                  "name": "heard", "tail_s": 0})");
    CHECK(rendered["as_heard"].asBool());
    const std::vector<float> offline = leftOf(rendered);
    const std::vector<float> heard = live.stop();
    // Its frames count song samples; the render, device frames at the rate.
    const std::int64_t frames = std::min(std::int64_t(offline.size()),
                                         std::int64_t(heard.size()) - std::int64_t(live.latency));
    REQUIRE(frames > kBar * std::int64_t(presses.size() + 1));  // past the last switch
    const auto [worst, first] = compare(heard, live.latency, offline, 0, frames);
    CHECK_MESSAGE(worst == 0.0, "differs by " << worst << " from frame " << first);
    return p.run("launch.commit", "{}");
}

}  // namespace

TEST_CASE(
    "under a pitch-keeping rate a capture runs over launched audio, take FX and cuts, and renders "
    "as heard" *
    doctest::description("rt")) {
    // tr_2's arrangement: the 5 s ramp moved to bar 4 (song 288000 to
    // 528000). tr_2 leaves it for cl_2 on bar 2, takes cl_3 (take FX) on bar
    // 3 and again on bar 4, returns into the ramp on bar 5 and leaves it for
    // cl_2 on bar 6; tr_1 launches its MIDI clip on bar 7. Before the
    // revision the first audio launch ended the capture at its switch.
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO((options.anticipative ? "anticipative" : "in-callback"));
        Project p;
        twoTracks(p);
        chainedClip(p);
        p.run("item.move", R"({"item": "it_2", "position": 12})");
        json::Value done = captureAndRender(p, options, true,
                                            {{"launch.clip", R"({"clip": "cl_2"})"},
                                             {"launch.clip", R"({"clip": "cl_3"})"},
                                             {"launch.clip", R"({"clip": "cl_3"})"},
                                             {"launch.arrangement", R"({"track": "tr_2"})"},
                                             {"launch.clip", R"({"clip": "cl_2"})"},
                                             {"launch.clip", R"({"clip": "cl_1"})"}});
        // Committed, with the limit said once, for tr_2 alone (tr_1 holds no
        // audio).
        const auto warned = codes(done);
        CHECK(std::count(warned.begin(), warned.end(), "launch.commit.stretched") == 1);
        REQUIRE(done.find("stretched"));
        CHECK(json::writeCompact(*done.find("stretched")) == R"(["tr_2"])");
        CHECK(done["tracks"].size() == 2);
        CHECK(done["items"].size() > 0);
    }
}

TEST_CASE("under a pitch-keeping rate a switch that cuts arrangement audio warns at the commit" *
          doctest::description("rt")) {
    // A MIDI clip launched on tr_2 over its audio item (from beat 4) and a
    // return to it: nothing launched is audio, but the commit cuts the item
    // where the converter read on live.
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO((options.anticipative ? "anticipative" : "in-callback"));
        Project p;
        twoTracks(p);
        p.run("item.move", R"({"item": "it_2", "position": 4})");
        p.run("scene.add", "{}");  // sc_3
        REQUIRE(p.run("clip.add", R"({"track": "tr_2", "scene": "sc_3", )"
                                  R"("notation": "voice v; 1: C4:w"})")["clip"]
                    .asString() == "cl_3");
        json::Value done = captureAndRender(p, options, true,
                                            {{"launch.clip", R"({"clip": "cl_3"})"},
                                             {"launch.arrangement", R"({"track": "tr_2"})"}});
        CHECK(has(codes(done), "launch.commit.stretched"));
        REQUIRE(done.find("stretched"));
        CHECK(json::writeCompact(*done.find("stretched")) == R"(["tr_2"])");
    }
}

TEST_CASE("a commit with nothing stretched does not warn launch.commit.stretched" *
          doctest::description("rt")) {
    // Keeping the pitch with only tr_1's MIDI launched (its arrangement is
    // MIDI), and an audio launch at 0.75 with the pitch moving (the tape
    // reading, which the items share): exact commits, no warning.
    for (const bool pitch : {true, false}) {
        INFO("pitch kept " << pitch);
        Project p;
        twoTracks(p);
        json::Value done =
            captureAndRender(p, kInCallback, pitch,
                             pitch ? std::vector<Press>{{"launch.clip", R"({"clip": "cl_1"})"}}
                                   : std::vector<Press>{{"launch.clip", R"({"clip": "cl_2"})"},
                                                        {"launch.clip", R"({"clip": "cl_1"})"}});
        CHECK_FALSE(has(codes(done), "launch.commit.stretched"));
        CHECK_FALSE(done.find("stretched"));
        CHECK(done["items"].size() > 0);
    }
}

TEST_CASE("a performance given to launch.commit warns by the project's playrate") {
    // Not from a capture: judged by the playrate it will play under. cl_2
    // (audio) for a bar from bar 2.
    for (const bool pitch : {true, false}) {
        INFO("pitch kept " << pitch);
        Project p;
        twoTracks(p);
        json::Value set = j(R"({"rate": 0.75})");
        set["preserve_pitch"] = pitch;
        p.runArgs("transport.playrate.set", set);
        json::Value args = json::Value::object();
        args["performance"] = j(R"({"sample_rate": 48000, "start": 0, "frames": 288000,
            "launches": [{"frame": 96000, "track": "tr_2", "action": "clip", "clip": "cl_2",
                          "anchor": 96000, "anchor_beat": 4},
                         {"frame": 192000, "track": "tr_2", "action": "arrangement",
                          "anchor": 192000, "anchor_beat": 8}]})");
        json::Value done = p.runArgs("launch.commit", args);
        CHECK(has(codes(done), "launch.commit.stretched") == pitch);
        CHECK(bool(done.find("stretched")) == pitch);
    }
}

TEST_CASE("notes that are played faster or higher are laid as they are, without a warning") {
    for (const char* set : {R"("playrate": 2)", R"("pitch": 5)"}) {
        CAPTURE(set);
        Project p;
        twoTracks(p);
        p.run("take.set", R"({"take": ")" + takeOf(p, "cl_1") + "\", " + set + "}");
        const json::Value done = p.run("launch.commit", R"({"performance":
            {"sample_rate": 48000, "start": 0, "frames": 288000, "launches": [
                {"frame": 96000, "track": "tr_1", "action": "clip", "clip": "cl_1",
                 "anchor": 96000, "anchor_beat": 4}]}})");
        CHECK(done.find("items")->size() > 0);
        CHECK_FALSE(has(codes(done), "launch.commit.stretched"));
        CHECK_FALSE(done.find("stretched"));
    }
}
