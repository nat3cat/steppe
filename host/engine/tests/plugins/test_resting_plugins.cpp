// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A plug-in that may rest in silence (FxInstance::autoBypassOnSilence) and says that it can is not
// called, and that is all: what is heard is what it would have played.
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/test/result.h>

#include <array>
#include <cmath>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "engine_fixture.h"
#include "realtime/realtime_support.h"

namespace {
constexpr std::size_t kFrames = 48000;

// A short sound on a strip of four channels at 0 s and at 0.5 s, silence between, and `fx` on it,
// whose word for rest is the fixture's `mode`.
struct Sparse {
    engine_fixture::ProcessTempDir folder{"supple-resting-", true};
    model::Session s;
    Id fx;
    Sparse(std::array<std::uint8_t, 4> mode, const std::function<void(model::FxInstance&)>& set) {
        audio::AudioData sound;
        sound.sampleRate = 48000;
        sound.channels.assign(2, std::vector<float>(kFrames));
        for (const std::size_t from : {0u, 24000u})
            for (std::size_t i = 0; i < 1000; ++i) {
                sound.channels[0][from + i] = float(.4 * std::sin(.1 * double(i)));
                sound.channels[1][from + i] = float(.3 * std::cos(.13 * double(i)));
            }
        std::filesystem::create_directories(folder.path / "media");
        REQUIRE(audio::writeWav(folder.path / "media" / "sparse.wav", sound));
        model::EditTxn t(model::Session::create(model::Project::linear()), 1);
        const Id track = engine_fixture::addChannel(t);
        t.modify<model::Track>(track, [](model::Track& x) { x.channels = 4; });
        model::Take take;
        take.source =
            t.create(model::MediaSource{"sparse.wav", "", "wav", 48000, 2, std::int64_t{kFrames}});
        model::Item item;
        item.track = track;
        item.length = 2;
        item.activeTake = t.create(take);
        item.takes = {*item.activeTake};
        t.create(item);
        model::FxInstance effect;
        effect.plugin.id = "com.suppleaudio.test.edge";
        effect.state = "sha256:resting";
        t.putBlob(*effect.state,
                  std::make_shared<const model::Blob>(model::Blob{{mode.begin(), mode.end()}}));
        set(effect);
        fx = engine_fixture::addFx(t, track, effect);
        s = requireValue(t.commit());
    }
    // The song at half its tempo from here on.
    void slower(double seconds) {
        model::EditTxn t(s, s.version + 1);
        t.create(model::TempoPointObj{seconds * 2, 60, false});
        s = requireValue(t.commit());
    }
    model::Session resting(bool rests) const {
        model::EditTxn t(s, s.version + 1);
        t.modify<model::FxInstance>(fx, [&](auto& x) { x.autoBypassOnSilence = rests; });
        return requireValue(t.commit());
    }
};

struct Heard {
    std::vector<std::vector<float>> channels;
    std::size_t calls = 0;  // of the plug-in: it puts out one event in each
};
Heard heard(const Sparse& song, bool rests, const EngineOptions& options) {
    auto [pool, media, backend, engine] = ManualRig(
        options, {.sampleRate = 48000, .blockSize = 128}, {.captureFrames = std::int64_t{kFrames}});
    Heard out;
    REQUIRE(engine.load(song.resting(rests), song.folder.path));
    engine.play();
    for (int part = 0; part < 10; ++part) {
        runFrames(engine, backend, options, kFrames / 10, 128);
        for (const auto& e : engine.takePluginOutputs().events)
            out.calls += e.event.kind == host::OutputEvent::Kind::ParamValue;
    }
    CHECK(engine.processErrors() == 0);
    engine.stop();
    out.channels = backend.capture().channels;
    return out;
}
}  // namespace

TEST_CASE("a plug-in that rests in silence is not called, and nothing it plays is missing" *
          doctest::description("rt")) {
    struct Case {
        const char* what;
        std::function<void(model::FxInstance&)> set;
    };
    const Case cases[] = {
        {"as it is", [](model::FxInstance&) {}},
        {"half wet", [](model::FxInstance& x) { x.wet = 40; }},
        {"oversampled", [](model::FxInstance& x) { x.oversampling = 4; }},
        {"oversampled, half wet",
         [](model::FxInstance& x) {
             x.oversampling = 4;
             x.wet = 40;
         }},
        // What comes in stays on its channels; the plug-in's silence is on others.
        {"onto the other pair",
         [](model::FxInstance& x) {
             x.pins.in = {1, 2};
             x.pins.out = {3, 4};
         }},
        {"from the other pair, over what is on this one",
         [](model::FxInstance& x) {
             x.pins.in = {3, 4};
             x.pins.out = {1, 2};
         }},
    };
    struct Word {
        const char* what;
        std::array<std::uint8_t, 4> mode;
        double within;
    };
    // At once, until it is quiet, and until its tail of 700 frames is over (an echo comes then).
    for (const Word& word : {Word{"sleep", {11, 0, 0, 0}, 0}, Word{"until quiet", {21}, 1e-4},
                             Word{"tail", {22, 700 & 0xff, 700 >> 8, 0}, 0}})
        for (const Case& x : cases)
            for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 1}}) {
                CAPTURE(std::string(word.what));
                CAPTURE(std::string(x.what));
                CAPTURE(options.anticipative);
                const Sparse song(word.mode, x.set);
                const Heard always = heard(song, false, options),
                            rests = heard(song, true, options);
                CHECK(rests.calls > 0);
                CHECK(rests.calls < always.calls / 3);
                for (const std::size_t side : {0u, 1u})
                    CHECK(maxDiff(rests.channels[side], 0, always.channels[side], kFrames) <=
                          word.within);
            }
}

TEST_CASE("a plug-in that rests hears that the song starts, and its tempo" *
          doctest::description("rt")) {
    // At 0.25 s, in the middle of the silence, nothing else happens.
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 1}}) {
        CAPTURE(options.anticipative);
        Sparse song({11, 0, 0, 0}, [](model::FxInstance&) {});
        const auto even = heard(song, true, options).calls;
        song.slower(.25);
        CHECK(heard(song, true, options).calls > even);
    }
    Sparse song({11, 0, 0, 0}, [](model::FxInstance&) {});
    auto [pool, media, backend, engine] =
        ManualRig(kInCallback, {.sampleRate = 48000, .blockSize = 128}, {.captureFrames = 1});
    REQUIRE(engine.load(song.resting(true), song.folder.path));
    const auto calls = [&](int blocks) {
        std::size_t n = 0;
        runFrames(engine, backend, kInCallback, blocks * 128, 128);
        for (const auto& e : engine.takePluginOutputs().events)
            n += e.event.kind == host::OutputEvent::Kind::ParamValue;
        return n;
    };
    engine.seek(.1);
    calls(20);
    CHECK(calls(20) == 0);
    engine.play();
    CHECK(calls(20) > 0);
    engine.stop();
}
