// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <cstdint>
#include "playback/plan_carry.h"
#include "playback/plan_internal.h"

namespace {
using namespace supple;
using namespace supple::engine::detail;
using Event = host::Event;
constexpr auto kOn = Event::Kind::NoteOn;
constexpr auto kOff = Event::Kind::NoteOff;
constexpr auto kMod = Event::Kind::ParamMod;

Event note(std::int32_t id, std::uint32_t time, Event::Kind kind = kOn) {
    Event e;
    e.kind = kind;
    e.time = time;
    e.noteId = id;
    return e;
}

void prepare(Stage& s) {
    s.blockEvents.reserve(host::Instance::kBridgeBlockEvents);
    s.sourceIds.reserve(s.blockEvents.capacity());
    s.pendingVoices.reserve(512);
    s.nextNoteId = 74;
    s.turns.notes = {{0, 2}, {}, {2, 1}, {0, 8}};
    for (std::uint32_t k = 0; k < 8; ++k)
        s.turns.values.push_back({201 + k, double(k) * .25 - .75});
}

TEST_CASE("turn playback: source and running ids survive expansion and a same-block release") {
    Stage stage;
    prepare(stage);
    auto& block = stage.blockEvents;
    block = {note(0, 1),        note(1, 1),  note(2, 5),   note(1, 9, kOff), note(2, 11, kOff),
             note(0, 19, kOff), note(0, 19), note(-1, 19), note(1 << 30, 19)};
    block.reserve(host::Instance::kBridgeBlockEvents);
    prepareNoteIds(stage);
    REQUIRE(block.size() == 14);
    CHECK(stage.sourceIds ==
          std::vector<std::int32_t>{0, -1, -1, 1, 2, -1, 1, 2, 0, 0, -1, -1, -1, 1 << 30});
    const int ids[] = {74, 74, 74, 75, 76, 76, 75, 76, 74, 77, 77, 77, -1, 78};
    for (std::size_t i = 0; i < block.size(); ++i) CHECK(block[i].noteId == ids[i]);
    for (std::size_t i : {1, 2, 5, 10, 11}) {
        CHECK(block[i].kind == kMod);
        CHECK(block[i].time == block[i - 1].time);
        auto k = i == 5 ? 2u : (i == 2 || i == 11 ? 1u : 0u);
        CHECK(block[i].paramId == 201 + k);
        CHECK(block[i].value == double(k) * .25 - .75);
    }
    REQUIRE(stage.pendingVoices.size() == 3);
    CHECK(stage.pendingVoices.front().sourceId == 0);
    CHECK(stage.pendingVoices.front().noteId == 77);
    CHECK(stage.voiceDropped == 0);
}

TEST_CASE("turn playback: the last crowded strike fits whole or leaves its neighbour alone") {
    for (std::size_t free = 0; free <= 9; ++free) {
        CAPTURE(free);
        Stage stage;
        prepare(stage);
        auto& block = stage.blockEvents;
        const auto capacity = block.capacity();
        const auto before = host::Instance::kBridgeBlockEvents - 4 - free;
        Event param;
        param.kind = Event::Kind::Param;
        block.resize(before, param);
        block.push_back(note(1, 0));
        block.push_back(note(3, 1));
        block.push_back(note(3, 22, kOff));
        block.push_back(note(1, 44, kOff));
        prepareNoteIds(stage);
        const bool fits = free >= 8;
        CHECK(block.capacity() == capacity);
        REQUIRE(block.size() == before + (fits ? 12 : 2));
        REQUIRE(stage.sourceIds.size() == block.size());
        CHECK(stage.voiceDropped == (fits ? 0 : 1));
        CHECK(stage.turns.dropped == (fits ? 0 : 1));
        CHECK(stage.pendingVoices.empty());
        CHECK(block[before].noteId == 74);
        CHECK(block.back().kind == kOff);
        CHECK(block.back().noteId == 74);
        if (fits) {
            CHECK(block[before + 1].kind == kOn);
            for (std::size_t i = 0; i < 8; ++i) {
                const auto& e = block[before + 2 + i];
                CHECK(e.kind == kMod);
                CHECK(e.noteId == 75);
                CHECK(e.paramId == 201 + i);
            }
            CHECK(block[before + 10].kind == kOff);
            CHECK(block[before + 10].noteId == 75);
        }
    }
}
TEST_CASE("turn playback: oversized unisons preserve exact duplicate ordinals only") {
    Stage old, next;
    midi::Note quiet{0, 10, 0, 60, 1, 0}, loud{0, 10, 0, 60, 100, 0};
    auto add = [](Stage& stage, const midi::Note& n) {
        NoteSource row;
        row.written = &n;
        row.unison = true;
        row.ordinal = static_cast<std::uint32_t>(stage.noteSources.size());
        row.id = static_cast<std::int32_t>(row.ordinal);
        stage.noteSources.push_back(row);
        stage.noteSourceIndex.push_back(row);
    };
    add(old, quiet);
    for (int i = 0; i < 70; ++i) {
        add(old, loud);
        if (i < 68) add(next, loud);
    }
    CHECK_FALSE(rebindStrike(old, next, 0));
    for (int i = 1; i <= 68; ++i) {
        const auto* to = rebindStrike(old, next, i);
        REQUIRE(to);
        CHECK(to->id == i - 1);
    }
    CHECK_FALSE(rebindStrike(old, next, 69));
    CHECK_FALSE(rebindStrike(old, next, 70));
}
}  // namespace
