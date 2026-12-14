// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <tuple>
#include <vector>
#include "plan.h"
#include "rack_runtime.h"

namespace {
using namespace supple;
using namespace supple::engine;
namespace d = supple::engine::detail;

host::Event makeNote(host::Event::Kind kind, std::uint32_t time, std::int16_t port,
                     std::int16_t channel, std::int16_t key, std::int32_t noteId,
                     double velocity = 0.75) {
    host::Event e;
    e.kind = kind;
    e.time = time;
    e.port = port;
    e.channel = channel;
    e.key = key;
    e.noteId = noteId;
    e.velocity = velocity;
    return e;
}

host::OutputEvent makeOutNote(host::OutputEvent::Kind kind, std::uint32_t time, std::int16_t port,
                              std::int16_t channel, std::int16_t key, std::int32_t noteId,
                              double velocity = 0.75) {
    host::OutputEvent o;
    o.kind = kind;
    o.time = time;
    o.port = port;
    o.channel = channel;
    o.key = key;
    o.noteId = noteId;
    o.value = velocity;
    return o;
}

host::OutputEvent makeOutMidi(std::uint32_t time, std::int16_t port, std::uint8_t b0,
                              std::uint8_t b1, std::uint8_t b2) {
    host::OutputEvent o;
    o.kind = host::OutputEvent::Kind::Midi;
    o.time = time;
    o.port = port;
    o.midi[0] = b0;
    o.midi[1] = b1;
    o.midi[2] = b2;
    return o;
}

d::Node makeMidiTrackNode(std::size_t pool, std::size_t timelineInputs, bool withLive) {
    d::Node node;
    const std::size_t live = withLive ? 16 * 128 : 0;
    node.midiHeld.assign(pool, {});
    for (std::size_t s = pool; s-- > 0;) node.midiFree.push_back(static_cast<std::int32_t>(s));
    node.midiFree.reserve(pool);
    node.midiInput.assign(timelineInputs + live, -1);
    node.midiLiveBase = static_cast<std::int32_t>(timelineInputs);
    node.midiRoutedBase = static_cast<std::int32_t>(timelineInputs + live);
    if (withLive) node.midiIn = d::Node::MidiIn{"Keys", 0, 0, 1};
    node.midiStage.blockEvents.reserve(64);
    node.midiSortScratch.reserve(64);
    node.midiOrder.prepare(64, 64);
    node.midiPreFx.reserve(64);
    node.midiPostFx.reserve(64);
    node.midiPreTimeline.reserve(64);
    node.midiPostTimeline.reserve(64);
    node.midiInstrument.reserve(64);
    node.midiChain.reserve(64);
    return node;
}
}  // namespace

TEST_CASE("event sort preserves leading releases, equal-time order and shared scratch bounds" *
          doctest::description("rt")) {
    using K = host::Event::Kind;
    std::vector<host::Event> events;
    events.reserve(96);
    // Leading special releases at time 0 must remain at [0..releases).
    events.push_back(makeNote(K::NoteOff, 0, 0, 0, 60, 1001, 0.0));
    events.push_back(makeNote(K::NoteOff, 0, 0, 0, 64, 1002, 0.0));
    // Interleaved notes, automation and modulation with ties and reverse times (> kRun=16).
    for (std::uint32_t i = 0; i < 40; ++i) {
        const std::uint32_t t = (39 - i) % 8;
        events.push_back(makeNote(K::NoteOn, t, 0, 0, static_cast<std::int16_t>(40 + i),
                                  static_cast<std::int32_t>(i)));
        host::Event param;
        param.kind = K::Param;
        param.time = t;
        param.paramId = 100 + i;
        param.value = static_cast<double>(i);
        events.push_back(param);
    }

    auto verify = [&](const std::vector<host::Event>& sorted,
                      const std::vector<host::Event>& original) {
        REQUIRE(sorted.size() == original.size());
        // Leading special releases stay first in exact order.
        CHECK(sorted[0].kind == K::NoteOff);
        CHECK(sorted[0].noteId == 1001);
        CHECK(sorted[1].kind == K::NoteOff);
        CHECK(sorted[1].noteId == 1002);
        for (std::size_t i = 1; i < sorted.size(); ++i) CHECK(sorted[i - 1].time <= sorted[i].time);
        // Same-time entries preserve original arrival order (note before its paired param,
        // and earlier loop iterations before later ones).
        std::vector<std::size_t> expected(original.size());
        for (std::size_t i = 0; i < original.size(); ++i) expected[i] = i;
        std::stable_sort(expected.begin(), expected.end(), [&](std::size_t a, std::size_t b) {
            return original[a].time < original[b].time;
        });
        for (std::size_t i = 0; i < sorted.size(); ++i) {
            const auto& want = original[expected[i]];
            CHECK(sorted[i].kind == want.kind);
            CHECK(sorted[i].time == want.time);
            CHECK(sorted[i].noteId == want.noteId);
            CHECK(sorted[i].paramId == want.paramId);
        }
    };

    // Normal preallocated scratch, undersized scratch, null scratch, and aliased scratch all
    // produce bit-identical stable output without allocating.
    {
        auto copy = events;
        std::vector<host::Event> scratch;
        scratch.reserve(events.size());
        d::sortEventsByTime(copy, &scratch);
        verify(copy, events);
    }
    {
        auto copy = events;
        std::vector<host::Event> smallScratch;
        smallScratch.reserve(4);
        d::sortEventsByTime(copy, &smallScratch);
        CHECK(smallScratch.capacity() == 4);
        verify(copy, events);
    }
    {
        auto copy = events;
        d::sortEventsByTime(copy, nullptr);
        verify(copy, events);
    }
    {
        auto copy = events;
        d::sortEventsByTime(copy, &copy);  // aliased guard
        verify(copy, events);
    }

    // MidiOrder preserves larger shared scratch capacity and handles oversized/aliased safely.
    d::MidiOrder order;
    order.prepare(8, 32);
    std::vector<host::Event> midi;
    midi.reserve(8);
    midi.push_back(makeNote(K::NoteOn, 5, 0, 0, 60, 1));
    midi.push_back(makeNote(K::NoteOff, 5, 0, 0, 62, 2));
    std::vector<host::Event> sharedScratch;
    sharedScratch.reserve(128);
    const std::size_t largeCap = sharedScratch.capacity();
    order.sort(
        midi, sharedScratch, [](const auto& e) { return e.time; },
        [](const auto& e) { return std::tuple{e.noteId, e.port, e.channel, e.key}; },
        [](const auto& e) { return e.kind == K::NoteOff  ? 0
                                   : e.kind == K::NoteOn ? 2
                                                         : 1; });
    CHECK(sharedScratch.capacity() == largeCap);
    REQUIRE(midi.size() == 2);
    CHECK(midi[0].kind == K::NoteOff);  // release precedes onset for distinct voices at same frame
    CHECK(midi[1].kind == K::NoteOn);

    // Oversized MidiOrder fallback never reallocates indices or scratch.
    d::MidiOrder tinyOrder;
    tinyOrder.prepare(1, 32);
    std::vector<host::Event> tinyScratch;
    tinyScratch.reserve(1);
    std::vector<host::Event> over = {makeNote(K::NoteOn, 8, 0, 0, 60, 1),
                                     makeNote(K::NoteOn, 2, 0, 0, 64, 2)};
    tinyOrder.sort(
        over, tinyScratch, [](const auto& e) { return e.time; },
        [](const auto& e) { return std::tuple{e.noteId, e.port, e.channel, e.key}; },
        [](const auto& e) { return e.kind == K::NoteOff  ? 0
                                   : e.kind == K::NoteOn ? 2
                                                         : 1; });
    CHECK(tinyOrder.indices.capacity() == 1);
    CHECK(tinyScratch.capacity() == 1);
    CHECK(over[0].time == 2);
    CHECK(over[1].time == 8);
}

TEST_CASE("MIDI bus validates plugin outputs, wildcards, capacities and merged order" *
          doctest::description("rt")) {
    using K = host::Event::Kind;
    using OK = host::OutputEvent::Kind;

    d::Node node;
    node.midiBusOn = true;
    node.midiHeld.assign(4, {});
    node.midiBusStages = {0};
    node.midiBus.reserve(64);
    node.midiBusNext.reserve(64);
    node.midiBusGen.reserve(64);
    node.midiPostFx.reserve(64);
    node.midiPostTimeline.reserve(64);
    node.midiPostHeld.assign(4 + d::kBusVoices, {});

    d::Stage st;
    st.busPart = 0;
    st.busMerge = true;
    st.busLive = true;
    st.busBase = 4;
    st.busHeld.assign(d::kBusVoices, {});
    st.processed = true;
    st.outStorage.resize(32);
    st.outEvents.storage = st.outStorage;

    // Existing bus event at frame 10 (should precede stage output at frame 10 when merging).
    d::BusEvent pre;
    pre.event = makeNote(K::NoteOn, 10, 0, 0, 55, 0, 0.5);
    pre.part = -1;
    node.midiBus.push_back(pre);

    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    std::vector<host::OutputEvent> outs = {
        // Unsorted valid note-ons (frame 10 before frame 4) to verify stable sorting before merge.
        makeOutNote(OK::NoteOn, 10, 0, 0, 60, 7, 0.8),
        makeOutNote(OK::NoteOn, 4, 0, 1, 64, 8, 0.6),
        // Invalid NoteOns: negative port, out-of-range channel/key, bad noteId, non-finite vel.
        makeOutNote(OK::NoteOn, 5, -1, 0, 61, 9, 0.5),
        makeOutNote(OK::NoteOn, 5, 0, -1, 61, 10, 0.5),
        makeOutNote(OK::NoteOn, 5, 0, 16, 61, 11, 0.5),
        makeOutNote(OK::NoteOn, 5, 0, 0, -1, 12, 0.5),
        makeOutNote(OK::NoteOn, 5, 0, 0, 128, 13, 0.5),
        makeOutNote(OK::NoteOn, 5, 0, 0, 61, -2, 0.5),
        makeOutNote(OK::NoteOn, 5, 0, 0, 61, 14, nan),
        makeOutNote(OK::NoteOn, 5, 0, 0, 61, 15, inf),
        makeOutNote(OK::NoteOn, 5, 0, 0, 61, 16, -inf),
        // Invalid NoteOff/NoteChoke (< -1 must NOT act as wildcard and kill held notes).
        makeOutNote(OK::NoteOff, 11, -2, 0, 60, -1, 0.0),
        makeOutNote(OK::NoteOff, 11, 0, -2, 60, -1, 0.0),
        makeOutNote(OK::NoteOff, 11, 0, 0, -2, -1, 0.0),
        makeOutNote(OK::NoteOff, 11, 0, 0, 60, -2, 0.0),
        makeOutNote(OK::NoteChoke, 11, 0, 16, 60, -1, 0.0),
        makeOutNote(OK::NoteChoke, 11, 0, 0, 128, -1, 0.0),
        // Malformed MIDI 1.0 outputs: negative port, non-status, SysEx, high-bit data bytes.
        makeOutMidi(12, -1, 0x80, 60, 0),    // invalid port must NOT wildcard-release key 60
        makeOutMidi(12, 0, 0x70, 60, 64),    // non-status byte
        makeOutMidi(12, 0, 0xf0, 1, 2),      // SysEx start
        makeOutMidi(12, 0, 0x90, 0x80, 64),  // high-bit key
        makeOutMidi(12, 0, 0x90, 60, 0x80),  // high-bit velocity
        makeOutMidi(12, 0, 0xb0, 7, 0x80),   // high-bit CC data
    };
    REQUIRE(outs.size() <= st.outStorage.size());
    std::copy(outs.begin(), outs.end(), st.outStorage.begin());
    st.outEvents.count = outs.size();

    d::stageMidiBus(node, st);

    // Only the 2 valid NoteOns entered busHeld; none were killed by invalid <-1 NoteOffs.
    CHECK(st.busHeld[0].high);
    CHECK(st.busHeld[0].key == 60);
    CHECK(st.busHeld[1].high);
    CHECK(st.busHeld[1].key == 64);
    CHECK_FALSE(st.busHeld[2].high);
    CHECK(st.busControllers[0] == 0);

    // Merged bus order: frame 4 (generated), frame 10 (pre-FX bus first), frame 10 (generated).
    REQUIRE(node.midiBus.size() == 3);
    CHECK(node.midiBus[0].event.time == 4);
    CHECK(node.midiBus[0].event.key == 64);
    CHECK(node.midiBus[1].event.time == 10);
    CHECK(node.midiBus[1].part == -1);
    CHECK(node.midiBus[1].event.key == 55);
    CHECK(node.midiBus[2].event.time == 10);
    CHECK(node.midiBus[2].part == 0);
    CHECK(node.midiBus[2].event.key == 60);

    // Exact -1 wildcard NoteOff releases channel 0 (key 60) while leaving channel 1 (key 64) held.
    node.midiBus.clear();
    st.outStorage[0] = makeOutNote(OK::NoteOff, 15, -1, 0, -1, -1, 0.0);
    st.outEvents.count = 1;
    d::stageMidiBus(node, st);
    CHECK_FALSE(st.busHeld[0].high);
    CHECK(st.busHeld[1].high);

    // Capacity exhaustion in midiBusGen drops NoteOn without leaving a stuck busHeld voice.
    node.midiBusGen.clear();
    node.midiBusGen.shrink_to_fit();
    st.outStorage[0] = makeOutNote(OK::NoteOn, 20, 0, 2, 72, 99, 0.9);
    st.outEvents.count = 1;
    const auto droppedBefore = st.voiceDropped;
    d::stageMidiBus(node, st);
    CHECK(st.voiceDropped == droppedBefore + 1);
    CHECK_FALSE(st.busHeld[0].high);
    CHECK(st.busHeld[1].high);
    CHECK_FALSE(st.busHeld[2].high);

    // finishMidiBus rejects malformed NoteOn without corrupting midiPostHeld.
    node.chain.push_back(std::move(st));
    node.midiBus.clear();
    d::BusEvent bad;
    bad.event = makeNote(K::NoteOn, 0, 0, 0, 60, 0, nan);
    node.midiBus.push_back(bad);
    d::BusEvent good;
    good.event = makeNote(K::NoteOn, 1, 0, 0, 62, 1, 2.5);
    node.midiBus.push_back(good);
    d::finishMidiBus(node);
    REQUIRE(node.midiPostFx.size() == 1);
    CHECK(node.midiPostFx[0].key == 62);
    CHECK_FALSE(node.midiPostHeld[0].high);
    CHECK(node.midiPostHeld[1].high);
    CHECK(node.midiPostHeld[1].velocity == 127);
}

TEST_CASE("track MIDI stream and processBlock reject invalid live MIDI without corrupting state" *
          doctest::description("rt")) {
    using K = host::Event::Kind;

    // Direct finishTrackMidi test: raw high-bit keys, out-of-range channels and NaN velocity
    // must not alias into midiLiveBase + channel*128 + key or leave stuck slots.
    auto node = makeMidiTrackNode(4, 2, true);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    node.midiStage.blockEvents = {
        makeNote(K::NoteOn, 0, 0, 0, 128, -1, 0.8),  // raw high-bit key
        makeNote(K::NoteOn, 0, 0, 0, 255, -1, 0.8),  // high-bit key
        makeNote(K::NoteOn, 0, 0, -1, 60, -1, 0.8),  // negative channel
        makeNote(K::NoteOn, 0, 0, 16, 60, -1, 0.8),  // out-of-range channel
        makeNote(K::NoteOn, 0, 0, 0, 60, -1, nan),   // non-finite velocity
        makeNote(K::NoteOn, 1, 0, 0, 60, -1, 0.75),  // valid live note
    };
    host::Event badMidi;
    badMidi.kind = K::Midi;
    badMidi.time = 1;
    badMidi.midi[0] = 0xb0;
    badMidi.midi[1] = 120;
    badMidi.midi[2] = 0x80;  // invalid high-bit data byte must not trigger All Sound Off
    node.midiStage.blockEvents.push_back(badMidi);

    d::finishTrackMidi(node);
    REQUIRE(node.midiPreFx.size() == 1);
    CHECK(node.midiPreFx[0].kind == K::NoteOn);
    CHECK(node.midiPreFx[0].key == 60);
    const int heldCount = static_cast<int>(std::count_if(
        node.midiHeld.begin(), node.midiHeld.end(), [](const d::MidiSlot& s) { return s.high; }));
    CHECK(heldCount == 1);

    // End-to-end compile + prepare + processBlock with live MIDI input containing invalid bytes
    // and reverse-ordered valid messages with same-frame ties.
    model::EditTxn edit(model::Session::create(model::Project{}), 1);
    model::Track tr;
    tr.parent = model::kMaster;
    tr.type = model::StripType::Channel;
    const model::Id trackId = edit.create(tr);
    edit.modify<model::Track>(model::kMaster,
                              [&](auto& master) { master.children.push_back(trackId); });
    model::Route midiIn;
    midiIn.from.midiDevice = "Keys";
    midiIn.to.track = trackId;
    midiIn.midi.emplace();
    const model::Id routeId = edit.create(midiIn);
    edit.modify<model::Track>(trackId, [&](auto& t) {
        t.record.input = routeId;
        t.record.armed = true;
        t.record.monitor = model::Monitor::On;
    });
    const model::Session session = requireValue(edit.commit());

    InstancePool pool([](const model::PluginRef&) -> Result<host::PluginInfo> {
        return Error("test.plugin", "unused");
    });
    d::Plan plan = requireValue(d::compile(session, pool, 0.0, 64, 48000.0));
    REQUIRE(d::prepare(plan, session));

    d::Node* liveNode = d::findNode(plan, trackId);
    REQUIRE(liveNode != nullptr);
    REQUIRE(liveNode->midiIn.has_value());
    liveNode->midiIn->ports = 1;

    std::vector<MidiInputEvent> device = {
        {2, 0, 3, {0x90, 0x80, 100}},  // invalid high-bit key
        {2, 0, 3, {0x90, 60, 0x80}},   // invalid high-bit velocity
        {2, 0, 2, {0x90, 60, 100}},    // truncated note-on
        {2, 0, 3, {0x70, 60, 100}},    // non-status byte
        {10, 0, 3, {0x90, 64, 90}},    // valid note-on at frame 10
        {4, 0, 3, {0x90, 60, 100}},    // earlier valid note-on at frame 4
        {4, 0, 3, {0x90, 67, 80}},     // same-frame tie at frame 4
    };
    plan.deviceMidi = device;
    plan.deviceMidiOffset = 0;
    REQUIRE(d::processBlock(plan, 0, 64, true));

    REQUIRE(liveNode->midiPreFx.size() == 3);
    CHECK(liveNode->midiPreFx[0].time == 4);
    CHECK(liveNode->midiPreFx[0].key == 60);
    CHECK(liveNode->midiPreFx[1].time == 4);
    CHECK(liveNode->midiPreFx[1].key == 67);
    CHECK(liveNode->midiPreFx[2].time == 10);
    CHECK(liveNode->midiPreFx[2].key == 64);
}
