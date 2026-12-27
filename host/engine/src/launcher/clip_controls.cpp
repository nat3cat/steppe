// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "launcher/clip_controls.h"

#include <algorithm>
#include <cmath>

#include "supple/model/clip_window.h"
#include "supple/model/source_mapping.h"

namespace supple::engine::detail {

namespace {
// joinEdges counts in whole numbers: a beat's.
constexpr double kPlaces = 1e6;
}  // namespace

std::vector<ClipControl> clipControls(const model::Session& s, const model::Clip& clip,
                                      const model::Take& take, const midi::Sequence& seq) {
    std::vector<ClipControl> out;
    if (seq.controls.empty() || seq.ppq <= 0 || !(clip.length > 0)) return out;
    constexpr double kNone = 1e-9;
    const model::ClipWindow window = model::clipWindow(s, clip, take);
    const double rate = take.playrate > 0 ? take.playrate : 1.0;
    const bool whole = window.begins.has_value(), passes = window.looping && !whole;
    const model::SourceBeatMapping mapping{take.startOffset + (passes ? window.from * rate : 0.0),
                                           rate,
                                           whole ? static_cast<double>(seq.length) / seq.ppq : 0.0};
    const auto part = [&](double beats) {
        std::vector<PlayedControl> placed;
        placeControls(seq, mapping, whole, beats,
                      [&](double beat, const midi::Control& c, Moves moves) {
                          if (beat >= beats - kNone && moves != Moves::End) return Placed::Past;
                          placed.push_back({.at = 0, .control = c, .item = 0, .moves = moves});
                          placed.back().beat = beat;
                          return Placed::Within;
                      });
        return placed;
    };
    const double length = passes ? std::min(window.length, clip.length) : clip.length;
    const auto count = static_cast<std::uint64_t>(std::ceil(clip.length / length - kNone));
    const double rest = clip.length - static_cast<double>(count - 1) * length;
    const std::vector<PlayedControl> full = part(length),
                                     last = rest < length - kNone ? part(rest) : full;
    // The second period shows what a period finds set by the one before.
    const std::uint64_t periods = clip.mode == model::ClipMode::Once ? 1 : 2;
    std::vector<PlayedControl> played;
    for (std::uint64_t pass = 0; pass < periods * count; ++pass)
        for (PlayedControl c : (pass + 1) % count == 0 ? last : full) {
            c.item = pass;
            c.beat += static_cast<double>(pass % count) * length;
            c.at =
                std::llround((static_cast<double>(pass / count) * clip.length + c.beat) * kPlaces);
            played.push_back(c);
        }
    joinEdges(played);
    const auto setAgain = [&](const midi::Control& c) {
        return std::any_of(played.begin(), played.end(), [&](const PlayedControl& p) {
            return p.item == count && p.moves == Moves::Held && sameController(p.control, c);
        });
    };
    for (const PlayedControl& p : played) {
        if (p.item >= count) continue;
        const bool first = periods > 1 && p.item == 0 && p.moves == Moves::Held;
        out.push_back(
            {p.beat, p.control, p.moves, first && !setAgain(p.control), static_cast<int>(p.item)});
    }
    return out;
}

}  // namespace supple::engine::detail
