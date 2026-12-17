// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music_trace.h"
#include <cmath>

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
    if (!s.harmonics.empty()) {
        auto series = Value::array();
        for (const auto& h : s.harmonics) {
            const auto level = std::hypot(h.sine, h.cosine);
            series.push_back(
                Value::object({{"sine", h.sine},
                               {"cosine", h.cosine},
                               {"level", std::isfinite(level) ? Value(level) : Value()}}));
        }
        row["harmonics"] = std::move(series);
    }
    if (s.component) {
        const auto& c = *s.component;
        auto names = Value::array();
        for (const auto& name : c.inputs) names.push_back(name);
        row["component"] = Value::object({{"name", c.name},
                                          {"inputs", std::move(names)},
                                          {"states", c.states},
                                          {"instructions", c.instructions},
                                          {"cost", c.cost},
                                          {"source", c.source}});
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

// A page may start in the middle of the calculation. Index the entire
// strike once, then describe only connections touching the requested rows.
struct Connections {
    using Channel = music::TraceSource::Channel;
    static void channel(Value& site, Channel ch) {
        if (ch != Channel::Both) site["channel"] = ch == Channel::Left ? "left" : "right";
    }
    const std::vector<music::TraceStage>& stages;
    const music::Score& score;
    struct Use {
        std::size_t step;
        const std::string& name;
        const char* side;
        Channel channel;
    };
    std::vector<std::vector<Use>> uses;

    Connections(const music::Trace& path, const music::Score& context)
        : stages(path.stages), score(context), uses(stages.size()) {
        for (std::size_t j = 0; j < stages.size(); ++j) {
            for (const auto& in : stages[j].inputs) {
                const bool split = in.right && in.rightSource.stage != in.source.stage;
                const auto ch = in.right && !split ? Channel::Both : in.source.channel;
                uses[in.source.stage].push_back({j, in.name, split ? "left" : nullptr, ch});
                if (split)
                    uses[in.rightSource.stage].push_back(
                        {j, in.name, "right", in.rightSource.channel});
            }
        }
    }
    Value site(std::size_t index) const {
        const auto& s = stages[index];
        return Value::object({{"step", static_cast<int>(index + 1)},
                              {"op", s.op},
                              {"label", s.label},
                              {"line", s.line}});
    }
    Value from(const music::TraceSource& source) const {
        auto result = site(source.stage);
        channel(result, source.channel);
        auto names = Value::array();
        for (std::size_t i = 0; i < score.controls.size(); ++i)
            if (source.knobs.test(i)) names.push_back(score.controls[i].name);
        result["knobs"] = std::move(names);
        return result;
    }
    void explain(std::size_t index, Value& row) const {
        row["step"] = static_cast<int>(index + 1);
        const auto& inputs = stages[index].inputs;
        for (std::size_t i = 0; i < inputs.size(); ++i) {
            const auto& link = inputs[i];
            auto& in = row["inputs"].asArray()[i];
            in["source"] = from(link.source);
            if (link.right) in["right_source"] = from(link.rightSource);
        }
        auto feeds = Value::array();
        for (const auto& use : uses[index]) {
            auto target = site(use.step);
            target["id"] = stages[use.step].id;
            target["input"] = use.name;
            channel(target, use.channel);
            if (use.side) target["side"] = use.side;
            feeds.push_back(std::move(target));
        }
        row["feeds"] = std::move(feeds);
    }
};
}  // namespace

Value describePath(const music::Trace& trace, bool detail, int first, int limit,
                   const music::Score* connections, std::string_view source) {
    auto page = Value::array();
    std::optional<Connections> wires;
    if (connections) wires.emplace(trace, *connections);
    int count = 0;
    for (std::size_t index = 0; index < trace.stages.size(); ++index) {
        const auto& s = trace.stages[index];
        if (!s.compact && !detail) continue;
        if (++count < first || count - first >= limit) continue;
        auto row = describeStage(s);
        if (!s.harmonics.empty()) row["weight_list"] = s.hasWeightList(source);
        if (wires) wires->explain(index, row);
        page.push_back(std::move(row));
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
