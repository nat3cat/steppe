// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music_trace.h"

namespace supple::engine::music_code {
json::Value describeTurn(const music::Turn& turn) {
    return json::Value::object({{"base", turn.base},
                                {"amount", turn.amount},
                                {"value", turn.value},
                                {"clamped", turn.clamped}});
}

namespace {
using json::Value;

Value describeStage(const music::TraceStage& s) {
    auto row = Value::object({{"id", s.id},
                              {"op", s.op},
                              {"label", s.label},
                              {"line", s.line},
                              {"uses", s.uses},
                              {"stereo", s.stereo},
                              {"output", s.output},
                              {"sound", s.sound},
                              {"listen", s.listen},
                              {"bypass", s.bypass},
                              {"peak", s.peak},
                              {"rms", s.rms},
                              {"mean", s.mean},
                              {"value", s.value}});
    if (!s.alternatives.empty()) {
        auto choices = Value::array();
        for (const auto& op : s.alternatives) choices.push_back(op);
        row["alternatives"] = std::move(choices);
    }
    if (s.right) row["right"] = *s.right;
    if (s.turn) row["turn"] = describeTurn(*s.turn);
    if (!s.unit.empty()) row["unit"] = s.unit;
    if (!s.inputs.empty()) {
        auto inputs = Value::array();
        for (const auto& link : s.inputs) {
            auto input =
                Value::object({{"id", link.id}, {"name", link.name}, {"value", link.value}});
            if (link.atStart) input["at_start"] = true;
            if (!link.unit.empty()) input["unit"] = link.unit;
            if (link.right) {
                input["right"] = *link.right;
                input["right_id"] = link.rightId;
            }
            if (!link.mute.empty()) input["mute"] = link.mute;
            inputs.push_back(std::move(input));
        }
        row["inputs"] = std::move(inputs);
    }
    if (!s.bins.empty()) {
        auto bins = Value::array();
        for (const auto& b : s.bins) bins.push_back(json::Array{b.low, b.high, b.value});
        row["bins"] = std::move(bins);
    }
    return row;
}
}  // namespace

Value describePath(const music::Trace& trace, bool detail, int first, int limit) {
    auto page = Value::array();
    int count = 0;
    for (const auto& s : trace.stages) {
        if (!s.compact && !detail) continue;
        if (++count >= first && count - first < limit) page.push_back(describeStage(s));
    }
    const auto frames = trace.event.end - trace.event.start;
    auto result = Value::object({{"instrument", trace.event.instrument},
                                 {"seconds", trace.seconds},
                                 {"sample_rate", trace.sampleRate},
                                 {"peak", trace.peak},
                                 {"frames", frames},
                                 {"cursor", trace.cursor},
                                 {"first", first},
                                 {"total", count},
                                 {"stages", std::move(page)}});
    if (trace.window)
        result["window"] =
            Value::object({{"first_frame", trace.window->first}, {"frames", trace.window->frames}});
    if (count - first >= limit) result["next"] = first + limit;
    return result;
}

}  // namespace supple::engine::music_code
