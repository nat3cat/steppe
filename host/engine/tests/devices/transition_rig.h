// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A track that plays a level through a device whose transport moves (test_device_transitions.cpp,
// test_armed_transitions.cpp).
#pragma once

#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/base/sha256.h>
#include <supple/engine/offline.h>
#include <supple/engine/realtime.h>
#include <supple/test/result.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <semaphore>
#include <thread>
#include <tuple>
#include <vector>

#include "engine_fixture.h"
#include "engine_test_access.h"
#include "realtime/device_smoothing.h"
#include "realtime/realtime_common.h"

namespace {

namespace fs = std::filesystem;

inline EngineOptions smoothing(EngineOptions options, bool on) {
    options.smoothTransport = on;
    return options;
}

constexpr std::uint32_t kBlock = 64;       // shorter than the ramp (about 144 frames)
constexpr std::int64_t kBeat = 24000;      // 120 bpm at 48 kHz
constexpr std::int64_t kFile = 4 * 48000;  // frames of the DC file
constexpr std::int64_t kFlip = 2 * 48000;  // where its sign flips, if it does
constexpr std::int64_t kCapture = 2 * kFile;
constexpr float kLevel = 0.5f;                 // the file's DC
constexpr float kMic[2] = {0.125f, -0.0625f};  // the device inputs, monitored
// A ramp's largest step, as a fraction of the level it moves: a 3 ms raised
// cosine's is about 0.011; a cut's is 1.
constexpr double kSmoothStep = 0.05;
constexpr std::int64_t kRampMost = 480;  // 10 ms: "about 3 ms", with room

// A stereo file of kFile frames: +kLevel before `flip`, -kLevel from it.
inline fs::path dcFile(const fs::path& dir, std::int64_t flip) {
    audio::AudioData data;
    data.sampleRate = 48000;
    data.channels.assign(2, std::vector<float>(kFile, kLevel));
    for (auto& channel : data.channels)
        std::fill(channel.begin() + std::min(flip, kFile), channel.end(), -kLevel);
    const fs::path path = dir / ("dc-" + std::to_string(flip) + ".wav");
    REQUIRE(audio::writeWav(path, data));
    return path;
}

struct Layout {
    bool monitor = false;   // a track monitoring device inputs 1/2, armed, to outputs 1/2
    bool separate = false;  // playback through a second master on outputs 3/4
    bool own = false;       // the item is on the monitoring track itself
    bool empty = false;     // no item
    std::int64_t at = 0;    // the item's first frame
    // By 512 frames. Beside: in a buss that the track feeds too, for which its own way out waits.
    enum class Late : std::uint8_t { None, Track, Master, Beside } late = Late::None;
};

// A track playing `file` from `layout.at` to its end, at unity.
inline model::Session dcSession(const fs::path& file, Layout layout = {}) {
    model::EditTxn t(model::Session::create(model::Project::linear()), 1);
    Id master = kMaster;
    if (layout.separate) {
        model::Track stems;
        stems.type = model::StripType::Master;
        stems.name = "Stems";
        stems.hwOutput = std::vector<int>{3, 4};
        master = t.create(stems);
        auto project = t.project();
        project.masters.push_back(master);
        t.setProject(project);
    }
    const auto add = [&](const char* name, Id parent) {
        model::Track tr;
        tr.name = name;
        tr.parent = parent;
        const Id id = t.create(tr);
        t.modify<model::Track>(parent, [&](model::Track& m) { m.children.push_back(id); });
        return id;
    };
    const Id play = add("Play", master);
    const Id mic = layout.monitor ? add("Mic", kMaster) : play;
    if (!layout.empty) {
        model::Take take;
        take.source = t.create(model::MediaSource{file.string(), "", "wav", 48000, 2, kFile});
        const Id tk = t.create(take);
        model::Item item;
        item.track = layout.own ? mic : play;
        item.position = double(layout.at) / double(kBeat);
        item.length = double(kFile - layout.at) / double(kBeat);
        item.takes = {tk};
        item.activeTake = tk;
        t.create(item);
    }
    if (layout.monitor) {
        model::Route r;
        r.from.hwChannels = std::vector<int>{1, 2};
        r.to.track = mic;
        const Id in = t.create(r);
        t.modify<model::Track>(mic, [&](model::Track& x) {
            x.record.input = in;
            x.record.monitor = model::Monitor::On;
            x.record.armed = true;
        });
    }
    if (layout.late != Layout::Late::None) {
        // Mode 49: a delay that says how long it is.
        const std::vector<std::uint8_t> state{49, 512 % 256, 512 / 256, 0};
        model::FxInstance fx;
        fx.plugin.id = "com.suppleaudio.test.edge";
        fx.state = "sha256:" + sha256Hex(state);
        t.putBlob(*fx.state, std::make_shared<const model::Blob>(model::Blob{state}));
        const Id made = t.create(fx);
        Id on = layout.late == Layout::Late::Master ? master : layout.own ? mic : play;
        if (layout.late == Layout::Late::Beside) {
            model::Route send;
            send.from.track = on;
            on = add("Late", master);
            t.modify<model::Track>(on, [](model::Track& x) { x.type = model::StripType::Buss; });
            send.to.track = on;
            t.create(send);
        }
        t.modify<model::Track>(on, [&](model::Track& x) { x.chain.push_back(made); });
    }
    return t.commit().value();
}

// An engine on a manual device with four outputs and kMic on its inputs.
// run() keeps the anticipative engine ahead while it plays, as a device's
// clock would, and waits on the renderer's state alone.
struct Rig {
    InstancePool pool = makePool();
    MediaCache media;
    DummyBackend backend;
    Engine engine;
    bool anticipative, playing = false;
    using Step = EngineTestAccess::PassStep;
    std::atomic<std::uint64_t> passes{0};  // that the renderer has begun
    std::atomic<std::optional<Step>> holdsAt{};
    std::binary_semaphore held{0}, goOn{0};

    using Mic = float (*)(std::int64_t frame, std::uint32_t channel);
    Rig(
        const EngineOptions& options, const model::Session& session,
        Mic mic = [](std::int64_t, std::uint32_t c) { return kMic[c]; })
        : backend({.mode = DummyBackend::Mode::Manual,
                   .captureFrames = kCapture,
                   .input =
                       [mic](float* const* in, std::uint32_t channels, std::uint32_t n,
                             std::int64_t from) {
                           for (std::uint32_t c = 0; c < channels && c < 2; ++c)
                               for (std::uint32_t i = 0; i < n; ++i) in[c][i] = mic(from + i, c);
                       }}),
          engine(pool, media, options),
          anticipative(options.anticipative) {
        EngineTestAccess::whileItMoves(
            engine, [](void* self, Step at) { static_cast<Rig*>(self)->step(at); }, nullptr, this);
        REQUIRE(engine.start(
            backend, {.sampleRate = 48000, .blockSize = kBlock, .inputs = 2, .outputs = 4}));
        REQUIRE(engine.load(session));
    }
    ~Rig() { engine.stop(); }
    Rig(const Rig&) = delete;
    Rig& operator=(const Rig&) = delete;

    std::int64_t frame() const { return backend.cycles() * kBlock; }
    void run(std::int64_t frames) {
        const std::int64_t cycles = (frames + kBlock - 1) / kBlock;
        if (anticipative && playing)
            runAheadOnState(engine, backend, cycles, kBlock);
        else
            backend.run(cycles);
    }
    void step(Step at) {
        if (at == Step::Begins) passes.fetch_add(1);
        if (holdsAt.load() != at) return;
        holdsAt = std::nullopt;
        held.release();
        goOn.acquire();
    }
    // The renderer goes on until it is there, and waits.
    void holdAt(Step at, bool waits = true) {
        holdsAt = at;
        if (waits) goOn.release();
        EngineTestAccess::wakeRenderer(engine);
        held.acquire();
    }
    // The renderer takes the plan that `edit` makes before it knows of the jump, and hands it over
    // where it has not placed that yet.
    template <class Edit, class Jump>
    void meet(Edit&& edit, Jump&& jump) {
        holdAt(Step::Begins, false);
        edit();
        holdAt(Step::Picked);
        jump();
        backend.run(1);
        holdAt(Step::Placing);
        backend.run(1);
        goOn.release();
    }
    // Until the renderer has taken all it was given, and done all it can for it.
    void rendererRests() {
        if (!anticipative) return;
        if (playing) engine_fixture::settle(engine);
        for (const auto from = passes.load(); passes.load() < from + 2; std::this_thread::yield())
            EngineTestAccess::wakeRenderer(engine);
    }
    // The same frames whenever its thread runs.
    void runInStep(std::int64_t frames) {
        for (; frames > 0; frames -= kBlock) {
            rendererRests();
            if (playing)
                run(kBlock);
            else
                backend.run(1);
        }
    }
    void play() {
        engine.play();
        playing = true;
    }
    void pause() {
        engine.pause();
        playing = false;
    }
    // Output channel `c` (0-based) as heard so far.
    std::vector<float> out(std::size_t c) const {
        const auto& all = backend.capture().channels[c];
        return {all.begin(), all.begin() + std::min<std::int64_t>(frame(), all.size())};
    }
};

// The largest |x[i] - x[i - 1]| for i in [from, x.size()).
inline double largestStep(const std::vector<float>& x, std::int64_t from) {
    double worst = 0;
    for (std::size_t i = std::max<std::int64_t>(from, 1); i < x.size(); ++i)
        worst = std::max(worst, std::fabs(double(x[i]) - double(x[i - 1])));
    return worst;
}
// Frames from `from` strictly between `low` and `high` (a ramp's).
inline std::int64_t between(const std::vector<float>& x, std::int64_t from, double low,
                            double high) {
    return std::count_if(x.begin() + from, x.end(), [&](float v) {
        const double a = std::min(low, high), b = std::max(low, high);
        return double(v) > a && double(v) < b;
    });
}
// The largest |x[i]| from `from`.
inline double peak(const std::vector<float>& x, std::int64_t from) {
    double worst = 0;
    for (std::size_t i = from; i < x.size(); ++i) worst = std::max(worst, std::fabs(double(x[i])));
    return worst;
}

// The executors and where playback is heard: the anticipative engine split
// (an armed, monitored input live in the callback) plays the rendered track
// on its own pair, so the ramp there is the rendered part's.
struct Variant {
    const char* name;
    EngineOptions options;
    Layout layout;
    std::size_t channel;  // playback's left output
};
const std::array<Variant, 3> kVariants = {{
    {"in the callback", kInCallback, {}, 0},
    {"rendered ahead", EngineOptions{.workers = 0}, {}, 0},
    {"split, playback on 3/4", EngineOptions{.workers = 0}, {.monitor = true, .separate = true}, 2},
}};
const std::array<Variant, 2> kAhead = {kVariants[1], kVariants[2]};

// A cut, as smoothTransport = false plays it: the scenario does jump.
inline void checkCut(const std::vector<float>& x, std::int64_t mark, double level) {
    CHECK(largestStep(x, mark) >= 0.9 * level);
}

}  // namespace
