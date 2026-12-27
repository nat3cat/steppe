// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Modulation routes into a clip's take chain (ADR-0096; automation.md, "FX of
// a take"): the incoming clip's chain starts with its input, and a route moves
// it from that frame on at any block size. The route changes nothing else.
#include <supple/test/result.h>
#include <cmath>

#include "engine_test_access.h"
#include "launcher/clip_player_support.h"
#include "supple/params/params.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

namespace {

// rk_1 on tr_1 (its Out uncabled, silent): Transport's `playing`, 1 while
// playing, into the Mod Out mo_2's in_1.
void modulators(Project& p) {
    p.run("rack.add", R"({"track": "tr_1"})");                        // rk_1, mo_1 its Out
    p.run("module.add", R"({"rack": "rk_1", "type": "mod_out"})");    // mo_2
    p.run("module.add", R"({"rack": "rk_1", "type": "transport"})");  // mo_3
    p.run("cable.add", R"({"from": "mo_3.playing", "to": "mo_2.in_1"})");
}

// A plug-in added to `clip`'s take chain; its id.
std::string takeFx(Project& p, const char* clip, const char* plugin) {
    auto fx = json::Value::object({{"take", takeOf(p, clip)}, {"plugin", plugin}});
    return p.runArgs("fx.add", fx)["fx"].asString();
}

// A route from mo_2.in_1 into `fx`'s gain; its id.
std::string route(Project& p, const std::string& fx, double depth, bool enabled = true) {
    json::Value add = j(R"({"source": {"module": "mo_2", "input": "in_1"}})");
    add["target"] = json::Value::object();
    add["target"]["fx"] = fx;
    add["target"]["param"] = "gain";
    add["depth"] = depth;
    const std::string id = p.runArgs("modulation.add", add)["modulation"].asString();
    if (!enabled) {
        auto off = json::Value::object({{"modulation", id}, {"enabled", false}});
        p.runArgs("modulation.set", off);
    }
    return id;
}

void removeRoute(Project& p, const std::string& id) {
    auto args = json::Value::object({{"modulation", id}});
    p.runArgs("modulation.remove", args);
}

// The gain fixture's level at -6 dB moved by `clapOffset`, as
// test_modulation_engine.cpp computes it.
double gainAt(double clapOffset) {
    params::ParamSpec spec;
    spec.type = params::Type::Float;
    spec.unit = units::Unit::dB;
    spec.min = -60;
    spec.max = 12;
    const double db =
        params::fromClap(spec, std::clamp(params::toClap(spec, -6) + clapOffset, 0.0, 1.0));
    return std::pow(10.0, db / 20.0);
}

}  // namespace

TEST_CASE("a modulated clip chain: a MIDI clip's switch ends its notes where it did") {
    // Two MIDI clips, each playing through a sine, a gain and a tremolo
    // counted from its reset in its take chain, and a route (disabled: it
    // moves nothing) into the second's gain. The switch from the first to the
    // second ends the first's notes and starts the second's plug-ins where it
    // does with no route at all, at any block size.
    Project p;
    modulators(p);
    p.run("clip.add", R"({"track": "tr_1", "scene": "sc_1", "notation": "voice a; 1: C3:w"})");
    p.run("clip.add", R"({"track": "tr_1", "scene": "sc_2", "notation": "voice b; 1: E3:w"})");
    std::string gain;
    for (const char* clip : {"cl_1", "cl_2"}) {
        takeFx(p, clip, "com.suppleaudio.test.sine");
        gain = takeFx(p, clip, "com.suppleaudio.test.gain");  // cl_2's last
        takeFx(p, clip, "com.suppleaudio.test.tremolo");
    }
    const std::vector<LaunchLogEntry> log = {launch(kBeat + 5, "cl_1"),
                                             launch(3 * kBeat + 11, "cl_2"),
                                             back(5 * kBeat, LaunchLogEntry::Action::Stop)};
    const std::string r = route(p, gain, 0.3, false);
    std::vector<std::vector<float>> routed;
    for (const std::uint32_t block : {37u, 128u, 512u}) routed.push_back(p.render(3.0, log, block));
    removeRoute(p, r);
    std::size_t k = 0;
    for (const std::uint32_t block : {37u, 128u, 512u}) {
        INFO("block " << block);
        const auto plain = p.render(3.0, log, block);
        CHECK(plain[std::size_t(3 * kBeat + 10)] != 0.0f);  // cl_1 sounds to the switch
        CHECK(routed[k] == plain);
        ++k;
    }
}

TEST_CASE("a modulated clip chain: relaunching the playing audio clip leaves no gap") {
    // The playing clip relaunched: its chain is already active and is not
    // entered again, and its input runs to the switch, so the pass before
    // it is heard to its last frame, as with no route.
    Project p;
    modulators(p);
    auto args = j(R"({"track": "tr_1", "scene": "sc_1"})");
    args["audio_file"] = p.ramp("ramp.wav", 96000).string();
    p.runArgs("clip.add", args);  // cl_1
    const std::string gain = takeFx(p, "cl_1", "com.suppleaudio.test.gain");
    const std::vector<LaunchLogEntry> log = {launch(kBeat, "cl_1"), launch(2 * kBeat + 77, "cl_1")};
    const std::string r = route(p, gain, 0.3, false);
    std::vector<std::vector<float>> routed;
    for (const std::uint32_t block : {37u, 128u, 512u}) routed.push_back(p.render(2.0, log, block));
    removeRoute(p, r);
    std::size_t k = 0;
    for (const std::uint32_t block : {37u, 128u, 512u}) {
        INFO("block " << block);
        const auto plain = p.render(2.0, log, block);
        // The first pass to the frame before the relaunch (its crossfade
        // into the new pass starts at the switch).
        for (std::int64_t t = 2 * kBeat + 77 - 40; t < 2 * kBeat + 77; ++t)
            REQUIRE(routed[k][std::size_t(t)] == rampAt(t - kBeat));
        CHECK(routed[k] == plain);
        ++k;
    }
}

TEST_CASE("a route into a clip's take FX moves it from the launch's first frame") {
    // A clip of constant 0.5 through the gain at -6 dB, launched off the
    // 32-frame grid: the route's offset (Transport playing x -0.25) is on
    // the plug-in from the anchor itself, at every block size. The launch fades in
    // over 5 ms, so its first frames are compared with the same launch
    // unrouted: the ratio is the route's from the first frame that sounds.
    Project p;
    modulators(p);
    audio::AudioData half;
    half.sampleRate = 48000;
    half.channels.assign(1, std::vector<float>(96000, 0.5f));
    const fs::path file = p.root / "half.wav";
    REQUIRE(audio::writeWav(file, half));
    auto args = j(R"({"track": "tr_1", "scene": "sc_1"})");
    args["audio_file"] = file.string();
    p.runArgs("clip.add", args);  // cl_1
    const std::string gain = takeFx(p, "cl_1", "com.suppleaudio.test.gain");
    auto level = json::Value::object({{"fx", gain}, {"values", j(R"({"gain": -6})")}});
    p.runArgs("fx.param.set", level);
    constexpr std::int64_t kAt = kBeat + 7;
    const std::vector<LaunchLogEntry> log = {launch(kAt, "cl_1")};
    const auto plain = p.render(1.0, log, 512);
    route(p, gain, -0.25);
    const auto at512 = p.render(1.0, log, 512);
    CHECK(at512[std::size_t(kAt - 1)] == 0.0f);
    const double ratio = gainAt(-0.25) / gainAt(0);
    for (std::int64_t t = kAt + 1; t <= kAt + 240; ++t) {
        INFO("frame " << t);
        REQUIRE(plain[std::size_t(t)] > 0.0f);
        REQUIRE(double(at512[std::size_t(t)]) ==
                doctest::Approx(double(plain[std::size_t(t)]) * ratio).epsilon(1e-4));
    }
    CHECK(double(at512[std::size_t(kAt + 3000)]) ==
          doctest::Approx(0.5 * gainAt(-0.25)).epsilon(1e-4));
    for (const std::uint32_t block : {37u, 128u}) {
        INFO("block " << block);
        CHECK(p.render(1.0, log, block) == at512);
    }
}

// --- The live launch path ---

namespace {

// tr_1's launches at 113 BPM, so a bar (101946.9 frames) and the anchors
// quantized to it fall off the 32-frame grid.
void offGrid(Project& p) { p.run("tempo.set", R"({"points": [{"beat": 0, "bpm": 113}]})"); }

// The whole mix offline, replaying `log`.
std::vector<float> mixOf(Project& p, const model::Session& s, double seconds,
                         const std::vector<LaunchLogEntry>& log, std::uint32_t block) {
    InstancePool pool = makePool();
    OfflineSettings settings;
    settings.endSeconds = seconds;
    settings.blockSize = block;
    settings.projectDir = p.app->projectDir();
    settings.launches = log;
    auto r = requireValue(renderOffline(s, pool, settings));
    return r.audio.channels[0];
}

// A clip of constant 0.5 on tr_1 through the gain at -6 dB, a route from
// Transport's `playing` (x depth) on that gain.
std::string halfClip(Project& p, const char* scene, double depth) {
    audio::AudioData half;
    half.sampleRate = 48000;
    half.channels.assign(1, std::vector<float>(96000, 0.5f));
    const fs::path file = p.root / (std::string("half-") + scene + ".wav");
    REQUIRE(audio::writeWav(file, half));
    auto args = j(R"({"track": "tr_1"})");
    args["scene"] = scene;
    args["audio_file"] = file.string();
    const std::string clip = p.runArgs("clip.add", args)["clip"].asString();
    const std::string gain = takeFx(p, clip.c_str(), "com.suppleaudio.test.gain");
    auto level = json::Value::object({{"fx", gain}, {"values", j(R"({"gain": -6})")}});
    p.runArgs("fx.param.set", level);
    route(p, gain, depth);
    return clip;
}

}  // namespace

TEST_CASE("a modulated clip chain launched live plays as the replay of its log" *
          doctest::description("rt")) {
    // An audio clip launched live on an off-grid bar and relaunched a bar
    // later: the replay of the executors' own log starts the chain at the same
    // frame, so real time equals the offline render, in both executors, at 128
    // and 512.
    Project p;
    modulators(p);
    offGrid(p);
    halfClip(p, "sc_1", -0.25);  // cl_1, mr_1
    const model::Session s = p.app->head();
    p.run("modulation.set", R"({"modulation": "mr_1", "enabled": false})");
    const model::Session unrouted = p.app->head();
    const std::int64_t frames = 48000 * 5 + 8192;
    for (const std::uint32_t block : {128u, 512u})
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
            INFO("block " << block << ", anticipative " << options.anticipative);
            const Live live =
                playLive(s, p.app->projectDir(), options, block, frames,
                         {{4000 / block, {request("tr_1", "cl_1")}},
                          {(101947 + 50000) / std::int64_t(block), {request("tr_1", "cl_1")}}});
            INFO(live.report);
            REQUIRE(live.log.size() == 2);
            CHECK(live.log[0].anchorSample % 32 != 0);
            const auto offline = mixOf(p, s, 5.0, live.log, block);
            CHECK(maxDiff(live.left, live.latency, offline, 48000 * 5) == 0.0);
            // The route moves it from the launch's anchor.
            const auto at = std::size_t(live.log[0].anchorSample + 1000);
            CHECK(offline[at] != mixOf(p, unrouted, 5.0, live.log, block)[at]);
        }
}

TEST_CASE("a modulated MIDI clip switch plays live as the replay of its log" *
          doctest::description("rt")) {
    // cl_1 to cl_2, each through a sine and a gain, a route on cl_2's gain:
    // the switch is live where the replay has it. At 112 BPM bars 2 and 3 (102857, 205714) are off
    // the block grid, and each clip's first note sounds (their anchors round down).
    Project p;
    modulators(p);
    p.run("tempo.set", R"({"points": [{"beat": 0, "bpm": 112}]})");
    p.run("clip.add", R"({"track": "tr_1", "scene": "sc_1", "notation": "voice a; 1: C3:w"})");
    p.run("clip.add", R"({"track": "tr_1", "scene": "sc_2", "notation": "voice b; 1: E3:w"})");
    std::string gain;
    for (const char* clip : {"cl_1", "cl_2"}) {
        takeFx(p, clip, "com.suppleaudio.test.sine");
        gain = takeFx(p, clip, "com.suppleaudio.test.gain");
    }
    route(p, gain, 0.3);
    const model::Session s = p.app->head();
    const std::int64_t frames = 48000 * 5 + 8192;
    for (const std::uint32_t block : {128u, 512u})
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
            INFO("block " << block << ", anticipative " << options.anticipative);
            const Live live =
                playLive(s, p.app->projectDir(), options, block, frames,
                         {{4000 / block, {request("tr_1", "cl_1")}},
                          {(102857 + 50000) / std::int64_t(block), {request("tr_1", "cl_2")}}});
            INFO(live.report);
            REQUIRE(live.log.size() == 2);
            CHECK(live.log[1].anchorSample % 32 != 0);  // off the grid
            const auto replay = mixOf(p, s, 5.0, live.log, block);
            double peak = 0;  // not silence against silence
            for (std::size_t f = std::size_t(live.log[1].runningFrame); f < replay.size(); ++f)
                peak = std::max(peak, std::fabs(double(replay[f])));
            CHECK(peak > 0.01);
            CHECK(maxDiff(live.left, live.latency, replay, 48000 * 5) == 0.0);
        }
}

TEST_CASE("a render without launches keeps a node's item-chain route live") {
    // tr_1 holds an item and a clip, each through a modulated gain. A render
    // without launches drops the clip chains (dropClipChains) and leaves the
    // clip's route unplayed; the item's route still moves the item, with no
    // inert warning.
    Project p;
    modulators(p);
    halfClip(p, "sc_1", 0.3);  // cl_1, its route mr_1
    auto item = j(R"({"track": "tr_1", "bar": 1})");
    item["audio_file"] = (p.root / "half-sc_1.wav").string();
    const auto added = p.runArgs("item.add", item);
    auto fx = json::Value::object(
        {{"take", added.find("take")->asString()}, {"plugin", "com.suppleaudio.test.gain"}});
    const std::string gain = p.runArgs("fx.add", fx)["fx"].asString();
    const std::string itemRoute = route(p, gain, -0.25);
    const auto rendered = [&](const model::Session& s) {
        InstancePool pool = makePool();
        OfflineSettings settings;
        settings.endSeconds = 1.0;
        settings.projectDir = p.app->projectDir();
        return requireValue(renderOffline(s, pool, settings));
    };
    const auto live = rendered(p.app->head());
    for (const std::string& w : live.warnings) {
        INFO(w);
        CHECK(w.find(itemRoute) == std::string::npos);
    }
    auto off = json::Value::object({{"modulation", itemRoute}, {"enabled", false}});
    p.runArgs("modulation.set", off);
    CHECK(rendered(p.app->head()).audio.channels[0][24000] != live.audio.channels[0][24000]);
}

namespace {

// A live run at block 32 that launches cl_1 on the next bar and pauses in the
// block after the one in which its clip chain's input has taken it, before the
// switch's block; it plays again 300 cycles later and the launch, not heard, is
// placed again. With `seekTo` (song samples) it seeks there instead, playing on.
struct StoppedEarly {
    std::vector<float> out;
    std::uint32_t latency = 0;
    std::int64_t paused = 0, resumed = 0;  // cycles
    std::int64_t from = 0;                 // the song sample it went on from
    std::vector<LaunchLogEntry> log;
    std::uint64_t epochBefore = 0, misses = 0, errors = 0;
    // The launch is on its way to tr_1's node just before the stop, and after
    // it (stopped, its take-back done).
    bool comingBefore = false, comingAfter = true;
};
const detail::Node& firstTrack(const Engine& engine) {
    for (const detail::Node& n : EngineTestAccess::latestPlan(engine).nodes)
        if (n.id == id("tr_1")) return n;
    FAIL("tr_1 isn't played");
    std::abort();
}
StoppedEarly stoppedEarly(const model::Session& s, const fs::path& dir,
                          const EngineOptions& options, std::int64_t seekTo) {
    constexpr std::uint32_t kBlock = 32;
    const std::int64_t frames = 48000 * 6;
    InstancePool pool = makePool();
    MediaCache media;
    DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = frames});
    Engine engine(pool, media, withoutDeviceFades(options));
    REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = kBlock}));
    REQUIRE(engine.load(s, dir));
    engine.play();
    std::int64_t done = 0;
    const auto run = [&](std::int64_t until) {
        if (until <= done) return;
        if (options.anticipative)
            runAheadOnState(engine, backend, until - done, kBlock);
        else
            backend.run(until - done);
        done = until;
        engine.service();
    };
    run(100);
    const LaunchRequest first = request("tr_1", "cl_1");
    const auto placed =
        requireValue(engine.launch(std::span(&first, 1), model::LaunchQuantize::Bar));
    // The block in which its input takes it, then stop: the switch's has not run.
    const detail::Node& track = firstTrack(engine);
    const std::int64_t at = placed.stream + track.timelineShift, taken = at - track.launchLead;
    REQUIRE(taken / kBlock < at / kBlock);
    StoppedEarly out;
    out.paused = taken / kBlock + 1;
    run(out.paused);
    out.comingBefore = firstTrack(engine).launch.next.on;
    out.epochBefore = EngineTestAccess::epoch(engine);
    if (seekTo >= 0) {
        engine.seek(double(seekTo) / 48000);
        out.resumed = done;
        out.from = seekTo;
        run(done + 1);
        out.comingAfter = firstTrack(engine).launch.next.on;
    } else {
        engine.pause();
        run(done + 300);
        out.comingAfter = firstTrack(engine).launch.next.on;
        engine.play();
        out.resumed = done;
        out.from = out.paused * kBlock;
    }
    run(frames / kBlock);
    out.misses = engine.anticipationMisses();
    out.latency = engine.outputLatency();
    out.log = engine.launchLog();
    engine.stop();
    out.errors = engine.processErrors();
    out.out = backend.capture().channels[0];
    return out;
}

// The mix offline from `start` seconds for `frames`, replaying `log`.
std::vector<float> mixFrom(Project& p, const model::Session& s, double start, std::size_t frames,
                           const std::vector<LaunchLogEntry>& log) {
    InstancePool pool = makePool();
    OfflineSettings settings;
    settings.startSeconds = start;
    settings.endSeconds = start + double(frames) / 48000 + 0.05;
    settings.blockSize = 32;
    settings.projectDir = p.app->projectDir();
    settings.launches = log;
    auto r = requireValue(renderOffline(s, pool, settings));
    return r.audio.channels[0];
}

}  // namespace

TEST_CASE(
    "a stop or a seek between a clip chain's input and its switch takes the launch back, in both "
    "executors" *
    doctest::description("rt")) {
    // cl_1 (constant 0.5 through a routed gain, a latent one and a tremolo
    // counted from its reset) launched on an off-grid bar; the transport paused,
    // or sought to song sample 24000 while playing, after the chain's input has
    // taken the clip and before its switch. The switch was not heard, so the
    // launch is taken back (the undo record carries what is on its way) and
    // placed again: nothing of the first is left coming in, which would keep the
    // chain running, not reset, until the second. What plays then is its log's
    // replay, for two seconds.
    Project p;
    modulators(p);
    offGrid(p);
    halfClip(p, "sc_1", -0.25);  // cl_1, mr_1
    auto latent = j(R"({"patch": {"params": {"latency": "short"}}})");
    latent["fx"] = takeFx(p, "cl_1", "com.suppleaudio.test.gain");
    p.runArgs("fx.patch.merge", latent);
    (void)takeFx(p, "cl_1", "com.suppleaudio.test.tremolo");
    const model::Session s = p.app->head();
    for (const std::int64_t seekTo : {std::int64_t{-1}, std::int64_t{24000}})
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
            INFO("seek to " << seekTo << ", anticipative " << options.anticipative);
            const StoppedEarly live = stoppedEarly(s, p.app->projectDir(), options, seekTo);
            CHECK(live.errors == 0);
            CHECK(live.misses == 0);
            // (The renderer has switched already.)
            if (!options.anticipative) CHECK(live.comingBefore);
            CHECK_FALSE(live.comingAfter);
            // Logged once, in the new epoch: placed again.
            INFO(describe(live.log));
            REQUIRE(live.log.size() == 1);
            CHECK(live.log[0].epoch > live.epochBefore);
            const std::size_t n = 96000;
            const auto offline = mixFrom(p, s, double(live.from) / 48000, n, live.log);
            const std::size_t at = live.latency + std::size_t(live.resumed * 32);
            CHECK(std::any_of(offline.begin(), offline.end(), [](float v) { return v != 0.0f; }));
            INFO(differences(live.out, at, offline, n));
            CHECK(maxDiff(live.out, at, offline, n) == 0.0);
        }
}

namespace {

// tr_1 holds an item at `bar` (a constant 0.5, six seconds) whose take runs
// through the gain fixture at -6 dB, routed -0.25 from Transport's playing.
std::string itemChain(Project& p, int bar) {
    modulators(p);
    audio::AudioData half;
    half.sampleRate = 48000;
    half.channels.assign(1, std::vector<float>(48000 * 6, 0.5f));
    const fs::path file = p.root / "item-half.wav";
    REQUIRE(audio::writeWav(file, half));
    auto item = j(R"({"track": "tr_1"})");
    item["bar"] = bar;
    item["audio_file"] = file.string();
    const auto added = p.runArgs("item.add", item);
    auto fx = json::Value::object(
        {{"take", added.find("take")->asString()}, {"plugin", "com.suppleaudio.test.gain"}});
    const std::string gain = p.runArgs("fx.add", fx)["fx"].asString();
    auto level = json::Value::object({{"fx", gain}, {"values", j(R"({"gain": -6})")}});
    p.runArgs("fx.param.set", level);
    return route(p, gain, -0.25);
}

}  // namespace

TEST_CASE(
    "an item's modulated take chain from a locate off the grid plays as offline, after a seek "
    "while playing or a pause, seek and play, in both executors" *
    doctest::description("rt")) {
    // A locate starts a run for the take chains too (restartModulation): the
    // take FX is sent its routes' sums at the run's first frame, as an
    // offline render from there does.
    Project p;
    (void)itemChain(p, 1);
    const model::Session s = p.app->head();
    const std::vector<std::int64_t> to = {145360, 145375, 145376, 145377, 96011, 96031};
    constexpr std::int64_t kSeg = 2048;
    for (const std::uint32_t block : {37u, 128u}) {
        std::vector<std::vector<float>> offline;
        auto pool = makePool();
        for (const std::int64_t x : to) {
            OfflineSettings settings;
            settings.startSeconds = double(x) / 48000.0;
            settings.endSeconds = double(x + kSeg) / 48000.0;
            settings.blockSize = block;
            settings.projectDir = p.app->projectDir();
            auto r = requireValue(renderOffline(s, pool, settings));
            offline.push_back(r.audio.channels[0]);
        }
        for (const bool stopped : {false, true})
            for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
                INFO("block " << block << ", anticipative " << options.anticipative << ", "
                              << (stopped ? "pause, seek, play" : "seek while playing"));
                const std::int64_t cycles = (kSeg + block - 1) / block + 2;
                constexpr std::int64_t kStopped = 3;
                const std::int64_t each = cycles + (stopped ? 2 * kStopped : 0);
                auto [rtPool, media, backend, engine] = ManualRig(
                    withoutDeviceFades(options), {.sampleRate = 48000, .blockSize = block},
                    {.captureFrames =
                         std::int64_t(block) * (cycles + each * std::int64_t(to.size()))});
                REQUIRE(engine.load(s, p.app->projectDir()));
                REQUIRE(engine.awaitPlan());
                std::int64_t done = 0;
                const auto run = [&](std::int64_t n) {
                    if (options.anticipative)
                        runAheadOnState(engine, backend, n, block);
                    else
                        backend.run(n);
                    done += n;
                };
                engine.play();
                run(cycles);
                const std::size_t latency = engine.outputLatency();
                for (std::size_t k = 0; k < to.size(); ++k) {
                    INFO("to " << to[k] << " (" << to[k] % 32 << " past the grid)");
                    if (stopped) {
                        engine.pause();
                        run(kStopped);
                        engine.seek(double(to[k]) / 48000.0);
                        run(kStopped);
                        engine.play();
                    } else {
                        engine.seek(double(to[k]) / 48000.0);
                    }
                    const std::size_t at = std::size_t(block) * std::size_t(done) + latency;
                    run(cycles);
                    const auto& out = backend.capture().channels[0];
                    INFO(differences(out, at, offline[k], std::size_t(kSeg) - latency));
                    CHECK(maxDiff(out, at, offline[k], std::size_t(kSeg) - latency) == 0.0);
                }
                engine.stop();
                CHECK(engine.processErrors() == 0);
                CHECK(engine.anticipationMisses() == 0);
            }
    }
}

namespace {
// Whether every take chain stage on tr_1 has consumed its run's start.
bool takeRunStartsConsumed(const Engine& engine) {
    for (const detail::Node& n : EngineTestAccess::latestPlan(engine).nodes)
        if (n.id == id("tr_1"))
            for (const detail::TakeChain& tc : n.takeChains)
                for (const detail::Stage& st : tc.chain)
                    if (st.modRunStart) return false;
    return true;
}
}  // namespace

TEST_CASE(
    "an item's modulated take chain entered while playing is sent its routes at its onset and "
    "plays as offline; a take chain that does not run consumes a run's start" *
    doctest::description("rt")) {
    // At 113 BPM the item on bar 3 starts off the grid (song sample 203894).
    // Its chain starts at its onset, which is routed, live and offline alike, in
    // both executors. Before the onset, the item's
    // chain and the idle clip cl_1's chain do not run: each consumes the run's
    // start a play start or a seek gives it (skipModulation), so a chain that
    // first runs in a plan an adoption brings keeps to the grid (no test
    // reached the take chains' skips). The flags are read in-callback, on this
    // thread.
    Project p;
    offGrid(p);
    (void)itemChain(p, 3);
    halfClip(p, "sc_1", -0.25);  // cl_1, idle: never launched
    const model::Session s = p.app->head();
    const double routed = 0.5 * gainAt(-0.25);
    constexpr std::uint32_t kB = 16;
    const std::int64_t frames = 48000 * 6;
    InstancePool pool = makePool();
    OfflineSettings settings;
    settings.endSeconds = double(frames) / 48000.0;
    settings.blockSize = kB;
    settings.projectDir = p.app->projectDir();
    auto offline = requireValue(renderOffline(s, pool, settings));
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        INFO("anticipative " << options.anticipative);
        auto [rtPool, media, backend, engine] =
            ManualRig(options, {.sampleRate = 48000, .blockSize = kB}, {.captureFrames = frames});
        REQUIRE(engine.load(s, p.app->projectDir()));
        REQUIRE(engine.awaitPlan());
        engine.play();
        const auto run = [&](std::int64_t n) {
            if (options.anticipative)
                runAheadOnState(engine, backend, n, kB);
            else
                backend.run(n);
        };
        run(100);
        if (!options.anticipative) CHECK(takeRunStartsConsumed(engine));
        const std::int64_t cycles = frames / kB - 256;
        run(cycles - 100);
        const std::size_t latency = engine.outputLatency();
        const auto& out = backend.capture().channels[0];
        std::size_t entry = latency;
        while (entry < out.size() && out[entry] == 0.0f) ++entry;
        REQUIRE(entry < out.size());
        INFO("entry at song " << entry - latency);
        CHECK((entry - latency) % 32 != 0);  // the item starts off the grid
        CHECK(std::fabs(double(out[entry]) - routed) < 1e-6);
        const std::size_t n = std::size_t(cycles * kB) - latency - 4096;
        INFO(differences(out, latency, offline.audio.channels[0], n));
        CHECK(maxDiff(out, latency, offline.audio.channels[0], n) == 0.0);
        if (!options.anticipative) {
            // A seek while playing to before the item: consumed again.
            engine.seek(1.0);
            run(1);
            CHECK(takeRunStartsConsumed(engine));
        }
        engine.stop();
        CHECK(engine.processErrors() == 0);
    }
}

TEST_CASE(
    "a modulated clip chain that starts again at a play start is sent its routes at its first "
    "frame, as offline, in both executors" *
    doctest::description("rt")) {
    // cl_1 playing through its routed gain from off the grid; a pause there;
    // then a play, with or without tr_1 returned to the arrangement while
    // stopped (its chain then fades out from the play start). A play start is
    // a run's start for the clip chains too (restartModulation): the epoch
    // from it plays as its log replays from that song sample. Without, the
    // chain keeps what it was sent before the pause (red in all four cases).
    Project p;
    modulators(p);
    halfClip(p, "sc_1", -0.25);  // cl_1
    const model::Session s = p.app->head();
    constexpr std::uint32_t kB = 32;
    for (const bool toArrangement : {false, true})
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
            INFO("anticipative " << options.anticipative << ", "
                                 << (toArrangement ? "to the arrangement" : "cl_1 on"));
            const std::int64_t frames = 48000 * 4;
            InstancePool pool = makePool();
            MediaCache media;
            DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = frames});
            Engine engine(pool, media, withoutDeviceFades(options));
            REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = kB}));
            REQUIRE(engine.load(s, p.app->projectDir()));
            std::int64_t done = 0;
            const auto run = [&](std::int64_t n) {
                if (options.anticipative)
                    runAheadOnState(engine, backend, n, kB);
                else
                    backend.run(n);
                done += n;
                engine.service();
            };
            // From off the grid (31 past it), so the pause and the play
            // start are too.
            engine.seek(double(24031) / 48000.0);
            engine.play();
            run(20);
            const LaunchRequest r = request("tr_1", "cl_1");
            REQUIRE(engine.launch(std::span(&r, 1), model::LaunchQuantize::None));
            run(400);
            engine.pause();
            run(20);
            const std::uint64_t before = EngineTestAccess::epoch(engine);
            REQUIRE(engine.awaitTransport());
            const std::int64_t song = engine.transport().sample;
            REQUIRE(song % 32 == 31);
            if (toArrangement) {
                const LaunchRequest back = backTo("tr_1");
                REQUIRE(engine.launch(std::span(&back, 1), model::LaunchQuantize::None));
            }
            engine.play();
            const std::int64_t from = done;
            run(200);
            // cl_1 carried in, then the return (logged while stopped, at the
            // play start's song sample), both at the replay's frame 0.
            const auto& log = engine.launchLog();
            REQUIRE(!log.empty());
            REQUIRE(log.front().action == LaunchLogEntry::Action::Clip);
            std::vector<LaunchLogEntry> resumed{log.front()};
            if (toArrangement) {
                REQUIRE(log.size() == 2);
                CHECK(log[1].action == LaunchLogEntry::Action::Arrangement);
                CHECK(log[1].anchorSample == song);
                resumed.push_back(log[1]);
            }
            CHECK(log.size() == resumed.size());
            for (LaunchLogEntry& e : resumed) {
                e.runningFrame = 0;
                e.epoch = before + 1;
            }
            const std::uint32_t latency = engine.outputLatency();
            engine.stop();
            const std::size_t n = 4096;
            const auto offline = mixFrom(p, s, double(song) / 48000, n, resumed);
            const auto& out = backend.capture().channels[0];
            const std::size_t at = latency + std::size_t(from * kB);
            INFO(describe(engine.launchLog()));
            INFO(describe(resumed));
            INFO(differences(out, at, offline, n));
            CHECK(maxDiff(out, at, offline, n) == 0.0);
        }
}
