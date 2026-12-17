// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Extract the sound at the keyboard, after the score has made its decisions.
// The result is an ordinary music program. No score text or host references
// enter it. The order of construction is part of the sound (noise and drift)
// and the installed script's identity, even for independent branches.
#include "live.h"
#include "observer.h"

#include <bit>
#include <charconv>
#include <cmath>
#include <set>

namespace supple::music {
namespace {
using namespace detail;
using std::string;
using std::to_string;

string number(double value) {
    if (value == 0) return std::signbit(value) ? "-0.0" : "0";
    char buffer[64];
    auto end = std::to_chars(buffer, buffer + sizeof buffer, value, std::chars_format::general).ptr;
    return string(buffer, end);
}

string harmonicTable(const Harmonics& spectrum) {
    string out = "{";
    std::size_t width = 0;
    for (int i = 0; i < spectrum.count; ++i) {
        auto entry = number(spectrum.weights[i * 2]);
        if (const auto cosine = spectrum.weights[i * 2 + 1]; cosine != 0)
            entry = "{" + entry + ", " + number(cosine) + "}";
        if (i) out += ',';
        if (width + entry.size() > 68) {
            out += "\n    ";
            width = 0;
        } else if (i)
            out += ' ';
        out += entry;
        width += entry.size() + 2;
    }
    return out + "}";
}

string keyTable(const KeyMap& map) {
    // A nearly constant chromatic map is much easier to read as a few
    // exceptions plus a fallback. A sparse map must preserve every hole.
    std::optional<double> fallback;
    if (map.keys.all()) {
        std::map<std::uint64_t, int> counts;
        int best = 1;
        for (double value : map.values) {
            const int count = ++counts[std::bit_cast<std::uint64_t>(value)];
            if (count > best) {
                best = count;
                fallback = value;
            }
        }
        if (best == 128)
            return "by_key({[0]=" + number(*fallback) + "}, " + number(*fallback) + ")";
    }
    string out = "by_key({";
    std::size_t width = 0;
    for (int key = 0; key < 128; ++key) {
        if (!map.keys[key]) continue;
        if (fallback && std::bit_cast<std::uint64_t>(*fallback) ==
                            std::bit_cast<std::uint64_t>(map.values[key]))
            continue;
        const auto entry = "[" + to_string(key) + "]=" + number(map.values[key]);
        if (width != 0) {
            out += ',';
            if (width + entry.size() > 78) {
                out += "\n    ";
                width = 0;
            } else
                out += " ";
        }
        out += entry;
        width += entry.size() + 2;
    }
    return out + (fallback ? "}, " + number(*fallback) + ")" : "})");
}

string infix(Op op) {
    switch (op) {
        case Op::Add:
            return "+";
        case Op::Sub:
            return "-";
        case Op::Mul:
            return "*";
        case Op::Div:
            return "/";
        case Op::Pow:
            return "^";
        default:
            return {};
    }
}

struct Line {
    int id;
    string lhs, text;
    bool group = false;
};

struct Source {
    const Plan& plan;
    const std::vector<Node>& nodes;
    int defaultVoices;
    std::vector<int> uses;
    std::vector<bool> needsSignal;
    std::vector<string> refs;
    std::vector<Line> lines;
    std::set<string> names;
    std::map<std::size_t, string> definitions;  // Lua name of each component the voice runs

    Source(const Plan& p, const Voice& voice)
        : plan(p),
          nodes(voice.nodes),
          defaultVoices(voice.keys.all() ? 8 : 16),
          uses(nodes.size()),
          needsSignal(nodes.size()),
          refs(nodes.size()) {
        for (const auto& node : nodes) {
            for (int arg : node.inputs())
                if (arg >= 0) ++uses[arg];
            // Lua would fold arithmetic on plain numbers. Retain a signal
            // for unary minus or one side of a binary operation.
            if (node.op == Op::Neg || (!infix(node.op).empty() && nodes[node.b].op == Op::Number))
                needsSignal[node.a] = true;
        }
    }

    static string knobName(std::string_view name) {
        string result = "dial";
        for (char ch : name) {
            if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9'))
                result += ch;
        }
        return result;
    }

    string label(const string& base) {
        string name = base;
        for (int which = 2; !names.insert(name).second; ++which) name = base + to_string(which);
        return name;
    }

    // Inline only a suffix of still-adjacent statements, in the order in
    // which Lua evaluates the arguments. A number first becomes a signal
    // *inside* a call, after the argument expressions have been evaluated.
    std::array<string, Node::kInputs> arguments(const Node& n, bool arithmetic) {
        const auto ids = n.inputs();
        std::array<string, Node::kInputs> args;
        for (int j = Node::kInputs - 1; j >= 0; --j) {
            const auto id = ids[j];
            if (id < 0 || lines.empty() || lines.back().id != id || nodes[id].op != Op::Number ||
                needsSignal[id])
                continue;
            // Equal constants will intern again on subsequent uses.
            refs[id] = number(nodes[id].x);
            names.erase(lines.back().lhs);
            lines.pop_back();
        }
        for (int j = 0; j < Node::kInputs; ++j)
            if (ids[j] >= 0) args[j] = refs[ids[j]];
        if (n.op == Op::Pow && args[0].starts_with('-')) args[0] = "(" + args[0] + ")";
        std::size_t width = 0;
        for (int j = Node::kInputs - 1; j >= 0; --j) {
            const auto id = ids[j];
            if (id < 0 || lines.empty() || lines.back().id != id || uses[id] != 1) continue;
            const auto& line = lines.back();
            if (nodes[id].op == Op::Number || nodes[id].op == Op::ByKey ||
                nodes[id].op == Op::Knob || width + line.text.size() > 65)
                continue;
            args[j] = arithmetic && line.group ? "(" + line.text + ")" : line.text;
            width += line.text.size();
            names.erase(line.lhs);
            lines.pop_back();
        }
        return args;
    }

    void emit(int& i) {
        const auto& n = nodes[i];
        // A complete pan has two results. A score can also have thrown
        // away one side with channels(), or reused just one elsewhere.
        if (n.op == Op::Balance && n.x < 0 && i + 1 < static_cast<int>(nodes.size())) {
            const auto& r = nodes[i + 1];
            if (r.op == Op::Balance && r.x > 0 && n.b == r.b && r.a < i) {
                const auto signal =
                    n.a == r.a ? refs[n.a] : "stereo(" + refs[n.a] + ", " + refs[r.a] + ")";
                refs[i] = label("left");
                refs[i + 1] = label("right");
                lines.push_back({-1, refs[i] + ", " + refs[i + 1],
                                 "channels(pan(" + signal + ", " + refs[n.b] + "))"});
                ++i;
                return;
            }
        }
        const auto op = infix(n.op);
        const bool arithmetic = !op.empty() || n.op == Op::Neg;
        const auto [a, b, c, d] = arguments(n, arithmetic);
        auto set = [&](const string& base, string text) {
            refs[i] = label(base);
            lines.push_back({i, refs[i], std::move(text), arithmetic});
        };
        auto unary = [&](const string& base, const string& function) {
            set(base, function + "(" + a + ")");
        };
        auto filter = [&](const string& name) {
            set("filtered", name + "(" + a + ", " + b + (c.empty() ? "" : ", " + c) + ")");
        };
        switch (n.op) {
            case Op::Time:
                refs[i] = "t";
                break;
            case Op::Pitch:
                refs[i] = "pitch";
                break;
            case Op::Velocity:
                refs[i] = "velocity";
                break;
            case Op::Pressure:
                refs[i] = "pressure";
                break;
            case Op::Offset:
                refs[i] = "offset";
                break;
            case Op::Number:
                set("value", "channels(" + number(n.x) + ")");
                break;
            case Op::Knob: {
                const auto& k = plan.score.controls[static_cast<int>(n.x)];
                set(knobName(k.name), "knob(" + literal(k.name) + ", " + number(k.value) + ", " +
                                          number(k.minimum) + ", " + number(k.maximum) + ")");
                break;
            }
            case Op::ByKey:
                set("keys", keyTable(plan.maps[static_cast<std::size_t>(n.x)]));
                break;
            case Op::OneShot:
                set("ring", "oneshot(" + (n.a < 0 ? number(n.x) : a) + ")");
                break;
            case Op::Play:  // liveVoice refuses computed buffers before this
                set("buffer", "0");
                break;
            case Op::Sample:
                set("recording", "sample(" + a +
                                     (n.x == 0 && !std::signbit(n.x) ? "" : ", " + number(n.x)) +
                                     ")");
                break;
            case Op::Stereo:
                set("pair", "stereo(" + a + ", " + b + ")");
                break;
            case Op::Balance: {
                const auto pair = "channels(pan(" + a + ", " + b + "))";
                if (n.x < 0)
                    set("left", "(" + pair + ")");
                else
                    set("right", "select(2, " + pair + ")");
                break;
            }
            case Op::Add:
            case Op::Sub:
            case Op::Mul:
            case Op::Div:
            case Op::Pow:
                set("signal", a + " " + op + " " + b);
                break;
            case Op::Neg:
                set("signal", "-" + a);
                break;
            case Op::Wrap:
                unary("position", "wrap");
                break;
            case Op::Abs:
                unary("signal", "abs");
                break;
            case Op::Sin:
                unary("signal", "sin");
                break;
            case Op::Cos:
                unary("signal", "cos");
                break;
            case Op::Exp:
                unary("signal", "exp");
                break;
            case Op::Tanh:
                unary("signal", "tanh");
                break;
            case Op::Min:
                set("signal", "min(" + a + ", " + b + ")");
                break;
            case Op::Max:
                set("signal", "max(" + a + ", " + b + ")");
                break;
            case Op::Travel:
                unary("distance", "travel");
                break;
            case Op::Sine:
                unary("tone", "sine");
                break;
            case Op::Saw:
                unary("tone", "saw");
                break;
            case Op::Triangle:
                unary("tone", "triangle");
                break;
            case Op::Square:
                unary("tone", "square");
                break;
            case Op::Noise:
                set("air", "noise()");
                break;
            case Op::Drift:
                unary("motion", "drift");
                break;
            case Op::Attack:
                unary("rise", "attack");
                break;
            case Op::Decay:
                unary("fall", "decay");
                break;
            case Op::Adsr:
                set("env", "adsr(" + number(n.x) + ", " + number(n.y) + ", " + number(n.z) + ", " +
                               number(n.w) + ")");
                break;
            case Op::Lowpass:
            case Op::ResonantLowpass:
                filter("lowpass");
                break;
            case Op::Highpass:
            case Op::ResonantHighpass:
                filter("highpass");
                break;
            case Op::Harmonics:
                set("tone", "harmonics(" + a + ", " +
                                harmonicTable(plan.spectra[static_cast<std::size_t>(n.x)]) + ")");
                break;
            case Op::Formant:
                set("tone", "formant(" + a + ", " + b + ", " + c + ")");
                break;
            case Op::Component: {
                const auto& definition = definitions.at(static_cast<std::size_t>(n.x));
                string call = definition + "(" + a;
                for (const auto* more : {&b, &c, &d})
                    if (!more->empty()) call += ", " + *more;
                set("processed", call + ")");
                break;
            }
            case Op::Resonate:
                set("mode",
                    "resonate(" + a + ", " + b + ", " + c + (d.empty() ? "" : ", " + d) + ")");
                break;
            case Op::Bandpass:
                filter("bandpass");
                break;
        }
    }

    // Declare each component the voice runs, in order of first use, before
    // any signal. Unused components and the musician's text stay behind.
    void declare() {
        for (const auto& n : nodes) {
            if (n.op != Op::Component) continue;
            const auto index = static_cast<std::size_t>(n.x);
            if (definitions.contains(index)) continue;
            const auto lhs = label("processor");
            definitions.emplace(index, lhs);
            lines.push_back({-1, lhs, "component " + plan.components[index].luaLiteral()});
        }
    }

    Result<string> program(std::string_view name, const Keyboard& keyboard) {
        declare();
        for (int i = 0; i < static_cast<int>(nodes.size()); ++i) emit(i);
        string root = refs.back();
        if (!lines.empty() && lines.back().id == static_cast<int>(nodes.size()) - 1 &&
            lines.back().text.size() + name.size() < 77) {
            root = nodes.back().op == Op::Number ? number(nodes.back().x) : lines.back().text;
            lines.pop_back();
        }
        string text;
        for (const auto& line : lines) text += "local " + line.lhs + " = " + line.text + "\n";
        text += "local voice = instrument(" + literal(name) + ", " + root;
        string settings;
        const auto field = [&](const string& key, const string& value) {
            if (!settings.empty()) settings += ", ";
            settings += key + " = " + value;
        };
        if (keyboard.gain != .25) field("gain", number(keyboard.gain));
        if (keyboard.voices != defaultVoices) field("voices", to_string(keyboard.voices));
        if (keyboard.dynamics != Keyboard::Dynamics::Both)
            field("dynamics", literal(keyboard.response()));
        if (keyboard.articulation != 1.) field("articulation", number(keyboard.articulation));
        auto words = wordTable(plan.score, name);
        if (!words.empty()) field("words", words);
        if (!settings.empty()) text += ",\n    {" + settings + "}";
        text += ")\n";
        if (text.size() > 65536)
            return Error("music.instrument", "the extracted voice exceeds 64 KiB of music code",
                         "/instrument", "use fewer keys or words, or smaller maps");
        return text;
    }
};
}  // namespace

std::string detail::wordTable(const Score& score, std::string_view name) {
    const auto found = score.instrumentWords.find(std::string(name));
    if (found == score.instrumentWords.end()) return {};
    std::string table = "{\n";
    for (const auto& [word, turns] : found->second) {
        table += "        [" + literal(word) + "] = {";
        // Control numbers and declaration order can change on extraction.
        // Key the amounts by the names the player sees.
        std::map<std::string_view, double> amounts;
        for (const auto& t : turns) amounts.emplace(score.controls[t.control].name, t.amount);
        bool first = true;
        for (const auto& [knob, amount] : amounts) {
            if (!first) table += ", ";
            table += "[" + literal(knob) + "] = " + number(amount);
            first = false;
        }
        table += "},\n";
    }
    return table + "    }";
}

Result<std::string> voiceSource(const Program& program, std::string_view name,
                                std::optional<Keyboard> keyboard) {
    const auto& plan = detail::Inspector::plan(program);
    auto id = detail::liveVoice(plan, name);
    if (!id) return id.error();
    const auto& voice = plan.voices[*id];
    if (!keyboard) keyboard = plan.score.keyboards.at(string(name));
    if (!(keyboard->gain >= 0 && keyboard->gain <= 1 && keyboard->articulation >= 0 &&
          keyboard->articulation <= 1 && keyboard->voices >= 1 && keyboard->voices <= 64 &&
          keyboard->dynamics >= Keyboard::Dynamics::Level &&
          keyboard->dynamics <= Keyboard::Dynamics::Both) ||
        ((keyboard->dynamics != Keyboard::Dynamics::Both || keyboard->articulation != 1) &&
         std::none_of(voice.nodes.begin(), voice.nodes.end(),
                      [](const Node& node) { return node.op == Op::Velocity; })))
        return Error("music.instrument", "invalid playing settings for this voice", "/fx",
                     "check the gain, dynamics, articulation and voice limit");
    return Source(plan, voice).program(name, *keyboard);
}
}  // namespace supple::music
