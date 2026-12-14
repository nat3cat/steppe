// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include "midi_output.h"
using namespace supple;
using namespace supple::engine;
namespace {
struct Sink : detail::MidiSink {
    double clock = 10;
    std::vector<double> waits;
    std::vector<detail::TimedMidiOutput> sent;
    bool fail = false, timestamps = false;
    Sink() { names = {"Synth", "Clock"}; }
    Status start() override { return okStatus(); }
    void stop() override {}
    double now() const SUPPLE_RT override { return clock; }
    bool timestamped() const override { return timestamps; }
    bool send(const detail::TimedMidiOutput& e) override {
        sent.push_back(e);
        return !fail;
    }
    void waitUntil(double deadline) override {
        waits.push_back(deadline);
        clock = std::max(clock, deadline);
    }
    bool changed() override { return false; }
};
}  // namespace
TEST_CASE("MIDI output staging validates complete messages and sorts stable frame ties") {
    detail::MidiOutputCycle cycle;
    cycle.begin(64, 2);
    CHECK(cycle.write({63, 1, 1, {0xf8}}));
    CHECK(cycle.write({1, 0, 2, {0xf1, 7}}));
    CHECK(cycle.write({1, 1, 3, {0xf2, 0, 4}}));
    CHECK(cycle.write({0, 0, 10, {0xf0, 0x7f, 0x7f, 1, 1, 0, 2, 3, 4, 0xf7}}));
    for (const auto status : {0xfa, 0xfb, 0xfc})
        CHECK(cycle.write({0, 0, 1, {static_cast<std::uint8_t>(status)}}));
    CHECK_FALSE(cycle.write({64, 0, 1, {0xf8}}));
    CHECK_FALSE(cycle.write({0, 2, 1, {0xf8}}));
    CHECK_FALSE(cycle.write({0, 0, 3, {0xf1, 0, 0}}));
    CHECK_FALSE(cycle.write({0, 0, 3, {0x90, 128, 0}}));
    CHECK_FALSE(cycle.write({0, 0, 2, {0xf0, 0}}));
    CHECK_FALSE(cycle.write({0, 0, 11, {0xf8}}));
    CHECK(cycle.dropped() == 6);
    const auto sorted = cycle.sorted();
    REQUIRE(sorted.size() == 7);
    CHECK(sorted[0].size == 10);
    CHECK(sorted[4].port == 0);
    CHECK(sorted[5].port == 1);
    CHECK(sorted[6].frame == 63);
    CHECK_FALSE(cycle.write({0, 0, 1, {0xf8}}));  // outside callback
    cycle.begin(512, 1);
    cycle.chunk(256, 128);
    for (std::size_t n = 0; n < kMaxMidiOutputEvents; ++n) CHECK(cycle.write({2, 0, 1, {0xf8}}));
    cycle.chunk(384, 128);
    CHECK_FALSE(cycle.write({0, 0, 1, {0xf8}}));  // budget spans chunks
    CHECK(cycle.sorted().front().frame == 258);
}
TEST_CASE("native output scheduler uses fake due times and preserves port order") {
    Sink sink;
    auto sender = std::make_unique<detail::MidiOutputSender>(sink);
    REQUIRE(sender->push({11, {0, 0, 1, {0xfa}}}));
    REQUIRE(sender->push({10.5, {0, 1, 1, {0xf8}}}));
    REQUIRE(sender->push({11, {0, 0, 1, {0xfc}}}));
    CHECK(sender->dispatch() == 10.5);
    CHECK(sink.sent.empty());
    sink.clock = 10.5;
    CHECK(sender->dispatch() == 11);
    REQUIRE(sink.sent.size() == 1);
    CHECK(sink.sent[0].event.port == 1);
    sink.clock = 11;
    sender->dispatch();
    REQUIRE(sink.sent.size() == 3);
    CHECK(sink.sent[1].event.bytes[0] == 0xfa);
    CHECK(sink.sent[2].event.bytes[0] == 0xfc);
    CHECK_FALSE(sender->push({10, {0, 0, 1, {0xf8}}}));  // discontinuity
    sink.timestamps = true;
    REQUIRE(sender->push({12, {0, 0, 1, {0xf8}}}));
    sender->dispatch();
    REQUIRE(sink.sent.size() == 4);
    CHECK(sink.sent.back().seconds == 12);  // OS schedules future time
    sink.fail = true;
    REQUIRE(sender->push({13, {0, 0, 1, {0xf8}}}));
    sender->dispatch();
    CHECK(sender->dropped() == 2);
    CHECK(sender->dropped(0) == 2);
    CHECK(sender->dropped(1) == 0);
}
TEST_CASE("native output queue overflow and shutdown discard pending output") {
    Sink sink;
    auto sender = std::make_unique<detail::MidiOutputSender>(sink);
    for (std::size_t n = 0; n < detail::kMidiOutputQueueSize; ++n)
        REQUIRE(sender->push({20, {0, 0, 1, {0xf8}}}));
    CHECK_FALSE(sender->push({20, {0, 0, 1, {0xf8}}}));
    CHECK(sender->dropped() == 1);
    sender->stop();
    CHECK(sender->dropped() == detail::kMidiOutputQueueSize + 1);
    CHECK(sink.sent.empty());
}
TEST_CASE("dummy MIDI output capture retains absolute frames and bounded losses") {
    DummyBackend backend(
        {.midiOutputPorts = {"Synth"}, .midiOutputLatency = {-15}, .midiCaptureEvents = 3});
    REQUIRE(backend.start({.blockSize = 64, .midiOutputs = true}, [&](auto, auto, unsigned n) {
        if (!n) return;
        REQUIRE(backend.writeMidi({63, 0, 1, {0xfc}}));
        REQUIRE(backend.writeMidi({0, 0, 1, {0xfa}}));
    }));
    CHECK(backend.midiOutputPorts() == std::vector<std::string>{"Synth"});
    CHECK(backend.midiOutputLatency() == std::vector<std::int64_t>{-15});
    backend.run(2);
    backend.stop();
    REQUIRE(backend.midiCapture().size() == 3);
    CHECK(backend.midiCapture()[0].frame == 0);
    CHECK(backend.midiCapture()[1].frame == 63);
    CHECK(backend.midiCapture()[2].frame == 64);
    CHECK(backend.midiOutDropped() == 1);
    CHECK(backend.midiOutAsyncDropped(0) == 1);
}

TEST_CASE("CoreMIDI wire encoding supports system, channel voice and full-frame SysEx7 UMPs") {
    auto encoded = detail::midiOutputUmp({0, 0, 1, {0xf8}});
    CHECK(encoded.count == 1);
    CHECK(encoded.words[0] == 0x10f80000u);
    encoded = detail::midiOutputUmp({0, 0, 3, {0x91, 60, 100}});
    CHECK(encoded.words[0] == 0x20913c64u);
    encoded = detail::midiOutputUmp({0, 0, 2, {0xf1, 4}});
    CHECK(encoded.words[0] == 0x10f10400u);
    encoded = detail::midiOutputUmp({0, 0, 3, {0xf2, 1, 2}});
    CHECK(encoded.words[0] == 0x10f20102u);
    encoded = detail::midiOutputUmp({0, 0, 10, {0xf0, 0x7f, 0x7f, 1, 1, 0, 2, 3, 4, 0xf7}});
    REQUIRE(encoded.count == 4);
    CHECK(encoded.words == std::array<std::uint32_t, 4>{0x30167f7fu, 0x01010002u, 0x30320304u, 0});
    encoded = detail::midiOutputUmp({0, 0, 2, {0xf0, 0xf7}});
    CHECK(encoded.count == 2);
    CHECK(encoded.words[0] == 0x30000000u);
}
TEST_CASE("native output shutdown sends releases now without endpoint flush") {
    Sink sink;
    auto sender = std::make_unique<detail::MidiOutputSender>(sink);
    REQUIRE(sender->push({20, {0, 0, 3, {0x90, 60, 100}}}));
    REQUIRE(sender->push(
        {10, {0, 0, 3, {0x80, 60, 0}}}));  // clamped behind previously scheduled events
    REQUIRE(sender->push({10, {0, 0, 3, {0xb0, 64, 0}}}));
    sender->stop();
    REQUIRE(sink.sent.size() == 2);
    CHECK(sink.sent[0].event.bytes[0] == 0x80);
    CHECK(sink.sent[0].seconds == 10);
    CHECK(sink.sent[1].event.bytes[1] == 64);
    CHECK(sender->dropped() == 1);
}

TEST_CASE("timestamped closing releases follow accepted events and wait before disposal") {
    Sink sink;
    sink.timestamps = true;
    auto sender = std::make_unique<detail::MidiOutputSender>(sink);
    REQUIRE(sender->push({20, {0, 0, 3, {0x90, 60, 100}}}));
    sender->dispatch();
    REQUIRE(sender->push({20, {0, 0, 3, {0x80, 60, 0}}, true}));
    sender->dispatch();
    REQUIRE(sink.sent.size() == 2);
    CHECK(sink.sent[0].seconds == 20);
    CHECK(sink.sent[1].seconds == 20);
    sink.clock = 11;
    REQUIRE(sender->push({21, {0, 0, 3, {0xb0, 64, 0}}, true}));
    sender->stop();
    REQUIRE(sink.sent.size() == 3);
    CHECK(sink.sent[2].seconds == 20);
    REQUIRE(sink.waits.size() == 1);
    CHECK(sink.waits[0] == doctest::Approx(11.25));
}

TEST_CASE("timestamped native close waits the remaining plan delay up to the shared bound") {
    for (double delay : {.05, 1.}) {
        Sink sink;
        sink.timestamps = true;
        auto sender = std::make_unique<detail::MidiOutputSender>(sink);
        REQUIRE(sender->push({10 + delay, {0, 0, 3, {0x90, 60, 100}}}));
        sender->dispatch();
        REQUIRE(sender->push({10, {0, 0, 3, {0x80, 60, 0}}, true}));
        sender->stop();
        REQUIRE(sink.sent.size() == 2);
        CHECK(sink.sent[1].seconds == doctest::Approx(10 + delay));
        CHECK(sink.clock ==
              doctest::Approx(10 + std::min(delay, detail::kMidiOutputCloseWaitSeconds)));
        sink.stop();  // port disposal follows sender's bounded wait
    }
    CHECK(detail::midiOutputCloseDeadline(10, 9) == 10);
}

TEST_CASE("shutdown keeps a clock slave's pending Stop, ordered with the note releases") {
    for (bool timestamps : {false, true}) {
        CAPTURE(timestamps);
        Sink sink;
        sink.timestamps = timestamps;
        auto sender = std::make_unique<detail::MidiOutputSender>(sink);
        // A note on Synth and a clock on Clock, both still in the future
        // when the engine stops; then the running cycle's Stop for Clock.
        REQUIRE(sender->push({10.1, {0, 0, 3, {0x90, 60, 100}}}));
        REQUIRE(sender->push({10.1, {0, 1, 1, {0xf8}}}));
        if (timestamps) sender->dispatch();  // a timestamped sink has them scheduled
        // Stamped earlier than the clock already accepted on its port: kept,
        // and moved behind it rather than refused.
        REQUIRE(sender->push({10.05, {0, 1, 1, {0xfc}}}));
        // The final callback's release of the held note.
        REQUIRE(sender->push({10, {0, 0, 3, {0x80, 60, 0}}, true}));
        sender->stop();
        auto at = [&](std::uint16_t port, std::uint8_t status) {
            for (std::size_t i = 0; i < sink.sent.size(); ++i)
                if (sink.sent[i].event.port == port && sink.sent[i].event.bytes[0] == status)
                    return static_cast<int>(i);
            return -1;
        };
        const int stop = at(1, 0xfc), off = at(0, 0x80);
        REQUIRE(stop >= 0);
        REQUIRE(off >= 0);
        if (timestamps) {
            // Every stamp on a port follows what it carried before.
            CHECK(sink.sent[static_cast<std::size_t>(stop)].seconds >= 10.1);
            CHECK(sink.sent[static_cast<std::size_t>(off)].seconds >= 10.1);
            CHECK(sink.clock == doctest::Approx(10.1));  // waited for the latest stamp (bounded)
        } else {
            // WinMM: the future note-on and clock tick never leave; the Stop
            // and the release go now.
            CHECK(at(0, 0x90) < 0);
            CHECK(at(1, 0xf8) < 0);
            CHECK(sink.sent[static_cast<std::size_t>(stop)].seconds == 10);
        }
    }
}

TEST_CASE("MIDI output staging stably sorts reverse and run-ordered full-capacity ties") {
    detail::MidiOutputCycle cycle;
    for (unsigned mode : {0u, 1u, 2u}) {
        CAPTURE(mode);
        cycle.reset();
        cycle.begin(64, 16);
        for (unsigned n = 0; n < kMaxMidiOutputEvents; ++n) {
            const unsigned frame = mode == 0   ? n * 64 / kMaxMidiOutputEvents
                                   : mode == 1 ? n % 64
                                               : 63 - n * 64 / kMaxMidiOutputEvents;
            REQUIRE(cycle.write({frame,
                                 static_cast<std::uint16_t>(n % 16),
                                 3,
                                 {0x90, static_cast<std::uint8_t>(n / 16), 64}}));
        }
        CHECK_FALSE(cycle.write({0, 0, 1, {0xf8}}));  // capacity overflow
        CHECK(cycle.dropped() == 1);
        const auto events = cycle.sorted();
        REQUIRE(events.size() == kMaxMidiOutputEvents);
        for (std::size_t i = 1; i < events.size(); ++i) {
            const auto& a = events[i - 1];
            const auto& b = events[i];
            const auto seqA = static_cast<unsigned>(a.bytes[1]) * 16u + a.port;
            const auto seqB = static_cast<unsigned>(b.bytes[1]) * 16u + b.port;
            CHECK(a.frame <= b.frame);
            if (a.frame == b.frame) CHECK(seqA < seqB);
        }
    }
}

TEST_CASE("MIDI validation guards routeMidi and dummy ingress with stable capacity sorting") {
    std::uint8_t routed[3]{};
    // Valid 2-byte and 3-byte channel messages pass.
    CHECK(routeMidi({0, 0, 2, {0xc0, 12, 0}}, 1, 0, 0, routed));
    CHECK(routed[0] == 0xc0);
    CHECK(routed[1] == 12);
    CHECK(routed[2] == 0);
    CHECK(routeMidi({0, 0, 3, {0x9f, 127, 100}}, 1, 16, 2, routed));
    CHECK(routed[0] == 0x91);
    CHECK(routed[1] == 127);
    CHECK(routed[2] == 100);
    // Malformed lengths, status bytes, system bytes and high-bit data fail.
    CHECK_FALSE(routeMidi({0, 0, 2, {0x90, 60, 100}}, 1, 0, 0, routed));  // truncated note-on
    CHECK_FALSE(routeMidi({0, 0, 3, {0xc0, 12, 0}}, 1, 0, 0, routed));    // overlong program change
    CHECK_FALSE(routeMidi({0, 0, 3, {0x70, 60, 100}}, 1, 0, 0, routed));  // non-status byte
    CHECK_FALSE(routeMidi({0, 0, 3, {0x9f, 128, 100}}, 1, 0, 0, routed));  // high-bit key
    CHECK_FALSE(routeMidi({0, 0, 3, {0x90, 60, 200}}, 1, 0, 0, routed));   // high-bit velocity
    CHECK_FALSE(routeMidi({0, 0, 1, {0xf8, 0, 0}}, 1, 0, 0, routed));      // system realtime

    std::vector<MidiInputEvent> seenMidi;
    std::vector<SyncMidiEvent> seenSync;
    DummyBackend backend(
        {.midiPorts = {"Keys"},
         .midi =
             [](std::vector<MidiInputEvent>& out, std::uint32_t, std::int64_t) {
                 // Invalid messages should be rejected and counted without taking capacity.
                 out.push_back({0, 0, 2, {0x90, 60, 100}});
                 out.push_back({0, 0, 3, {0xc0, 1, 0}});
                 out.push_back({0, 0, 3, {0x9f, 128, 100}});
                 out.push_back({0, 0, 3, {0x7f, 60, 100}});
                 // Full capacity in reverse frame order with same-frame ties + 2 overflow.
                 for (unsigned i = 0; i < kMaxMidiInputEvents + 2; ++i) {
                     const unsigned frame = 63 - (i % 64);
                     out.push_back({frame,
                                    static_cast<std::uint16_t>(i % 16),
                                    3,
                                    {0x90, static_cast<std::uint8_t>((i / 16) & 127), 64}});
                 }
             },
         .sync =
             [](std::vector<SyncMidiEvent>& out, std::uint32_t, std::int64_t) {
                 out.push_back({0, 0, 2, {0xf1, 0x80}});  // high-bit quarter frame: invalid
                 out.push_back({0, 0, 10, {0xf0, 0x7f, 0x80, 1, 1, 0, 0, 0, 0, 0xf7}});  // bad id
                 for (unsigned i = 0; i < kMaxSyncMidiEvents + 1; ++i) {
                     const unsigned frame = 63 - (i % 64);
                     out.push_back({frame, static_cast<std::uint16_t>(i), 1, {0xf8}});
                 }
             }});
    REQUIRE(backend.start({.blockSize = 64, .midiInputs = true}, [&](auto, auto, unsigned n) {
        if (!n) return;
        seenMidi.assign(backend.midiInput().begin(), backend.midiInput().end());
        seenSync.assign(backend.syncMidi().begin(), backend.syncMidi().end());
    }));
    backend.run(1);
    backend.stop();
    REQUIRE(seenMidi.size() == kMaxMidiInputEvents);
    for (std::size_t i = 1; i < seenMidi.size(); ++i) {
        const auto& a = seenMidi[i - 1];
        const auto& b = seenMidi[i];
        const auto seqA = static_cast<unsigned>(a.bytes[1]) * 16u + a.port;
        const auto seqB = static_cast<unsigned>(b.bytes[1]) * 16u + b.port;
        CHECK(a.frame <= b.frame);
        if (a.frame == b.frame) CHECK(seqA < seqB);
    }
    REQUIRE(seenSync.size() == kMaxSyncMidiEvents);
    for (std::size_t i = 1; i < seenSync.size(); ++i) {
        CHECK(seenSync[i - 1].frame <= seenSync[i].frame);
        if (seenSync[i - 1].frame == seenSync[i].frame)
            CHECK(seenSync[i - 1].port < seenSync[i].port);
    }
    // 4 invalid MIDI + 2 MIDI overflow + 2 invalid sync + 1 sync overflow = 9.
    CHECK(backend.midiDropped() == 9);
}
