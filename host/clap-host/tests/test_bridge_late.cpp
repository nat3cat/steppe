// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A bridge that misses a live deadline, and what its plug-in is told afterwards.
#include <doctest/doctest.h>
#include <sys/mman.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

#include "../src/bridge_transport.h"
#include "../src/remote_instance.h"
#include "host_fixture.h"
#include "scripted_bridge.h"
#include "supple/host/bridge.h"
#include "supple/host/bridge_live.h"
#include "supple/host/instance.h"

using namespace supple;
using namespace supple::host;

namespace {
// A scripted bridge audio thread for the live path (ADR-0081). It answers the
// requests it receives in turn, the n-th (from 1) only once `allowed` >= n.
// The gate is an atomic, so nothing depends on timing: a call made under a
// deadline already past is late exactly when the peer holds its request.
using Outcome = Instance::ProcessResult;
struct GatedPeer {
    bridge::Layout layout{64, 2, 2};
    bridge::Header* header = nullptr;
    std::unique_ptr<RemoteInstance> instance;
    std::atomic<bool> quit{false};
    std::atomic<unsigned> allowed, accepted{0}, completed{0};
    bool refuseStart = false;
    std::atomic<bool> rests{false};  // its plug-in asks to sleep with every block
    // Written by the peer before it answers; read once that answer is seen.
    std::vector<bridge::Cmd> commands;
    std::vector<std::vector<Event>> blocks;  // each Process's events
    std::vector<float> firstInput;           // each Process's first input sample
    std::vector<std::uint32_t> periods;      // each command's livePeriodNs
    std::thread thread;

    // `hold`: the first request it holds (0: none).
    explicit GatedPeer(unsigned hold = 1, std::uint32_t previous = 0, bool refuse = false)
        : allowed(hold ? hold - 1 : ~0u), refuseStart(refuse) {
        commands.reserve(64);
        blocks.reserve(64);
        firstInput.reserve(64);
        periods.reserve(64);
        void* arena =
            ::mmap(nullptr, layout.size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        REQUIRE(arena != MAP_FAILED);
        header = new (arena) bridge::Header{};
        header->request = previous;
        header->done = previous;
        instance =
            BridgeTestAccess::dataPlane(BridgeTestAccess::adopt(-1, -1), arena, layout, previous);
        BridgeTestAccess::neverHung(*instance);
        thread = std::thread([this, previous] { run(previous); });
    }
    ~GatedPeer() {
        quit = true;
        thread.join();
        instance.reset();  // unmaps the arena
    }
    void release(unsigned upTo = ~0u) { allowed.store(upTo); }
    void run(std::uint32_t last) {
        auto* base = reinterpret_cast<std::uint8_t*>(header);
        bool sounding = false, processing = false;
        while (!quit.load()) {
            const std::uint32_t req = header->request.load(std::memory_order_acquire);
            if (req == last) {
                std::this_thread::yield();
                continue;
            }
            const unsigned n = accepted.fetch_add(1) + 1;
            while (allowed.load() < n && !quit.load()) std::this_thread::yield();
            if (quit.load()) return;
            const auto cmd = static_cast<bridge::Cmd>(header->cmd);
            commands.push_back(cmd);
            periods.push_back(header->livePeriodNs);
            if (cmd == bridge::Cmd::StartProcessing) processing = !refuseStart;
            if (cmd == bridge::Cmd::StopProcessing) processing = false;
            if (cmd == bridge::Cmd::Reset) sounding = false;
            if (cmd == bridge::Cmd::Process) {
                const auto* ev = reinterpret_cast<const Event*>(base + layout.events);
                blocks.emplace_back(ev, ev + header->eventCount);
                for (const Event& e : blocks.back()) {
                    if (e.kind == Event::Kind::NoteOn) sounding = true;
                    if (e.kind == Event::Kind::NoteOff) sounding = false;
                }
                firstInput.push_back(reinterpret_cast<const float*>(base + layout.inAudio)[0]);
                auto* out = reinterpret_cast<float*>(base + layout.outAudio);
                std::fill_n(out, layout.maxFrames * layout.outChannels, sounding ? 1.0f : 0.0f);
                header->outEventCount = 0;
            }
            header->processing = processing ? 1 : 0;
            header->result = 1;
            header->sleeping = rests.load() ? 1 : 0;
            header->seenNs = header->postedNs;
            header->finishedNs = steadyNanoseconds();
            header->cpu = 0;
            last = req;
            header->done.store(req, std::memory_order_release);
            bridge::futexWake(header->done);
            completed.fetch_add(1);
        }
    }
    static void waitFor(const std::atomic<unsigned>& count, unsigned n) {
        while (count.load() < n) std::this_thread::yield();
    }
};

// Calls under a deadline already past: late unless already answered. Only
// held requests, or ones answered before the call, are made this way.
struct Past {
    LiveBridgeDeadline deadline{steadyNanoseconds() - 1};
};
// Calls with a deadline far off: they wait for the peer's answer.
struct Patient {
    LiveBridgeDeadline deadline{steadyNanoseconds() + 30'000'000'000};
};

Event note(Event::Kind kind, std::int16_t key, std::uint32_t time = 0) {
    Event e;
    e.kind = kind;
    e.key = key;
    e.time = time;
    return e;
}
Event param(std::uint32_t id, double value, std::uint32_t time = 0) {
    Event e;
    e.kind = Event::Kind::Param;
    e.paramId = id;
    e.value = value;
    e.time = time;
    return e;
}
}  // namespace

TEST_CASE("a late bridged request stays outstanding when its number wraps through zero") {
    // Request 0 is told from none outstanding: else the next call would write the arena the
    // bridge still owns.
    GatedPeer peer(1, std::numeric_limits<std::uint32_t>::max());
    Buffers buf(64);
    std::fill(buf.l.begin(), buf.l.end(), 1.0f);
    {
        Past past;
        CHECK(peer.instance->process(buf.block(64), nullptr) == Outcome::Late);  // request 0, held
    }
    GatedPeer::waitFor(peer.accepted, 1);
    std::fill(buf.l.begin(), buf.l.end(), 2.0f);
    {
        Past past;
        CHECK(peer.instance->process(buf.block(64), nullptr) ==
              Outcome::Late);  // skipped: 0 is outstanding
    }
    CHECK(peer.header->request.load() == 0);
    const auto* input = reinterpret_cast<const float*>(
        reinterpret_cast<std::uint8_t*>(peer.header) + peer.layout.inAudio);
    CHECK(input[0] == 1.0f);
    peer.release();
    {
        Patient patient;
        CHECK(peer.instance->process(buf.block(64), nullptr) == Outcome::Ok);
    }
    REQUIRE(peer.firstInput.size() == 2);
    CHECK(peer.firstInput[0] == 1.0f);
    CHECK(peer.firstInput[1] == 2.0f);
    CHECK_FALSE(peer.instance->failed());
}

TEST_CASE("what skipped blocks tell a late bridged plug-in reaches it with the next block") {
    // A block skipped while a late one is outstanding keeps its events for the next: with a note
    // off among them, the note would sound on (ADR-0081 §4).
    GatedPeer peer;
    Buffers buf(64);
    const Event on = note(Event::Kind::NoteOn, 60, 3);
    {
        Past past;
        CHECK(peer.instance->process(buf.block(64, {&on, 1}), nullptr) ==
              Outcome::Late);  // late, held
    }
    GatedPeer::waitFor(peer.accepted, 1);
    const std::array skipped{param(3, 0.25, 5), note(Event::Kind::NoteOff, 60, 17)};
    {
        Past past;
        CHECK(peer.instance->process(buf.block(64, skipped), nullptr) == Outcome::Late);
    }
    CHECK(std::all_of(buf.ol.begin(), buf.ol.end(), [](float x) { return x == 0.0f; }));
    peer.release();
    const Event own = param(3, 0.5, 9);
    {
        Patient patient;
        CHECK(peer.instance->process(buf.block(64, {&own, 1}), nullptr) == Outcome::Ok);
    }
    CHECK(buf.ol[0] == 0.0f);  // the note off arrived
    REQUIRE(peer.blocks.size() == 2);
    const std::vector<Event>& got = peer.blocks[1];
    REQUIRE(got.size() == 3);
    CHECK(got[0].kind == Event::Kind::Param);
    CHECK(got[0].value == 0.25);
    CHECK(got[0].time == 0);
    CHECK(got[1].kind == Event::Kind::NoteOff);
    CHECK(got[1].time == 0);
    CHECK(got[2].value == 0.5);
    CHECK(got[2].time == 9);
    CHECK_FALSE(peer.instance->failed());
}

TEST_CASE("lifecycle commands a late bridge cannot take yet are sent before its next block") {
    // Reset, stop and flush issued while a late request is outstanding are kept: dropped, a seek
    // would leave the plug-in's voices playing.
    Buffers buf(64);
    const Event on = note(Event::Kind::NoteOn, 60);
    using bridge::Cmd;
    SUBCASE("a reset, sent once, drops the notes carried before it") {
        GatedPeer peer;
        {
            Past past;
            CHECK(peer.instance->process(buf.block(64, {&on, 1}), nullptr) == Outcome::Late);
        }
        GatedPeer::waitFor(peer.accepted, 1);
        const std::array skipped{note(Event::Kind::NoteOn, 64), param(2, 0.75)};
        {
            Past past;
            CHECK(peer.instance->process(buf.block(64, skipped), nullptr) == Outcome::Late);
            peer.instance->reset();
            peer.instance->reset();
        }
        peer.release();
        {
            Patient patient;
            CHECK(peer.instance->process(buf.block(64), nullptr) == Outcome::Ok);
        }
        CHECK(peer.commands == std::vector{Cmd::Process, Cmd::Reset, Cmd::Process});
        REQUIRE(peer.blocks.size() == 2);
        REQUIRE(peer.blocks[1].size() == 1);
        CHECK(peer.blocks[1][0].kind == Event::Kind::Param);
        CHECK(buf.ol[0] == 0.0f);  // nothing sounds after the reset
    }
    SUBCASE("in order: reset, stop, flush, then what is asked next") {
        GatedPeer peer;
        {
            Past past;
            CHECK(peer.instance->process(buf.block(64), nullptr) == Outcome::Late);
        }
        GatedPeer::waitFor(peer.accepted, 1);
        {
            Past past;
            peer.instance->flushParams();
            peer.instance->stopProcessing();
            peer.instance->reset();
        }
        peer.release();
        {
            Patient patient;
            CHECK(peer.instance->startProcessing());
        }
        CHECK(peer.commands == std::vector{Cmd::Process, Cmd::Reset, Cmd::StopProcessing,
                                           Cmd::Flush, Cmd::StartProcessing});
    }
    SUBCASE("a kept command late in its turn is outstanding, the others still kept") {
        GatedPeer peer;
        {
            Past past;
            CHECK(peer.instance->process(buf.block(64), nullptr) ==
                  Outcome::Late);  // request 1, held
        }
        GatedPeer::waitFor(peer.accepted, 1);
        {
            Past past;
            peer.instance->reset();
            peer.instance->stopProcessing();
        }
        peer.release(1);  // answers the block, holds what comes next
        GatedPeer::waitFor(peer.completed, 1);
        {
            Past past;
            peer.instance->flushParams();  // settles, posts the reset, which is held
        }
        CHECK(peer.header->request.load() == 2);
        peer.release();
        {
            Patient patient;
            CHECK(peer.instance->process(buf.block(64), nullptr) == Outcome::Ok);
        }
        CHECK(peer.commands ==
              std::vector{Cmd::Process, Cmd::Reset, Cmd::StopProcessing, Cmd::Flush, Cmd::Process});
    }
}

TEST_CASE("more than a late bridge can carry resets it and keeps each parameter's value") {
    GatedPeer peer;
    Buffers buf(64);
    const Event on = note(Event::Kind::NoteOn, 60);
    {
        Past past;
        CHECK(peer.instance->process(buf.block(64, {&on, 1}), nullptr) == Outcome::Late);
    }
    GatedPeer::waitFor(peer.accepted, 1);
    // Notes that nearly fill the carry, then more parameter changes than fit
    // beside them: ten parameters, cycling. Notes cannot be merged; the
    // parameters' changes give way to their latest only.
    std::vector<Event> notes{note(Event::Kind::NoteOn, 64)};
    while (notes.size() < RemoteInstance::kMaxCarried - 3)
        notes.push_back(note(notes.size() % 2 ? Event::Kind::NoteOff : Event::Kind::NoteOn, 64));
    REQUIRE(notes.back().kind == Event::Kind::NoteOn);
    std::vector<Event> skipped;
    const std::uint32_t changes = RemoteInstance::kMaxCarried + 88;
    for (std::uint32_t i = 0; i < changes; ++i) skipped.push_back(param(i % 10, i, i % 64));
    {
        Past past;
        CHECK(peer.instance->process(buf.block(64, notes), nullptr) == Outcome::Late);
        CHECK(peer.instance->process(buf.block(64, skipped), nullptr) == Outcome::Late);
    }
    peer.release();
    {
        Patient patient;
        CHECK(peer.instance->process(buf.block(64), nullptr) == Outcome::Ok);
    }
    using bridge::Cmd;
    CHECK(peer.commands == std::vector{Cmd::Process, Cmd::Reset, Cmd::Process});
    REQUIRE(peer.blocks.size() == 2);
    const std::vector<Event>& got = peer.blocks[1];
    CHECK(got.size() <= RemoteInstance::kMaxCarried);
    CHECK(std::all_of(got.begin(), got.end(),
                      [](const Event& e) { return e.kind == Event::Kind::Param; }));
    for (std::uint32_t id = 0; id < 10; ++id) {
        CAPTURE(id);
        const auto last =
            std::find_if(got.rbegin(), got.rend(), [&](const Event& e) { return e.paramId == id; });
        REQUIRE(last != got.rend());
        // The last change of parameter `id`.
        std::uint32_t expected = changes - 1;
        while (expected % 10 != id) --expected;
        CHECK(last->value == double(expected));
    }
    CHECK(buf.ol[0] == 0.0f);
}

TEST_CASE("a full block after a late bridge loses none of its events to the carry") {
    // One carried parameter and a block of 2048 events do not fit one call. If the carry crowded
    // out the block's last event, its NoteOff, and the reset kept for the overflow came before
    // its NoteOn, the note would hang.
    GatedPeer peer;
    Buffers buf(64);
    {
        Past past;
        CHECK(peer.instance->process(buf.block(64), nullptr) == Outcome::Late);
    }
    GatedPeer::waitFor(peer.accepted, 1);
    const std::vector<Event> skipped{param(7, 0.25, 3), param(8, 0.5, 9)};
    {
        Past past;
        CHECK(peer.instance->process(buf.block(64, skipped), nullptr) == Outcome::Late);
    }
    // A legal block, full: a note from its start to its end, parameter 7
    // again, and other parameters.
    std::vector<Event> full{note(Event::Kind::NoteOn, 60)};
    full.push_back(param(7, 0.75, 1));
    while (full.size() < bridge::kMaxEvents - 1)
        full.push_back(param(100 + full.size() % 50, double(full.size()), 2));
    full.push_back(note(Event::Kind::NoteOff, 60, 63));
    peer.release();
    {
        Patient patient;
        CHECK(peer.instance->process(buf.block(64, full), nullptr) == Outcome::Ok);
        CHECK(peer.instance->process(buf.block(64), nullptr) == Outcome::Ok);
    }
    using bridge::Cmd;
    // Nothing but parameters was carried: no reset.
    CHECK(peer.commands == std::vector{Cmd::Process, Cmd::Process, Cmd::Process});
    REQUIRE(peer.blocks.size() == 3);
    const std::vector<Event>& got = peer.blocks[1];
    REQUIRE(got.size() == full.size());  // every event of the block
    for (std::size_t i = 0; i < full.size(); ++i) {
        CAPTURE(i);
        CHECK(got[i].kind == full[i].kind);
        CHECK(got[i].time == full[i].time);
        CHECK(got[i].paramId == full[i].paramId);
        CHECK(got[i].value == full[i].value);
    }
    // Parameter 7's carried value gave way to the block's later one;
    // parameter 8's, which did not fit, came with the next block.
    REQUIRE(peer.blocks[2].size() == 1);
    CHECK(peer.blocks[2][0].paramId == 8);
    CHECK(peer.blocks[2][0].value == 0.5);
    CHECK(peer.blocks[2][0].time == 0);
    CHECK(buf.ol[0] == 0.0f);  // the note ended
}

TEST_CASE("a bridged plug-in does not sleep while the host still carries values for it") {
    // A full block leaves room for some of the values carried from late ones; a plug-in asked for
    // no more blocks would never get the rest.
    GatedPeer peer;
    peer.rests = true;
    Buffers buf(64);
    {
        Past past;
        CHECK(peer.instance->process(buf.block(64), nullptr) == Outcome::Late);
    }
    GatedPeer::waitFor(peer.accepted, 1);
    constexpr std::uint32_t kSkipped = 400;
    std::vector<Event> skipped, own;
    for (std::uint32_t i = 0; i < kSkipped; ++i) skipped.push_back(param(1000 + i, 0.25));
    for (std::uint32_t i = 0; i < Instance::kBridgeBlockEvents - 100; ++i)
        own.push_back(param(1, 0.5, i % 64));
    {
        Past past;
        CHECK(peer.instance->process(buf.block(64, skipped), nullptr) == Outcome::Late);
    }
    peer.release();
    const auto delivered = [&] {
        std::size_t n = 0;
        for (const auto& events : peer.blocks)
            for (const Event& e : events) n += e.paramId >= 1000;
        return n;
    };
    Patient patient;
    CHECK(peer.instance->process(buf.block(64, own), nullptr) == Outcome::Ok);
    CHECK(delivered() == 100);
    CHECK_FALSE(peer.instance->sleeping());
    CHECK(peer.instance->process(buf.block(64), nullptr) == Outcome::Ok);
    CHECK(delivered() == kSkipped);
    CHECK(peer.instance->sleeping());
}

TEST_CASE("a late bridge's carry full of parameters still takes a later value of one") {
    // 512 distinct parameters fill the carry; a later value of one of them still replaces the
    // earlier one.
    GatedPeer peer;
    Buffers buf(64);
    {
        Past past;
        CHECK(peer.instance->process(buf.block(64), nullptr) == Outcome::Late);
    }
    GatedPeer::waitFor(peer.accepted, 1);
    std::vector<Event> skipped;
    for (std::uint32_t id = 0; id < RemoteInstance::kMaxCarried; ++id)
        skipped.push_back(param(id, 0.1));
    const std::vector<Event> later{param(0, 0.9, 5), param(9999, 0.3, 6)};
    {
        Past past;
        CHECK(peer.instance->process(buf.block(64, skipped), nullptr) == Outcome::Late);
        CHECK(peer.instance->process(buf.block(64, later), nullptr) == Outcome::Late);
    }
    peer.release();
    {
        Patient patient;
        CHECK(peer.instance->process(buf.block(64), nullptr) == Outcome::Ok);
    }
    using bridge::Cmd;
    CHECK(peer.commands == std::vector{Cmd::Process, Cmd::Process});
    REQUIRE(peer.blocks.size() == 2);
    const std::vector<Event>& got = peer.blocks[1];
    CHECK(got.size() == RemoteInstance::kMaxCarried);
    const auto zero =
        std::find_if(got.begin(), got.end(), [](const Event& e) { return e.paramId == 0; });
    REQUIRE(zero != got.end());
    CHECK(zero->value == 0.9);  // the latest value
    CHECK(std::count_if(got.begin(), got.end(), [](const Event& e) { return e.paramId == 0; }) ==
          1);
    // A 513th target has no room: it is the one value lost.
    CHECK(std::none_of(got.begin(), got.end(), [](const Event& e) { return e.paramId == 9999; }));
}

namespace {
Event mod(std::uint32_t id, double value, std::uint32_t time = 0, std::int32_t noteId = -1) {
    Event e = param(id, value, time);
    e.kind = Event::Kind::ParamMod;
    e.noteId = noteId;
    return e;
}
// A note on and the amounts of its own voice, as the engine sends them:
// adjacent, at one time, under one note id.
std::vector<Event> strike(std::int32_t noteId, std::uint32_t mods, std::uint32_t time = 0) {
    std::vector<Event> events{note(Event::Kind::NoteOn, 64, time)};
    events[0].port = 1;
    events[0].channel = 5;
    events[0].noteId = noteId;
    events[0].velocity = 0.5;
    for (std::uint32_t id = 0; id < mods; ++id)
        events.push_back(mod(id, noteId + id / 16.0, time, noteId));
    return events;
}
void append(std::vector<Event>& to, const std::vector<Event>& events) {
    to.insert(to.end(), events.begin(), events.end());
}
std::vector<Event> atStart(std::vector<Event> events) {
    for (Event& e : events) e.time = 0;
    return events;
}
bool sameEvent(const Event& a, const Event& b) {
    return a.kind == b.kind && a.time == b.time && a.port == b.port && a.channel == b.channel &&
           a.key == b.key && a.noteId == b.noteId && a.velocity == b.velocity &&
           a.paramId == b.paramId && a.value == b.value;
}
void checkEvents(const std::vector<Event>& got, const std::vector<Event>& expected) {
    REQUIRE(got.size() == expected.size());
    for (std::size_t i = 0; i < got.size(); ++i) {
        CAPTURE(i);
        CHECK(sameEvent(got[i], expected[i]));
    }
}
// Whether the carried `events` of one note id arrived. A part of them, or
// all of them apart or out of order, fails.
bool arrivedWhole(const std::vector<Event>& got, const std::vector<Event>& events) {
    const std::int32_t id = events.front().noteId;
    CAPTURE(id);
    const auto count =
        std::count_if(got.begin(), got.end(), [&](const Event& e) { return e.noteId == id; });
    if (count == 0) return false;
    CHECK(count == std::ssize(events));
    const std::vector<Event> whole = atStart(events);
    CHECK(std::search(got.begin(), got.end(), whole.begin(), whole.end(), sameEvent) != got.end());
    return true;
}
// Leaves an empty block outstanding, held by the peer.
void holdBlock(GatedPeer& peer, Buffers& buf) {
    {
        Past past;
        CHECK(peer.instance->process(buf.block(64), nullptr) == Outcome::Late);
    }
    GatedPeer::waitFor(peer.accepted, 1);
}
void skipBlock(GatedPeer& peer, Buffers& buf, const std::vector<Event>& events) {
    Past past;
    CHECK(peer.instance->process(buf.block(64, events), nullptr) == Outcome::Late);
}
void processBlock(GatedPeer& peer, Buffers& buf, const std::vector<Event>& events = {}) {
    Patient patient;
    CHECK(peer.instance->process(buf.block(64, events), nullptr) == Outcome::Ok);
}
}  // namespace

TEST_CASE("skipped strikes reach a late bridge whole, in order and with their addresses") {
    GatedPeer peer;
    Buffers buf(64);
    holdBlock(peer, buf);
    // Two voices of one key moving the same parameters, a global amount for
    // one of those parameters, and a strike without amounts.
    std::vector<Event> first{mod(0, 0.125, 2)};
    append(first, strike(7, 8, 5));
    append(first, strike(8, 8, 5));
    first.push_back(param(0, 0.25, 6));
    std::vector<Event> second = strike(9, 0, 3);
    second.push_back(note(Event::Kind::NoteOff, 64, 11));
    second.back().noteId = 7;
    append(second, strike(10, 3, 12));
    skipBlock(peer, buf, first);
    skipBlock(peer, buf, second);
    peer.release();
    const std::vector<Event> own = strike(11, 8, 9);
    processBlock(peer, buf, own);

    using bridge::Cmd;
    CHECK(peer.commands == std::vector{Cmd::Process, Cmd::Process});
    std::vector<Event> expected = atStart(first);
    append(expected, atStart(second));
    append(expected, own);  // at its own time
    REQUIRE(peer.blocks.size() == 2);
    checkEvents(peer.blocks[1], expected);
    CHECK_FALSE(peer.instance->failed());
}

TEST_CASE("a reset drops a carried strike with its amounts and keeps the global ones") {
    GatedPeer peer;
    Buffers buf(64);
    holdBlock(peer, buf);
    std::vector<Event> skipped{param(0, 0.25, 1), mod(0, 0.125, 2)};
    append(skipped, strike(7, 8, 5));
    skipped.push_back(mod(1, 0.375, 6));
    skipBlock(peer, buf, skipped);
    {
        Past past;
        peer.instance->reset();
    }
    // Struck after the reset, so not dropped by it.
    const std::vector<Event> later = strike(8, 8, 4);
    skipBlock(peer, buf, later);
    peer.release();
    processBlock(peer, buf);

    using bridge::Cmd;
    CHECK(peer.commands == std::vector{Cmd::Process, Cmd::Reset, Cmd::Process});
    std::vector<Event> expected{param(0, 0.25), mod(0, 0.125), mod(1, 0.375)};
    append(expected, atStart(later));
    REQUIRE(peer.blocks.size() == 2);
    checkEvents(peer.blocks[1], expected);
}

TEST_CASE("a full block after a late bridge drops a carried strike with its amounts") {
    GatedPeer peer;
    Buffers buf(64);
    holdBlock(peer, buf);
    std::vector<Event> skipped{mod(0, 0.125, 2)};
    append(skipped, strike(7, 8, 5));
    skipped.push_back(param(1, 0.25, 6));
    skipBlock(peer, buf, skipped);
    // A legal block, full of strikes. Their amounts move parameters 0 and 1
    // too, each for its own voice, so they replace neither global value.
    std::vector<Event> full;
    for (std::int32_t id = 100; full.size() + 9 <= bridge::kMaxEvents; ++id)
        append(full, strike(id, 8, 1));
    while (full.size() < bridge::kMaxEvents)
        full.push_back(param(100 + static_cast<std::uint32_t>(full.size()), 0.5, 2));
    peer.release();
    processBlock(peer, buf, full);
    processBlock(peer, buf);

    using bridge::Cmd;
    CHECK(peer.commands == std::vector{Cmd::Process, Cmd::Reset, Cmd::Process, Cmd::Process});
    REQUIRE(peer.blocks.size() == 3);
    checkEvents(peer.blocks[1], full);
    checkEvents(peer.blocks[2], {mod(0, 0.125), param(1, 0.25)});
}

TEST_CASE("a strike that straddles the end of a late bridge's carry is never split") {
    // 56 strikes of nine events and `globals` others leave the last strike
    // room for eight of its nine events down to none.
    for (std::uint32_t globals = 0; globals <= 8; ++globals) {
        CAPTURE(globals);
        GatedPeer peer;
        Buffers buf(64);
        holdBlock(peer, buf);
        std::vector<Event> kept;
        for (std::uint32_t id = 0; id < globals; ++id)
            kept.push_back(id % 2 ? param(id, 0.25, 1) : mod(id, 0.125, 1));
        std::vector<std::vector<Event>> strikes;
        for (std::int32_t id = 0; id < 57; ++id) strikes.push_back(strike(id, 8, 2));
        std::vector<Event> skipped = kept;
        for (const auto& s : strikes) append(skipped, s);
        REQUIRE(skipped.size() - 9 <= RemoteInstance::kMaxCarried);
        REQUIRE(skipped.size() > RemoteInstance::kMaxCarried);
        skipBlock(peer, buf, skipped);
        peer.release();
        processBlock(peer, buf);

        // Not all of them fit. Whichever went, the plug-in is reset first.
        using bridge::Cmd;
        CHECK(peer.commands == std::vector{Cmd::Process, Cmd::Reset, Cmd::Process});
        REQUIRE(peer.blocks.size() == 2);
        const std::vector<Event>& got = peer.blocks[1];
        CHECK(got.size() <= RemoteInstance::kMaxCarried);
        for (const auto& s : strikes) (void)arrivedWhole(got, s);
        std::vector<Event> global;
        for (const Event& e : got)
            if (e.noteId == -1) global.push_back(e);
        checkEvents(global, atStart(kept));
    }
}

TEST_CASE("a strike crowded out of a late bridge's carry by global parameters leaves no part") {
    // Distinct parameters cannot give way to each other, so only a strike
    // with room for all nine of its events fits beside them.
    for (std::uint32_t room = 0; room <= 9; ++room) {
        CAPTURE(room);
        GatedPeer peer;
        Buffers buf(64);
        holdBlock(peer, buf);
        const std::uint32_t globals = RemoteInstance::kMaxCarried - room;
        std::vector<Event> skipped;
        for (std::uint32_t id = 0; id < globals; ++id)
            skipped.push_back(id % 2 ? param(id, id, 1) : mod(id, id, 1));
        const std::vector<Event> struck = strike(7, 8, 2);
        append(skipped, struck);
        // After a strike that was crowded out, a later global value still counts.
        const bool fits = room == struck.size();
        if (!fits) skipped.push_back(mod(0, 0.75, 3));
        skipBlock(peer, buf, skipped);
        peer.release();
        processBlock(peer, buf);

        using bridge::Cmd;
        if (fits)
            CHECK(peer.commands == std::vector{Cmd::Process, Cmd::Process});
        else
            CHECK(peer.commands == std::vector{Cmd::Process, Cmd::Reset, Cmd::Process});
        REQUIRE(peer.blocks.size() == 2);
        const std::vector<Event>& got = peer.blocks[1];
        CHECK(got.size() <= RemoteInstance::kMaxCarried);
        CHECK(arrivedWhole(got, struck) == fits);
        for (std::uint32_t id = 0; id < globals; ++id) {
            CAPTURE(id);
            const auto last = std::find_if(got.rbegin(), got.rend(), [&](const Event& e) {
                return e.noteId == -1 && e.paramId == id;
            });
            REQUIRE(last != got.rend());
            CHECK(last->kind == (id % 2 ? Event::Kind::Param : Event::Kind::ParamMod));
            CHECK(last->value == (id == 0 && !fits ? 0.75 : double(id)));
        }
    }
}

namespace {
// A note expression (CLAP_NOTE_EXPRESSION_TUNING 3, _PRESSURE 6) for the
// voice `strike` makes for `noteId`.
Event expression(std::uint32_t id, double value, std::int32_t noteId, std::uint32_t time = 0) {
    Event e = param(id, value, time);
    e.kind = Event::Kind::NoteExpression;
    e.port = 1;
    e.channel = 5;
    e.key = 64;
    e.noteId = noteId;
    return e;
}
Event noteOff(std::int32_t noteId, std::uint32_t time = 0) {
    Event e = note(Event::Kind::NoteOff, 64, time);
    e.port = 1;
    e.channel = 5;
    e.noteId = noteId;
    return e;
}
}  // namespace

TEST_CASE("a late bridge carries sustained voices' expressions without a reset") {
    // Review: every expression and per-voice amount of a skipped block was
    // carried, so eight sustained voices moving tuning, pressure and two
    // amounts every 8 frames filled the 512 within 512 frames, and the
    // overflow reset the plug-in, cutting the voices.
    GatedPeer peer;
    Buffers buf(64);
    holdBlock(peer, buf);
    constexpr std::int32_t kVoices = 8;
    std::vector<Event> struck;
    for (std::int32_t v = 0; v < kVoices; ++v) append(struck, strike(v, 2, 1));
    skipBlock(peer, buf, struck);
    constexpr std::uint32_t kBlocks = 8;  // 512 frames
    std::uint32_t sent = 0;
    auto streams = [](std::int32_t v, double value, std::uint32_t time) {
        return std::vector<Event>{expression(3, value, v, time), expression(6, value / 4, v, time),
                                  mod(0, value / 2, time, v), mod(1, value / 3, time, v)};
    };
    for (std::uint32_t block = 0; block < kBlocks; ++block) {
        std::vector<Event> events;
        for (std::uint32_t frame = 0; frame < 64; frame += 8)
            for (std::int32_t v = 0; v < kVoices; ++v)
                append(events, streams(v, block * 64 + frame + v / 16.0, frame));
        sent += static_cast<std::uint32_t>(events.size());
        skipBlock(peer, buf, events);
    }
    REQUIRE(sent > RemoteInstance::kMaxCarried);
    peer.release();
    processBlock(peer, buf);

    using bridge::Cmd;
    CHECK(peer.commands == std::vector{Cmd::Process, Cmd::Process});  // no reset
    // Each strike whole, then each target's latest value, in the order
    // each target first came.
    std::vector<Event> expected = atStart(struck);
    for (std::int32_t v = 0; v < kVoices; ++v)
        append(expected, atStart(streams(v, (kBlocks - 1) * 64 + 56 + v / 16.0, 0)));
    REQUIRE(peer.blocks.size() == 2);
    checkEvents(peer.blocks[1], expected);
    CHECK(buf.ol[0] == 1.0f);  // the voices still sound
    CHECK_FALSE(peer.instance->failed());
}

TEST_CASE("a late bridge's carry never moves a value across a note boundary") {
    GatedPeer peer;
    Buffers buf(64);
    holdBlock(peer, buf);
    // Voice 7 ends and its note id strikes again; voice 8 plays on.
    std::vector<Event> first{expression(3, 1.0, 7, 2), expression(3, 0.5, 8, 2), param(5, 0.1, 2),
                             noteOff(7, 4)};
    append(first, strike(7, 0, 6));
    const std::vector<Event> second{expression(3, 2.0, 7, 1), expression(3, 0.6, 8, 1),
                                    param(5, 0.2, 1), expression(3, 3.0, 7, 9), param(5, 0.3, 9)};
    skipBlock(peer, buf, first);
    skipBlock(peer, buf, second);
    peer.release();
    processBlock(peer, buf);

    using bridge::Cmd;
    CHECK(peer.commands == std::vector{Cmd::Process, Cmd::Process});
    // Voice 7's last value before its end stays before it, the new voice's
    // latest after its strike; voice 8's latest takes its place, since
    // nothing between addressed it; the global parameter does not cross the
    // note-on.
    std::vector<Event> expected{expression(3, 1.0, 7), expression(3, 0.6, 8), param(5, 0.1),
                                noteOff(7)};
    append(expected, atStart(strike(7, 0)));
    expected.push_back(expression(3, 3.0, 7));
    expected.push_back(param(5, 0.3));
    REQUIRE(peer.blocks.size() == 2);
    checkEvents(peer.blocks[1], expected);
}

TEST_CASE("a late bridge's carry full of voice values gives way to a note end, never resets") {
    GatedPeer peer;
    Buffers buf(64);
    holdBlock(peer, buf);
    std::vector<Event> skipped;
    for (std::int32_t v = 0; v < std::int32_t(RemoteInstance::kMaxCarried); ++v)
        skipped.push_back(expression(6, 0.25, 1000 + v, 1));
    skipBlock(peer, buf, skipped);
    // A note end: the oldest voice value gives way. A later value of a
    // carried target still takes its place; one for a new target has no
    // room and is lost, without a reset.
    skipBlock(peer, buf,
              {noteOff(1000, 2), expression(6, 0.75, 1001, 3), expression(6, 0.5, 5000, 4)});
    peer.release();
    processBlock(peer, buf);

    using bridge::Cmd;
    CHECK(peer.commands == std::vector{Cmd::Process, Cmd::Process});
    std::vector<Event> expected{expression(6, 0.75, 1001)};
    for (std::int32_t v = 2; v < std::int32_t(RemoteInstance::kMaxCarried); ++v)
        expected.push_back(expression(6, 0.25, 1000 + v));
    expected.push_back(noteOff(1000));
    REQUIRE(peer.blocks.size() == 2);
    checkEvents(peer.blocks[1], expected);
}

TEST_CASE("a start posted under a live deadline is waited for off the callback for what is left") {
    // A pending start reached by a call off the callback waits only the rest of its lifecycle
    // deadline, counted from its post.
    CHECK(lifecycleLeftMs(7000, 0) == 7000);
    CHECK(lifecycleLeftMs(7000, 6'000'000'000) == 1000);
    CHECK(lifecycleLeftMs(7000, 6'999'000'001) == 1);  // rounded up
    CHECK(lifecycleLeftMs(7000, 7'000'000'000) == 0);
    CHECK(lifecycleLeftMs(7000, 9'000'000'000) == 0);  // past it: no wait at all
}

TEST_CASE("a bridged start that misses its live deadline is unanswered, not refused") {
    // The engine never asks a plug-in again that refused, and asks one again that did not answer.
    {
        GatedPeer peer;
        {
            Past past;
            CHECK_FALSE(peer.instance->startProcessing());
        }
        CHECK(peer.instance->startUnanswered());
        GatedPeer::waitFor(peer.accepted, 1);
        {
            Past past;  // still held
            CHECK_FALSE(peer.instance->startProcessing());
            CHECK(peer.instance->startUnanswered());
        }
        peer.release();
        // Its answer is looked for, never waited for (ADR-0101): asked again
        // until it is seen, the answer and not a second start. The bound
        // only guards a bridge that died.
        bool started = false;
        for (int asked = 0; !started; ++asked) {
            REQUIRE(asked < 60'000);
            Patient patient;
            started = peer.instance->startProcessing();
            if (!started) {
                REQUIRE(peer.instance->startUnanswered());
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        CHECK_FALSE(peer.instance->startUnanswered());
        CHECK(peer.commands == std::vector{bridge::Cmd::StartProcessing});
    }
    {
        GatedPeer peer(0, 0, true);  // answers at once, refusing
        Patient patient;
        CHECK_FALSE(peer.instance->startProcessing());
        CHECK_FALSE(peer.instance->startUnanswered());
    }
}

TEST_CASE("bridged calls carry the device period for the live class") {
    // The engine's device period goes with every command: macOS sizes the live time constraint by
    // it, not by the activation's capacity (a 1024-frame render block on a 128-frame device).
    struct Restore {
        ~Restore() { setLiveBridgeAudioPolicy({ThreadPolicy::Kind::Normal, 0}); }
    } restore;
    GatedPeer peer(0);
    Buffers buf(64);
    setLiveBridgeAudioPolicy({ThreadPolicy::Kind::Normal, 0}, 128, 48000);
    {
        Patient patient;
        CHECK(peer.instance->startProcessing());
        CHECK(peer.instance->process(buf.block(64), nullptr) == Outcome::Ok);
    }
    setLiveBridgeAudioPolicy({ThreadPolicy::Kind::Normal, 0}, 256, 48000);
    {
        Patient patient;
        CHECK(peer.instance->process(buf.block(64), nullptr) == Outcome::Ok);
    }
    CHECK(liveBridgePeriodNs() == 5333333);
    // A duration: the device's frames at the device's rate.
    CHECK(peer.periods == std::vector<std::uint32_t>{2666667, 2666667, 5333333});
}

TEST_CASE("the live class's period is the device's whatever rate a plug-in runs at") {
    // The device's period in frames divided by the plug-in's activation rate would have a 2x or
    // 4x oversampled effect on a 48 kHz, 128-frame device ask for a half or a quarter of 2.667 ms.
    const std::uint32_t device = 2666667;  // 128 frames at 48 kHz
    for (const double rate : {48000.0, 96000.0, 192000.0}) {
        CAPTURE(rate);
        CHECK(bridge::liveClassPeriodNs(device, 128, rate) == double(device));
        CHECK(bridge::liveClassPeriodNs(device, 1024, rate) == double(device));
    }
    // Without a device period: the command's block at the activation rate.
    CHECK(bridge::liveClassPeriodNs(0, 256, 96000) == doctest::Approx(2666666.67));
    CHECK(bridge::liveClassPeriodNs(0, 256, 0) == 0.0);
}
