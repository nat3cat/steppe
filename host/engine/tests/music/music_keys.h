// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A studio with the Script Player, a glass voice and a sampled kit, for the tests of instruments
// made from scores.
#pragma once
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/base/files.h>
#include <supple/base/sha256.h>
#include <supple/test/result.h>
#include <algorithm>
#include <cmath>
#include "music/music_jobs.h"

namespace music_keys {
using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
using Value = json::Value;
namespace fs = std::filesystem;

inline const fs::path kPlayer = fs::path(STOCK_CLAP_DIR) / "Script Player.clap";

inline const std::string kKeys = R"lua(
local ring=knob("Ring",.25,.05,.8)
local glass=instrument("Glass", (sine(pitch) + sine(pitch*2.71)*decay(.035)*.29)
                              *adsr(.002,.04,.6,.15)*decay(ring))
local hiss=instrument("Hiss",highpass(noise(),4000)*decay(.025))
play(glass,0,"C4",.5)
play(glass,.25,"G4",.5)
play(glass,1,"D5",.5)
emit(hiss,0,.25,.04)
)lua";

struct Keys {
    ProcessTempDir dir;
    DummyBackend backend{{.mode = DummyBackend::Mode::Manual, .captureFrames = 54016}};
    EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    explicit Keys(bool usePlayer = true, const std::string& prefix = "supple-music-instrument-",
                  AppOptions opts = {})
        : dir(prefix) {
        opts.workdir = dir.path;
        opts.pluginPath = {usePlayer ? kPlayer : fs::path(FIXTURE_CLAP_PATH)};
        app = createApp(opts, model::Project::linear());
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
    }
    Result<Value> call(const std::string& name, Value args = Value::object()) {
        return bus->execute({name, std::move(args), {cmd::Origin::Type::Test, "music", {}}});
    }
    Value run(const std::string& name, Value args = Value::object()) {
        return requireValue(call(name, std::move(args)));
    }
    std::vector<std::vector<float>> mix(const std::string& name) {
        auto path =
            run("render.mix", Value::object({{"name", name}, {"end_beat", 2}}))["path"].asString();
        return requireValue(audio::readAudio(path)).channels;
    }
    Value keys(const char* target = "track") {
        return Value::object({{"source", kKeys},
                              {"target", target},
                              {"length", 2},
                              {"instrument", "Glass"},
                              {"copy_notes", std::string_view(target) == "track"}});
    }
};

// Three distinct pitches and levels in one recording. Each pad starts 20 to 30 ms
// into its slice, so its .2 s hit never crosses into the next.
inline const std::string kSlices =
    "emit(sine(220),0,.5,.2) emit(sine(660),.5,.5,.5) emit(sine(1100),1,.5,.35)";

// C2, D2 and E2 are pads. Every tap is 50 ms long. No other key has a slice, in
// particular the A4 that stands in for a key elsewhere.
inline const std::string kKit = R"lua(
local starts = {C2=.02, [38]=.28, E2=.53}
local trim = {C2=1, [38]=.8, E2=.5}
local kit = instrument("Kit", sample(by_key(starts)+t)*by_key(trim)*velocity*oneshot(.2))
play(kit, .25, "C2", .1, {gain=.6, pan=0, velocity=.7, send=0})
play(kit, .75, 38, .1, {gain=.15, velocity=.7})
play(kit, 1.25, "E2", .1, {gain=.6, velocity=.7})
)lua";

inline constexpr size_t kHit = 9600, kTaper = 96;  // .2 s and 2 ms at 48 kHz

// A muted channel holding the recording. Returns its item.
inline std::string recordSlices(Keys& k) {
    auto made = k.run("music.write",
                      Value::object({{"source", kSlices}, {"length", 2}, {"new_track", true}}));
    k.run("track.set", Value::object({{"track", made["track"]}, {"mute", true}}));
    return made["item"].asString();
}

inline double loudest(const std::vector<float>& sound, size_t from, size_t to) {
    REQUIRE(to <= sound.size());
    double peak = 0;
    for (auto i = from; i < to; ++i) peak = std::max(peak, std::abs(static_cast<double>(sound[i])));
    return peak;
}

// One full hit of the recording from `start`, then nothing up to `until`.
// The body runs well past the key-up at 2400 frames and stops at the taper.
inline void checkHit(const std::vector<std::vector<float>>& mix, size_t at, size_t until,
                     const std::vector<float>& recording, size_t start, double gain) {
    CAPTURE(at);
    CAPTURE(start);
    REQUIRE(mix.size() == 2);
    REQUIRE(start + kHit <= recording.size());
    REQUIRE(loudest(recording, start, start + kHit) * gain > .01);
    const size_t body = kHit - kTaper - 2;
    for (const auto& channel : mix) {
        REQUIRE(until <= channel.size());
        double error = 0;
        for (size_t i = 0; i < body; ++i)
            error = std::max(error, std::abs(static_cast<double>(channel[at + i]) -
                                             static_cast<double>(recording[start + i]) * gain));
        CHECK(error < 1e-4);
        CHECK(loudest(channel, at + kHit + 2, until) < 1e-6);
    }
}

// The largest difference on either side between `a` from frame `at` and `b` from 0.
inline double furthest(const std::vector<std::vector<float>>& a, size_t at,
                       const std::vector<std::vector<float>>& b, size_t frames) {
    REQUIRE(a.size() == 2);
    REQUIRE(b.size() == 2);
    double error = 0;
    for (size_t c = 0; c < 2; ++c) {
        REQUIRE(at + frames <= a[c].size());
        REQUIRE(frames <= b[c].size());
        for (size_t i = 0; i < frames; ++i)
            error = std::max(
                error, std::abs(static_cast<double>(a[c][at + i]) - static_cast<double>(b[c][i])));
    }
    return error;
}

// Revising an installed voice at its own effect ID.
inline Value replaceText(const std::string& before, const std::string& after) {
    return Value::object({{"old", before}, {"new", after}});
}

inline Value readVoice(Keys& k, const Value& fx) {
    return k.run("music.check", Value::object({{"fx", fx}, {"include_source", true}}));
}

inline Value revision(Keys& k, const Value& fx, json::Array edits) {
    return Value::object({{"target", "fx"},
                          {"fx", fx},
                          {"fx_hash", readVoice(k, fx)["fx_hash"]},
                          {"patch", std::move(edits)}});
}

inline Value currentSettings(Keys& k, const Value& fx) {
    return k.run("fx.patch.get", Value::object({{"fx", fx}}))["patch"];
}

inline model::FxInstance storedFx(const Keys& k, const Value& fx) {
    const auto* found = k.app->head().fx.find(*model::Id::parse(fx.asString()));
    REQUIRE(found);
    return *found;
}
}  // namespace music_keys
