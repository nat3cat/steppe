// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#include "music_signals.h"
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
    static const std::map<std::string, std::string, std::less<>> names = {{"number", "Number"},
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
std::string side(const Value& row, const char* key) {
    if (const auto* member = row.find(key)) return member->asString() == "left" ? " L" : " R";
    return {};
}
Wire wire(const Value& site) {
    Wire w;
    w.step = static_cast<int>(site.find("step")->asInt());
    w.line = static_cast<int>(site.find("line")->asInt());
    w.name = operationName(str(site, "op"));
    if (w.name.empty()) w.name = str(site, "label");
    w.name += side(site, "channel");
    if (const auto* names = site.find("knobs")) {
        for (const auto& n : names->asArray()) {
            if (!w.knobs.empty()) w.knobs += " · ";
            w.knobs += n.asString();
            w.controls.push_back(n.asString());
        }
    }
    return w;
}
void inlets(Stage& s, std::string_view op, const Value& in) {
    const auto role = port(op, str(in, "name"));
    const auto unit = str(in, "unit");
    const auto append = [&](bool right) {
        const auto* site = in.find(right ? "right_source" : "source");
        if (!site) return;
        auto w = wire(*site);
        w.id = str(in, right ? "right_id" : "id");
        w.port = role;
        if (in.find("right")) w.port += right ? " R" : " L";
        w.control = !unit.empty() || role == "Q" || role == "Pan" || role == "Rate" ||
                    role == "Strike" || role == "Exponent" || role == "Divisor";
        w.reading = reading(in.find(right ? "right" : "value")->asDouble());
        if (!unit.empty()) w.reading += " " + unit;
        if (in.find("at_start")) w.reading += " at start";
        for (const auto& knob : w.controls)
            if (std::find(s.controls.begin(), s.controls.end(), knob) == s.controls.end())
                s.controls.push_back(knob);
        s.incoming.push_back(std::move(w));
    };
    append(false);
    append(true);
}
}  // namespace

std::string Wire::description() const {
    std::string result = port;
    if (!reading.empty()) result += "  " + reading;
    result += "    ·    " + name;
    if (line) result += "   L" + std::to_string(line);
    if (!knobs.empty()) result += "    ·    " + knobs;
    return result;
}

Stage readStage(const Value& v) {
    Stage s;
    s.id = str(v, "id");
    auto op = str(v, "op");
    if (op == "knob") s.controls.push_back(str(v, "label"));
    s.name = operationName(op);
    if (s.name.empty()) s.name = str(v, "label");
    if (const auto* choices = v.find("alternatives")) {
        s.options.push_back(op);
        for (const auto& option : choices->asArray()) s.options.push_back(option.asString());
    }
    s.unit = str(v, "unit");
    if (const auto* turn = v.find("turn")) {
        const auto delta = turn->find("amount")->asDouble();
        s.inputs = number(turn->find("base")->asDouble(), 6) + (delta < 0 ? " − " : " + ") +
                   number(std::abs(delta), 6) + " → " + number(turn->find("value")->asDouble(), 6);
        if (turn->find("clamped")->asBool()) s.inputs += "    At limit";
    }
    s.sound = v.find("sound")->asBool();
    s.listen = v.find("listen")->asBool();
    s.bypass = v.find("bypass")->asBool();
    s.output = v.find("output")->asBool();
    s.peak = v.find("peak")->asDouble();
    s.rms = v.find("rms")->asDouble();
    s.value = v.find("value")->asDouble();
    s.line = static_cast<int>(v.find("line")->asInt());
    s.uses = static_cast<int>(v.find("uses")->asInt());
    if (const auto* step = v.find("step")) {
        s.step = static_cast<int>(step->asInt());
        for (const auto& feed : v.find("feeds")->asArray()) {
            auto w = wire(feed);
            w.id = str(feed, "id");
            w.port = port(str(feed, "op"), str(feed, "input")) + side(feed, "side");
            if (w.port == "A" || w.port == "B") w.port = "Input " + w.port;
            s.outgoing.push_back(std::move(w));
        }
    }
    if (const auto* inputs = v.find("inputs")) {
        for (std::size_t i = 0; i < inputs->size(); ++i) {
            const auto& in = inputs->at(i);
            inlets(s, op, in);
            const auto name = str(in, "name"), unit = str(in, "unit");
            if (in.find("mute")) {
                (i == 0 ? s.muteA : s.muteB) = str(in, "mute");
                (i == 0 ? s.a : s.b) = str(in, "id");
            }
            const auto value = in.find("value")->asDouble();
            if (name == "ring") s.inputs = "Ring " + timeLabel(value);
            if (name == "strike") s.inputs += "    Strike " + number(value, 3);
            if (!s.context.empty()) continue;
            if (unit == "Hz") s.context = reading(value) + " Hz";
            if (unit == "s") s.context = timeLabel(value);
            if (name == "pan") s.context = number(value, 3);
        }
    }
    if (const auto* bins = v.find("bins"))
        for (const auto& b : bins->asArray())
            s.bins.push_back({b.at(0).asDouble(), b.at(1).asDouble(), b.at(2).asDouble()});
    if (!s.muteA.empty()) s.context = "A + B";
    if (!s.muteA.empty() && str(v, "op") == "sub") s.context = "A − B";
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
