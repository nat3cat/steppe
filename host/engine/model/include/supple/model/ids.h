// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Object IDs (docs/specs/session-model.md#objects): `<kind>_<n>`, n from a per-kind
// counter that never goes backwards within a lineage. `tr_0` is the master.
#pragma once

#include <array>
#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace supple::model {

// Adding a kind: put it before Project, raise kKindCount, add its prefix to
// kPrefixes (session.cpp) and handle it in the Kind switches of versions.cpp.
// The prefix table is checked at compile time and those switches have no
// `default`, so a step left out fails the build.
enum class Kind : std::uint8_t {
    Track,          // tr
    Item,           // it
    Take,           // tk
    Media,          // md  audio media source
    Midi,           // mi  MIDI source
    Fx,             // fx  plugin instance
    Route,          // sd
    Envelope,       // en
    AutoItem,       // ai
    Marker,         // mk
    Region,         // rg
    TempoPoint,     // tp
    Meter,          // ts
    Group,          // gr
    Lane,           // ln
    RenderJob,      // rj
    Rack,           // rk  a modular rack
    Module,         // mo  a module in a rack
    Cable,          // cb  a cable between modules
    Modulation,     // mr  a modulation route
    Context,        // cx  a key or chord point of the context track
    Scene,          // sc  a launcher column
    Clip,           // cl  a channel's material for one scene
    Project = 255,  // non-allocated singleton, used in changes/diffs
};
inline constexpr std::size_t kKindCount = 23;

std::string_view prefix(Kind kind);  // "tr"
std::optional<Kind> kindFromPrefix(std::string_view prefix);
// The word commands and errors use for a kind: "track", "env", "timesig".
std::string_view kindWord(Kind kind);

struct Id {
    Kind kind = Kind::Track;
    std::uint32_t n = 0;

    std::string str() const;  // "tr_3"
    static std::optional<Id> parse(std::string_view text);
    friend auto operator<=>(const Id&, const Id&) = default;
    friend bool operator==(const Id&, const Id&) = default;
};

inline constexpr Id kMaster{Kind::Track, 0};
// What a merge calls an object of one side that the other never had: a copy of something that is
// not there. No object gets such an ID. `which`, up to INT32_MAX, tells several apart.
constexpr Id absent(Kind kind, std::uint32_t which = 0) { return {kind, UINT32_MAX - which}; }
constexpr bool isAbsent(Id id) { return id.n > INT32_MAX; }
inline constexpr Id kProject{Kind::Project, 0};

// Per-kind next-ID counters (the file's project.next_ids).
struct Counters {
    std::array<std::uint32_t, kKindCount> next{};
    std::uint32_t& operator[](Kind k) { return next[static_cast<std::size_t>(k)]; }
    std::uint32_t operator[](Kind k) const { return next[static_cast<std::size_t>(k)]; }
    friend bool operator==(const Counters&, const Counters&) = default;
};

}  // namespace supple::model
