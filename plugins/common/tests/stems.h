// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "stock_engine.h"

// A main mix and eight stereo pairs on the same sample clock.
namespace supple::test::stems {
inline EngineEvent hit(int16_t key, uint32_t frame, double velocity = 0.61, int id = -1) {
    EngineEvent event;
    event.type = EngineEvent::Type::Note;
    event.time = frame;
    event.note = {.key = key, .noteId = id, .velocity = velocity};
    return event;
}

struct Events {
    const std::vector<EngineEvent>& sequence;
    size_t cursor = 0;
    uint32_t frame = 0;
    uint32_t end = 0;

    bool next(EngineEvent& item) {
        if (cursor == sequence.size() || sequence[cursor].time >= end) return false;
        item = sequence[cursor++];
        item.time -= frame;
        return true;
    }
};

using Pair = std::array<std::vector<double>, 2>;
using Recording = std::array<Pair, 9>;

inline Recording record(StockEngine& engine, const std::vector<EngineEvent>& notes, uint32_t frames,
                        uint32_t block = 256, double rate = 48000.0) {
    CHECK(engine.activate(rate, static_cast<int>(block), 0, 2));
    Recording take;
    for (auto& pair : take)
        for (auto& channel : pair) channel.resize(frames);
    Events events{notes};
    while (events.frame < frames) {
        std::array<std::array<double*, 2>, 9> output{};
        std::array<double* const*, 8> direct{};
        for (size_t b = 0; b < output.size(); ++b) {
            for (size_t c = 0; c < 2; ++c) output[b][c] = take[b][c].data() + events.frame;
            if (b > 0) direct[b - 1] = output[b].data();
        }
        const supple::AudioBuses<double> io{.out = output[0].data(), .aux = direct.data()};
        events.end = std::min(events.frame + block, frames);
        engine.process(io, static_cast<int>(events.end - events.frame), events);
        events.frame = events.end;
    }
    engine.deactivate();
    return take;
}

inline double peak(const Pair& pair, size_t start = 0) {
    double result = 0;
    for (const auto& channel : pair) {
        for (size_t i = start; i < channel.size(); ++i) {
            if (!std::isfinite(channel[i])) return INFINITY;
            result = std::max(result, std::abs(channel[i]));
        }
    }
    return result;
}

}  // namespace supple::test::stems
