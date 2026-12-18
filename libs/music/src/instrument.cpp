// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Lower a single voice into the same DSP language that musicians can edit.
// Only numeric literals, quoted labels and fixed expressions leave the graph.
// In particular, no Lua text ever appears in a script, even in a comment.
#include "delay_pool.h"
#include "live.h"
#include "observer.h"

#include <supple/base/sha256.h>
#include <supple/product.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

namespace supple::music {
namespace {
using namespace detail;
using std::string;
using std::to_string;

string real(double x) {
    char buffer[64];
    auto result = std::to_chars(buffer, buffer + sizeof buffer, x, std::chars_format::general);
    string out(buffer, result.ptr);
    if (out.find_first_of(".eE") == string::npos) out += ".0";
    return out;
}

bool displayable(std::string_view label) {
    return !label.empty() && label.size() <= 63 &&
           std::none_of(label.begin(), label.end(),
                        [](unsigned char ch) { return ch < 32 || ch == 127; });
}
}  // namespace

std::string detail::literal(std::string_view text) {
    string out = "\"";
    for (char ch : text) {
        if (ch == '"' || ch == '\\') out += '\\';
        out += ch;
    }
    return out + "\"";
}

namespace {
string patchKey(const string& name, std::set<string>& taken) {
    string base;
    bool gap = false;
    for (char ch : name) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
            if (gap && !base.empty()) base += '_';
            if (base.empty() && ch < 'a') base = "knob_";
            base += ch;
            gap = false;
        } else
            gap = true;
    }
    if (base.empty()) base = "knob";
    if (base.size() > 48) base.resize(48);
    string key = base;
    for (int n = 2; !taken.insert(key).second; ++n) key = base + "_" + to_string(n);
    return key;
}

// The per-sample code shared with the score renderer (render.cpp), as
// CMakeLists.txt embeds it from src/*.inc. Functions keep the spacing they
// have always had in generated scripts.
#include "drift_source.h"
#include "edge_source.h"
#include "envelope_source.h"
#include "formant_source.h"
#include "harmonics_source.h"
#include "one_pole_source.h"
#include "resonate_source.h"
#include "state_variable_source.h"

// The names one node gives a statement kernel's identifiers.
using Names = std::initializer_list<std::pair<std::string_view, string>>;

// A statement kernel's lines for one node. Every identifier in `names` is
// renamed; numbers, operators, spacing and every other name stay as written.
std::vector<string> rename(std::string_view text, Names names) {
    std::vector<string> lines(1);
    const auto word = [](char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_' ||
               (ch >= '0' && ch <= '9');
    };
    for (std::size_t i = 0; i < text.size();) {
        const char ch = text[i];
        if (ch == '\n') {
            lines.emplace_back();
            ++i;
        } else if ((ch >= '0' && ch <= '9') ||
                   (ch == '.' && i + 1 < text.size() && text[i + 1] >= '0' && text[i + 1] <= '9')) {
            // A number, including an exponent such as 1e-30.
            const auto from = i;
            while (i < text.size() && (word(text[i]) || text[i] == '.' ||
                                       ((text[i] == '-' || text[i] == '+') &&
                                        (text[i - 1] == 'e' || text[i - 1] == 'E'))))
                ++i;
            lines.back() += text.substr(from, i - from);
        } else if (word(ch)) {
            const auto from = i;
            while (i < text.size() && word(text[i])) ++i;
            const auto id = text.substr(from, i - from);
            const auto* to = std::find_if(names.begin(), names.end(),
                                          [&](const auto& name) { return name.first == id; });
            lines.back() += to == names.end() ? string(id) : to->second;
        } else {
            lines.back() += ch;
            ++i;
        }
    }
    if (lines.back().empty()) lines.pop_back();
    return lines;
}

struct Writer {
    string params, state, reset, setup, body;
    bool velocity = false, byKey = false;
    bool edge = false, envelope = false, mode = false, formant = false, harmonics = false;
    int noise = 0;
    // Delay lanes handed out so far, in node order: the order of
    // delayLayout(), so node k's first lane is the sum of earlier delays.
    std::size_t delayLanes = 0;
    // The first refusal while writing; the script is then discarded.
    std::optional<Error> failure;
    std::set<string> keys{"output_gain", "voice_limit", "key_dynamics", "articulation", "material"};

    void emit(const string& line) { body += "                " + line + "\n"; }
    void statements(std::string_view kernel, Names names) {
        for (const auto& line : rename(kernel, names)) emit(line);
    }
    string memory(const string& suffix) {
        const string name = "m" + suffix;
        state += "        double " + name + " = 0.0;\n";
        reset += "        s." + name + " = 0.0;\n";
        return "s." + name;
    }
    string expression(const Plan& plan, const Node& n, const string& i, Instrument& out) {
        const auto a = "n" + to_string(n.a), b = "n" + to_string(n.b);
        switch (n.op) {
            case Op::Stereo:
                return {};  // stereo operands go directly to the two outputs
            case Op::Balance:
                return a + " * sqrt(1.0 " + (n.x < 0 ? "- " : "+ ") + "clamp(" + b +
                       ", -1.0, 1.0))";
            case Op::Number:
                return real(n.x);
            case Op::Time:
                return "t";
            case Op::Travel: {
                const auto m = memory(i), p = "position" + i;
                emit("const double " + p + " = " + m + " / rate;");
                emit(m + " += " + a + ";");
                return p;
            }
            case Op::Pitch:
                return "voiceHz(v, i)";
            case Op::Velocity:
                velocity = true;
                return "articulationValue";
            case Op::Pressure:
                setup += "            const double pressure = clamp(voicePressure(v), 0.0, 1.0);\n";
                return "pressure";
            case Op::Offset:
                // A played key has no independent per-strike time offset.
                // Keep a named knob or a by_key lookup in the expression
                // when a live voice needs an adjustable or mapped start.
                out.usesOffset = true;
                return "0.0";
            case Op::ByKey: {
                byKey = true;
                const auto& m = plan.maps[static_cast<std::size_t>(n.x)];
                params += "    Array<double, 128> map" + i + " = {";
                for (int k = 0; k < 128; ++k) {
                    if (k) params += ", ";
                    params += real(m.values[k]);
                }
                params += "};\n";
                setup += "            const double mapped" + i + " = map" + i + "[playedKey];\n";
                return "mapped" + i;
            }
            case Op::OneShot:
                return "clamp((" + (n.a >= 0 ? a : real(n.x)) +
                       " - t) / min(remaining, 0.002), 0.0, 1.0)";
            case Op::Play:  // liveVoice refuses computed buffers before this
                return "0.0";
            case Op::Sample: {
                if (!out.material) {
                    out.material = plan.input;
                    params +=
                        "    AudioFile material = audioFile(\"Material\").help(\"Recording read by "
                        "this voice.\");\n";
                }
                const auto frame = "frame" + i;
                emit("const double " + frame + " = " + a + " * rate;");
                const auto left = "material.read(0, " + frame + ")";
                const auto right = "material.read(1, " + frame + ")";
                const auto value = n.x == 1   ? left
                                   : n.x == 2 ? right
                                              : "0.5 * (" + left + " + " + right + ")";
                return frame + " >= 0.0 && " + frame + " < material.frames() ? " + value + " : 0.0";
            }
            case Op::Knob: {
                const auto& knob = plan.score.controls[static_cast<int>(n.x)];
                auto key = patchKey(knob.name, keys);
                out.parameters.emplace(knob.name, key);
                params += "    Param k" + i + " = continuous(" + literal(knob.name) + ", " +
                          real(knob.minimum) + ", " + real(knob.maximum) + ", " + real(knob.value) +
                          ").withKey(" + literal(key) +
                          ").polyModulated().help(\"Shape the voice with this music control.\");\n";
                setup += "            const double knob" + i + " = k" + i + ".forVoice(v);\n";
                return "knob" + i;
            }
            case Op::Add:
                return a + " + " + b;
            case Op::Sub:
                return a + " - " + b;
            case Op::Mul:
                return a + " * " + b;
            case Op::Div:
                return a + " / " + b;
            case Op::Pow:
                return "pow(" + a + ", " + b + ")";
            case Op::Neg:
                return "-" + a;
            case Op::Wrap:
                return "min(" + a + " - floor(" + a + "), 0.9999999999999999)";
            case Op::Abs:
                return "abs(" + a + ")";
            case Op::Sin:
                return "sin(" + a + ")";
            case Op::Cos:
                return "cos(" + a + ")";
            case Op::Exp:
                return "exp(" + a + ")";
            case Op::Tanh:
                return "tanh(" + a + ")";
            case Op::Min:
                return "min(" + a + ", " + b + ")";
            case Op::Max:
                return "max(" + a + ", " + b + ")";
            case Op::Formant: {
                formant = true;
                const auto p = "p" + i, f = "f" + i, m = memory(i);
                emit("const double " + p + " = " + m + ";");
                emit("const double " + f + " = clamp(" + a + ", 10.0, 0.5 * rate);");
                const auto next = "(" + p + " + " + f + " / rate)";
                emit(m + " = " + next + " - floor(" + next + ");");
                return "formant(" + p + " * twoPi, " + f + ", " + b + ", n" + to_string(n.c) +
                       ", rate)";
            }
            case Op::Harmonics:
            case Op::Sine:
            case Op::Triangle:
            case Op::Square:
            case Op::Saw: {
                const auto p = "p" + i, w = "w" + i, m = memory(i);
                emit("const double " + p + " = " + m + ";");
                emit("const double " + w + " = clamp(" + a + " / rate, -0.5, 0.5);");
                emit(m + " = (" + p + " + " + w + ") - floor(" + p + " + " + w + ");");
                if (n.op == Op::Harmonics) {
                    harmonics = true;
                    const auto& spectrum = plan.spectra[static_cast<std::size_t>(n.x)];
                    const auto table = "weights" + i;
                    params += "    Array<double, 128> " + table + " = {";
                    for (int j = 0; j < 2 * spectrum.count; ++j) {
                        if (j) params += ", ";
                        params += real(spectrum.weights[j]);
                    }
                    params += "};\n";
                    return "harmonics(" + p + " * twoPi, " + w + ", " + table + ", " +
                           to_string(spectrum.count) + ")";
                }
                if (n.op == Op::Sine) return "sin(" + p + " * twoPi)";
                if (n.op == Op::Triangle) return "1.0 - 4.0 * abs(" + p + " - 0.5)";
                edge = true;
                const auto step = "edge(" + p + ", abs(" + w + "))";
                if (n.op == Op::Saw) return "2.0 * " + p + " - 1.0 - " + step;
                return "(" + p + " < 0.5 ? 1.0 : -1.0) + " + step + " - edge(" + p + " < 0.5 ? " +
                       p + " + 0.5 : " + p + " - 0.5, abs(" + w + "))";
            }
            case Op::Drift:
            case Op::Noise: {
                const auto label = "noise" + i;
                const auto salt =
                    (plan.seed + static_cast<unsigned int>(++noise) * 7919U) & 0x3fffffffU;
                state += "        Random " + label + ";\n";
                reset += "        s." + label + ".seed(" + to_string(salt) +
                         " + 67 * voiceKey(v) + v + 997 * hits);\n";
                const auto random = "s." + label + ".bipolar()";
                if (n.op == Op::Noise) return random;
                const auto from = memory("From" + i), to = memory("To" + i), u = memory("U" + i);
                reset += "        const double first" + i + " = " + random + ";\n" +
                         "        const double last" + i + " = " + random + ";\n" + "        " +
                         from + " = first" + i + ";\n        " + to + " = last" + i + ";\n";
                const auto value = "drift" + i;
                statements(kDrift, {{"value", value},
                                    {"from", from},
                                    {"to", to},
                                    {"u", u},
                                    {"speed", a},
                                    {"next", "next" + i},
                                    {"bipolar", "s." + label + ".bipolar"}});
                return value;
            }
            case Op::Attack:
                return "1.0 - exp(-t / max(1e-9, " + a + "))";
            case Op::Decay:
                return "exp(-t / max(1e-9, " + a + "))";
            case Op::Adsr:
                envelope = true;
                return "envelope(t, s.gate, " + real(n.x) + ", " + real(n.y) + ", " + real(n.z) +
                       ", " + real(n.w) + ")";
            case Op::Component: {
                // Only generated names reach the script. The component's own
                // names reach the voice ID through a digest of its canonical text.
                const auto& c = plan.components[static_cast<std::size_t>(n.x)];
                Component::Names names;
                const auto from = n.inputs();
                for (std::size_t k = 0; k < c.inputs.size(); ++k)
                    names.inputs.push_back("n" + to_string(from[k]));
                for (std::size_t k = 0; k < c.fields.size(); ++k) {
                    const auto field = "c" + i + "_" + to_string(k);
                    state += "        double " + field + " = " + real(c.init[k]) + ";\n";
                    reset += "        s." + field + " = " + real(c.init[k]) + ";\n";
                    names.state.push_back("s." + field);
                }
                names.prefix = "u" + i + "_";
                names.output = "u" + i + "_out";
                if (!c.delays.empty()) {
                    names.delays = "delays";
                    names.voice = "v";
                    names.delayBase = delayLanes;
                    delayLanes += c.delays.size();
                }
                auto text = c.writeBody(names, "                ");
                if (!text) {
                    if (!failure) failure = Error(text.error()).at("/source");
                    return "0.0";
                }
                body += *text;
                return names.output;
            }
            case Op::Resonate: {
                mode = true;
                state += "        Mode mode" + i + ";\n";
                const auto strike = n.d < 0 ? "0.0" : "n" + to_string(n.d);
                return "resonate(s.mode" + i + ", " + a + ", " + b + ", n" + to_string(n.c) + ", " +
                       strike + ", s.age == 0.0, rate)";
            }
            case Op::Bandpass:
            case Op::ResonantLowpass:
            case Op::ResonantHighpass: {
                const auto m = memory(i + "a"), s = memory(i + "b");
                const auto k = "kq" + i, band = "band" + i, low = "lp" + i;
                statements(kStateVariable, {{"g", "fg" + i},
                                            {"k", k},
                                            {"band", band},
                                            {"low", low},
                                            {"m", m},
                                            {"s", s},
                                            {"input", a},
                                            {"frequency", b},
                                            {"q", "n" + to_string(n.c)}});
                if (n.op == Op::Bandpass) return k + " * " + band;
                if (n.op == Op::ResonantLowpass) return low;
                return a + " - " + k + " * " + band + " - " + low;
            }
            case Op::Lowpass:
            case Op::Highpass: {
                const auto m = memory(i);
                statements(kOnePole, {{"m", m}, {"input", a}, {"frequency", b}});
                return n.op == Op::Lowpass ? m : a + " - " + m;
            }
        }
        return {};
    }

    // `pool` is delayPoolSource()'s or delayLargePoolSource()'s text, or empty
    // for a voice without delays. `slots` is the voice-limit knob's maximum:
    // 64, or the large pool's slot count.
    string script(const Voice& voice, const Instrument& instrument, const string& pool, int slots) {
        const auto& keyboard = instrument.keyboard;
        // Script Player requires distinct display names as well as distinct
        // keys. Preserve the musician's labels and the built-in patch keys.
        const auto label = [&](const string& name) {
            if (!instrument.parameters.contains(name)) return literal(name);
            auto extra = name + " (keyboard)";
            for (int i = 2; instrument.parameters.contains(extra); ++i)
                extra = name + " (keyboard " + to_string(i) + ")";
            return literal(extra);
        };
        const string tail = real(std::max(.002, voice.release));
        const auto& output = voice.nodes.back();
        const bool stereo = output.op == Op::Stereo;
        const string root =
            "n" + to_string(stereo ? output.a : static_cast<int>(voice.nodes.size() - 1));
        const string right = stereo ? "z" : "y";
        const string suffix = " * min(1.0, remaining / 0.002) * outputGain.at(i);\n";
        string release = "s.gate + " + tail;
        if (voice.minimum > 0) release = "max(" + real(voice.minimum) + ", " + release + ")";
        if (!voice.mappedShots.empty()) {
            setup += "            double ring = " + real(voice.minimum) + ";\n";
            for (int index : voice.mappedShots)
                setup += "            ring = max(ring, mapped" + to_string(index) + ");\n";
            release = "max(ring, s.gate + " + tail + ")";
        }
        if (byKey) {
            string guard =
                "            const int playedKey = voiceKey(v);\n"
                "            if (playedKey < 0 || playedKey > 127) { voiceFinished(v); continue; "
                "}\n";
            if (!voice.keys.all()) {
                params += "    Array<int, 128> allowed = {";
                for (int k = 0; k < 128; ++k) {
                    if (k) params += ", ";
                    params += voice.keys.test(k) ? "1" : "0";
                }
                params += "};\n";
                guard +=
                    "            if (allowed[playedKey] == 0) { voiceFinished(v); continue; }\n";
            }
            setup = guard + setup;
        }
        if (noise) {
            params += "    int hits = 0;\n";
            reset = "        hits = (hits + 1) % 1000003;\n" + reset;
        }
        if (velocity) {
            params += R"dsp(    Param keyDynamics = choice()dsp" + label("Key dynamics") +
                      R"dsp(, {"Level", "Articulation", "Both"}, )dsp" +
                      to_string(static_cast<int>(keyboard.dynamics)) + R"dsp()
                            .keys({"level", "articulation", "both"})
                            .help("Choose how key velocity shapes the sound.");
    Param articulation = continuous()dsp" +
                      label("Articulation") + R"dsp(, 0, 1, )dsp" +
                      (keyboard.articulation == 1 ? string("1") : real(keyboard.articulation)) +
                      R"dsp()
                             .help("Fixed articulation when the key controls level only.");
)dsp";
            setup +=
                R"dsp(            const double articulationValue = keyDynamics.index() == 0 ? articulation.value() : velocity;
            const double gain = (keyDynamics.index() == 1 ? 1.0 : velocity) * voiceVolume(v);
)dsp";
        } else
            setup += "            const double gain = velocity * voiceVolume(v);\n";
        // Leave headroom for an extra pad tap. The player allocates a
        // voice before the patch can dismiss a key outside its map.
        const auto voiceLimit = to_string(keyboard.voices);
        return params + R"dsp(    Param voiceLimit = integer()dsp" + label("Voices") +
               R"dsp(, 1, )dsp" + to_string(slots) + ", " + voiceLimit +
               R"dsp().help("Maximum simultaneous notes.");
    Param outputGain = continuous()dsp" +
               label("Output gain") + R"dsp(, 0, 1, )dsp" + real(keyboard.gain) + R"dsp()
                           .smoothed(10).help("Gain per voice at full key velocity.");

)dsp" + (mode ? kMode : "") +
               (formant ? kFormant : "") + (harmonics ? kHarmonics : "") + pool +
               (pool.empty() ? "" : "\n") + R"dsp(    struct Voice {
        double age = 0.0;
        double gate = -1.0;
)dsp" + state + R"dsp(    };
    Array<Voice, 64> voices;

    void update() { setVoiceLimit(voiceLimit.index()); }
)dsp" + (pool.empty() ? "" : "    void prepare() { delays.prepare(sampleRate()); }\n") +
               R"dsp(
    void startVoice(int v) {
        Voice& s = voices[v];
        s.age = 0.0;
        s.gate = -1.0;
)dsp" + (pool.empty() ? "" : "        delays.start(v);\n") +
               reset + R"dsp(    }
    void releaseVoice(int v) { voices[v].gate = voices[v].age / sampleRate(); }
    void stopVoice(int v) { voices[v].age = 0.0; }
)dsp" + (edge ? kEdge : "") +
               (envelope ? kEnvelope : "") + R"dsp(
    void process(Block& io) {
        const double rate = sampleRate();
        for (int v = 0; v < voiceLimit.index(); ++v) {
            if (!voicePlaying(v)) continue;
            Voice& s = voices[v];
            const double velocity = voiceVelocity(v);
)dsp" + setup + R"dsp(            const double pan = clamp(voicePan(v), 0.0, 1.0);
            const double left = gain * sqrt(2.0 * (1.0 - pan));
            const double right = gain * sqrt(2.0 * pan);
            for (int i = 0; i < io.frames; ++i) {
                const double t = s.age / rate;
                const double remaining = s.gate < 0.0 ? 1.0 : )dsp" +
               release + R"dsp( - t;
                if (remaining <= 0.0) {
                    voiceFinished(v);
                    break;
                }
)dsp" + body +
               "                const double y = " + root + suffix +
               (stereo ? "                const double z = n" + to_string(output.b) + suffix : "") +
               "                if (!isFinite(y)" + (stereo ? " || !isFinite(z)" : "") + R"dsp() {
                    voiceFinished(v);
                    break;
                }
                io[0][i] += clamp(y * left, -4.0, 4.0);
                if (io.channels > 1) io[1][i] += clamp()dsp" +
               right + R"dsp( * right, -4.0, 4.0);
                s.age += 1.0;
            }
        }
    }
};
)dsp";
    }
};

Result<int> selectVoice(const Plan& plan, std::string_view& name) {
    if (plan.instruments.empty())
        return Error("music.instrument", "this score has no named instrument", "/source",
                     "name a voice with instrument('Bell', sine(pitch)*decay(.2))");
    if (name.empty() && plan.instruments.size() == 1) name = plan.instruments.begin()->first;
    auto it = plan.instruments.find(string(name));
    if (it == plan.instruments.end())
        return Error("music.instrument",
                     name.empty() ? "choose one of the instruments" : "no such instrument",
                     "/instrument", "give an instrument name from music.check");
    return it->second;
}

std::shared_ptr<Plan> singleNote(const Plan& plan, const Voice& voice, const Keyboard& keyboard,
                                 int key, double velocity, std::int64_t gate, std::int64_t frames) {
    auto p = std::make_shared<Plan>();
    p->score.sampleRate = plan.score.sampleRate;
    p->score.frames = frames;
    p->score.controls = plan.score.controls;
    p->wiring = plan.wiring;
    p->input = plan.input;
    p->maps = plan.maps;
    p->spectra = plan.spectra;
    p->components = plan.components;
    p->buffers = plan.buffers;
    p->seed = plan.seed;
    const double gain =
        keyboard.gain * (keyboard.dynamics == Keyboard::Dynamics::Articulation ? 1. : velocity);
    const double touch =
        keyboard.dynamics == Keyboard::Dynamics::Level ? keyboard.articulation : velocity;
    p->score.events.push_back({0, 1, key, gain, 0, touch, voice.nodes.back().line, {}, 0, frames});
    p->voices.push_back(voice);
    p->eventVoice = {0};
    p->unison = {0};
    p->noteOff = {gate};
    return p;
}
}  // namespace

Result<std::shared_ptr<detail::Plan>> detail::keyPlan(const Plan& plan, const KeyPress& press) {
    std::string_view name = press.instrument;
    auto id = selectVoice(plan, name);
    if (!id) return id.error();
    const auto& voice = plan.voices[*id];
    if (press.key < 0 || press.key > 127 || !voice.keys.test(press.key))
        return Error(
            "music.key", "this key is outside the instrument's map", "/key",
            "use a MIDI key from instrument_keys in music.check, or 0..127 for a full keyboard");
    if (!(press.velocity >= 0 && press.velocity <= 1))
        return Error("music.key", "strike velocity is outside 0..1", "/velocity",
                     "use 1 for a full strike");
    if (!(press.pressure >= 0 && press.pressure <= 1))
        return Error("music.key", "key pressure is outside 0..1", "/pressure",
                     "use 0 for no pressure or 1 for a firm press");
    if (press.pressure > 0 && !plan.score.keyboards.at(string(name)).pressure)
        return Error("music.key", "this instrument does not read finger pressure", "/pressure",
                     "omit pressure, or use the pressure signal in the voice");
    if (!(press.hold >= .01 && press.hold <= 8))
        return Error("music.key", "key hold is outside .01..8 seconds", "/hold",
                     "give the time before release, in seconds");
    const double rate = plan.score.sampleRate;
    const auto gate = time::samplesAt(press.hold, rate);
    const auto frames = std::max(time::samplesAt(voice.sustainFor(press.key, plan.maps), rate),
                                 gate + time::samplesAt(std::max(.002, voice.release), rate));
    if (frames > kMaxFrames || static_cast<std::uint64_t>(frames) * voice.work > kWorkLimit)
        return Error("music.limit", "key plus release exceeds the preview budget", "/hold",
                     "shorten the hold or envelope, or simplify this voice");
    auto note = singleNote(plan, voice, plan.score.keyboards.at(string(name)), press.key,
                           press.velocity, gate, frames);
    auto& event = note->score.events.front();
    event.instrument = name;
    event.pressure = press.pressure;
    if (!press.word.empty()) {
        event.word = press.word;
        if (auto ok = detail::applyWord(plan.score, event, "/word"); !ok) return ok.error();
    }
    return note;
}

Result<audio::AudioData> renderKey(const Program& program, const KeyPress& press,
                                   const std::function<bool()>& cancelled) {
    auto plan = detail::keyPlan(*program.plan_, press);
    if (!plan) return plan.error();
    return render(Program{std::move(*plan)}, cancelled);
}

Result<int> detail::liveVoice(const Plan& plan, std::string_view& name) {
    auto id = selectVoice(plan, name);
    if (!id) return id.error();
    const auto& voice = plan.voices[*id];
    if (voice.work > kLiveNodeLimit)
        return Error("music.instrument", "the voice is too complex for a live instrument",
                     "/source",
                     "simplify to 192 weighted nodes. Use fewer harmonics or formant bands");
    const auto invalid = [] {
        return Error("music.label", "a DSP display name must fit on one line in 63 bytes",
                     "/source",
                     "shorten the instrument and knob names and remove control characters");
    };
    if (std::any_of(voice.nodes.begin(), voice.nodes.end(),
                    [](const Node& n) { return n.op == Op::Play; }))
        return Error("music.buffer",
                     "a voice that plays a computed buffer cannot become a live instrument yet",
                     "/source",
                     "render the score offline, or rebuild the sound from signals and sample()");
    if (!displayable(name)) return invalid();
    for (const auto& n : voice.nodes)
        if (n.op == Op::Knob && !displayable(plan.score.controls[static_cast<int>(n.x)].name))
            return invalid();
    return id;
}

namespace {
constexpr std::string_view kInclude = "#include <supple/script.h>\n\n";
constexpr std::string_view kGenerationOne = "// Generated from a named music voice.";
constexpr std::string_view kGeneratorLine = "// Music voice generator ";

// Generator 1 predates the version line and must stay byte-identical, so its
// scripts are recognised by their fixed header. Later versions name
// themselves on the line after the include.
string versionLine(int generator) {
    return generator == 1 ? string() : string(kGeneratorLine) + to_string(generator) + "\n";
}

// Stable names. Never reuse the enumerator order, which may change.
std::string_view opName(Op op) {
    switch (op) {
        case Op::Number:
            return "number";
        case Op::Stereo:
            return "stereo";
        case Op::Balance:
            return "balance";
        case Op::Time:
            return "time";
        case Op::Pitch:
            return "pitch";
        case Op::Velocity:
            return "velocity";
        case Op::Offset:
            return "offset";
        case Op::ByKey:
            return "by_key";
        case Op::OneShot:
            return "oneshot";
        case Op::Knob:
            return "knob";
        case Op::Sample:
            return "sample";
        case Op::Add:
            return "add";
        case Op::Sub:
            return "sub";
        case Op::Mul:
            return "mul";
        case Op::Div:
            return "div";
        case Op::Pow:
            return "pow";
        case Op::Neg:
            return "neg";
        case Op::Abs:
            return "abs";
        case Op::Sin:
            return "sin";
        case Op::Cos:
            return "cos";
        case Op::Exp:
            return "exp";
        case Op::Tanh:
            return "tanh";
        case Op::Min:
            return "min";
        case Op::Max:
            return "max";
        case Op::Sine:
            return "sine";
        case Op::Saw:
            return "saw";
        case Op::Triangle:
            return "triangle";
        case Op::Square:
            return "square";
        case Op::Noise:
            return "noise";
        case Op::Drift:
            return "drift";
        case Op::Attack:
            return "attack";
        case Op::Decay:
            return "decay";
        case Op::Adsr:
            return "adsr";
        case Op::Lowpass:
            return "lowpass";
        case Op::Highpass:
            return "highpass";
        case Op::Bandpass:
            return "bandpass";
        case Op::ResonantLowpass:
            return "resonant_lowpass";
        case Op::ResonantHighpass:
            return "resonant_highpass";
        case Op::Resonate:
            return "resonate";
        case Op::Formant:
            return "formant";
        case Op::Travel:
            return "travel";
        case Op::Wrap:
            return "wrap";
        case Op::Harmonics:
            return "harmonics";
        case Op::Component:
            return "component";
        case Op::Pressure:
            return "pressure";
        case Op::Play:
            return "play";
    }
    return "unknown";
}

// Canonical serialization of what a voice is, independent of how any
// generator spells it in DSP. Each line is one fact. Nodes keep their
// evaluation order, which also decides the noise streams. Table indices are
// replaced by their contents. Source lines, derived costs and spelling flags
// such as an implicit bandpass Q are left out. Numbers keep their exact
// shortest round-trip spelling.
string canonicalVoice(const Plan& plan, const Voice& voice, const Instrument& out) {
    string text = string(kVoiceFingerprint) + "\nname " + literal(out.name) + "\n";
    const auto& k = out.keyboard;
    text += "keyboard " + real(k.gain) + " " + real(k.articulation) + " " + to_string(k.voices) +
            " " + string(k.response()) + (k.pressure ? " pressure" : "") + "\n";
    text += "keys " + voice.keys.to_string() + "\n";
    bool random = false;
    for (std::size_t i = 0; i < voice.nodes.size(); ++i) {
        const auto& n = voice.nodes[i];
        text += to_string(i) + " " + string(opName(n.op));
        for (int input : n.inputs()) text += " " + to_string(input);
        const auto index = [&] { return static_cast<std::size_t>(n.x); };
        switch (n.op) {
            case Op::Knob: {
                const auto& c = plan.score.controls[index()];
                text += " " + literal(c.name) + " " + real(c.minimum) + " " + real(c.maximum) +
                        " " + real(c.value);
                break;
            }
            case Op::ByKey:
                for (double v : plan.maps[index()].values) text += " " + real(v);
                break;
            case Op::Harmonics: {
                const auto& h = plan.spectra[index()];
                text += " " + to_string(h.count);
                for (int j = 0; j < 2 * h.count; ++j) text += " " + real(h.weights[j]);
                break;
            }
            case Op::Component: {
                const auto& c = plan.components[index()].canonical;
                text += " " + to_string(c.size()) + ":" + c;
                break;
            }
            default:
                random = random || n.op == Op::Noise || n.op == Op::Drift;
                text += " " + real(n.x) + " " + real(n.y) + " " + real(n.z) + " " + real(n.w);
        }
        text += "\n";
    }
    if (random) text += "seed " + to_string(plan.seed) + "\n";
    if (const auto words = wordTable(plan.score, out.name); !words.empty())
        text += "words " + to_string(words.size()) + ":" + words + "\n";
    return text;
}

Result<Instrument> generate(const Plan& plan, const Voice& voice, std::string_view name,
                            int generator) {
    Instrument out;
    out.name = name;
    out.generator = generator;
    out.keyboard = plan.score.keyboards.at(out.name);
    // A voice that delays a signal gets one pool of delay memory, laid out
    // per component use in node order. Refuse a layout the pool cannot hold
    // before writing any text: there is no dry fallback. A layout the first
    // release admitted keeps its classic pool for 64 voices, byte for byte;
    // a larger one gets a slot per voice the instrument plays at once, and
    // the instrument then plays no more voices than that.
    const auto layout = delayLayout(plan, voice);
    string pool;
    int slots = kDelayVoices;
    if (!layout.empty()) {
        if (auto ok = checkDelayLayout(layout); !ok) return Error(ok.error()).at("/source");
        const bool classic = delayLayoutClassic(layout);
        if (!classic) slots = std::clamp(out.keyboard.voices, 1, kDelayVoices);
        auto text = classic ? delayPoolSource(layout) : delayLargePoolSource(layout, slots);
        if (!text) return Error(text.error()).at("/source");
        pool = std::move(*text);
    }
    if (const auto keys = plan.score.instrumentKeys.find(out.name);
        keys != plan.score.instrumentKeys.end())
        out.mappedKeys = keys->second;
    out.fingerprint = string(kVoiceFingerprint) + ":" + sha256Hex(canonicalVoice(plan, voice, out));
    // Every byte below belongs to `generator`. A change to any of them is a
    // new generator version: branch on `generator` and keep older output
    // exactly, as long as that version is supported (ADR-0153).
    Writer writer;
    for (size_t i = 0; i < voice.nodes.size(); ++i) {
        const auto& n = voice.nodes[i];
        const auto expr = writer.expression(plan, n, to_string(i), out);
        if (n.op != Op::Stereo) writer.emit("const double n" + to_string(i) + " = " + expr + ";");
    }
    if (writer.failure) return *writer.failure;
    if (writer.delayLanes != layout.size())
        return Error("music.delay", "the voice's delay lanes do not match its delay layout",
                     "/source", "report this voice; it cannot become a live instrument");
    // The score and unused controls do not affect a voice's identity. All
    // live defaults and the generated implementation do.
    const auto front = string(kInclude) + versionLine(generator) + string(kGenerationOne) +
                       R"dsp( Mix effects and the phrase stay in the score.
struct MusicVoice : Instrument {
    static constexpr Info info = {.name = )dsp" +
                       literal(name) + ", .id = \"";
    auto back =
        "\", .voices = " + to_string(slots) + "};\n\n" + writer.script(voice, out, pool, slots);
    // One ID owns one editable voice.lua. Keep different vocabularies
    // distinct, without sending a single word of Lua into the DSP.
    if (const auto words = wordTable(plan.score, name); !words.empty())
        back += "\n// Performance words " + sha256Hex(words) + "\n";
    // Components write with generated names, so texts that differ only in
    // names write the same script. Keep their IDs apart the same way.
    std::string components;
    for (const auto& n : voice.nodes)
        if (n.op == Op::Component) {
            const auto& text = plan.components[static_cast<std::size_t>(n.x)].canonical;
            components += to_string(text.size()) + ":" + text;
        }
    if (!components.empty()) back += "\n// Components " + sha256Hex(components) + "\n";
    if (writer.noise) out.randomSeed = static_cast<int>(plan.seed);
    out.usesVelocity = writer.velocity;
    const auto digest = sha256Hex(front + back).substr(0, 32);
    out.id = string(product::kVendorId) + ".music." + digest;
    out.script = "music_" + digest;
    out.source = front + out.id + back;
    return out;
}

}  // namespace

Result<int> scriptGenerator(std::string_view installed) {
    const auto unknown = [] {
        return Error("music.generator", "this is not a script written by the music generator",
                     "/instrument", "reinstall the instrument from its music voice");
    };
    if (!installed.starts_with(kInclude)) return unknown();
    auto rest = installed.substr(kInclude.size());
    if (rest.starts_with(kGenerationOne)) return 1;
    if (!rest.starts_with(kGeneratorLine)) return unknown();
    rest.remove_prefix(kGeneratorLine.size());
    int version = 0;
    const auto [end, ec] = std::from_chars(rest.data(), rest.data() + rest.size(), version);
    // Exactly the canonical spelling. Version 1 never writes this line.
    if (ec != std::errc{} || end == rest.data() + rest.size() || *end != '\n' || version < 2 ||
        rest.front() == '0')
        return unknown();
    if (version > kVoiceGenerator)
        return Error("music.generator", "a newer version wrote this instrument", "/instrument",
                     "open it with the version that installed it, or reinstall the voice here");
    if (version < kOldestVoiceGenerator)
        return Error("music.generator", "this instrument's generator is no longer supported",
                     "/instrument", "reinstall the instrument from its music voice");
    return version;
}

Result<Instrument> matchInstrument(const Program& program, std::string_view name,
                                   std::string_view installed) {
    const auto& plan = detail::Inspector::plan(program);
    auto id = liveVoice(plan, name);
    if (!id) return id.error();
    auto generator = scriptGenerator(installed);
    if (!generator) return generator.error();
    auto result = generate(plan, plan.voices[*id], name, *generator);
    if (!result) return result.error();
    if (result->source != installed)
        return Error("music.instrument", "this voice does not match the installed script",
                     "/instrument", "check the installed instrument and its source");
    return result;
}

Result<Instrument> regenerateInstrument(const Program& program, std::string_view name,
                                        std::string_view installed) {
    const auto& plan = detail::Inspector::plan(program);
    auto id = liveVoice(plan, name);
    if (!id) return id.error();
    auto generator = scriptGenerator(installed);
    if (!generator) return generator.error();
    // The probe renders the graph offline, the same for every generator.
    auto current = instrument(program, name);
    if (!current || *generator == kVoiceGenerator) return current;
    return generate(plan, plan.voices[*id], name, *generator);
}

Result<Instrument> instrument(const Program& program, std::string_view name) {
    const auto& plan = *program.plan_;
    auto id = liveVoice(plan, name);
    if (!id) return id.error();
    const auto& voice = plan.voices[*id];
    // A script can type-check and still fail at the onset of every key
    // (for example division by t). Exercise this graph before installation.
    auto probe =
        singleNote(plan, voice, plan.score.keyboards.at(std::string(name)), 69, .8, 768, 1024);
    const bool mapped = std::any_of(voice.nodes.begin(), voice.nodes.end(),
                                    [](const Node& n) { return n.op == Op::ByKey; });
    for (int key = 0; key < 128; ++key) {
        if (!voice.keys.test(key) || (!mapped && key != 69)) continue;
        probe->score.events.front().pitch = key;
        if (auto sound = render(Program{probe}); !sound) {
            auto error = sound.error();
            if (mapped) error.message += " on MIDI key " + to_string(key);
            return error;
        }
    }
    return generate(plan, voice, name, kVoiceGenerator);
}

}  // namespace supple::music
