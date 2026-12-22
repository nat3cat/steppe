// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Extract the sound at the keyboard, after the score has made its decisions.
// The result is an ordinary score. No text of the original or host references
// enter it. The order of construction is part of the sound (noise and drift)
// and the installed script's identity, even for independent branches.
#include "live.h"
#include "observer.h"
#include "text.h"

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

// Lua's arithmetic metamethods, written infix.
bool infix(Op op) { return opInfo(op).binding == optable::Binding::Operator && op != Op::Neg; }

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
            if (node.op == Op::Neg || (infix(node.op) && nodes[node.b].op == Op::Number))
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
        const auto& info = opInfo(n.op);
        const bool arithmetic = info.binding == optable::Binding::Operator;
        const auto args = arguments(n, arithmetic);
        const auto& [a, b, c, d] = args;
        auto set = [&](std::string_view base, string text) {
            refs[i] = label(string(base));
            lines.push_back({i, refs[i], std::move(text), arithmetic});
        };
        switch (n.op) {
            case Op::Time:
            case Op::Pitch:
            case Op::Velocity:
            case Op::Pressure:
            case Op::Offset:
                refs[i] = info.lua;
                return;
            case Op::Number:
                return set(info.local, "channels(" + number(n.x) + ")");
            case Op::Knob: {
                const auto& k = plan.score.controls[static_cast<int>(n.x)];
                return set(knobName(k.name), "knob(" + literal(k.name) + ", " + number(k.value) +
                                                 ", " + number(k.minimum) + ", " +
                                                 number(k.maximum) + ")");
            }
            case Op::ByKey:
                return set(info.local, keyTable(plan.maps[static_cast<std::size_t>(n.x)]));
            case Op::OneShot:
                return set(info.local, "oneshot(" + (n.a < 0 ? number(n.x) : a) + ")");
            case Op::Play:  // liveVoice refuses computed buffers before this
                return set(info.local, "0");
            case Op::Sample:
                return set(info.local,
                           "sample(" + a +
                               (n.x == 0 && !std::signbit(n.x) ? "" : ", " + number(n.x)) + ")");
            case Op::Balance: {
                const auto pair = "channels(pan(" + a + ", " + b + "))";
                if (n.x < 0) return set("left", "(" + pair + ")");
                return set("right", "select(2, " + pair + ")");
            }
            case Op::Neg:
                return set(info.local, "-" + a);
            case Op::Adsr:
                return set(info.local, "adsr(" + number(n.x) + ", " + number(n.y) + ", " +
                                           number(n.z) + ", " + number(n.w) + ")");
            case Op::Harmonics:
                return set(info.local,
                           "harmonics(" + a + ", " +
                               harmonicTable(plan.spectra[static_cast<std::size_t>(n.x)]) + ")");
            default:
                break;
        }
        if (arithmetic) return set(info.local, a + " " + string(info.lua) + " " + b);
        // Every other operation is a call with its wired operands in order. A
        // filter's Q and a resonator's strike are optional; a component's
        // function is the local that declares it.
        string call = n.op == Op::Component ? definitions.at(static_cast<std::size_t>(n.x))
                                            : string(info.lua);
        call += "(";
        bool first = true;
        for (const auto& arg : args) {
            if (arg.empty()) continue;
            if (!first) call += ", ";
            call += arg;
            first = false;
        }
        set(info.local, call + ")");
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
        if (text.size() > kSourceBytes)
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
