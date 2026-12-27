// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <tuple>
#include <vector>
#include "midi/track_midi.h"
#include "playback/plan.h"
#include "playback/plan_compile.h"
#include "playback/plan_process.h"

namespace {
using namespace supple;
using namespace supple::engine;
namespace d = supple::engine::detail;

host::Event noteEv(host::Event::Kind k, std::uint32_t t, std::int16_t ch, std::int16_t key,
                   std::int32_t id, double v = 0.75) {
    host::Event e{};
    e.kind = k;
    e.time = t;
    e.channel = ch;
    e.key = key;
    e.noteId = id;
    e.velocity = v;
    return e;
}

host::OutputEvent outNote(host::OutputEvent::Kind k, std::uint32_t t, std::int16_t p,
                          std::int16_t ch, std::int16_t key, std::int32_t id, double v = 0.75) {
    host::OutputEvent o{};
    o.kind = k;
    o.time = t;
    o.port = p;
    o.channel = ch;
    o.key = key;
    o.noteId = id;
    o.value = v;
    return o;
}

template <class Range, class Time, class Seq>
void checkStableOrder(const Range& items, Time time, Seq seq) {
    for (std::size_t i = 1; i < items.size(); ++i) {
        REQUIRE(time(items[i - 1]) <= time(items[i]));
        if (time(items[i - 1]) == time(items[i])) REQUIRE(seq(items[i - 1]) < seq(items[i]));
    }
}

void sortMidi(d::MidiOrder& order, std::vector<host::Event>& ev, std::vector<host::Event>& scr) {
    using K = host::Event::Kind;
    order.sort(
        ev, scr, [](const auto& e) { return e.time; },
        [](const auto& e) { return std::tuple{e.noteId, e.port, e.channel, e.key}; },
        [](const auto& e) {
            return e.kind == K::NoteOff  ? d::kReleaseRank
                   : e.kind == K::NoteOn ? d::kOnsetRank
                                         : d::kControllerRank;
        },
        [](const auto& e) {
            return e.kind == K::NoteOn ? d::onsetKey(0, e.channel, e.key)
                   : e.kind == K::Midi ? d::messageKey(0, e.midi[0], e.midi[1])
                                       : d::MidiKey{};
        });
}
}  // namespace

TEST_CASE("event sort, fallbacks, MidiOrder and shortMidiLength" * doctest::description("rt")) {
    using K = host::Event::Kind;
    const std::uint8_t lens[][2] = {
        {0x00, 0}, {0x7f, 0}, {0x80, 3}, {0x9f, 3}, {0xb0, 3}, {0xc0, 2}, {0xdf, 2}, {0xe0, 3},
        {0xf0, 0}, {0xf1, 2}, {0xf2, 3}, {0xf3, 2}, {0xf4, 0}, {0xf6, 1}, {0xf7, 0}, {0xf8, 1}};
    for (const auto& c : lens) CHECK(d::shortMidiLength(c[0]) == c[1]);

    // Leading releases at time 0 stay first; ties and reverse times (> kRun) stay stable.
    std::vector<host::Event> events = {noteEv(K::NoteOff, 0, 0, 60, 1001, 0.0),
                                       noteEv(K::NoteOff, 0, 0, 64, 1002, 0.0)};
    for (std::uint32_t i = 0; i < 40; ++i) {
        const std::uint32_t t = (39 - i) % 8;
        events.push_back(noteEv(K::NoteOn, t, 0, static_cast<std::int16_t>(40 + i),
                                static_cast<std::int32_t>(i)));
        host::Event p{};
        p.kind = K::Param;
        p.time = t;
        p.paramId = 100 + i;
        p.value = static_cast<double>(i);
        events.push_back(p);
    }
    std::vector<std::size_t> want(events.size());
    std::iota(want.begin(), want.end(), 0);
    std::stable_sort(want.begin(), want.end(),
                     [&](std::size_t a, std::size_t b) { return events[a].time < events[b].time; });
    for (int mode = 0; mode < 4; ++mode) {
        auto copy = events;
        std::vector<host::Event> scratch;
        if (mode < 2) scratch.reserve(mode == 0 ? events.size() : 4);
        d::sortEventsByTime(copy, mode == 2 ? nullptr : mode == 3 ? &copy : &scratch);
        if (mode == 1) CHECK(scratch.capacity() == 4);
        REQUIRE(copy.size() == events.size());
        CHECK((copy[0].noteId == 1001 && copy[1].noteId == 1002));
        for (std::size_t i = 0; i < copy.size(); ++i) {
            const auto& w = events[want[i]];
            CHECK((copy[i].kind == w.kind && copy[i].time == w.time && copy[i].noteId == w.noteId &&
                   copy[i].paramId == w.paramId));
        }
    }

    // Mixed ties on both sides of the run boundary, merged in place and through scratch.
    struct Timed {
        std::uint32_t time, seq;
    };
    auto tKey = [](const Timed& x) noexcept SUPPLE_RT { return x.time; };
    auto sKey = [](const Timed& x) noexcept { return x.seq; };
    const std::uint32_t mixedTimes[] = {2, 0, 1, 2, 0, 1, 2, 0, 1, 2, 0, 1, 2, 0, 1, 2, 1, 0, 2, 1};
    const std::uint32_t mixedWant[] = {1,  4,  7,  10, 13, 17, 2, 5,  8,  11,
                                       14, 16, 19, 0,  3,  6,  9, 12, 15, 18};
    std::vector<Timed> mixedScr(20);
    for (const bool buffered : {false, true}) {
        std::vector<Timed> mixed;
        for (std::uint32_t i = 0; i < 20; ++i) mixed.push_back({mixedTimes[i], i});
        d::stableTimeSort(std::span<Timed>(mixed),
                          buffered ? std::span<Timed>(mixedScr) : std::span<Timed>{}, tKey);
        for (std::size_t i = 0; i < 20; ++i) CHECK(mixed[i].seq == mixedWant[i]);
    }

    // Undersized, exact-alias and partial-overlap scratch fall back to the in-place merge.
    constexpr std::size_t kSubN = 257;
    std::vector<Timed> base(kSubN), small(16), buf(kSubN + 4);
    for (std::size_t i = 0; i < kSubN; ++i)
        base[i] = {static_cast<std::uint32_t>((kSubN - 1 - i) % 19), static_cast<std::uint32_t>(i)};
    for (int mode = 0; mode < 3; ++mode) {
        std::copy(base.begin(), base.end(), buf.begin());
        auto items = std::span<Timed>(buf.data(), kSubN);
        auto scr = mode == 0   ? std::span<Timed>(small)
                   : mode == 1 ? items
                               : std::span<Timed>(buf.data() + 3, kSubN);
        d::stableTimeSort(items, scr, tKey);
        checkStableOrder(items, tKey, sKey);
    }

    // OutputEvent unsorted (> kRun) via shared host::stableTimeSort without scratch.
    std::vector<host::OutputEvent> outEv;
    for (std::uint32_t i = 0; i < 48; ++i)
        outEv.push_back(outNote(host::OutputEvent::Kind::NoteOn, (47 - i) % 9, 0, 0, 60,
                                static_cast<std::int32_t>(i)));
    host::stableTimeSort(std::span<host::OutputEvent>(outEv), std::span<host::OutputEvent>{},
                         [](const host::OutputEvent& e) noexcept SUPPLE_RT { return e.time; });
    checkStableOrder(
        outEv, [](const auto& e) { return e.time; }, [](const auto& e) { return e.noteId; });

    // MidiOrder: scratch capacity preservation, release-before-onset across voices, same-voice
    // chronology at one frame, and allocation-free oversized/aliased fallback with ties.
    d::MidiOrder order, tinyOrder;
    order.prepare(16, 32);
    tinyOrder.prepare(1, 32);
    std::vector<host::Event> midi = {noteEv(K::NoteOn, 5, 0, 60, 1),
                                     noteEv(K::NoteOff, 5, 0, 62, 2),
                                     noteEv(K::NoteOn, 7, 0, 64, 3),
                                     noteEv(K::NoteOff, 7, 0, 64, 3)},
                             sharedScr, tinyScr, over;
    sharedScr.reserve(128);
    tinyScr.reserve(1);
    const std::size_t largeCap = sharedScr.capacity();
    sortMidi(order, midi, sharedScr);
    CHECK((sharedScr.capacity() == largeCap && midi.size() == 4));
    CHECK((midi[0].kind == K::NoteOff && midi[0].noteId == 2 && midi[1].noteId == 1 &&
           midi[2].kind == K::NoteOn && midi[3].kind == K::NoteOff));
    // Already in order: nothing moves. Onsets only: the voice pass is skipped, address
    // order still holds.
    sortMidi(order, midi, sharedScr);
    CHECK((midi[0].noteId == 2 && midi[1].noteId == 1 && midi[2].kind == K::NoteOn &&
           midi[3].kind == K::NoteOff));
    std::vector<host::Event> onsets = {noteEv(K::NoteOn, 3, 0, 62, 9),
                                       noteEv(K::NoteOn, 3, 0, 60, 4),
                                       noteEv(K::NoteOn, 1, 0, 64, 7)};
    sortMidi(order, onsets, sharedScr);
    CHECK((onsets[0].noteId == 7 && onsets[1].noteId == 4 && onsets[2].noteId == 9));
    // A key's pressure follows the onset it came after, and only that one's: what came before is
    // for the note that ends there. The sostenuto pedal follows any of its channel.
    const auto message = [](std::uint32_t t, std::uint8_t status, std::uint8_t data1,
                            std::uint8_t value) {
        host::Event e{};
        e.kind = K::Midi;
        e.time = t;
        e.midi[0] = status;
        e.midi[1] = data1;
        e.midi[2] = value;
        return e;
    };
    const auto press = [&](std::uint32_t t, std::uint8_t key, std::uint8_t value) {
        return message(t, 0xa0, key, value);
    };
    std::vector<host::Event> pressed = {press(4, 60, 1),
                                        noteEv(K::NoteOff, 4, 0, 60, 1),
                                        noteEv(K::NoteOn, 4, 0, 60, 2),
                                        press(4, 60, 2),
                                        press(4, 62, 3),
                                        noteEv(K::NoteOn, 4, 0, 62, 3),
                                        press(5, 60, 4),
                                        noteEv(K::NoteOn, 5, 1, 60, 4),
                                        press(5, 60, 5),
                                        message(6, 0xb0, 66, 6),
                                        noteEv(K::NoteOn, 6, 0, 64, 6),
                                        message(6, 0xb1, 66, 7),
                                        message(6, 0xb0, 66, 8),
                                        message(6, 0xb0, 64, 9)};
    sortMidi(order, pressed, sharedScr);
    std::vector<int> run;  // a note's id, or minus a message's value
    for (const auto& e : pressed) run.push_back(e.kind == K::Midi ? -e.midi[2] : e.noteId);
    CHECK(run == std::vector<int>{1, -1, -3, 2, 3, -2, -4, -5, 4, -6, -7, -9, 6, -8});
    for (std::uint32_t i = 0; i < 40; ++i)
        over.push_back(noteEv(i % 2 ? K::NoteOff : K::NoteOn, (39 - i) % 6, 0, 60,
                              static_cast<std::int32_t>(i)));
    auto overAlias = over;
    sortMidi(tinyOrder, over, tinyScr);
    sortMidi(order, overAlias, overAlias);
    CHECK((tinyOrder.indices.capacity() == 1 && tinyScr.capacity() == 1));
    for (const auto* seq : {&over, &overAlias})
        checkStableOrder(
            *seq, [](const auto& e) { return e.time; }, [](const auto& e) { return e.noteId; });
}

TEST_CASE("MIDI bus validates plugin outputs, wildcards, capacities and merged order" *
          doctest::description("rt")) {
    using K = host::Event::Kind;
    using OK = host::OutputEvent::Kind;
    const double nan = std::numeric_limits<double>::quiet_NaN(),
                 inf = std::numeric_limits<double>::infinity();

    d::Node node;
    node.midiBusOn = true;
    node.midiHeld.assign(4, {});
    node.midiBusStages = {0};
    for (auto* v : {&node.midiBus, &node.midiBusNext, &node.midiBusGen}) v->reserve(64);
    node.midiPostFx.reserve(64);
    node.midiPostTimeline.reserve(64);
    node.midiPostHeld.assign(4 + d::kBusVoices, {});

    d::Stage st;
    st.busPart = 0;
    st.busMerge = st.busLive = st.processed = true;
    st.busBase = 4;
    st.busHeld.assign(d::kBusVoices, {});
    st.outStorage.resize(32);
    st.outEvents.storage = st.outStorage;
    node.midiBus.push_back({noteEv(K::NoteOn, 10, 0, 55, 0, 0.5), -1});

    std::vector<host::OutputEvent> outs = {
        outNote(OK::NoteOn, 10, 0, 0, 60, 7, 0.8),   outNote(OK::NoteOn, 4, 0, 1, 64, 8, 0.6),
        outNote(OK::NoteOn, 5, -1, 0, 61, 9, 0.5),   outNote(OK::NoteOn, 5, 0, -1, 61, 10, 0.5),
        outNote(OK::NoteOn, 5, 0, 16, 61, 11, 0.5),  outNote(OK::NoteOn, 5, 0, 0, -1, 12, 0.5),
        outNote(OK::NoteOn, 5, 0, 0, 128, 13, 0.5),  outNote(OK::NoteOn, 5, 0, 0, 61, -2, 0.5),
        outNote(OK::NoteOn, 5, 0, 0, 61, 14, nan),   outNote(OK::NoteOn, 5, 0, 0, 61, 15, inf),
        outNote(OK::NoteOn, 5, 0, 0, 61, 16, -inf),  outNote(OK::NoteOff, 11, -2, 0, 60, -1, 0.0),
        outNote(OK::NoteOff, 11, 0, -2, 60, -1, 0),  outNote(OK::NoteOff, 11, 0, 0, -2, -1, 0.0),
        outNote(OK::NoteOff, 11, 0, 0, 60, -2, 0),   outNote(OK::NoteChoke, 11, 0, 16, 60, -1, 0),
        outNote(OK::NoteChoke, 11, 0, 0, 128, -1, 0)};
    const std::int16_t badMidi[][4] = {{-1, 0x80, 60, 0},   {0, 0x70, 60, 64},
                                       {0, 0xf0, 1, 2},     {0, 0x90, 0x80, 64},
                                       {0, 0x90, 60, 0x80}, {0, 0xb0, 7, 0x80}};
    for (const auto& m : badMidi) {
        host::OutputEvent o{};
        o.kind = OK::Midi;
        o.time = 12;
        o.port = m[0];
        o.midi[0] = static_cast<std::uint8_t>(m[1]);
        o.midi[1] = static_cast<std::uint8_t>(m[2]);
        o.midi[2] = static_cast<std::uint8_t>(m[3]);
        outs.push_back(o);
    }
    REQUIRE(outs.size() <= st.outStorage.size());
    std::copy(outs.begin(), outs.end(), st.outStorage.begin());
    st.outEvents.count = outs.size();
    d::stageMidiBus(node, st);

    CHECK((st.busHeld[0].high && st.busHeld[0].key == 60 && st.busHeld[1].high &&
           st.busHeld[1].key == 64 && !st.busHeld[2].high && st.busControllers[0] == 0));
    REQUIRE(node.midiBus.size() == 3);
    const std::tuple<std::uint32_t, std::int16_t, std::int16_t> wantBus[] = {
        {4, 0, 64}, {10, -1, 55}, {10, 0, 60}};
    for (std::size_t i = 0; i < 3; ++i)
        CHECK(std::tuple{node.midiBus[i].event.time, node.midiBus[i].part,
                         node.midiBus[i].event.key} == wantBus[i]);

    // Exact -1 wildcard NoteOff releases channel 0 while leaving channel 1 held.
    node.midiBus.clear();
    st.outStorage[0] = outNote(OK::NoteOff, 15, -1, 0, -1, -1, 0.0);
    st.outEvents.count = 1;
    d::stageMidiBus(node, st);
    CHECK((!st.busHeld[0].high && st.busHeld[1].high));

    // Capacity exhaustion drops NoteOn without leaving a stuck busHeld voice.
    node.midiBusGen.clear();
    node.midiBusGen.shrink_to_fit();
    st.outStorage[0] = outNote(OK::NoteOn, 20, 0, 2, 72, 99, 0.9);
    const auto droppedBefore = st.voiceDropped;
    d::stageMidiBus(node, st);
    CHECK((st.voiceDropped == droppedBefore + 1 && !st.busHeld[0].high && st.busHeld[1].high &&
           !st.busHeld[2].high));

    // finishMidiBus rejects malformed NoteOn and clamps valid velocity.
    node.chain.push_back(std::move(st));
    node.midiBus = {{noteEv(K::NoteOn, 0, 0, 60, 0, nan), -1},
                    {noteEv(K::NoteOn, 1, 0, 62, 1, 2.5), -1}};
    d::finishMidiBus(node);
    REQUIRE(node.midiPostFx.size() == 1);
    CHECK((node.midiPostFx[0].key == 62 && !node.midiPostHeld[0].high &&
           node.midiPostHeld[1].high && node.midiPostHeld[1].velocity == 127));
}

TEST_CASE("track MIDI stream and processBlock reject invalid live MIDI without corrupting state" *
          doctest::description("rt")) {
    using K = host::Event::Kind;
    const double nan = std::numeric_limits<double>::quiet_NaN();

    d::Node node;
    node.midiHeld.assign(4, {});
    for (int s = 3; s >= 0; --s) node.midiFree.push_back(s);
    node.midiInput.assign(2 + 16 * 128, -1);
    node.midiLiveBase = 2;
    node.midiRoutedBase = 2 + 16 * 128;
    node.midiIn = d::Node::MidiIn{"Keys", 0, 0, 1};
    node.midiOrder.prepare(64, 64);
    for (auto* v :
         {&node.midiStage.blockEvents, &node.midiSortScratch, &node.midiPreFx, &node.midiPostFx})
        v->reserve(64);
    node.midiInstrument.reserve(64);
    for (auto* v : {&node.midiChain, &node.midiPreTimeline, &node.midiPostTimeline}) v->reserve(64);
    node.midiStage.blockEvents = {
        noteEv(K::NoteOn, 0, 0, 128, -1, 0.8), noteEv(K::NoteOn, 0, 0, 255, -1, 0.8),
        noteEv(K::NoteOn, 0, -1, 60, -1, 0.8), noteEv(K::NoteOn, 0, 16, 60, -1, 0.8),
        noteEv(K::NoteOn, 0, 0, 60, -1, nan),  noteEv(K::NoteOn, 1, 0, 60, -1, 0.75)};
    host::Event badMidi{};
    badMidi.kind = K::Midi;
    badMidi.time = 1;
    badMidi.midi[0] = 0xb0;
    badMidi.midi[1] = 120;
    badMidi.midi[2] = 0x80;
    node.midiStage.blockEvents.push_back(badMidi);
    d::finishTrackMidi(node);
    REQUIRE(node.midiPreFx.size() == 1);
    CHECK((node.midiPreFx[0].kind == K::NoteOn && node.midiPreFx[0].key == 60));
    CHECK(std::count_if(node.midiHeld.begin(), node.midiHeld.end(),
                        [](const d::MidiSlot& s) { return s.high; }) == 1);

    // A malformed release still identifies its held input. Do not strand the voice.
    auto& events = node.midiStage.blockEvents;
    events = {noteEv(K::NoteOff, 0, 16, 128, node.midiLiveBase + 60)};
    d::finishTrackMidi(node);
    REQUIRE(node.midiPreFx.size() == 1);
    const auto& off = node.midiPreFx.front();
    CHECK((off.kind == K::NoteOff && off.channel == 0 && off.key == 60));
    CHECK(node.midiFree.size() == node.midiHeld.size());

    // Repeated controllers still reach the plug-in. A later one must release
    // the reattack without releasing a note on the neighbouring channel.
    auto cc = badMidi;
    cc.midi[2] = 0;
    events = {noteEv(K::NoteOn, 0, 1, 61, -1), cc, cc, noteEv(K::NoteOn, 2, 0, 62, -1)};
    cc.time = 3;
    cc.midi[1] = 123;
    events.push_back(cc);
    d::finishTrackMidi(node);
    REQUIRE(node.midiPreFx.size() == 6);
    CHECK((node.midiPreFx[4].kind == K::NoteOff && node.midiPreFx[4].key == 62));
    CHECK(node.midiInput[static_cast<std::size_t>(node.midiLiveBase + 62)] == -1);
    CHECK(node.midiInput[static_cast<std::size_t>(node.midiLiveBase + 128 + 61)] >= 0);

    model::EditTxn edit(model::Session::create(model::Project{}), 1);
    model::Track tr;
    tr.parent = model::kMaster;
    tr.type = model::StripType::Channel;
    const model::Id trackId = edit.create(tr);
    edit.modify<model::Track>(model::kMaster, [&](auto& m) { m.children.push_back(trackId); });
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
    REQUIRE((liveNode && liveNode->midiIn.has_value()));
    liveNode->midiIn->ports = 1;

    std::vector<MidiInputEvent> device = {{2, 0, 3, {0x90, 0x80, 100}}, {2, 0, 3, {0x90, 60, 0x80}},
                                          {2, 0, 2, {0x90, 60, 100}},   {2, 0, 3, {0x70, 60, 100}},
                                          {10, 0, 3, {0x90, 64, 90}},   {4, 0, 3, {0x90, 60, 100}},
                                          {4, 0, 3, {0x90, 67, 80}}};
    plan.deviceMidi = device;
    plan.deviceMidiOffset = 0;
    REQUIRE(d::processBlock(plan, 0, 64, true));
    REQUIRE(liveNode->midiPreFx.size() == 3);
    const std::pair<std::uint32_t, std::int16_t> wantLive[] = {{4, 60}, {4, 67}, {10, 64}};
    for (std::size_t i = 0; i < 3; ++i)
        CHECK(std::pair{liveNode->midiPreFx[i].time, liveNode->midiPreFx[i].key} == wantLive[i]);
}
