// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Recording that is switched on and off while the song plays.
#include <doctest/doctest.h>
#include <supple/base/sleep.h>
#include <supple/engine/app.h>
#include <supple/test/result.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

#include "app_rig.h"
#include "supple/audio/audio_file.h"

using namespace supple;
using namespace supple::engine;
using namespace app_test;

namespace {
constexpr int kBlock = 240;
constexpr std::int64_t kSecond = 48000;  // two beats

// tr_1 plays a tone, tr_2 is armed with an input that counts frames.
struct Hand : AppRig {
    DummyBackend backend{{.mode = DummyBackend::Mode::Manual,
                          .captureFrames = 20 * kSecond,
                          .input = [](float* const* in, std::uint32_t channels, std::uint32_t n,
                                      std::int64_t frame) {
                              for (std::uint32_t c = 0; c < channels; ++c)
                                  for (std::uint32_t i = 0; i < n; ++i)
                                      in[c][i] = static_cast<float>(frame + i) / float(1 << 24);
                          }}};
    bool ahead = false;
    ~Hand() { app->stopEngine(); }  // before its backend goes

    void start(const EngineOptions& options) {
        ahead = options.anticipative;
        audio::AudioData tone;
        tone.sampleRate = 48000;
        tone.channels.assign(1, std::vector<float>(std::size_t(8 * kSecond)));
        for (std::size_t i = 0; i < tone.frames(); ++i)
            tone.channels[0][i] = float(0.5 * std::sin(double(i) * 0.03));
        const auto file = app->mediaDir() / "tone.wav";
        std::filesystem::create_directories(file.parent_path());
        REQUIRE(audio::writeWav(file, tone));
        run("track.add", R"({"name": "Band"})");
        auto item = j(R"({"track": "tr_1", "position": 0})");
        item["audio_file"] = file.string();
        run("item.add", item);
        run("track.add", R"({"name": "Voice"})");
        run("track.set", R"({"track": "tr_2", "armed": true, "record_input": [1],
                             "monitor": "off", "volume_db": -150})");
        REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = kBlock, .inputs = 1},
                                 options));
    }
    // Up to `frame` of the device.
    void to(std::int64_t frame) {
        for (auto left = frame / kBlock - backend.cycles(); left > 0;) {
            if (ahead) REQUIRE(app->engine()->awaitRendered(4096));
            const auto count = std::min<std::int64_t>(left, 4096 / kBlock);
            backend.run(count);
            left -= count;
        }
    }
    bool is(const json::Value& state, const char* what) const { return state.find(what)->asBool(); }
    std::vector<float> heard() const { return backend.capture().channels[0]; }
};
const EngineOptions kExecutors[] = {
    {.anticipative = false, .workers = 0}, {.workers = 0}, {.workers = 2}};
}  // namespace

TEST_CASE("recording goes on and off while the song plays, which nobody hears" *
          doctest::description("rt")) {
    for (const auto& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        std::vector<float> song;
        for (const bool record : {false, true}) {
            Hand f;
            f.start(options);
            f.run("transport.metronome", R"({"count_in_bars": 1})");
            f.run("transport.seek", R"({"seconds": 0.5})");
            f.run("transport.play");
            f.to(kSecond);
            if (record) {
                const auto in = f.run("transport.record");
                CHECK(f.is(in, "playing"));
                CHECK(f.is(in, "recording"));
                CHECK_FALSE(f.is(in, "counting_in"));
            }
            f.to(2 * kSecond);
            if (record) {
                const auto out = f.run("transport.record.stop");
                CHECK(f.is(out, "playing"));
                CHECK_FALSE(f.is(out, "recording"));
                REQUIRE(out.find("recorded")->size() == 1);
            }
            f.to(2 * kSecond + kSecond / 2);
            if (record) f.run("transport.record");
            f.to(3 * kSecond);
            if (record) {
                REQUIRE(f.run("transport.record.stop").find("recorded")->size() == 1);
                CHECK(f.refusal("transport.record.stop", "{}").code == "record.stopped");
            }
            f.to(4 * kSecond);
            // Back to where playing began, not to where the recording did.
            CHECK(f.run("transport.stop").find("seconds")->asDouble() == 0.5);
            CHECK(f.app->engine()->processErrors() == 0);
            f.app->stopEngine();
            if (!record) {
                song = f.heard();
                continue;
            }
            const auto out = f.heard();
            CHECK((out == song));  // too long to print
            // Two takes, each where it was sung: the device was half a second behind the song.
            const auto& s = f.app->head();
            std::vector<const model::Item*> items;
            for (const auto& e : s.items)
                if (e.value->track == model::Id{model::Kind::Track, 2})
                    items.push_back(e.value.get());
            REQUIRE(items.size() == 2);
            CHECK(model::itemSpan(s, *items[0]).startSec == 1.5);
            CHECK(model::itemSpan(s, *items[0]).endSec == 2.5);
            CHECK(model::itemSpan(s, *items[1]).startSec == 3);
            CHECK(model::itemSpan(s, *items[1]).endSec == 3.5);
        }
    }
}

TEST_CASE("a count-in belongs to its recording: ended meanwhile, nothing plays") {
    for (const auto& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        Hand f;
        f.start(options);
        f.run("transport.metronome", R"({"count_in_bars": 1})");
        const auto before = f.app->head().version;
        f.run("transport.record");
        f.to(kSecond);
        const auto counting = f.run("transport.get");
        CHECK(f.is(counting, "counting_in"));
        CHECK(f.is(counting, "playing"));
        const auto out = f.run("transport.record.stop");
        CHECK_FALSE(f.is(out, "playing"));
        CHECK_FALSE(f.is(out, "recording"));
        CHECK(out.find("recorded")->size() == 0);
        CHECK(f.app->head().version == before);
        // The one before playback goes on, since the song was asked for.
        f.run("transport.metronome", R"({"count_in_playback": true})");
        f.run("transport.play");
        f.to(2 * kSecond);
        f.run("transport.record");
        f.to(2 * kSecond + kSecond / 2);
        CHECK_FALSE(f.is(f.run("transport.record.stop"), "recording"));
        CHECK(f.is(f.run("transport.get"), "counting_in"));
        f.to(3 * kSecond + kSecond / 2);
        const auto now = f.run("transport.get");
        CHECK(f.is(now, "playing"));
        CHECK_FALSE(f.is(now, "counting_in"));
        f.run("transport.stop");
    }
}

TEST_CASE("a master recorded by hand has none of its own items in the take" *
          doctest::description("rt")) {
    for (const auto& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        std::vector<float> takes[2], songs[2];
        for (const bool item : {false, true}) {
            Hand f;
            f.start(options);
            f.run("track.set", R"({"track": "tr_2", "armed": false})");
            f.run("track.set", R"({"track": "tr_0", "armed": true})");
            if (item) {
                audio::AudioData constant;
                constant.sampleRate = 48000;
                constant.channels.assign(1, std::vector<float>(std::size_t(4 * kSecond), 0.25f));
                const auto file = f.app->mediaDir() / "constant.wav";
                REQUIRE(audio::writeWav(file, constant));
                auto add = j(R"({"track": "tr_0", "position": 0})");
                add["audio_file"] = file.string();
                f.run("item.add", add);
                while (f.app->preparingAudio()) {
                    f.app->tick();
                    supple::sleepFor(std::chrono::milliseconds(1));
                }
            }
            f.run("transport.play");
            f.to(kSecond);
            f.run("transport.record");
            f.to(2 * kSecond);
            const auto out = f.run("transport.record.stop");
            REQUIRE(out.find("recorded")->size() == 1);
            const auto file =
                f.app->projectDir() / out.find("recorded")->at(0).find("file")->asString();
            takes[item] = requireValue(audio::readAudio(file)).channels[0];
            songs[item] = f.heard();
        }
        const auto last = std::size_t(kSecond - 1);  // before the recording
        REQUIRE(songs[1].at(last) - songs[0].at(last) == doctest::Approx(0.25));
        REQUIRE(takes[0].size() >= std::size_t(kSecond / 2));
        CHECK((takes[0] == takes[1]));  // too long to print
    }
}
