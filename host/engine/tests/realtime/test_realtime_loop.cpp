// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The loop changed while the song plays: not heard, in the epoch that runs,
// wherever no executor has got past an end of it (docs/specs/realtime.md#transport),
// and exact from the change on where one may have.
#include <doctest/doctest.h>

#include "../../../../tests/file_platform.h"
#include "engine_test_access.h"
#include "realtime/realtime_support.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

constexpr double kRate = 48000.0;

double seconds(std::int64_t frames) { return double(frames) / kRate; }

void setLoop(Engine& engine, const LoopRange& loop) {
    engine.setLoop(seconds(loop.start), seconds(loop.end), loop.on);
}

std::string describe(const LoopRange& loop) {
    return loop.on ? std::to_string(loop.start) + " .. " + std::to_string(loop.end) : "off";
}

std::string describe(const EngineOptions& o, std::uint32_t block) {
    return std::string(o.anticipative ? "ahead" : "in the callback") + ", workers " +
           std::to_string(o.workers) + ", block " + std::to_string(block);
}

// What a relocation would cut: an echo that repeats a short note at 0 a second
// later, and a track that holds a note for four seconds. With `live`, the echo's
// track and another hear a keyboard nobody plays, so the callback runs them and
// the renderer the held note.
model::Session soundingSession(bool live) {
    const model::Session base = live ? echoSession(true, model::Monitor::On, true)
                                     : echoSession(false, model::Monitor::Off);
    model::EditTxn t(base, 3);
    const Id track = engine_fixture::addChannel(t);
    engine_fixture::addFx(t, track, engine_fixture::fxOf("com.suppleaudio.test.sine"));
    model::MidiSource src;
    src.sequence.ppq = 960;
    src.sequence.length = 8 * 960;
    src.sequence.notes = {{0, 8 * 960, 0, 67, 100, 0}};
    model::Take take;
    take.source = t.create(src);
    const Id tk = t.create(take);
    model::Item item;
    item.track = track;
    item.length = 8.0;
    item.takes = {tk};
    item.activeTake = tk;
    t.create(item);
    return t.commit().value();
}

struct Change {
    std::int64_t at;  // the device frame, on a callback's edge or the next
    LoopRange to;
};

struct Heard {
    std::vector<float> left;
    std::uint64_t epochs = 0;  // begun while it played
    TransportState end;
};

// The device's output over `frames`, playing from 0 under `first` and changing
// the loop on the way.
Heard play(const model::Session& s, const EngineOptions& options, std::uint32_t block,
           std::int64_t frames, const LoopRange& first, const std::vector<Change>& changes) {
    auto [pool, media, backend, engine] =
        ManualRig(options, {.sampleRate = kRate, .blockSize = block, .midiInputs = true},
                  keyboard({}, frames + block));
    REQUIRE(engine.load(s));
    REQUIRE(engine.awaitPlan());
    setLoop(engine, first);
    engine.play();
    const auto epoch = EngineTestAccess::epoch(engine);
    std::int64_t cycle = 0;
    const auto until = [&](std::int64_t frame) {
        const std::int64_t to = (frame + block - 1) / block;
        runCycles(engine, backend, options, to - cycle, block);
        cycle = to;
    };
    for (const Change& c : changes) {
        until(c.at);
        setLoop(engine, c.to);
        CHECK(engine.transport().loop == c.to);
        engine.service();
    }
    until(frames);
    CHECK(engine.anticipationMisses() == 0);
    CHECK(engine.processErrors() == 0);
    Heard out;
    out.epochs = EngineTestAccess::epoch(engine) - epoch;
    out.end = engine.transport();
    engine.stop();
    out.left = backend.capture().channels[0];
    out.left.resize(static_cast<std::size_t>(frames));
    return out;
}

}  // namespace

TEST_CASE("a loop changed while the song plays is not heard, and wraps as if it had been there" *
          doctest::description("rt")) {
    // Until an end is met every loop plays alike, so the reference is the song
    // under the last loop from its start. A relocation at the change would drop
    // the echo waiting in its line and start the held note afresh.
    constexpr std::int64_t kFrames = 130000;
    const LoopRange off;
    struct Case {
        std::string what;
        LoopRange first;
        std::vector<Change> changes;
        bool reached = true;  // else the reference needs none
    };
    const Case cases[] = {
        {"switched on", off, {{30000, {24000, 52800, true}}}},
        {"its end moved nearer", {0, 72000, true}, {{30000, {24000, 52800, true}}}},
        {"its end moved away", {12000, 52800, true}, {{35000, {24000, 77777, true}}}},
        {"switched off while the echo sounds", {24000, 72000, true}, {{49500, off}}},
        {"behind what plays", off, {{49500, {0, 24000, true}}}, false},
        {"changed again and again",
         {0, 48000, true},
         {{5000, off},
          {5000, {1, 90000, true}},
          {9000, {3000, 60001, true}},
          {40000, off},
          {41000, {24000, 60001, true}}}},
    };
    for (const bool live : {false, true}) {
        const model::Session s = soundingSession(live);
        for (const EngineOptions& options : kBothExecutors)
            for (const std::uint32_t block : {64u, 256u, 480u, 1024u})
                for (const Case& c : cases) {
                    if (options.workers > 0 && block != 256) continue;
                    const LoopRange last = c.changes.back().to;
                    INFO(c.what << ", " << describe(options, block) << ", live " << live);
                    const Heard want = play(s, options, block, kFrames, c.reached ? last : off, {});
                    const Heard got = play(s, options, block, kFrames, c.first, c.changes);
                    CHECK(got.epochs == 0);
                    CHECK(got.end.loop == last);
                    CHECK(got.end.sample == want.end.sample);
                    CHECK(maxDiff(got.left, 0, want.left, want.left.size()) == 0.0);
                    CHECK(peakOf(want.left, 48000, 54000) > peakOf(want.left, 90000, 96000));
                }
    }
}

TEST_CASE("a chain that runs ahead of the song takes a loop changed while it plays" *
          doctest::description("rt")) {
    // Its latency lets the instrument read 64 frames before they are heard, and
    // so past an end that near: such an end begins a new epoch, one after it does
    // not. The notes lie on both sides of the end and of the start.
    const model::Session s =
        compensatedTakeSession(1.0, {{0, 100}, {958, 200}, {1000, 700}, {1915, 40}, {1919, 300}});
    constexpr std::int64_t kFrames = 110000, kEnd = 48000;
    const LoopRange to{23999, kEnd, true};
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (const std::uint32_t block : {32u, 256u}) {
            const std::int64_t ahead = options.anticipative ? 9600 + 1024 + block : block;
            for (const std::int64_t before : {ahead + 400, std::int64_t{24000}}) {
                INFO(describe(options, block) << ", " << before << " frames before the end");
                const std::int64_t at = (kEnd - before) / block * block;
                const Heard want = play(s, options, block, kFrames, to, {});
                const Heard got = play(s, options, block, kFrames, {}, {{at, to}});
                CHECK(got.epochs == 0);
                CHECK(maxDiff(got.left, 0, want.left, want.left.size()) == 0.0);
            }
        }
}

namespace {

// A track that plays a file whose frame k holds (k + 1) / 2^20 from the start of
// the song, so what the device plays says where the song is. With `live`, a
// track with a keyboard nobody plays beside it, so the callback runs the master.
struct Ruler {
    static constexpr std::int64_t kFrames = 480000;
    std::filesystem::path dir = supple::test::uniqueTempDir("supple-loop-");
    model::Session session;

    explicit Ruler(bool live)
        : session(live ? keyboardSession() : model::Session::create(model::Project::linear())) {
        std::filesystem::create_directories(dir);
        audio::AudioData a;
        a.sampleRate = 48000;
        a.channels.assign(1, std::vector<float>(kFrames));
        for (std::size_t k = 0; k < kFrames; ++k) a.channels[0][k] = float(k + 1) / (1 << 20);
        const auto file = dir / "ruler.wav";
        REQUIRE(audio::writeWav(file, a));
        model::EditTxn t(session, 2);
        const Id track = engine_fixture::addChannel(t);
        model::Take take;
        take.source =
            t.create(model::MediaSource{file.generic_string(), "", "wav", 48000, 1, kFrames});
        const Id tk = t.create(take);
        model::Item item;
        item.track = track;
        item.length = 20.0;
        item.takes = {tk};
        item.activeTake = tk;
        t.create(item);
        session = t.commit().value();
        InstancePool pool = makePool();
        song =
            renderOffline(session, pool, {.startSeconds = 0, .endSeconds = 10, .projectDir = dir})
                .value()
                .audio.channels[0];
        REQUIRE(song[1] > song[0]);
    }
    ~Ruler() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    Ruler(const Ruler&) = delete;
    Ruler& operator=(const Ruler&) = delete;

    std::vector<float> song;
};

// Someone listening: where the song has to be, moved by each frame that was
// played under the loop asked for last. What the device got must be the song
// there, and silence where time stood still.
struct Listener {
    Engine& engine;
    DummyBackend& backend;
    const std::vector<float>& song;
    std::uint32_t block;
    std::function<void(std::int64_t)> callbacks;  // so many of the device's
    std::int64_t pos = 0;
    LoopRange loop{};
    std::int64_t wraps = 0, moved = 0;  // frames the song went on

    void run(std::int64_t cycles) {
        using Access = EngineTestAccess;
        const auto inEpoch = [&] {
            return Access::playedEpoch(engine) == Access::rtEpoch(engine)
                       ? Access::playedFrames(engine)
                       : 0;
        };
        for (; cycles > 0; --cycles) {
            const std::uint64_t entered = Access::rtEpoch(engine);
            // (A renderer waits for a device's thread to enter its epoch.)
            if (engine.options().anticipative &&
                (!backend.ownsThread() || entered == Access::epoch(engine)))
                REQUIRE(engine.awaitRendered(4096));
            const std::int64_t before = inEpoch();
            const auto at = static_cast<std::size_t>(backend.cycles() * block);
            callbacks(1);
            const std::int64_t n = inEpoch() - (Access::rtEpoch(engine) == entered ? before : 0);
            const auto& out = backend.capture().channels[0];
            for (std::uint32_t i = 0; i < block; ++i) {
                const float want = i < n ? song[static_cast<std::size_t>(pos)] : 0.0f;
                if (out[at + i] != want)
                    FAIL("frame " << i << " of " << n << " played in cycle " << at / block
                                  << ", song at " << pos << ": " << out[at + i] << ", not "
                                  << want);
                if (i >= n) continue;
                ++moved;
                const std::int64_t next = loop.next(pos, pos + 1);
                wraps += next != pos + 1;
                pos = next;
            }
            REQUIRE(engine.transport().sample == pos);
        }
    }
    void set(const LoopRange& to) {
        setLoop(engine, to);
        loop = to;
        CHECK(engine.transport().loop == to);
    }
};

// With `threaded`, the callback runs on the device's own thread, as often as it
// is granted, while this one goes on.
struct Gate {
    std::atomic<std::int64_t> granted{0};
};
struct RulerRig : private Gate, ManualRig {
    Listener listener;

    RulerRig(const Ruler& ruler, const EngineOptions& options, std::uint32_t block,
             std::int64_t frames, bool threaded = false)
        : ManualRig(withoutDeviceFades(options),
                    {.sampleRate = kRate, .blockSize = block, .inputs = 2, .midiInputs = true},
                    device(threaded, frames)),
          listener{engine, backend, ruler.song, block, [this, threaded](std::int64_t n) {
                       threaded ? whileRunning(n, [] {}) : backend.run(n);
                   }} {
        EngineTestAccess::patientRelocate(engine, threaded);
        REQUIRE(engine.load(ruler.session, ruler.dir));
        REQUIRE(engine.awaitPlan());
        REQUIRE(engine.outputLatency() == 0);
    }
    ~RulerRig() { granted.store(INT64_MAX / 2); }
    // `n` callbacks, and `meanwhile` here.
    template <class F>
    void whileRunning(std::int64_t n, F&& meanwhile) {
        granted.fetch_add(n);
        meanwhile();
        while (backend.cycles() < granted.load()) std::this_thread::yield();
    }

  private:
    DummyBackend::Options device(bool threaded, std::int64_t frames) {
        DummyBackend::Options o = keyboard({}, frames);
        if (!threaded) return o;
        o.mode = DummyBackend::Mode::Thread;
        o.input = [this](float* const*, std::uint32_t, std::uint32_t n, std::int64_t frame) {
            while (frame / n >= granted.load()) std::this_thread::yield();
        };
        return o;
    }
};

}  // namespace

TEST_CASE("a loop whose end is close, or was, wraps exactly there or not at all" *
          doctest::description("rt")) {
    // Distances from what is heard to the new end, or to the old one that is
    // taken away: within a callback, within what is rendered ahead, and at both
    // edges of the window where a new epoch is due.
    constexpr std::uint32_t kBlock = 256;
    for (const bool live : {false, true}) {
        const Ruler ruler(live);
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
            for (const std::int64_t away :
                 {1, 255, 256, 257, 1000, 9600, 10879, 10880, 10881, 20000})
                for (const bool switchedOff : {false, true}) {
                    INFO(describe(options, kBlock) << ", live " << live << ", the end " << away
                                                   << " away, switched off " << switchedOff);
                    RulerRig rig(ruler, options, kBlock, 200000);
                    Listener& l = rig.listener;
                    const LoopRange loop{3000, 25600 + away, true};
                    if (switchedOff) l.set(loop);
                    rig.engine.play();
                    l.run(100);
                    REQUIRE(l.pos == 25600);
                    const auto epoch = EngineTestAccess::epoch(rig.engine);
                    l.set(switchedOff ? LoopRange{} : loop);
                    rig.engine.service();
                    l.run(250);
                    const std::int64_t past = l.moved - 25600 - away;
                    CHECK(l.wraps == (switchedOff ? 0 : 1 + past / (loop.end - loop.start)));
                    const bool ahead = options.anticipative;
                    if (away == 20000) CHECK(EngineTestAccess::epoch(rig.engine) == epoch);
                    if (away < (ahead ? 9600 : 256))
                        CHECK(EngineTestAccess::epoch(rig.engine) == epoch + 1);
                    CHECK(rig.engine.anticipationMisses() == 0);
                }
    }
}

TEST_CASE("a loop an executor has got too far for is taken all the same" *
          doctest::description("rt")) {
    // Asked for as if the main thread had not seen how far the renderer is:
    // it refuses, plays on under the loop before, and the next service begins an
    // epoch with the new one.
    constexpr std::uint32_t kBlock = 256;
    for (const bool live : {false, true}) {
        const Ruler ruler(live);
        RulerRig rig(ruler, {.workers = 0}, kBlock, 200000);
        Listener& l = rig.listener;
        rig.engine.play();
        l.run(100);
        engine_fixture::settle(rig.engine);
        const auto epoch = EngineTestAccess::epoch(rig.engine);
        const LoopRange wanted{3000, l.pos + 5000, true};
        EngineTestAccess::askLoop(rig.engine, wanted);
        l.run(3);
        CHECK(EngineTestAccess::epoch(rig.engine) == epoch);
        while (EngineTestAccess::loopSeen(rig.engine) < EngineTestAccess::loopAsked(rig.engine))
            std::this_thread::yield();
        rig.engine.service();
        CHECK(EngineTestAccess::epoch(rig.engine) == epoch + 1);
        l.loop = wanted;
        l.run(200);
        CHECK(l.wraps == 2);
        // Refused once and done: nothing begins another epoch.
        rig.engine.service();
        CHECK(EngineTestAccess::epoch(rig.engine) == epoch + 1);
    }
}

TEST_CASE("a loop the renderer passes on too late is taken all the same" *
          doctest::description("rt")) {
    // Everything is live, so the callback waits for no one: it is past the end by
    // the time it hears of the loop.
    constexpr std::uint32_t kBlock = 256;
    const model::Session s = keyboardSession();
    auto [pool, media, backend, engine] =
        ManualRig({.workers = 0}, {.sampleRate = kRate, .blockSize = kBlock, .midiInputs = true},
                  keyboard({}, 0));
    REQUIRE(engine.load(s));
    REQUIRE(engine.awaitPlan());
    engine.play();
    REQUIRE(engine.awaitTransport());
    backend.run(100);
    engine_fixture::settle(engine);
    const auto epoch = EngineTestAccess::epoch(engine);
    const LoopRange wanted{3000, 20000, true};
    EngineTestAccess::passLoopFrom(engine, wanted, 19000);
    backend.run(1);
    CHECK(engine.transport().sample == 101 * kBlock);  // not from 3000
    engine.service();
    CHECK(EngineTestAccess::epoch(engine) == epoch + 1);
    CHECK(engine.transport().loop == wanted);
}

TEST_CASE("any loop, any time: every change is in force from the frame it was made at" *
          doctest::description("rt")) {
    constexpr std::uint32_t kBlock = 256;
    constexpr int kSteps = 150;
    for (const bool live : {false, true}) {
        const Ruler ruler(live);
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
            std::uint32_t random = live ? 9001 : 77;
            const auto pick = [&](std::int64_t from, std::int64_t to) {  // [from, to)
                random = random * 1664525u + 1013904223u;
                return from + static_cast<std::int64_t>((random >> 8) % std::uint64_t(to - from));
            };
            INFO(describe(options, kBlock) << ", live " << live);
            RulerRig rig(ruler, options, kBlock, kSteps * 40 * kBlock);
            Listener& l = rig.listener;
            // An end between what is heard and what may be rendered needs an epoch
            // of its own; no other change may take one.
            const auto closeBy = [&](const LoopRange& loop) {
                return loop.endsWithin(l.pos - 1, l.pos + (options.anticipative ? 10881 : 257));
            };
            int seamless = 0;
            rig.engine.play();
            for (int step = 0; step < kSteps; ++step) {
                INFO("step " << step << ", at " << l.pos << ", loop " << describe(l.loop));
                LoopRange to = l.loop;
                switch (pick(0, 8)) {
                    case 0:
                        to.on = false;
                        break;
                    case 1:  // its end just ahead
                        to = {std::max<std::int64_t>(0, l.pos - pick(-100, 9000)),
                              l.pos + pick(1, 700), true};
                        break;
                    case 2:  // in what is rendered
                        to = {pick(0, l.pos + 1), l.pos + pick(700, 11000), true};
                        break;
                    case 3:  // behind
                        to = {pick(0, 5000), pick(5000, 12000), true};
                        break;
                    case 4:  // the same end from elsewhere
                        to = {pick(0, 4000), std::max<std::int64_t>(to.end, 4001), true};
                        break;
                    default:
                        to = {pick(0, 60000), l.pos + pick(11000, 60000), true};
                }
                const bool clear = !closeBy(l.loop) && !closeBy(to);
                const auto epoch = EngineTestAccess::epoch(rig.engine);
                l.set(to);
                if (clear) CHECK(EngineTestAccess::epoch(rig.engine) == epoch);
                seamless += clear;
                if (pick(0, 4) == 0) l.set({pick(0, 30000), pick(30001, 90000), true});
                if (pick(0, 3) != 0) rig.engine.service();
                if (pick(0, 6) == 0) {  // a plan taken over in between
                    rig.engine.setMidiPreferences({}, {});
                    REQUIRE(rig.engine.load(ruler.session, ruler.dir));
                }
                if (l.pos > 300000 || pick(0, 20) == 0) {
                    l.pos = pick(0, 50000);
                    rig.engine.seek(seconds(l.pos));
                }
                if (pick(0, 15) == 0) {  // changed while it stands
                    rig.engine.pause();
                    l.run(2);
                    l.set({pick(0, 30000), pick(30001, 90000), true});
                    l.run(pick(0, 2));
                    rig.engine.play();
                }
                l.run(pick(1, 38));
            }
            CHECK(l.wraps > 20);
            CHECK(seamless > kSteps / 4);
            CHECK(rig.engine.anticipationMisses() == 0);
            CHECK(rig.engine.processErrors() == 0);
        }
    }
}

TEST_CASE("threaded device: a loop changed as the callback runs is taken, or asked for anew" *
          doctest::description("rt")) {
    // How far the executors are when a change reaches them differs from run to
    // run. Some are asked for without a look at it, so that the renderer has to
    // refuse them. While they run, what is heard must be the song going on or
    // wrapping by a loop asked for since; after that, the last one exactly.
    constexpr std::uint32_t kBlock = 128;
    constexpr int kSteps = 200;
    for (const bool live : {false, true}) {
        const Ruler ruler(live);
        for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
            INFO(describe(options, kBlock) << ", live " << live);
            RulerRig rig(ruler, options, kBlock, std::int64_t{kSteps} * 40 * kBlock, true);
            Listener& l = rig.listener;
            const auto& out = rig.backend.capture().channels[0];
            using Access = EngineTestAccess;
            std::uint32_t random = live ? 4242 : 17;
            const auto pick = [&](std::int64_t from, std::int64_t to) {  // [from, to)
                random = random * 1664525u + 1013904223u;
                return from + static_cast<std::int64_t>((random >> 8) % std::uint64_t(to - from));
            };
            rig.engine.play();
            l.run(1);
            std::int64_t wraps = 0;
            int refused = 0;
            for (int step = 0; step < kSteps; ++step) {
                INFO("step " << step << ", at " << l.pos << ", loop " << describe(l.loop));
                std::vector<LoopRange> asked{l.loop};
                const bool blind = step % 8 == 0;
                if (blind) asked.push_back({l.pos / 2, l.pos + 2500, true});
                for (std::int64_t n = blind ? 0 : pick(1, 4); n > 0; --n)
                    asked.push_back({std::max<std::int64_t>(0, l.pos - pick(-200, 3000)),
                                     l.pos + pick(200, 13000), pick(0, 6) != 0});
                // No more than is rendered, so that none is missed.
                std::int64_t cycles = 6;
                if (options.anticipative) {
                    REQUIRE(rig.engine.awaitRendered(4096));
                    cycles = std::clamp<std::int64_t>(rig.engine.renderedAhead() / kBlock, 1, 8);
                }
                auto at = static_cast<std::size_t>(rig.backend.cycles() * kBlock);
                rig.whileRunning(cycles, [&] {
                    for (std::size_t i = 1; i < asked.size(); ++i) {
                        if (blind || pick(0, 4) == 0)
                            Access::askLoop(rig.engine, asked[i]);
                        else
                            setLoop(rig.engine, asked[i]);
                        for (std::int64_t spin = pick(0, 2000); spin > 0; --spin)
                            std::atomic_signal_fence(std::memory_order_seq_cst);
                        if (pick(0, 2)) rig.engine.service();
                    }
                });
                // Until the last one is taken, a refusal answered with an epoch. The
                // renderer refuses before it says that it has seen one, and what it
                // took reaches the callback in its next cycle.
                for (bool settled = false; !settled;) {
                    const bool seen = !options.anticipative ||
                                      Access::loopSeen(rig.engine) >= Access::loopAsked(rig.engine);
                    if (options.anticipative &&
                        Access::rtEpoch(rig.engine) == Access::epoch(rig.engine))
                        REQUIRE(rig.engine.awaitRendered(kBlock));
                    rig.whileRunning(1, [] {});
                    const auto epoch = Access::epoch(rig.engine);
                    rig.engine.service();
                    const bool anew = Access::epoch(rig.engine) != epoch;
                    refused += anew;
                    settled = seen && !anew && Access::rtEpoch(rig.engine) == epoch;
                }
                const auto end = static_cast<std::size_t>(rig.backend.cycles() * kBlock);
                const auto wrapTo = [&](const auto& there) {
                    const auto wrapped = std::ranges::find_if(asked, [&](const LoopRange& loop) {
                        return loop.on && loop.end == l.pos && there(loop.start);
                    });
                    if (wrapped == asked.end()) {
                        std::string loops;
                        for (const LoopRange& loop : asked) loops += "\n  " + describe(loop);
                        const float heard = at < end ? out[at] : 0.0f;
                        FAIL("at "
                             << l.pos << " the song went on at "
                             << std::ranges::lower_bound(ruler.song, heard) - ruler.song.begin()
                             << ", where none of these has it:" << loops);
                    }
                    l.pos = wrapped->start;
                    ++wraps;
                };
                const auto songAt = [&](std::int64_t pos) {
                    return ruler.song[static_cast<std::size_t>(pos)];
                };
                for (; at < end; ++at) {
                    if (out[at] == 0.0f) continue;  // time stands still
                    if (out[at] != songAt(l.pos))
                        wrapTo([&](std::int64_t start) { return songAt(start) == out[at]; });
                    ++l.pos;
                }
                const TransportState now = rig.engine.transport();
                if (now.sample != l.pos)
                    wrapTo([&](std::int64_t start) { return start == now.sample; });
                l.loop = asked.back();
                CHECK(now.loop == l.loop);
                if (l.pos > 400000) {
                    l.pos = pick(0, 9000);
                    rig.engine.seek(seconds(l.pos));
                }
                l.run(pick(1, 24));
            }
            CHECK(wraps + l.wraps > 20);
            if (options.anticipative) CHECK(refused > 0);
            CHECK(rig.engine.anticipationMisses() == 0);
            CHECK(rig.engine.processErrors() == 0);
        }
    }
}
