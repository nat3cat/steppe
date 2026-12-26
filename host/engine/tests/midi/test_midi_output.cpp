// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/base/result.h>
#include <supple/engine/dummy_backend.h>
#include "midi/midi_input.h"
#include "midi/midi_output.h"
#include "midi/midi_ump.h"
using namespace supple;
using namespace supple::engine;
namespace {
struct Sink : detail::MidiSink {
    double clock = 10;
    std::vector<double> waits;
    std::vector<detail::TimedMidiOutput> sent;
    bool fail = false, timestamps = false;
    Status start(MidiPorts&) override { return okStatus(); }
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

// `ports` output ports, open in a period.
void openOutputs(BackendMidi& midi, std::size_t ports, std::uint32_t frames) {
    midi.open();
    midi.publish({}, {std::vector<std::string>(ports, "Port"), {}});
    CHECK(midi.begin(frames).outputs == ports);
}
}  // namespace
TEST_CASE("MIDI output staging validates complete messages and sorts stable frame ties") {
    BackendMidi cycle;
    openOutputs(cycle, 2, 64);
    cycle.block(0, 64);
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
    CHECK(cycle.outputDropped() == 6);
    const auto sorted = cycle.end();
    REQUIRE(sorted.size() == 7);
    CHECK(sorted[0].size == 10);
    CHECK(sorted[4].port == 0);
    CHECK(sorted[5].port == 1);
    CHECK(sorted[6].frame == 63);
    CHECK_FALSE(cycle.write({0, 0, 1, {0xf8}}));  // outside callback
    cycle.begin(512);
    cycle.block(256, 128);
    for (std::size_t n = 0; n < kMaxMidiOutputEvents; ++n) CHECK(cycle.write({2, 0, 1, {0xf8}}));
    cycle.block(384, 128);
    CHECK_FALSE(cycle.write({0, 0, 1, {0xf8}}));  // the period's room, not the block's
    CHECK(cycle.end().front().frame == 258);
}
TEST_CASE("native output scheduler uses fake due times and preserves port order") {
    Sink sink;
    BackendMidi midi;
    auto sender = std::make_unique<detail::MidiOutputSender>(sink, midi);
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
    REQUIRE(sender->push({10, {0, 0, 3, {0x90, 60, 100}}}));  // behind its predecessor
    sender->dispatch();
    REQUIRE(sink.sent.size() == 4);
    CHECK(sink.sent.back().seconds == 11);
    CHECK(midi.outputDropped() == 0);
    sink.timestamps = true;
    REQUIRE(sender->push({12, {0, 0, 1, {0xf8}}}));
    sender->dispatch();
    REQUIRE(sink.sent.size() == 5);
    CHECK(sink.sent.back().seconds == 12);  // OS schedules future time
    sink.fail = true;
    REQUIRE(sender->push({13, {0, 0, 1, {0xf8}}}));
    sender->dispatch();
    CHECK(midi.outputDropped() == 1);
    CHECK(midi.outputDropped(0) == 1);
    CHECK(midi.outputDropped(1) == 0);
}
TEST_CASE("native output queue overflow and shutdown discard pending output") {
    Sink sink;
    BackendMidi midi;
    auto sender = std::make_unique<detail::MidiOutputSender>(sink, midi);
    for (std::size_t n = 0; n < detail::kMidiOutputQueueSize; ++n)
        REQUIRE(sender->push({20, {0, 0, 1, {0xf8}}}));
    CHECK_FALSE(sender->push({20, {0, 0, 1, {0xf8}}}));
    CHECK(midi.outputDropped() == 1);
    sender->stop();
    CHECK(midi.outputDropped() == detail::kMidiOutputQueueSize + 1);
    CHECK(sink.sent.empty());
}
TEST_CASE("dummy MIDI output capture retains absolute frames and bounded losses") {
    DummyBackend backend(
        {.midiOutputPorts = {"Synth"}, .midiOutputLatency = {-15}, .midiCaptureEvents = 3});
    REQUIRE(backend.start({.blockSize = 64, .midiOutputs = true}, [&](auto, auto, unsigned n) {
        if (!n) return;
        REQUIRE(backend.midi().write({63, 0, 1, {0xfc}}));
        REQUIRE(backend.midi().write({0, 0, 1, {0xfa}}));
    }));
    CHECK(backend.midi().outputs().names == std::vector<std::string>{"Synth"});
    CHECK(backend.midiOutputLatency() == std::vector<std::int64_t>{-15});
    backend.run(2);
    backend.stop();
    REQUIRE(backend.midiCapture().size() == 3);
    CHECK(backend.midiCapture()[0].frame == 0);
    CHECK(backend.midiCapture()[1].frame == 63);
    CHECK(backend.midiCapture()[2].frame == 64);
    CHECK(backend.midi().outputDropped() == 1);
    CHECK(backend.midi().outputDropped(0) == 1);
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
TEST_CASE("CoreMIDI input packets are read as MIDI 1.0 messages, SysEx put together") {
    BackendMidi midi;
    midi.open();
    midi.publish({{"Keys"}, {}}, {});
    auto queues = std::make_unique<detail::MidiInputQueues>(midi);
    detail::UmpReader reader;
    const auto read = [&](std::vector<std::uint32_t> words) { reader.read(words, *queues, 0, 10); };
    const auto period = [&] {
        midi.begin(64);
        queues->collect(10, 48000, 64);
        midi.block(0, 64);
    };
    // An MTC full frame over two packets, with other messages before, between and after.
    const std::vector<std::uint8_t> full{0xf0, 0x7f, 0x7f, 1, 1, 0x21, 2, 3, 4, 0xf7};
    const auto packets =
        detail::midiOutputUmp({0, 0, 10, {0xf0, 0x7f, 0x7f, 1, 1, 0x21, 2, 3, 4, 0xf7}});
    read({0x20913c64u, packets.words[0], packets.words[1]});
    read({0x10f80000u});
    read({packets.words[2], packets.words[3], 0x20c20700u});
    period();
    REQUIRE(midi.input().size() == 2);
    CHECK(std::equal(midi.input()[0].bytes, midi.input()[0].bytes + 3,
                     std::vector<std::uint8_t>{0x91, 0x3c, 0x64}.begin()));
    CHECK(midi.input()[1].size == 2);
    CHECK(midi.input()[1].bytes[0] == 0xc2);
    REQUIRE(midi.sync().size() == 2);
    CHECK(midi.sync()[0].bytes[0] == 0xf8);
    REQUIRE(midi.sync()[1].size == 10);
    CHECK(std::equal(full.begin(), full.end(), midi.sync()[1].bytes.begin()));
    CHECK(midi.inputDropped() == 0);
    // Packets nothing listens to are stepped over by their length; a SysEx longer than any we use
    // is let go whole, and the next one is read.
    read({0x00000000u, 0x50000000u, 1, 2, 3, 0x20903c40u});
    read({0x30160102u, 0x03040506u, 0x30260102u, 0x03040506u, 0x30310700u, 0});
    read({packets.words[0], packets.words[1], packets.words[2], packets.words[3]});
    period();
    CHECK(midi.input().size() == 1);
    CHECK(midi.sync().size() == 1);
    CHECK(midi.inputDropped() == 0);
    read({0x40903c00u, 0x80000000u});  // MIDI 2.0
    read({0x30167f7fu});               // cut short
    CHECK(midi.inputDropped() == 2);
}
TEST_CASE("native output shutdown sends releases now without endpoint flush") {
    Sink sink;
    BackendMidi midi;
    auto sender = std::make_unique<detail::MidiOutputSender>(sink, midi);
    REQUIRE(sender->push({20, {0, 0, 3, {0x90, 60, 100}}}));
    REQUIRE(sender->push(
        {10, {0, 0, 3, {0x80, 60, 0}}}));  // clamped behind previously scheduled events
    REQUIRE(sender->push({10, {0, 0, 3, {0xb0, 64, 0}}}));
    sender->stop();
    REQUIRE(sink.sent.size() == 2);
    CHECK(sink.sent[0].event.bytes[0] == 0x80);
    CHECK(sink.sent[0].seconds == 10);
    CHECK(sink.sent[1].event.bytes[1] == 64);
    CHECK(midi.outputDropped() == 1);
}

TEST_CASE("native output shutdown still delivers controllers that go back to rest") {
    Sink sink;
    BackendMidi midi;
    auto sender = std::make_unique<detail::MidiOutputSender>(sink, midi);
    REQUIRE(sender->push({20, {0, 0, 3, {0xe0, 0, 96}}}));  // not sent yet: never sent
    REQUIRE(sender->push({20, {0, 0, 3, {0xb0, 7, 127}}}));
    REQUIRE(sender->push({20, {0, 0, 3, {0xe0, 0, 64}}}));
    REQUIRE(sender->push({20, {0, 0, 3, {0xb0, 11, 127}}}));
    REQUIRE(sender->push({20, {0, 0, 3, {0xb0, 1, 0}}}));
    REQUIRE(sender->push({20, {0, 0, 2, {0xd0, 0}}}));
    sender->stop();
    std::vector<std::vector<int>> sent;
    for (const auto& e : sink.sent)
        sent.push_back({e.event.bytes[0], e.event.bytes[1], e.event.bytes[2]});
    CHECK(sent == std::vector<std::vector<int>>{
                      {0xe0, 0, 64}, {0xb0, 11, 127}, {0xb0, 1, 0}, {0xd0, 0, 0}});
    CHECK(midi.outputDropped() == 2);
}

TEST_CASE("timestamped closing releases follow accepted events and wait before disposal") {
    Sink sink;
    BackendMidi midi;
    sink.timestamps = true;
    auto sender = std::make_unique<detail::MidiOutputSender>(sink, midi);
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
        BackendMidi midi;
        sink.timestamps = true;
        auto sender = std::make_unique<detail::MidiOutputSender>(sink, midi);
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
}

TEST_CASE("shutdown keeps a clock slave's pending Stop, ordered with the note releases") {
    for (bool timestamps : {false, true}) {
        CAPTURE(timestamps);
        Sink sink;
        BackendMidi midi;
        sink.timestamps = timestamps;
        auto sender = std::make_unique<detail::MidiOutputSender>(sink, midi);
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

namespace {
template <class Range>
void checkFrameSeqOrder(const Range& events) {
    for (std::size_t i = 1; i < events.size(); ++i) {
        const auto& a = events[i - 1];
        const auto& b = events[i];
        CHECK(a.frame <= b.frame);
        if (a.frame == b.frame)
            CHECK(static_cast<unsigned>(a.bytes[1]) * 16u + a.port <
                  static_cast<unsigned>(b.bytes[1]) * 16u + b.port);
    }
}
}  // namespace

TEST_CASE("MIDI output staging stably sorts reverse and run-ordered full-capacity ties") {
    BackendMidi cycle;
    for (unsigned mode : {0u, 1u, 2u}) {
        CAPTURE(mode);
        openOutputs(cycle, 16, 64);
        cycle.block(0, 64);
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
        CHECK(cycle.outputDropped() == 1);
        const auto events = cycle.end();
        REQUIRE(events.size() == kMaxMidiOutputEvents);
        checkFrameSeqOrder(events);
    }
}

TEST_CASE("MIDI validation guards routeMidi and dummy ingress with stable capacity sorting") {
    std::uint8_t routed[3]{};
    // Valid 2-byte and 3-byte channel messages pass.
    CHECK(routeMidi({0, 0, 2, {0xc0, 12, 0}}, 1, 0, 0, routed));
    CHECK((routed[0] == 0xc0 && routed[1] == 12 && routed[2] == 0));
    CHECK(routeMidi({0, 0, 3, {0x9f, 127, 100}}, 1, 16, 2, routed));
    CHECK((routed[0] == 0x91 && routed[1] == 127 && routed[2] == 100));
    // Malformed lengths, status bytes, system bytes and high-bit data fail.
    for (const MidiInputEvent bad :
         {MidiInputEvent{0, 0, 2, {0x90, 60, 100}}, MidiInputEvent{0, 0, 3, {0xc0, 12, 0}},
          MidiInputEvent{0, 0, 3, {0x70, 60, 100}}, MidiInputEvent{0, 0, 3, {0x9f, 128, 100}},
          MidiInputEvent{0, 0, 3, {0x90, 60, 200}}, MidiInputEvent{0, 0, 1, {0xf8, 0, 0}}})
        CHECK_FALSE(routeMidi(bad, 1, 0, 0, routed));

    std::vector<MidiInputEvent> seenMidi;
    std::vector<SyncMidiEvent> seenSync;
    DummyBackend backend(
        {.midiPorts = {"Keys"},
         .midi =
             [](std::vector<MidiInputEvent>& out, std::uint32_t, std::int64_t) {
                 // Invalid messages are rejected and counted without taking capacity.
                 out.insert(out.end(), {{0, 0, 2, {0x90, 60, 100}},
                                        {0, 0, 3, {0xc0, 1, 0}},
                                        {0, 0, 3, {0x9f, 128, 100}},
                                        {0, 0, 3, {0x7f, 60, 100}}});
                 for (unsigned i = 0; i < kMaxMidiInputEvents + 2; ++i)
                     out.push_back({63 - (i % 64),
                                    static_cast<std::uint16_t>(i % 16),
                                    3,
                                    {0x90, static_cast<std::uint8_t>((i / 16) & 127), 64}});
             },
         .sync =
             [](std::vector<SyncMidiEvent>& out, std::uint32_t, std::int64_t) {
                 out.push_back({0, 0, 2, {0xf1, 0x80}});
                 out.push_back({0, 0, 10, {0xf0, 0x7f, 0x80, 1, 1, 0, 0, 0, 0, 0xf7}});
                 for (unsigned i = 0; i < kMaxSyncMidiEvents + 1; ++i)
                     out.push_back({63 - (i % 64), static_cast<std::uint16_t>(i), 1, {0xf8}});
             }});
    REQUIRE(backend.start({.blockSize = 64, .midiInputs = true}, [&](auto, auto, unsigned n) {
        if (!n) return;
        seenMidi.assign(backend.midi().input().begin(), backend.midi().input().end());
        seenSync.assign(backend.midi().sync().begin(), backend.midi().sync().end());
    }));
    backend.run(1);
    backend.stop();
    REQUIRE(seenMidi.size() == kMaxMidiInputEvents);
    checkFrameSeqOrder(seenMidi);
    REQUIRE(seenSync.size() == kMaxSyncMidiEvents);
    for (std::size_t i = 1; i < seenSync.size(); ++i) {
        CHECK(seenSync[i - 1].frame <= seenSync[i].frame);
        if (seenSync[i - 1].frame == seenSync[i].frame)
            CHECK(seenSync[i - 1].port < seenSync[i].port);
    }
    // 4 invalid MIDI + 2 MIDI overflow + 2 invalid sync + 1 sync overflow = 9.
    CHECK(backend.midi().inputDropped() == 9);
}
