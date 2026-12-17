// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#include "music_signals.h"
#include <limits>
#include <map>

namespace supple::gui::music_ui {
std::string db(double x) {
    if (x <= 1.e-8) return "–";
    const auto level = std::round(200. * std::log10(x)) * .1;
    return number(level == 0 ? 0 : level, 4);
}
std::string timeLabel(double t) {
    return t < 1 ? number(t * 1000, 4) + " ms" : number(t, 4) + " s";
}
std::string reading(double value) {
    // Keep a filter frequency like 13200 readable in the narrow value column.
    return number(value, std::abs(value) >= 10000 ? 6 : 4);
}
std::string operationName(std::string_view op) {
    static const std::map<std::string, std::string, std::less<>> names = {
        {"number", "Number"},
        {"pow", "Power"},
        {"neg", "Negate"},
        {"abs", "Magnitude"},
        {"mul", "Multiply"},
        {"add", "Sum"},
        {"sub", "Difference"},
        {"div", "Divide"},
        {"highpass", "High-pass"},
        {"lowpass", "Low-pass"},
        {"bandpass", "Band-pass"},
        {"resonate", "Resonator"},
        {"formant", "Formant"},
        {"harmonics", "Harmonics"},
        {"tanh", "Saturation"},
        {"sample", "Recording"},
        {"adsr", "ADSR"},
        {"oneshot", "One-shot"},
        {"by_key", "Key map"},
        {"t", "Time"},
        {"travel", "Travel"},
        {"wrap", "Wrap"},
        {"sine", "Sine"},
        {"saw", "Saw"},
        {"triangle", "Triangle"},
        {"square", "Square"},
        {"pan", "Pan"},
        {"noise", "Noise"},
        {"decay", "Decay"},
        {"attack", "Attack"},
        {"pitch", "Pitch"},
        {"velocity", "Velocity"},
        {"pressure", "Pressure"},
        {"drift", "Drift"},
        {"stereo", "Stereo"}};
    if (const auto it = names.find(op); it != names.end()) return it->second;
    return {};
}

namespace {
std::string port(std::string_view op, std::string text) {
    const bool second = text == "other";
    if (second || text == "input") {
        if (op == "add" || op == "sub") return second ? "B" : "A";
        if (op == "mul") return second ? "Factor" : "Signal";
        if (op == "pow") return "Base";
        return "Signal";
    }
    if (!text.empty() && text[0] >= 'a' && text[0] <= 'z')
        text[0] = static_cast<char>(text[0] - 'a' + 'A');
    return text;
}
namespace mr = music_results;
std::string side(const std::optional<std::string>& which) {
    if (which) return *which == "left" ? " L" : " R";
    return {};
}
Wire wire(const mr::TraceSite& site) {
    Wire w;
    w.step = site.step;
    w.line = site.line;
    w.name = operationName(site.op);
    if (w.name.empty()) w.name = site.label;
    w.name += side(site.channel);
    if (site.knobs) {
        for (const auto& n : *site.knobs) {
            if (!w.knobs.empty()) w.knobs += " · ";
            w.knobs += n;
            w.controls.push_back(n);
        }
    }
    return w;
}
void inlets(Stage& s, std::string_view op, const mr::TraceInput& in) {
    const auto role = port(op, in.name);
    const auto unit = in.unit.value_or("");
    const auto append = [&](bool right) {
        const auto& site = right ? in.rightSource : in.source;
        if (!site) return;
        auto w = wire(*site);
        w.id = right ? in.rightId.value_or("") : in.id;
        w.port = role;
        if (in.right) w.port += right ? " R" : " L";
        w.control = !unit.empty() || role == "Q" || role == "Pan" || role == "Rate" ||
                    role == "Strike" || role == "Exponent" || role == "Divisor";
        w.reading = reading(right ? in.right.value_or(0.) : in.value);
        if (!unit.empty()) w.reading += " " + unit;
        if (in.atStart) w.reading += " at start";
        for (const auto& knob : w.controls)
            if (std::find(s.controls.begin(), s.controls.end(), knob) == s.controls.end())
                s.controls.push_back(knob);
        s.incoming.push_back(std::move(w));
    };
    append(false);
    append(true);
}

std::optional<Component> readComponent(const mr::TraceStage& row) {
    if (!row.component) return std::nullopt;
    const auto& c = *row.component;
    Component result;
    result.name = c.name;
    if (result.name.empty()) result.name = row.label;
    result.source = c.source;
    result.states = std::max(0, c.states);
    result.instructions = std::max(0, c.instructions);
    result.cost = std::max(0, c.cost);
    result.inputs = c.inputs;
    static const std::vector<mr::TraceInput> none;
    const auto& inputs = row.inputs ? *row.inputs : none;
    const auto n = std::max(result.inputs.size(), inputs.size());
    for (std::size_t i = 0; i < n; ++i) {
        const mr::TraceInput* in = i < inputs.size() ? &inputs[i] : nullptr;
        std::string name = i < result.inputs.size() ? result.inputs[i] : std::string();
        if (name.empty() && in) name = in->name;
        if (name.empty()) name = "Input " + std::to_string(i + 1);
        std::string text = name;
        if (in) {
            text += "  " + reading(in->value);
            if (in->right) text += " / " + reading(*in->right);
            if (in->unit && !in->unit->empty()) text += " " + *in->unit;
        } else {
            text += "  unconnected";
        }
        if (in && in->source) {
            const auto& site = *in->source;
            auto from = operationName(site.op);
            if (from.empty()) from = site.label;
            if (!from.empty()) text += "  ← " + from;
            if (site.line) text += " L" + std::to_string(site.line);
        }
        result.connections.push_back(std::move(text));
    }
    return result;
}
}  // namespace

std::string Component::summary() const { return "C++    ·    " + stats(); }
std::string Component::stats() const {
    std::string text = std::to_string(states) + (states == 1 ? " state" : " states");
    text += "    ·    " + std::to_string(instructions) +
            (instructions == 1 ? " instruction" : " instructions");
    text += "    ·    Cost " + std::to_string(cost);
    return text;
}

std::string Wire::description() const {
    std::string result = port;
    if (!reading.empty()) result += "  " + reading;
    result += "    ·    " + name;
    if (line) result += "   L" + std::to_string(line);
    if (!knobs.empty()) result += "    ·    " + knobs;
    return result;
}

Stage readStage(const music_results::TraceStage& v) {
    Stage s;
    s.id = v.id;
    const auto& op = v.op;
    if (op == "knob") s.controls.push_back(v.label);
    s.name = operationName(op);
    if (s.name.empty()) s.name = v.label;
    if (op == "component") {
        s.component = readComponent(v);
        if (s.name.empty() && s.component) s.name = s.component->name;
    }
    if (v.harmonics) {
        for (const auto& pair : *v.harmonics)
            s.levels.push_back(pair.level.value.value_or(std::numeric_limits<double>::infinity()));
        s.weightList = v.weightList.value_or(false);
    }
    if (v.alternatives) {
        s.options.push_back(op);
        for (const auto& option : *v.alternatives) s.options.push_back(option);
    }
    s.unit = v.unit.value_or("");
    if (v.turn) {
        const auto& turn = *v.turn;
        const auto delta = turn.amount;
        s.inputs = number(turn.base, 6) + (delta < 0 ? " − " : " + ") + number(std::abs(delta), 6) +
                   " → " + number(turn.value, 6);
        if (turn.clamped) s.inputs += "    At limit";
    }
    s.sound = v.sound;
    s.listen = v.listen;
    s.bypass = v.bypass;
    s.output = v.output;
    s.peak = v.peak;
    s.rms = v.rms;
    s.value = v.value;
    s.line = v.line;
    s.uses = v.uses;
    if (v.step) {
        s.step = *v.step;
        if (v.feeds)
            for (const auto& feed : *v.feeds) {
                auto w = wire(feed);
                w.id = feed.id;
                w.port = port(feed.op, feed.input) + side(feed.side);
                if (w.port == "A" || w.port == "B") w.port = "Input " + w.port;
                s.outgoing.push_back(std::move(w));
            }
    }
    if (v.inputs) {
        for (std::size_t i = 0; i < v.inputs->size(); ++i) {
            const auto& in = (*v.inputs)[i];
            inlets(s, op, in);
            const auto& name = in.name;
            const auto unit = in.unit.value_or("");
            if (in.mute) {
                (i == 0 ? s.muteA : s.muteB) = *in.mute;
                (i == 0 ? s.a : s.b) = in.id;
            }
            const auto value = in.value;
            if (name == "ring") s.inputs = "Ring " + timeLabel(value);
            if (name == "strike") s.inputs += "    Strike " + number(value, 3);
            if (!s.context.empty()) continue;
            if (unit == "Hz") s.context = reading(value) + " Hz";
            if (unit == "s") s.context = timeLabel(value);
            if (name == "pan") s.context = number(value, 3);
        }
    }
    if (v.bins)
        for (const auto& b : *v.bins)
            if (b.size() >= 3) s.bins.push_back({b[0], b[1], b[2]});
    if (!s.muteA.empty()) s.context = "A + B";
    if (!s.muteA.empty() && op == "sub") s.context = "A − B";
    if (s.component) s.context = "C++";
    if (s.output && s.context.empty()) s.context = "Output";
    return s;
}

void drawWave(ui::Canvas& c, const Stage& s, ui::Rect wave, ui::Color tone, bool close, bool chosen,
              float opacity) {
    const float mid = wave.y + wave.h * .5f;
    if (s.peak > 0 && !s.bins.empty()) {
        const float width = wave.w / static_cast<float>(s.bins.size());
        const float amplitude = wave.h * .34f;
        const auto color = tone.withAlpha(opacity * (chosen ? .97f : .82f));
        float start = wave.x;
        float previous = 0;
        for (const auto& bin : s.bins) {
            const auto hi = mid - amplitude * static_cast<float>(bin.high / s.peak);
            const auto lo = mid - amplitude * static_cast<float>(bin.low / s.peak);
            if (close) {
                const auto sample = mid - amplitude * static_cast<float>(bin.first / s.peak);
                if (start > wave.x)
                    c.line({start - width, previous}, {start, sample}, color, chosen ? 1.7f : 1.4f);
                // Retain the extremes of both channels between readings.
                if (hi < lo) c.line({start, hi}, {start, lo}, color.withAlpha(.48f * opacity));
                previous = sample;
            } else {
                c.fillRect(
                    {start, hi - .5f, std::max(1.f, width - .35f), std::max(1.f, lo - hi + 1)},
                    color);
            }
            start += width;
        }
    }
}
}  // namespace supple::gui::music_ui
