// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Device-level transport transitions (EngineOptions::smoothTransport): when
// playback stops, pauses, seeks, or starves and resumes, what the device hears
// of the played program moves over a short raised cosine (about 3 ms) instead
// of jumping. A fresh onset in the program and an ordinary loop wrap are
// heard as they are. In an output channel that carries live (monitored) input
// as well, the playback ramps and the input is never touched. The audition is
// added after the ramp, so it is never attenuated.
//
// The program here is DC: a level that holds while playback runs, so every
// step in the output is a transition's, and what a ramp is made of (the
// samples it fades) cannot change what these checks see.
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

EngineOptions smoothing(EngineOptions options, bool on) {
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
fs::path dcFile(const fs::path& dir, std::int64_t flip) {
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
model::Session dcSession(const fs::path& file, Layout layout = {}) {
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
double largestStep(const std::vector<float>& x, std::int64_t from) {
    double worst = 0;
    for (std::size_t i = std::max<std::int64_t>(from, 1); i < x.size(); ++i)
        worst = std::max(worst, std::fabs(double(x[i]) - double(x[i - 1])));
    return worst;
}
// Frames from `from` strictly between `low` and `high` (a ramp's).
std::int64_t between(const std::vector<float>& x, std::int64_t from, double low, double high) {
    return std::count_if(x.begin() + from, x.end(), [&](float v) {
        const double a = std::min(low, high), b = std::max(low, high);
        return double(v) > a && double(v) < b;
    });
}
// The largest |x[i]| from `from`.
double peak(const std::vector<float>& x, std::int64_t from) {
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
void checkCut(const std::vector<float>& x, std::int64_t mark, double level) {
    CHECK(largestStep(x, mark) >= 0.9 * level);
}

}  // namespace

TEST_CASE("a monitor route removed at a cut leaves no held input on the new output" *
          doctest::description("rt")) {
    supple::engine::detail::DeviceSmoother smoother;
    smoother.reset(true, kBlock);
    std::array<float, kBlock> signal{};
    float* out[] = {signal.data()};
    signal.fill(.75f);
    smoother.apply(out, 1, 0, kBlock, kBlock, 1, 0, 48000);
    smoother.cut();
    for (int block = 0; block < 4; ++block) {
        signal.fill(0);
        smoother.apply(out, 1, 0, kBlock, kBlock, 0, 0, 48000);
        CHECK(std::all_of(signal.begin(), signal.end(), [](float x) { return x == 0; }));
    }
}

TEST_CASE("stopping fades playback out over a few milliseconds, longer than a block" *
          doctest::description("rt")) {
    engine_fixture::ProcessTempDir dir("supple-transitions-", true);
    const fs::path file = dcFile(dir.path, kFile);
    for (const Variant& v : kVariants) {
        INFO(v.name);
        for (const bool smooth : {true, false}) {
            INFO("smooth " << smooth);
            Rig rig(smoothing(v.options, smooth), dcSession(file, v.layout));
            rig.play();
            rig.run(9600);
            const std::int64_t mark = rig.frame();
            rig.pause();
            rig.run(4800);
            const auto x = rig.out(v.channel);
            REQUIRE(x.size() > std::size_t(mark + 2048));
            const double level = double(x[mark - 1]);
            REQUIRE(level > 0.1);
            // Silent once the ramp is over: nothing replayed after it.
            CHECK(std::all_of(x.end() - 2048, x.end(), [](float s) { return s == 0; }));
            CHECK(peak(x, mark) <= level);
            if (!smooth) {
                checkCut(x, mark, level);
                continue;
            }
            CHECK(largestStep(x, mark) <= kSmoothStep * level);
            const std::int64_t ramp = between(x, mark, 0, level);
            CHECK(ramp > kBlock);
            CHECK(ramp <= kRampMost);
        }
    }
}

TEST_CASE("a seek between levels of opposite sign crosses zero smoothly" *
          doctest::description("rt")) {
    engine_fixture::ProcessTempDir dir("supple-transitions-", true);
    const fs::path file = dcFile(dir.path, kFlip);
    for (const Variant& v : kVariants) {
        INFO(v.name);
        for (const bool smooth : {true, false}) {
            INFO("smooth " << smooth);
            Rig rig(smoothing(v.options, smooth), dcSession(file, v.layout));
            rig.play();
            rig.run(9600);
            const std::int64_t mark = rig.frame();
            rig.engine.seek(3.0);  // into the negative half
            rig.run(9600);
            const auto x = rig.out(v.channel);
            const double before = double(x[mark - 1]), after = double(x.back());
            REQUIRE(before > 0.1);
            CHECK(after == doctest::Approx(-before).epsilon(1e-6));
            CHECK(peak(x, mark) <= before * (1 + 1e-6));
            if (!smooth) {
                checkCut(x, mark, before);
                continue;
            }
            CHECK(largestStep(x, mark) <= kSmoothStep * before);
            CHECK(between(x, mark, after, before) > kBlock);
        }
    }
}

TEST_CASE("a starved renderer's gap fades out and back in, from what it rendered" *
          doctest::description("rt")) {
    // Held at a stream frame, the renderer has rendered exactly that much:
    // the callback plays it, then finds nothing (genuine misses, not a
    // stop), then plays again once the hold is lifted. Waits are on the
    // renderer's state only.
    constexpr std::int64_t kHeld = 4096, kStarved = 40;  // frames, cycles
    engine_fixture::ProcessTempDir dir("supple-transitions-", true);
    const fs::path file = dcFile(dir.path, kFile);
    for (const Variant& v : kAhead) {
        INFO(v.name);
        for (const bool smooth : {true, false}) {
            INFO("smooth " << smooth);
            Rig rig(smoothing(v.options, smooth), dcSession(file, v.layout));
            rig.engine.holdRendererFrom(kHeld);
            rig.play();
            REQUIRE(rig.engine.awaitRendered(kHeld));
            rig.backend.run(kHeld / kBlock + kStarved);
            CHECK(rig.engine.anticipationMisses() > 0);
            rig.engine.holdRendererFrom(std::numeric_limits<std::int64_t>::max());
            rig.run(9600);
            const auto x = rig.out(v.channel);
            constexpr std::int64_t from = kHeld / 2;  // steady, past the start
            const double level = double(x[from]);
            REQUIRE(level > 0.1);
            CHECK(std::find(x.begin() + from, x.end(), 0.0f) != x.end());  // the gap is heard
            CHECK(x.back() == doctest::Approx(level).epsilon(1e-6));       // and recovered
            CHECK(peak(x, from) <= level * (1 + 1e-6));
            if (!smooth) {
                checkCut(x, from, level);
                continue;
            }
            CHECK(largestStep(x, from) <= kSmoothStep * level);
            CHECK(between(x, from, 0, level) > 2 * kBlock);  // out and in
        }
    }
}

TEST_CASE("a gap the renderer leaves fades out of the channel an input is heard on" *
          doctest::description("rt")) {
    // As above, with the input monitored on the same outputs. What the
    // monitoring track itself plays comes from the callback: it has no gap,
    // and nothing of it fades.
    constexpr std::int64_t kHeld = 4096, kStarved = 40;  // frames, cycles
    engine_fixture::ProcessTempDir dir("supple-transitions-", true);
    const fs::path file = dcFile(dir.path, kFile);
    for (const bool own : {false, true}) {
        INFO("own " << own);
        Rig rig(smoothing(EngineOptions{.workers = 0}, true),
                dcSession(file, {.monitor = true, .own = own}));
        REQUIRE(rig.engine.awaitPlan());
        rig.run(4800);  // stopped: the input is heard
        const std::int64_t start = rig.frame();
        rig.engine.holdRendererFrom(kHeld);
        rig.play();
        REQUIRE(rig.engine.awaitRendered(kHeld));
        rig.backend.run(kHeld / kBlock + kStarved);
        CHECK(rig.engine.anticipationMisses() > 0);
        rig.engine.holdRendererFrom(std::numeric_limits<std::int64_t>::max());
        rig.run(9600);
        const auto x = rig.out(0);
        const std::int64_t from = start + kHeld / 2;  // steady, past the start
        const float input = x[start - 1], mixed = x[from];
        const double level = std::fabs(double(mixed) - double(input));
        REQUIRE(level > 0.1);
        CHECK(x.back() == mixed);
        if (own) {
            CHECK(std::all_of(x.begin() + from, x.end(), [&](float s) { return s == mixed; }));
            continue;
        }
        CHECK(std::find(x.begin() + from, x.end(), input) != x.end());  // the gap is heard
        CHECK(largestStep(x, from) <= kSmoothStep * level);
        CHECK(between(x, from, double(input), double(mixed)) > 2 * kBlock);  // out and in
    }
}

TEST_CASE("ordinary play, a fresh onset and a loop wrap are heard unramped" *
          doctest::description("rt")) {
    // The item starts at 0.25 s and the loop is [0, 1 s): each pass starts
    // silent, jumps to the level at the item's first frame, and jumps back
    // at the wrap. Nothing in between is a ramp's.
    engine_fixture::ProcessTempDir dir("supple-transitions-", true);
    const fs::path file = dcFile(dir.path, kFile);
    for (const Variant& v : kVariants) {
        INFO(v.name);
        Layout layout = v.layout;
        layout.at = kBeat / 2;
        Rig rig(smoothing(v.options, true), dcSession(file, layout));
        rig.engine.setLoop(0.0, 1.0, true);
        rig.play();
        rig.run(48000 * 5 / 2);  // two wraps
        const auto x = rig.out(v.channel);
        const double level = peak(x, 0);
        REQUIRE(level > 0.1);
        CHECK(
            std::all_of(x.begin(), x.end(), [&](float s) { return s == 0 || double(s) == level; }));
        std::int64_t jumps = 0;
        for (std::size_t i = 1; i < x.size(); ++i) jumps += x[i] != x[i - 1];
        CHECK(jumps >= 5);  // three onsets and two wraps
        if (rig.anticipative) CHECK(rig.engine.anticipationMisses() == 0);
    }
}

TEST_CASE("what plays after a jump rises from where it arrives behind a plug-in's latency" *
          doctest::description("rt")) {
    // Until then the device plays silence, for longer than the ramp is.
    engine_fixture::ProcessTempDir dir("supple-transitions-", true);
    const fs::path file = dcFile(dir.path, kFile);
    using Late = Layout::Late;
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (const Layout& layout :
             {Layout{.late = Late::Track}, Layout{.monitor = true, .late = Late::Track},
              Layout{.monitor = true, .late = Late::Master},
              Layout{.monitor = true, .own = true, .late = Late::Track},
              Layout{.monitor = true, .own = true, .late = Late::Master}}) {
            CAPTURE(options.anticipative);
            CAPTURE(layout.monitor);
            CAPTURE(layout.own);
            CAPTURE(int(layout.late));
            Rig rig(smoothing(options, true), dcSession(file, layout));
            REQUIRE(rig.engine.awaitPlan());
            rig.run(4800);  // stopped: the input is heard
            rig.play();
            rig.run(9600);
            REQUIRE(rig.engine.outputLatency() == 512);
            const std::int64_t mark = rig.frame();
            rig.engine.seek(2.0);
            rig.run(9600);
            rig.pause();
            rig.run(4800);
            const auto input = double(rig.out(0).back());
            rig.play();
            rig.run(9600);
            const auto x = rig.out(0);
            const double level = std::fabs(double(x[std::size_t(mark - 1)]) - input);
            CHECK(level > 0.1);
            CHECK(double(x.back()) == doctest::Approx(double(x[std::size_t(mark - 1)])));
            CHECK(largestStep(x, mark) <= kSmoothStep * level);
        }
}

TEST_CASE("what rises after a jump goes on rising when the input beside it goes" *
          doctest::description("rt")) {
    // Until then it rises where it joins the input, and from there on at the device.
    engine_fixture::ProcessTempDir dir("supple-transitions-", true);
    const fs::path file = dcFile(dir.path, kFile);
    const auto silence = [](std::int64_t, std::uint32_t) { return 0.0f; };
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (const auto late : {Layout::Late::Track, Layout::Late::Master})
            for (const bool own : {false, true})
                for (const std::uint32_t after : {0u, kBlock, 512u, 512u + kBlock}) {
                    CAPTURE(options.anticipative);
                    CAPTURE(int(late));
                    CAPTURE(own);
                    CAPTURE(after);
                    Layout layout{.monitor = true, .own = own, .late = late};
                    const model::Session heard = dcSession(file, layout);
                    model::EditTxn edit(heard, 1);
                    for (const auto& track : heard.tracks)
                        if (track.value->record.armed)
                            edit.modify<model::Track>(track.id, [](model::Track& x) {
                                x.record.armed = false;
                                x.record.monitor = model::Monitor::Off;
                            });
                    Rig rig(smoothing(options, true), heard, silence);
                    rig.play();
                    rig.run(9600);
                    const std::int64_t mark = rig.frame();
                    rig.engine.seek(2.0);
                    if (after > 0) rig.run(after);
                    REQUIRE(rig.engine.load(edit.commit().value()));
                    rig.run(9600);
                    const auto x = rig.out(0);
                    const double level = double(x[std::size_t(mark - 1)]);
                    CHECK(level > 0.1);
                    CHECK(double(x.back()) == doctest::Approx(level));
                    CHECK(largestStep(x, mark) <= kSmoothStep * level);
                }
}

TEST_CASE("a jump just before or after the track that plays is armed fades as any other" *
          doctest::description("rt")) {
    // The renderer still plays the track when the callback cuts, and its playback goes on in the
    // callback, joined to an input there: neither may start or end at once, nor sound twice. The
    // same with an input on another track, before the edit or from it on, and where a plug-in on
    // the track or behind it still holds what played, or it waits for a late track beside it. And
    // where the callback takes another edit with that one, or played the track before it already,
    // for a recording that nobody hears.
    engine_fixture::ProcessTempDir dir("supple-transitions-", true);
    const fs::path file = dcFile(dir.path, kFile);
    double rate = 1;  // the master's
    bool keepsPitch = false;
    auto late = Layout::Late::None;
    const auto song = [&](bool own, bool other, bool records = false, bool more = false) {
        const model::Session plain = dcSession(file, {.late = late});
        model::EditTxn edit(plain, 1);
        model::Project project = edit.project();
        project.playrate = {rate, keepsPitch};
        edit.setProject(project);
        const auto listen = [&](Id track, model::Monitor monitor = model::Monitor::On) {
            model::Route input;
            input.from.hwChannels = std::vector<int>{1, 2};
            input.to.track = track;
            const Id in = edit.create(input);
            edit.modify<model::Track>(track, [&](model::Track& x) {
                x.record.input = in;
                x.record.monitor = monitor;
                x.record.armed = true;
            });
        };
        const auto add = [&] {
            model::Track empty;
            empty.parent = kMaster;
            const Id made = edit.create(empty);
            edit.modify<model::Track>(kMaster,
                                      [&](model::Track& x) { x.children.push_back(made); });
            return made;
        };
        const Id beside = add(), play = plain.tracks.find(kMaster)->children.front();
        if (own) listen(play);
        if (records) {
            const Id fx = edit.create(engine_fixture::fxOf("com.suppleaudio.test.gain"));
            edit.modify<model::Track>(play, [&](model::Track& x) { x.inputChain = {fx}; });
            listen(play, model::Monitor::Off);
        }
        if (other) listen(beside);
        if (more) add();
        return edit.commit().value();
    };
    struct Arms {
        bool own[2], other[2];  // before, and in the edit
        bool amid = false;      // the edit comes while what the jump ends still fades
        bool late = false;      // the device plays on before the renderer has either
        bool taken = false;     // the renderer has the edit before the jump
        bool meets = false;     // it takes the edit as the jump comes
        bool twice = false;     // another edit follows it at once
        bool records = false;   // the track recorded an input before
    };
    Arms recorded{{false, true}, {true, true}, false, true, true};
    recorded.records = true;
    const auto silence = [](std::int64_t, std::uint32_t) { return 0.0f; };
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (const Arms& arms : {Arms{{false, true}, {false, false}},
                                 Arms{{false, true}, {true, true}},
                                 Arms{{false, false}, {false, true}},
                                 Arms{{false, true}, {false, true}},
                                 Arms{{true, false}, {true, true}},
                                 Arms{{false, true}, {true, true}, true},
                                 Arms{{true, false}, {true, true}, true},
                                 Arms{{true, false}, {false, false}},
                                 Arms{{true, false}, {false, false}, true},
                                 Arms{{false, true}, {false, false}, false, true},
                                 Arms{{false, true}, {true, true}, false, true},
                                 Arms{{true, false}, {true, true}, false, true},
                                 Arms{{true, false}, {false, false}, false, true},
                                 Arms{{false, true}, {false, false}, false, false, true},
                                 Arms{{false, true}, {true, true}, false, false, true},
                                 Arms{{false, false}, {false, true}, false, false, true},
                                 Arms{{true, false}, {true, true}, false, false, true},
                                 Arms{{true, false}, {false, false}, false, false, true},
                                 Arms{{false, true}, {false, false}, false, true, true},
                                 Arms{{false, true}, {true, true}, false, true, true},
                                 Arms{{false, false}, {false, true}, false, true, true},
                                 Arms{{true, false}, {true, true}, false, true, true},
                                 Arms{{true, false}, {false, false}, false, true, true},
                                 Arms{{false, true}, {false, false}, false, false, false, true},
                                 Arms{{false, true}, {true, true}, false, false, false, true},
                                 Arms{{false, false}, {false, true}, false, false, false, true},
                                 Arms{{true, false}, {true, true}, false, false, false, true},
                                 Arms{{true, false}, {false, false}, false, false, false, true},
                                 Arms{{false, true}, {true, true}, false, false, true, false, true},
                                 Arms{{false, true}, {true, true}, false, true, true, false, true},
                                 Arms{{true, false}, {true, true}, false, true, true, false, true},
                                 recorded})
            for (const auto& [to, playrate, pitch, holds] :
                 {std::tuple{-1., 1., false, Layout::Late::None},
                  {2., 1., false, Layout::Late::None},
                  {5., 1., false, Layout::Late::None},
                  {-1., 1.5, false, Layout::Late::None},
                  {2., 1.5, false, Layout::Late::None},
                  {-1., 1.5, true, Layout::Late::None},
                  {2., 1.5, true, Layout::Late::None},
                  {-1., 1., false, Layout::Late::Track},
                  {2., 1., false, Layout::Late::Track},
                  {5., 1., false, Layout::Late::Track},
                  {2., 1.5, false, Layout::Late::Track},
                  {-1., 1., false, Layout::Late::Master},
                  {2., 1., false, Layout::Late::Master},
                  {-1., 1., false, Layout::Late::Beside},
                  {2., 1., false, Layout::Late::Beside},
                  {5., 1., false, Layout::Late::Beside}}) {
                // A stop, or to where it plays or is over.
                rate = playrate;
                keepsPitch = pitch;
                late = holds;
                CAPTURE(options.anticipative);
                CAPTURE(rate);
                CAPTURE(keepsPitch);
                CAPTURE(int(late));
                CAPTURE(arms.own[1]);
                CAPTURE(arms.other[0]);
                CAPTURE(arms.other[1]);
                CAPTURE(arms.amid);
                CAPTURE(arms.late);
                CAPTURE(arms.taken);
                CAPTURE(arms.meets);
                CAPTURE(arms.twice);
                CAPTURE(arms.records);
                CAPTURE(to);
                const model::Session armed = song(arms.own[1], arms.other[1]);
                Rig rig(smoothing(options, true), song(arms.own[0], arms.other[0], arms.records),
                        silence);
                rig.play();
                rig.run(9600);
                const std::int64_t mark = rig.frame();
                const auto arm = [&] {
                    REQUIRE(rig.engine.load(armed));
                    if (!arms.twice) return;
                    rig.rendererRests();
                    REQUIRE(rig.engine.load(song(arms.own[1], arms.other[1], false, true)));
                };
                const auto jump = [&] {
                    if (to < 0)
                        rig.pause();
                    else
                        rig.engine.seek(to);
                };
                if (arms.meets && options.anticipative && rate == 1) {
                    rig.meet(arm, jump);
                } else {
                    const bool waits = arms.late && options.anticipative;
                    if (waits && !arms.taken) rig.holdAt(Rig::Step::Begins, false);
                    if (!arms.amid) arm();
                    if (arms.taken) rig.rendererRests();
                    if (waits && arms.taken) rig.holdAt(Rig::Step::Begins, false);
                    jump();
                    if (waits) {
                        rig.backend.run(1);
                        rig.goOn.release();
                    }
                }
                if (arms.amid) {
                    rig.runInStep(kBlock);
                    arm();
                    // (Under a playrate it is prepared for a place further on.)
                    for (int i = 0; rate != 1 && i < 60 && !rig.engine.awaitPlan(.05); ++i)
                        rig.run(kBlock);
                    REQUIRE(rig.engine.awaitPlan(60));
                }
                rig.runInStep(4800);
                rig.run(4800);
                CHECK(rig.engine.processErrors() == 0);
                const auto x = rig.out(0);
                const double level = double(x[std::size_t(mark - 1)]);
                CHECK(level > 0.1);
                // (What keeps the pitch keeps a level only nearly.)
                CHECK(double(x.back()) ==
                      doctest::Approx(to == 2 ? level : 0).epsilon(keepsPitch ? .01 : 1e-5));
                CHECK(largestStep(x, mark) <= kSmoothStep * level);
                // (What fades out and in may add up to a little more where the edit parts them.)
                const double most = arms.amid ? 1.4 : 1.01;
                CHECK(double(*std::max_element(x.begin() + mark, x.end())) < most * level);
            }
}

// `session`, where somebody is also heard through a track of its own if it `hears`.
model::Session hearsToo(const model::Session& session, bool hears) {
    if (!hears) return session;
    model::EditTxn edit(session, 1);
    model::Track other;
    other.parent = kMaster;
    const Id made = edit.create(other);
    model::Route input;
    input.from.hwChannels = std::vector<int>{1, 2};
    input.to.track = made;
    const Id in = edit.create(input);
    edit.modify<model::Track>(made, [&](model::Track& x) {
        x.record.input = in;
        x.record.monitor = model::Monitor::On;
        x.record.armed = true;
    });
    edit.modify<model::Track>(kMaster, [&](model::Track& x) { x.children.push_back(made); });
    return edit.commit().value();
}

TEST_CASE("a jump while playback still rises from another ends it at the level it had" *
          doctest::description("rt")) {
    // A track that is armed or disarmed in between has the rise go on where it began, and what it
    // plays ends where the edit has it end.
    engine_fixture::ProcessTempDir dir("supple-transitions-", true);
    const fs::path file = dcFile(dir.path, kFile);
    const auto silence = [](std::int64_t, std::uint32_t) { return 0.0f; };
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (const auto late : {Layout::Late::None, Layout::Late::Track, Layout::Late::Master})
            for (const auto& [own, beside] : {std::pair{false, false}, {true, false}, {true, true}})
                for (const bool arms : {false, true})
                    for (const double to : {-1.0, 2.5})
                        for (const std::int64_t edited : {0, 64, 128, 512, 576, 640})
                            for (const std::int64_t after : {0, 64, 128, 512}) {
                                CAPTURE(options.anticipative);
                                CAPTURE(int(late));
                                CAPTURE(own);
                                CAPTURE(beside);  // somebody is heard through another, too
                                CAPTURE(arms);
                                CAPTURE(to);
                                CAPTURE(edited);
                                CAPTURE(after);
                                const model::Session armed = hearsToo(
                                    dcSession(file, {.monitor = true, .own = own, .late = late}),
                                    beside);
                                model::EditTxn edit(armed, 1);
                                for (const auto& track : armed.tracks)
                                    if (track.value->record.armed && track.value->name == "Mic")
                                        edit.modify<model::Track>(track.id, [](model::Track& x) {
                                            x.record.armed = false;
                                            x.record.monitor = model::Monitor::Off;
                                        });
                                const model::Session bare = edit.commit().value();
                                Rig rig(smoothing(options, true), arms ? bare : armed, silence);
                                rig.play();
                                rig.run(9600);
                                const std::int64_t mark = rig.frame();
                                rig.engine.seek(2.0);
                                if (edited > 0) rig.runInStep(edited);
                                REQUIRE(rig.engine.load(arms ? armed : bare));
                                if (after > 0) rig.runInStep(after);
                                if (to < 0)
                                    rig.pause();
                                else
                                    rig.engine.seek(to);
                                rig.runInStep(1600);
                                rig.run(9600);
                                CHECK(rig.engine.processErrors() == 0);
                                const auto x = rig.out(0);
                                const double level = double(x[std::size_t(mark - 1)]);
                                CHECK(level > 0.1);
                                CHECK(double(x.back()) == doctest::Approx(to < 0 ? 0 : level));
                                CHECK(largestStep(x, mark) <= kSmoothStep * level);
                            }
}

TEST_CASE("what a strip still has on its way after a stop fades when the strip goes" *
          doctest::description("rt")) {
    // Somebody is heard through the track, whose plug-in rings on behind the stop. The track is
    // disarmed before that, or while it does, and the song may start again meanwhile.
    engine_fixture::ProcessTempDir dir("supple-transitions-", true);
    const fs::path file = dcFile(dir.path, kFile);
    const auto silence = [](std::int64_t, std::uint32_t) { return 0.0f; };
    enum class Edit : std::uint8_t { BeforeStop, Later, WithStart };
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (const auto late : {Layout::Late::Track, Layout::Late::Master})
            for (const auto& [rate, beside] : {std::pair{1.0, false}, {1.5, false}, {1.0, true}})
                for (const Edit when : {Edit::BeforeStop, Edit::Later, Edit::WithStart})
                    for (const bool starts : {false, true})
                        for (const std::int64_t after : {64, 192, 384, 512, 576, 704, 960}) {
                            if (when == Edit::WithStart && !starts) continue;
                            CAPTURE(options.anticipative);
                            CAPTURE(int(late));
                            CAPTURE(rate);
                            CAPTURE(beside);
                            CAPTURE(int(when));
                            CAPTURE(starts);
                            CAPTURE(after);
                            const auto song = [&](bool armed) {
                                model::EditTxn edit(
                                    dcSession(file, {.monitor = true, .own = true, .late = late}),
                                    1);
                                model::Project project = edit.project();
                                project.playrate = {rate, false};
                                edit.setProject(project);
                                for (const auto& track : edit.base().tracks)
                                    if (track.value->record.armed && !armed)
                                        edit.modify<model::Track>(track.id, [](model::Track& x) {
                                            x.record.armed = false;
                                            x.record.monitor = model::Monitor::Off;
                                        });
                                return hearsToo(edit.commit().value(), beside);
                            };
                            Rig rig(smoothing(options, true), song(true), silence);
                            const model::Session bare = song(false);
                            rig.play();
                            rig.run(9600);
                            const std::int64_t mark = rig.frame();
                            const auto disarm = [&] { REQUIRE(rig.engine.load(bare)); };
                            if (when == Edit::BeforeStop) disarm();
                            rig.rendererRests();
                            rig.pause();
                            rig.runInStep(after);
                            if (when != Edit::BeforeStop) disarm();
                            if (when == Edit::Later) rig.runInStep(kBlock);
                            if (starts) rig.play();
                            // (Under a playrate it is made again for where the song stands.)
                            for (int i = 0; rate != 1 && i < 16; ++i) {
                                rig.engine.service();
                                rig.runInStep(kBlock);
                            }
                            rig.runInStep(4800);
                            rig.run(4800);
                            CHECK(rig.engine.processErrors() == 0);
                            const auto x = rig.out(0);
                            const double level = double(x[std::size_t(mark - 1)]);
                            CHECK(level > 0.1);
                            CHECK(double(x.back()) == doctest::Approx(starts ? level : 0));
                            CHECK(largestStep(x, mark) <= kSmoothStep * level);
                            CHECK(double(*std::max_element(x.begin() + mark, x.end())) <
                                  1.01 * level);
                        }
}

TEST_CASE("a send made or taken away beside a jump comes and goes with what rings on" *
          doctest::description("rt")) {
    // The track is live, so what the jump ends of it rings on in its strip. A buss that nobody was
    // heard through before begins afresh with the send, and gets what still rings from here on.
    engine_fixture::ProcessTempDir dir("supple-transitions-", true);
    const fs::path file = dcFile(dir.path, kFile);
    const auto silence = [](std::int64_t, std::uint32_t) { return 0.0f; };
    for (const auto late : {Layout::Late::None, Layout::Late::Track}) {
        const model::Session plain = dcSession(file, {.monitor = true, .own = true, .late = late});
        const Id player = [&] {
            for (const auto& track : plain.tracks)
                if (track.value->record.armed) return track.id;
            return Id{};
        }();
        // `heard`: another input is heard through the buss all along.
        const auto song = [&](bool sends, bool heard, model::Tap tap) {
            model::EditTxn edit(plain, 1);
            model::Track buss;
            buss.type = model::StripType::Buss;
            buss.parent = kMaster;
            const Id to = edit.create(buss);
            edit.modify<model::Track>(kMaster, [&](model::Track& x) { x.children.push_back(to); });
            if (heard) {
                model::Track beside;
                beside.parent = to;
                const Id mic = edit.create(beside);
                edit.modify<model::Track>(to, [&](model::Track& x) { x.children.push_back(mic); });
                model::Route input;
                input.from.hwChannels = std::vector<int>{1, 2};
                input.to.track = mic;
                const Id in = edit.create(input);
                edit.modify<model::Track>(mic, [&](model::Track& x) {
                    x.record.input = in;
                    x.record.monitor = model::Monitor::On;
                    x.record.armed = true;
                });
            }
            if (sends) {
                model::Route send;
                send.from.track = player;
                send.to.track = to;
                send.tap = tap;
                edit.create(send);
            }
            return edit.commit().value();
        };
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
            for (const bool comes : {true, false})
                for (const bool heard : {false, true})
                    for (const model::Tap tap : {model::Tap::PreFader, model::Tap::PostFader})
                        for (const double to : {-1., 2., 5.})  // a stop, where it plays, or is over
                            for (const int after : {-1, 0, 1, 2}) {  // blocks from edit to jump
                                CAPTURE(options.anticipative);
                                CAPTURE(int(late));
                                CAPTURE(comes);
                                CAPTURE(heard);
                                CAPTURE(int(tap));
                                CAPTURE(to);
                                CAPTURE(after);
                                Rig rig(smoothing(options, true), song(!comes, heard, tap),
                                        silence);
                                rig.play();
                                rig.run(9600);
                                const std::int64_t mark = rig.frame();
                                const auto jump = [&] {
                                    if (to < 0)
                                        rig.pause();
                                    else
                                        rig.engine.seek(to);
                                };
                                if (after < 0) {
                                    jump();
                                    rig.runInStep(kBlock);
                                }
                                REQUIRE(rig.engine.load(song(comes, heard, tap)));
                                rig.rendererRests();
                                if (after > 0) rig.runInStep(after * kBlock);
                                if (after >= 0) jump();
                                rig.runInStep(4800);
                                rig.run(4800);
                                const auto x = rig.out(0);
                                const double level = peak(x, 0);
                                CHECK(level > 0.1);
                                CHECK(largestStep(x, mark) <= kSmoothStep * level);
                            }
    }
}

TEST_CASE("what waits on a send goes with it to another buss beside a jump" *
          doctest::description("rt")) {
    // An input is heard through two sends. One is to a late buss, for which the other's pair, or
    // its further channels, waits. As the song jumps, the send goes to a buss that nobody was heard
    // through so far: that begins afresh, and what rings on in the send is heard there without a
    // gap.
    const auto late = [](model::EditTxn& edit) {
        const std::vector<std::uint8_t> state{49, 512 % 256, 512 / 256, 0};  // as Layout::Late
        model::FxInstance fx;
        fx.plugin.id = "com.suppleaudio.test.edge";
        fx.state = "sha256:" + sha256Hex(state);
        edit.putBlob(*fx.state, std::make_shared<const model::Blob>(model::Blob{state}));
        return fx;
    };
    const auto song = [&](bool moved, bool links) {
        model::EditTxn edit(model::Session::create(model::Project::linear()), 1);
        const Id player = engine_fixture::addChannel(edit);
        const Id beside = engine_fixture::addChannel(edit, model::StripType::Buss);
        engine_fixture::addFx(edit, beside, late(edit));
        const auto listen = [&](Id track, model::Monitor monitor) {
            model::Route input;
            input.from.hwChannels = std::vector<int>{1, 2};
            input.to.track = track;
            const Id in = edit.create(input);
            edit.modify<model::Track>(track, [&](model::Track& x) {
                x.record.input = in;
                x.record.monitor = monitor;
                x.record.armed = true;
            });
        };
        const auto send = [&](Id from, Id to, bool further) {
            model::Route route;
            route.from.track = from;
            route.to.track = to;
            if (further) route.channels = {{1, 2}, {3, 4}};
            edit.create(route);
        };
        listen(player, model::Monitor::On);
        edit.modify<model::Track>(player, [](model::Track& x) { x.parentSend.enabled = false; });
        send(player, beside, false);
        std::vector<Id> targets;
        for (int k = 0; k < 2; ++k) {
            const Id to =
                targets.emplace_back(engine_fixture::addChannel(edit, model::StripType::Buss));
            if (links) {
                edit.modify<model::Track>(to, [](model::Track& x) { x.channels = 4; });
                model::FxInstance down = engine_fixture::fxOf("com.suppleaudio.test.gain");
                down.pins.in = {3, 4};
                down.pins.out = {1, 2};
                engine_fixture::addFx(edit, to, down);
            }
            // A track in it records an input that isn't heard: the callback plays both either way.
            model::Track child;
            child.parent = to;
            const Id records = edit.create(child);
            const Id fx = edit.create(engine_fixture::fxOf("com.suppleaudio.test.gain"));
            edit.modify<model::Track>(to, [&](model::Track& x) { x.children = {records}; });
            edit.modify<model::Track>(records, [&](model::Track& x) { x.inputChain = {fx}; });
            listen(records, model::Monitor::Off);
        }
        send(player, targets[moved], links);
        return requireValue(edit.commit());
    };
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (const bool links : {false, true}) {
            CAPTURE(options.anticipative);
            CAPTURE(links);
            Rig rig(smoothing(options, true), song(false, links));
            rig.play();
            rig.run(9600);
            const std::int64_t mark = rig.frame();
            const auto move = [&] { REQUIRE(rig.engine.load(song(true, links))); };
            const auto jump = [&] { rig.engine.seek(2); };
            if (options.anticipative) {
                rig.meet(move, jump);
            } else {
                move();
                jump();
            }
            rig.runInStep(4800);
            rig.run(4800);
            CHECK(rig.engine.processErrors() == 0);
            const auto x = rig.out(0);
            const double level = double(x[std::size_t(mark - 1)]);
            CHECK(level > 0.05);
            CHECK(largestStep(x, mark) <= kSmoothStep * level);
            CHECK(double(*std::min_element(x.begin() + mark, x.end())) > 0.95 * level);
            CHECK(double(*std::max_element(x.begin() + mark, x.end())) < 1.05 * level);
        }
}

TEST_CASE("an edit that a jump follows at once doesn't let what ends sound twice" *
          doctest::description("rt")) {
    // Playback that joins an input fades there, and so does what an edit changes on the way.
    engine_fixture::ProcessTempDir dir("supple-transitions-", true);
    const fs::path file = dcFile(dir.path, kFile);
    const auto silence = [](std::int64_t, std::uint32_t) { return 0.0f; };
    const model::Session plain = dcSession(file, {.monitor = true});
    enum class Edit : std::uint8_t { LateBeside, Inverted };
    const auto song = [&](Edit what, bool done) {
        model::EditTxn edit(plain, 1);
        const auto& tracks = plain.tracks.find(kMaster)->children;
        if (what == Edit::LateBeside && done) {
            const std::vector<std::uint8_t> state{49, 100, 0, 0};  // as Layout::Late
            model::FxInstance fx;
            fx.plugin.id = "com.suppleaudio.test.edge";
            fx.state = "sha256:" + sha256Hex(state);
            edit.putBlob(*fx.state, std::make_shared<const model::Blob>(model::Blob{state}));
            const Id made = edit.create(fx);
            model::Track beside;
            beside.parent = kMaster;
            beside.chain.push_back(made);
            const Id track = edit.create(beside);
            edit.modify<model::Track>(kMaster,
                                      [&](model::Track& x) { x.children.push_back(track); });
        }
        if (what == Edit::Inverted) {
            model::Track buss;  // that the input is heard through
            buss.type = model::StripType::Buss;
            buss.parent = kMaster;
            buss.children = {tracks.back()};
            const Id joint = edit.create(buss);
            edit.modify<model::Track>(tracks.back(), [&](model::Track& x) { x.parent = joint; });
            edit.modify<model::Track>(kMaster, [&](model::Track& x) { x.children.back() = joint; });
            model::Route send;
            send.from.track = tracks.front();
            send.to.track = joint;
            send.phaseInvert = done;
            send.volumeDb = -6;
            edit.create(send);
        }
        return edit.commit().value();
    };
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (const Edit what : {Edit::LateBeside, Edit::Inverted})
            for (const bool comes : {true, false})
                for (const double to : {-1., 2., 5.})  // a stop, where it plays, or is over
                    for (const int after : {-3, -1, 0, 1, 2}) {  // blocks from the edit to the jump
                        CAPTURE(options.anticipative);
                        CAPTURE(int(what));
                        CAPTURE(comes);
                        CAPTURE(to);
                        CAPTURE(after);
                        Rig rig(smoothing(options, true), song(what, !comes), silence);
                        rig.play();
                        rig.run(9600);
                        const std::int64_t mark = rig.frame();
                        const auto jump = [&] {
                            if (to < 0)
                                rig.pause();
                            else
                                rig.engine.seek(to);
                        };
                        if (after < 0) {
                            jump();
                            rig.runInStep(-after * kBlock);
                        }
                        REQUIRE(rig.engine.load(song(what, comes)));
                        rig.rendererRests();
                        if (after > 0) rig.runInStep(after * kBlock);
                        if (after >= 0) jump();
                        rig.runInStep(4800);
                        rig.run(4800);
                        const auto x = rig.out(0);
                        CHECK(peak(x, 0) > 0.1);
                        CHECK(largestStep(x, mark) <= kSmoothStep * peak(x, 0));
                    }
}

TEST_CASE("a frozen track fades at a jump though a track that is played feeds it" *
          doctest::description("rt")) {
    // It plays its print, in which nobody is heard: the notes of a track that is played go through
    // it at most.
    engine_fixture::ProcessTempDir dir("supple-transitions-", true);
    const fs::path file = dcFile(dir.path, kFile);
    const auto silence = [](std::int64_t, std::uint32_t) { return 0.0f; };
    for (const bool muted : {true, false})
        for (const auto late : {Layout::Late::None, Layout::Late::Track, Layout::Late::Master}) {
            const model::Session session = [&] {
                const model::Session plain =
                    dcSession(file, {.monitor = true, .own = true, .empty = true, .late = late});
                model::EditTxn edit(plain, 1);
                const auto& tracks = plain.tracks.find(kMaster)->children;
                const Id print = edit.create(model::MediaSource{
                    file.string(), sha256File(file).value(), "wav", 48000, 2, kFile});
                edit.modify<model::Track>(tracks.front(), [&](model::Track& x) {
                    x.freeze = model::TrackFreeze{print, kFile, 0, 0, "made here"};
                });
                if (late == Layout::Late::Track) {  // what goes by it waits for it
                    model::Track buss;
                    buss.type = model::StripType::Buss;
                    buss.parent = kMaster;
                    edit.modify<model::Track>(
                        tracks.back(), [&](model::Track& x) { std::swap(x.chain, buss.chain); });
                    model::Route by;
                    by.from.track = tracks.front();
                    by.to.track = edit.create(buss);
                    edit.modify<model::Track>(
                        kMaster, [&](model::Track& x) { x.children.push_back(*by.to.track); });
                    edit.create(by);
                }
                model::Route send;
                send.from.track = tracks.back();
                send.to.track = tracks.front();
                send.mute = muted;
                send.midi.emplace();
                edit.create(send);
                auto made = edit.commit();
                REQUIRE_MESSAGE(made, (made ? "" : made.error().toString()));
                return *made;
            }();
            for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
                for (const double to : {-1., 2., 5.}) {  // a stop, where it plays, or is over
                    CAPTURE(muted);
                    CAPTURE(int(late));
                    CAPTURE(options.anticipative);
                    CAPTURE(to);
                    Rig rig(smoothing(options, true), session, silence);
                    rig.play();
                    rig.run(9600);
                    const std::int64_t mark = rig.frame();
                    if (to < 0)
                        rig.pause();
                    else
                        rig.engine.seek(to);
                    rig.run(9600);
                    const auto x = rig.out(0);
                    const double level = double(x[std::size_t(mark - 1)]);
                    CHECK(level > 0.1);
                    CHECK(double(x.back()) == doctest::Approx(to == 2 ? level : 0));
                    CHECK(largestStep(x, mark) <= kSmoothStep * level);
                    CHECK(peak(x, mark) <= 1.01 * level);
                }
        }
}

TEST_CASE("a new tempo that comes as the track that plays is disarmed plays from its own place" *
          doctest::description("rt")) {
    // What is heard of the track fades before the plan without its input comes, and until then the
    // song does not play on where the new tempo has it: the old plan has other bars there.
    engine_fixture::ProcessTempDir dir("supple-transitions-", true);
    const fs::path file = dcFile(dir.path, kFile);
    const auto silence = [](std::int64_t, std::uint32_t) { return 0.0f; };
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        CAPTURE(options.anticipative);
        // It plays the bar before the item, which half the tempo puts beyond where the item is now.
        const model::Session armed =
            dcSession(file, {.monitor = true, .own = true, .at = 4 * kBeat});
        model::EditTxn edit(armed, 1);
        for (const auto& track : armed.tracks)
            if (track.value->record.armed)
                edit.modify<model::Track>(track.id, [](model::Track& x) {
                    x.record.armed = false;
                    x.record.monitor = model::Monitor::Off;
                });
        for (const auto& point : armed.tempo)
            edit.modify<model::TempoPointObj>(point.id, [](auto& x) { x.bpm = 60; });
        Rig rig(smoothing(options, true), armed, silence);
        rig.play();
        rig.run(3 * kBeat);
        REQUIRE(rig.engine.loadOnBeats(edit.commit().value(), {}, 0, 0, false));
        rig.run(kBeat);
        CHECK(peak(rig.out(0), 0) == 0);
        rig.run(2 * kBeat);  // (the last beat before it is twice as long)
        CHECK(peak(rig.out(0), 0) > 0.1);
    }
}

TEST_CASE("live monitoring is heard unchanged beside playback that stops and seeks" *
          doctest::description("rt")) {
    // Inputs 1/2, monitored, on outputs 1/2; playback on 3/4, on the same
    // pair from a track of its own, or from the monitoring track itself. On
    // its own pair the input is heard constant throughout. With playback in
    // it, what is heard besides the input ramps, and never leaves the range
    // between the input and the mix.
    engine_fixture::ProcessTempDir dir("supple-transitions-", true);
    const fs::path file = dcFile(dir.path, kFile);
    struct Where {
        const char* name;
        bool separate, own;
    };
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (const bool smooth : {true, false}) {
            INFO("anticipative " << options.anticipative << ", smooth " << smooth);
            std::array<float, 2> alone{};  // the input as heard with playback elsewhere
            for (const Where& where : {Where{"on 3/4", true, false}, Where{"on 1/2", false, false},
                                       Where{"on the track", false, true}}) {
                INFO(where.name);
                Rig rig(smoothing(options, smooth),
                        dcSession(file,
                                  {.monitor = true, .separate = where.separate, .own = where.own}));
                REQUIRE(rig.engine.awaitPlan());
                rig.run(4800);  // stopped: the input is heard
                const std::int64_t settled = rig.frame() - kBlock;
                rig.play();
                rig.run(9600);
                const std::int64_t sought = rig.frame();
                rig.engine.seek(2.0);
                rig.run(9600);
                const std::int64_t mark = rig.frame();
                rig.pause();
                rig.run(4800);
                for (std::size_t c = 0; c < 2; ++c) {
                    INFO("output " << c + 1);
                    const auto x = rig.out(c);
                    const float input = x[settled], mixed = x[mark - 1];
                    CHECK(input != 0);
                    CHECK(x.back() == input);
                    if (where.separate) {
                        alone[c] = input;
                        CHECK(std::all_of(x.begin() + settled, x.end(),
                                          [&](float s) { return s == input; }));
                        continue;
                    }
                    CHECK(input == alone[c]);
                    CHECK(mixed != input);
                    const double level = std::fabs(double(mixed) - double(input));
                    if (!smooth) {
                        checkCut(x, mark, level);
                        CHECK(std::all_of(x.begin() + settled, x.end(),
                                          [&](float s) { return s == input || s == mixed; }));
                        continue;
                    }
                    CHECK(largestStep(x, sought) <= kSmoothStep * level);
                    const std::int64_t ramp = between(x, mark, double(input), double(mixed));
                    CHECK(ramp > kBlock);
                    CHECK(ramp <= kRampMost);
                    const auto [low, high] = std::minmax_element(x.begin() + settled, x.end());
                    CHECK(double(*low) >= double(std::min(input, mixed)) - 1e-6);
                    CHECK(double(*high) <= double(std::max(input, mixed)) + 1e-6);
                }
                if (where.separate && smooth) {
                    const auto x = rig.out(2);
                    CHECK(x[mark - 1] > 0.1);
                    CHECK(x.back() == 0);
                    CHECK(largestStep(x, mark) <= kSmoothStep * double(x[mark - 1]));
                }
            }
        }
}

TEST_CASE("cuts leave monitored input alone where nothing plays" * doctest::description("rt")) {
    // Bit for bit what an engine without the ramp plays, with an input that
    // is not a constant: a ramp of any part of it would show.
    engine_fixture::ProcessTempDir dir("supple-transitions-", true);
    const fs::path file = dcFile(dir.path, kFile);
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        std::array<std::vector<float>, 2> heard;
        for (const bool smooth : {true, false}) {
            Rig rig(smoothing(options, smooth), dcSession(file, {.monitor = true, .empty = true}),
                    [](std::int64_t frame, std::uint32_t c) {
                        return float(std::sin(double(frame) * (0.05 + 0.02 * c)) * 0.25);
                    });
            REQUIRE(rig.engine.awaitPlan());
            rig.run(4800);
            rig.play();
            rig.run(9600);
            rig.engine.seek(2.0);
            rig.run(9600);
            rig.pause();
            rig.run(4800);
            heard[smooth ? 1 : 0] = rig.out(0);
        }
        CHECK(peak(heard[0], 4800) > 0.1);
        CHECK(heard[0] == heard[1]);
    }
}

TEST_CASE("live monitoring is heard while a seek or pause waits for the renderer to place it" *
          doctest::description("rt")) {
    // The anticipative split: the renderer places each new epoch on its own
    // thread, so how many callbacks find a seek or pause not yet placed is a
    // race (a few, or none). Here each stays unplaced, as the callback sees
    // it, for kUnplaced cycles. Meanwhile the live nodes play on as stopped:
    // the input is heard unchanged, the playback of the epoch left fades out
    // and none of the new one is heard, and the position holds.
    constexpr std::int64_t kUnplaced = 16;  // cycles: 1024 frames, past a ramp
    engine_fixture::ProcessTempDir dir("supple-transitions-", true);
    const fs::path file = dcFile(dir.path, kFile);
    for (const bool separate : {true, false}) {
        INFO("separate " << separate);
        Rig rig(smoothing(EngineOptions{.workers = 0}, true),
                dcSession(file, {.monitor = true, .separate = separate}));
        REQUIRE(rig.engine.awaitPlan());
        rig.run(4800);  // stopped: the input is heard
        const std::int64_t settled = rig.frame() - kBlock;
        std::vector<std::int64_t> spans;  // each unplaced span's first frame
        // `change`, placed by the renderer, then shown to the callback as
        // not placed yet for kUnplaced cycles.
        const auto unplaced = [&](auto change) {
            const std::uint64_t before = EngineTestAccess::rendererEpoch(rig.engine);
            const std::uint64_t heardEpoch = EngineTestAccess::playedEpoch(rig.engine);
            const std::int64_t heard = EngineTestAccess::playedFrames(rig.engine);
            change();
            REQUIRE(rig.engine.awaitTransport());
            const std::uint64_t placed = EngineTestAccess::rendererEpoch(rig.engine);
            REQUIRE(placed > before);
            spans.push_back(rig.frame());
            EngineTestAccess::placedEpoch(rig.engine, before);
            rig.backend.run(kUnplaced);
            CHECK(EngineTestAccess::rtEpoch(rig.engine) == placed);          // entered, not placed
            CHECK(EngineTestAccess::playedEpoch(rig.engine) == heardEpoch);  // nothing played
            CHECK(EngineTestAccess::playedFrames(rig.engine) == heard);
            EngineTestAccess::placedEpoch(rig.engine, placed);
        };
        rig.play();
        rig.run(9600);
        unplaced([&] { rig.engine.seek(2.0); });
        rig.run(9600);
        const std::int64_t mark = rig.frame();
        unplaced([&] { rig.pause(); });
        rig.run(4800);
        REQUIRE(spans.size() == 2);
        for (std::size_t c = 0; c < 2; ++c) {
            INFO("output " << c + 1);
            const auto x = rig.out(c);
            const float input = x[settled], mixed = x[mark - 1];
            CHECK(input != 0);
            CHECK(x.back() == input);
            for (const std::int64_t from : spans)
                CHECK(std::all_of(x.begin() + from + (separate ? 0 : kRampMost),
                                  x.begin() + from + kUnplaced * kBlock,
                                  [&](float s) { return s == input; }));
            if (separate) {
                CHECK(
                    std::all_of(x.begin() + settled, x.end(), [&](float s) { return s == input; }));
                continue;
            }
            CHECK(mixed != input);
            CHECK(largestStep(x, spans[0]) <=
                  kSmoothStep * std::fabs(double(mixed) - double(input)));
        }
        if (separate) {
            const auto x = rig.out(2);
            const double level = double(x[mark - 1]);
            CHECK(level > 0.1);  // playing again after the seek
            CHECK(x.back() == 0);
            for (const std::int64_t from : spans) {
                const std::int64_t end = from + kUnplaced * kBlock;
                CHECK(x[end - 1] == 0);  // faded out, nothing replayed
                CHECK(largestStep(std::vector<float>(x.begin(), x.begin() + end), from) <=
                      kSmoothStep * level);
            }
        }
    }
}

TEST_CASE("an audition is added after the ramp, never attenuated by a stop" *
          doctest::description("rt")) {
    constexpr float kAudition = 0.25f;
    engine_fixture::ProcessTempDir dir("supple-transitions-", true);
    const fs::path file = dcFile(dir.path, kFile);
    auto voice = std::make_shared<AuditionVoice>();
    voice->left.assign(kFile, kAudition);
    voice->right = voice->left;
    for (const Variant& v : {kVariants[0], kVariants[1]}) {
        INFO(v.name);
        Rig rig(smoothing(v.options, true), dcSession(file, v.layout));
        REQUIRE(rig.engine.audition(voice) != 0);
        rig.run(4800);
        rig.play();
        rig.run(9600);
        const std::int64_t mark = rig.frame();
        rig.pause();
        rig.run(4800);
        const auto x = rig.out(0);
        const double before = double(x[mark - 1]);
        REQUIRE(before > double(kAudition) + 0.1);
        CHECK(x.back() == kAudition);
        CHECK(*std::min_element(x.begin() + mark, x.end()) == kAudition);
        CHECK(largestStep(x, mark) <= kSmoothStep * (before - double(kAudition)));
        CHECK(between(x, mark, double(kAudition), before) > kBlock);
    }
}
