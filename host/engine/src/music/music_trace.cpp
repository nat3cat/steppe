// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music/music_trace.h"
#include <cmath>

namespace supple::engine::music_code {
namespace mr = music_results;

mr::Turn describeTurn(const music::Turn& turn) {
    return {turn.base, turn.amount, turn.value, turn.clamped};
}

namespace {

mr::TraceStage describeStage(const music::TraceStage& s) {
    mr::TraceStage row;
    row.id = s.id;
    row.op = s.op;
    row.label = s.label;
    row.line = s.line;
    row.uses = s.uses;
    row.stereo = s.stereo;
    row.output = s.output;
    row.sound = s.sound;
    row.listen = s.listen;
    row.bypass = s.bypass;
    row.peak = s.peak;
    row.rms = s.rms;
    row.mean = s.mean;
    row.value = s.value;
    if (!s.alternatives.empty()) row.alternatives = s.alternatives;
    if (!s.harmonics.empty()) {
        auto& series = row.harmonics.emplace();
        for (const auto& h : s.harmonics)
            series.push_back({h.sine, h.cosine, mr::reading(std::hypot(h.sine, h.cosine))});
    }
    if (s.component) {
        const auto& c = *s.component;
        row.component =
            mr::TraceComponent{c.name, c.inputs, c.states, c.instructions, c.cost, c.source};
    }
    row.right = s.right;
    if (s.turn) row.turn = describeTurn(*s.turn);
    if (!s.unit.empty()) row.unit = s.unit;
    if (!s.inputs.empty()) {
        auto& inputs = row.inputs.emplace();
        for (const auto& link : s.inputs) {
            mr::TraceInput input;
            input.id = link.id;
            input.name = link.name;
            input.value = link.value;
            if (link.atStart) input.atStart = true;
            if (!link.unit.empty()) input.unit = link.unit;
            if (link.right) {
                input.right = *link.right;
                input.rightId = link.rightId;
            }
            if (!link.mute.empty()) input.mute = link.mute;
            inputs.push_back(std::move(input));
        }
    }
    if (!s.bins.empty()) {
        auto& bins = row.bins.emplace();
        for (const auto& b : s.bins) bins.push_back({b.low, b.high, b.value});
    }
    return row;
}

// A page may start in the middle of the calculation. Index the entire
// strike once, then describe only connections touching the requested rows.
struct Connections {
    using Channel = music::TraceSource::Channel;
    static std::optional<std::string> channel(Channel ch) {
        if (ch == Channel::Both) return std::nullopt;
        return ch == Channel::Left ? "left" : "right";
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
    template <class Site>
    void site(Site& out, std::size_t index) const {
        const auto& s = stages[index];
        out.step = static_cast<int>(index + 1);
        out.op = s.op;
        out.label = s.label;
        out.line = s.line;
    }
    mr::TraceSite from(const music::TraceSource& source) const {
        mr::TraceSite result;
        site(result, source.stage);
        result.channel = channel(source.channel);
        auto& names = result.knobs.emplace();
        for (std::size_t i = 0; i < score.controls.size(); ++i)
            if (source.knobs.test(i)) names.push_back(score.controls[i].name);
        return result;
    }
    void explain(std::size_t index, mr::TraceStage& row) const {
        row.step = static_cast<int>(index + 1);
        const auto& inputs = stages[index].inputs;
        for (std::size_t i = 0; i < inputs.size(); ++i) {
            const auto& link = inputs[i];
            auto& in = row.inputs.value()[i];
            in.source = from(link.source);
            if (link.right) in.rightSource = from(link.rightSource);
        }
        auto& feeds = row.feeds.emplace();
        for (const auto& use : uses[index]) {
            mr::TraceFeed target;
            site(target, use.step);
            target.id = stages[use.step].id;
            target.input = use.name;
            target.channel = channel(use.channel);
            if (use.side) target.side = use.side;
            feeds.push_back(std::move(target));
        }
    }
};
}  // namespace

mr::Trace describePath(const music::Trace& trace, bool detail, int first, int limit,
                       const music::Score* connections, std::string_view source) {
    mr::Trace result;
    std::optional<Connections> wires;
    if (connections) wires.emplace(trace, *connections);
    int count = 0;
    for (std::size_t index = 0; index < trace.stages.size(); ++index) {
        const auto& s = trace.stages[index];
        if (!s.compact && !detail) continue;
        if (++count < first || count - first >= limit) continue;
        auto row = describeStage(s);
        if (!s.harmonics.empty()) row.weightList = s.hasWeightList(source);
        if (wires) wires->explain(index, row);
        result.stages.push_back(std::move(row));
    }
    result.instrument = trace.event.instrument;
    result.seconds = trace.seconds;
    result.sampleRate = trace.sampleRate;
    result.peak = trace.peak;
    result.frames = trace.event.end - trace.event.start;
    result.cursor = trace.cursor;
    result.first = first;
    result.total = count;
    if (trace.window) result.window = mr::TraceWindow{trace.window->first, trace.window->frames};
    if (count - first >= limit) result.next = first + limit;
    return result;
}

}  // namespace supple::engine::music_code
