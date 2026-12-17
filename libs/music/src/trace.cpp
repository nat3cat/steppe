// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Measurement and reversible listening on a single performance (ADR-0124).
#include "observer.h"

#include <supple/base/sha256.h>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace supple::music {
namespace {
using namespace detail;

std::string_view operation(Op op) {
    switch (op) {
        case Op::Number:
            return "number";
        case Op::Stereo:
            return "stereo";
        case Op::Balance:
            return "pan";
        case Op::Time:
            return "t";
        case Op::Travel:
            return "travel";
        case Op::Pitch:
            return "pitch";
        case Op::Velocity:
            return "velocity";
        case Op::Pressure:
            return "pressure";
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
        case Op::Wrap:
            return "wrap";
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
        case Op::ResonantLowpass:
            return "lowpass";
        case Op::Highpass:
        case Op::ResonantHighpass:
            return "highpass";
        case Op::Bandpass:
            return "bandpass";
        case Op::Resonate:
            return "resonate";
        case Op::Formant:
            return "formant";
        case Op::Harmonics:
            return "harmonics";
        case Op::Component:
            return "component";
        case Op::Play:
            return "buffer";
    }
    return {};
}
bool oscillator(Op op) {
    return op == Op::Formant || op == Op::Harmonics || op == Op::Sine || op == Op::Saw ||
           op == Op::Square || op == Op::Triangle;
}
// Measuring and tapping must agree about which input carries a pitch.
int frequencyInput(const Node& node) {
    // A band or harmonic series can contain only the upper harmonics of a sub-audio
    // fundamental. Judge the sound in its band by the measured energy.
    if (node.op == Op::Formant || node.op == Op::Harmonics) return -1;
    if (node.op == Op::Resonate) return node.b;
    return oscillator(node.op) ? node.a : -1;
}
// A component can make its own sound, like an oscillator, or shape what
// it is given. Every input can carry sound.
bool generator(Op op) {
    return oscillator(op) || op == Op::Component || op == Op::Resonate || op == Op::Noise ||
           op == Op::Sample || op == Op::Play || op == Op::Sin || op == Op::Cos;
}
bool filter(Op op) {
    return op == Op::Lowpass || op == Op::Highpass || op == Op::Bandpass ||
           op == Op::ResonantLowpass || op == Op::ResonantHighpass;
}
bool sum(Op op) { return op == Op::Add || op == Op::Sub; }

struct Port {
    const char* name;
    const char* unit;
    bool signal;
};
Port port(Op op, int slot) {
    if (op == Op::Formant) {
        if (slot == 1) return {"centre", "Hz", false};
        if (slot == 2) return {"width", "Hz", false};
    }
    if (oscillator(op) || op == Op::Drift) return {"frequency", "Hz", false};
    if (op == Op::Sin || op == Op::Cos) return {"phase", "rad", false};
    if (op == Op::Sample || op == Op::Play) return {"position", "s", false};
    if (op == Op::Travel) return {"rate", "", false};
    if (op == Op::Attack || op == Op::Decay || op == Op::OneShot) return {"time", "s", false};
    if (op == Op::Resonate) {
        if (slot == 0) return {"excitation", "", true};
        if (slot == 1) return {"frequency", "Hz", false};
        if (slot == 2) return {"ring", "s", false};
        return {"strike", "", false};
    }
    if (filter(op)) {
        if (slot == 1) return {"cutoff", "Hz", false};
        if (slot == 2) return {"Q", "", false};
    }
    if (op == Op::Balance && slot == 1) return {"pan", "", false};
    if (op == Op::Stereo) return {slot ? "right" : "left", "", true};
    if (op == Op::Div && slot == 1) return {"divisor", "", false};
    if (op == Op::Pow && slot == 1) return {"exponent", "", false};
    return {slot ? "other" : "input", "", true};
}

struct StageNodes {
    int first, second;  // first alone for mono
    int operation;      // slot to bypass or to mute an input on
};

// Use the full voice in construction order. In particular, never promote
// the tapped subexpression to a voice of its own: that renumbers its noise.
// For stereo operations fold the two channels back into one visible stage.
struct Path {
    const Plan& plan;
    std::size_t index;
    std::int64_t frames;
    Observation view;
    std::vector<StageNodes> members;
    std::vector<TraceStage> stages;
    std::vector<int> owner, origins;
    std::vector<bool> carrier, audible, silent;

    Path(const Plan& p, std::size_t i) : plan(p), index(i) {
        const auto& e = plan.score.events[i];
        frames = e.end - e.start;
        const auto& wiring = *plan.wiring;
        const auto root = plan.voices[plan.eventVoice[i]].original;
        std::map<int, int> selected;
        std::vector<int> stack{root};
        while (!stack.empty()) {
            const int id = stack.back();
            stack.pop_back();
            if (!selected.emplace(id, -1).second) continue;
            const auto& n = wiring.nodes[id];
            for (int child : n.inputs())
                if (child >= 0) stack.push_back(child);
        }
        auto& nodes = view.nodes;
        nodes.reserve(selected.size());
        origins.reserve(selected.size());
        int count = 0;
        for (auto& [_, at] : selected) at = count++;
        std::string signature = wiring.sourceHash;
        for (auto [id, at] : selected) {
            origins.push_back(id);
            auto n = wiring.nodes[id];
            for (int* child : {&n.a, &n.b, &n.c, &n.d, &n.partner})
                *child = selected.contains(*child) ? selected.at(*child) : -1;
            nodes.push_back(n);
            signature += operation(n.op);
            signature += std::to_string(id);  // distinct sites in a loop can share a line
            for (int field : {n.line, n.a, n.b, n.c, n.partner})
                signature += "," + std::to_string(field);
            if (n.d >= 0) signature += ",d" + std::to_string(n.d);
        }
        const auto prefix = sha256Hex(signature).substr(0, 20) + ":";
        classify();
        owner.assign(count, -1);
        for (int iNode = 0; iNode < count; ++iNode) {
            const auto& n = nodes[iNode];
            if (owner[iNode] >= 0) continue;
            if (n.op == Op::Stereo && owner[n.a] == owner[n.b] && n.a < n.b &&
                nodes[n.a].partner == n.b) {
                owner[iNode] = owner[n.a];
                continue;
            }
            const int id = static_cast<int>(members.size());
            owner[iNode] = id;
            if (n.partner >= 0) owner[n.partner] = id;
            members.push_back(n.op == Op::Stereo ? StageNodes{n.a, n.b, iNode}
                                                 : StageNodes{iNode, n.partner, iNode});
            auto& stage = stages.emplace_back();
            stage.id = prefix + std::to_string(id + 1);
            stage.op = operation(n.op);
            stage.alternatives = alternatives(n);
            if (n.op == Op::Harmonics) {
                const auto& h = plan.spectra[static_cast<std::size_t>(n.x)];
                stage.harmonics.reserve(h.count);
                for (int j = 0; j < h.count; ++j)
                    stage.harmonics.push_back({h.weights[2 * j], h.weights[2 * j + 1]});
            }
            stage.label =
                n.op == Op::Knob ? p.score.controls[static_cast<int>(n.x)].name : stage.op;
            if (n.op == Op::Component) {
                const auto& c = plan.components[static_cast<std::size_t>(n.x)];
                stage.label = c.name;
                stage.component = TraceComponent{c.name,
                                                 c.inputs,
                                                 static_cast<int>(c.fields.size()),
                                                 static_cast<int>(c.instructionCount()),
                                                 1 + static_cast<int>(n.y),
                                                 c.canonical};
            }
            if (n.op == Op::Pitch) stage.unit = "Hz";
            if (n.op == Op::Time || n.op == Op::Offset) stage.unit = "s";
            stage.line = n.line;
            stage.stereo = members.back().second >= 0;
            const auto& pair = members.back();
            // A deliberate silent side is common on a split stereo patch.
            // Never send a control down that side just because the other is audio.
            stage.sound = audible[pair.first];
            if (stage.stereo)
                stage.sound = (audible[pair.first] || silent[pair.first]) &&
                              (audible[pair.second] || silent[pair.second]) &&
                              (audible[pair.first] || audible[pair.second]);
            stage.bypass = stage.sound && (filter(n.op) || n.op == Op::Tanh);
            // A struck mode can ring with no audio input. Only offer to
            // substitute the excitation if it really carries sound.
            if (stage.sound && n.op == Op::Resonate) {
                const int left = n.a, right = n.partner < 0 ? left : nodes[n.partner].a;
                stage.bypass = (audible[left] || silent[left]) &&
                               (audible[right] || silent[right]) &&
                               (audible[left] || audible[right]);
            }
        }
        stages[owner.back()].output = true;
        for (std::size_t j = 0; j < members.size(); ++j) inputs(j);
    }

    void classify() {
        const auto& nodes = view.nodes;
        carrier.assign(nodes.size(), false);
        audible.assign(nodes.size(), false);
        silent.assign(nodes.size(), false);
        // A tap needs both a sound source below it and a sound path to the
        // output. A sine used solely as vibrato fails the second condition.
        for (std::size_t i = 0; i < nodes.size(); ++i) {
            const auto& n = nodes[i];
            carrier[i] = generator(n.op);
            silent[i] = (n.op == Op::Number && n.x == 0) ||
                        ((filter(n.op) || n.op == Op::Balance || n.op == Op::Tanh ||
                          n.op == Op::Abs || n.op == Op::Wrap || n.op == Op::Neg) &&
                         silent[n.a]) ||
                        (n.op == Op::Mul && (silent[n.a] || silent[n.b])) ||
                        (sum(n.op) && silent[n.a] && silent[n.b]);
            int slot = 0;
            for (int child : n.inputs()) {
                if (child >= 0 && port(n.op, slot).signal && carrier[child]) carrier[i] = true;
                ++slot;
            }
        }
        audible.back() = carrier.back();
        for (std::size_t i = nodes.size(); i-- > 0;) {
            if (!audible[i]) continue;
            const auto& n = nodes[i];
            int slot = 0;
            for (int child : n.inputs()) {
                if (child >= 0 && port(n.op, slot).signal && carrier[child]) audible[child] = true;
                ++slot;
            }
        }
    }

    template <class Peak>
    std::vector<bool> moving(Peak peak) const {
        std::vector<bool> result(view.nodes.size());
        for (std::size_t i = 0; i < view.nodes.size(); ++i) {
            const auto& n = view.nodes[i];
            if (!audible[i]) continue;
            // A slow square or saw has sharp edges. First differences
            // alone mistake those clicks for a tone.
            const int frequency = frequencyInput(n);
            result[i] = generator(n.op) && (frequency < 0 || peak(frequency) >= 20.);
            int slot = 0;
            for (int child : n.inputs()) {
                if (child >= 0 && port(n.op, slot).signal && result[child]) result[i] = true;
                ++slot;
            }
        }
        return result;
    }
    TraceSource reference(int node) const {
        const auto stage = static_cast<std::size_t>(owner[node]);
        TraceSource result{stage, {}};
        const auto& pair = members[stage];
        if (pair.second >= 0) {
            if (node == pair.first) result.channel = TraceSource::Channel::Left;
            if (node == pair.second) result.channel = TraceSource::Channel::Right;
        }
        return result;
    }
    void inputs(std::size_t i) {
        auto& stage = stages[i];
        const auto& n = view.nodes[members[i].operation];
        stage.compact = stage.output || stage.bypass ||
                        (stage.sound && (generator(n.op) || sum(n.op) || n.op == Op::Balance)) ||
                        n.op == Op::Adsr || n.op == Op::Decay || n.op == Op::Attack ||
                        n.op == Op::OneShot || n.op == Op::Knob || n.op == Op::Pitch ||
                        n.op == Op::Velocity || n.op == Op::Pressure || n.op == Op::Offset;
        int slot = 0;
        for (int child : n.inputs()) {
            if (child < 0) {
                ++slot;
                continue;
            }
            const auto p = port(n.op, slot);
            auto& previous = stages[owner[child]];
            ++previous.uses;
            auto& input = stage.inputs.emplace_back();
            input.name = n.op == Op::Component ? plan.components[static_cast<std::size_t>(n.x)]
                                                     .inputs[static_cast<std::size_t>(slot)]
                                               : p.name;
            input.unit = p.unit;
            input.id = previous.id;
            input.source = reference(child);
            if (n.partner >= 0) {
                const auto& right = view.nodes[n.partner];
                const auto other = right.inputs()[slot];
                if (other != child) {
                    auto& otherStage = stages[owner[other]];
                    input.rightId = otherStage.id;
                    input.rightSource = reference(other);
                    if (owner[child] != owner[other]) ++otherStage.uses;
                }
            }
            // An operand can be left-only or right-only. Check the pair
            // before offering to remove it from both sides of this sum.
            const auto musical = [&](int side) {
                const int left = side == 0 ? n.a : n.b;
                if (n.partner < 0) return bool(audible[left]);
                const auto& second = view.nodes[n.partner];
                const int right = side == 0 ? second.a : second.b;
                return (audible[left] || silent[left]) && (audible[right] || silent[right]) &&
                       (audible[left] || audible[right]);
            };
            if (stage.sound && sum(n.op) && musical(0) && musical(1)) {
                if (n.partner >= 0) {
                    const auto& other = view.nodes[n.partner];
                    stages[owner[slot == 0 ? other.a : other.b]].compact = true;
                }
                input.mute = stage.id + (slot == 0 ? ".a" : ".b");
                previous.compact = true;
            }
            ++slot;
        }
    }
};

struct Selection {
    const Plan* plan;
    std::size_t event;
    std::shared_ptr<Plan> key;
};

Result<Selection> select(const Program& program, const Strike& strike) {
    const auto& plan = Inspector::plan(program);
    if (const auto* press = std::get_if<KeyPress>(&strike)) {
        auto p = keyPlan(plan, *press);
        if (!p) return p.error();
        return Selection{p->get(), 0, std::move(*p)};
    }
    const auto i = std::get<std::size_t>(strike);
    if (plan.score.midi || !plan.score.curve.empty())
        return Error("music.trace", "this performance has no audio voice", "/event",
                     "choose a synthesized or sampled instrument");
    if (i >= plan.score.events.size())
        return Error("music.event", "event outside the score", "/event",
                     "choose an event from music.check with outline true");
    return Selection{&plan, i, {}};
}
Status checkWork(const Path& path) {
    if (path.frames < 1 || path.frames > 12000000 ||
        static_cast<std::uint64_t>(path.frames) * workPerFrame(path.view.nodes) > kWorkLimit)
        return Error("music.limit",
                     "strike exceeds the trace budget before repeated operations are shared",
                     "/source", "try a shorter key hold or simplify the instrument");
    return {};
}

// Keep the public values finite even when a large intermediate is cancelled
// by a later operation. Scale only in the unusual case of very large inputs.
struct Meter {
    double scale = 1, sum = 0, energy = 0, difference = 0, last = 0, value = 0, peak = 0;
    double tail = 0, onset = 0;
    std::int64_t count = 0;
    std::vector<TraceBin> bins;

    void collect(std::int64_t first, std::span<const double> block, std::int64_t length,
                 std::int64_t cursor, TraceWindow window = {}) {
        if (first == 0 && !block.empty()) onset = block.front();
        count += static_cast<std::int64_t>(block.size());
        std::int64_t i = first;
        for (const auto sample : block) {
            const auto magnitude = std::abs(sample);
            peak = std::max(peak, magnitude);
            if (magnitude > scale * 1e100) {
                const double factor = scale / magnitude;
                scale = magnitude;
                sum *= factor;
                tail *= factor;
                energy *= factor * factor;
                difference *= factor * factor;
                last *= factor;
            }
            const double x = sample / scale;
            sum += x;
            if (i >= length * 3 / 4) tail += x;
            energy += x * x;
            const auto delta = x - last;
            if (i) difference += delta * delta;
            last = x;
            if (i == cursor) value = sample;
            if (!bins.empty() && i >= window.first && i < window.first + window.frames) {
                const auto bin = static_cast<std::size_t>(
                    (i - window.first) * static_cast<std::int64_t>(bins.size()) / window.frames);
                auto& b = bins[bin];
                // Frequencies, knob values and intermediate audio need not fit in ±1.
                if (b.low > b.high) {
                    b = {sample, sample, sample};
                } else {
                    b.low = std::min(b.low, sample);
                    b.high = std::max(b.high, sample);
                }
            }
            ++i;
        }
    }
    double mean(double frames) const { return std::clamp(sum / frames, -1e100, 1e100) * scale; }
    double rms(double frames) const { return std::sqrt(energy / frames) * scale; }
    bool hasOffset() const {
        const double n = static_cast<double>(count);
        const auto average = mean(n);
        // Do not replace the quiet tail of a one-sided transient with a
        // constant pedestal, or soften the attack of a short drum sample.
        const auto end = tail / static_cast<double>(count - count * 3 / 4) * scale;
        return std::abs(average) > .12 * rms(n) && std::abs(end) > .35 * std::abs(average) &&
               (end > 0) == (average > 0);
    }
    bool listen(double rate) const {
        // At low frequencies the ratio of first-difference RMS to signal
        // RMS approaches 2*pi*f/rate. Reject flat and sub-audio movement.
        const auto threshold = 2 * std::numbers::pi * 20 / rate;
        if (count < 2 || peak <= 1e-9 || peak > 1e6) return false;
        const auto ac = std::max(0., energy - sum * sum / static_cast<double>(count));
        return difference > threshold * threshold * ac;
    }
};

Error refusal() {
    return Error("music.trace.control", "this stage is silent, too large or a control signal",
                 "/tap", "read its value in music.trace or choose a stage with listen enabled");
}
Error stale(const char* arg) {
    return Error("music.trace.stale", "the listening point is no longer in this voice", arg,
                 "trace this note again and choose a current address");
}

bool playable(const Meter& a, const Meter& b, double rate) {
    return std::max(a.peak, b.peak) <= 1e6 && (a.listen(rate) || b.listen(rate));
}

}  // namespace

Result<int> detail::stageOrigin(const Program& program, const Strike& strike,
                                std::string_view address) {
    auto selected = select(program, strike);
    if (!selected) return selected.error();
    const Path path(*selected->plan, selected->event);
    for (std::size_t i = 0; i < path.stages.size(); ++i)
        if (path.stages[i].id == address) return path.origins[path.members[i].operation];
    return stale("/swap/stage");
}

Result<Trace> trace(const Program& program, const Strike& strike, int bins, double seconds,
                    const std::function<bool()>& cancelled, double windowSeconds) {
    if (bins < 0 || bins > 128)
        return Error("music.trace", "invalid waveform resolution", "/bins", "use 0..128 bins");
    auto selected = select(program, strike);
    if (!selected) return selected.error();
    const auto& plan = *selected->plan;
    Path path(plan, selected->event);
    SUPPLE_TRY(checkWork(path));
    const auto& event = plan.score.events[path.index];
    const auto rate = plan.score.sampleRate;
    if (!(seconds >= 0 && seconds <= path.frames / rate))
        return Error("music.trace", "cursor outside the note", "/seconds",
                     "give seconds from the onset, within the strike and release");
    const auto cursor = std::min(
        path.frames - 1, static_cast<std::int64_t>(std::ceil(std::nextafter(seconds * rate, 0.))));
    if (!std::isfinite(windowSeconds) || windowSeconds < 0 || (windowSeconds && !bins))
        return Error("music.trace", "invalid waveform window", "/window_seconds",
                     "give a duration in seconds with 1..128 bins, or omit the window");
    TraceWindow window{0, path.frames};
    if (windowSeconds > 0 && windowSeconds < path.frames / rate) {
        const auto requested = std::ceil(std::nextafter(windowSeconds * rate, 0.));
        window.frames =
            std::clamp<std::int64_t>(static_cast<std::int64_t>(requested), 1, path.frames);
        window.first =
            std::clamp<std::int64_t>(cursor - window.frames / 2, 0, path.frames - window.frames);
    }
    std::vector<Meter> readings(path.view.nodes.size());
    const auto width = std::min<std::int64_t>(bins, window.frames);
    for (auto& m : readings) m.bins.resize(static_cast<std::size_t>(width), {1, -1, 0});
    path.view.collect = [&](int j, std::int64_t first, std::span<const double> block) {
        readings[j].collect(first, block, path.frames, cursor, window);
    };
    SUPPLE_TRY(observe(plan, path.index, path.view, nullptr, cancelled));
    const auto moving = path.moving([&](int input) { return readings[input].peak; });
    // Track the actual operands before stereo stages are folded into
    // display rows. A control on the right need never reach the left.
    std::vector<std::bitset<64>> knobs(path.view.nodes.size());
    for (std::size_t i = 0; i < knobs.size(); ++i) {
        const auto& n = path.view.nodes[i];
        if (n.op == Op::Knob) knobs[i].set(static_cast<std::size_t>(n.x));
        for (int child : n.inputs())
            if (child >= 0) knobs[i] |= knobs[child];
    }
    const auto length = static_cast<double>(path.frames);
    for (std::size_t i = 0; i < path.stages.size(); ++i) {
        auto& stage = path.stages[i];
        const auto& pair = path.members[i];
        const auto& a = readings[pair.first];
        const auto& b = stage.stereo ? readings[pair.second] : a;
        stage.peak = std::max(a.peak, b.peak);
        stage.rms =
            std::hypot(a.rms(length) / std::numbers::sqrt2, b.rms(length) / std::numbers::sqrt2);
        stage.mean = .5 * a.mean(length) + .5 * b.mean(length);
        stage.value = a.value;
        if (stage.stereo) stage.right = b.value;
        stage.listen = stage.sound &&
                       (moving[pair.first] || (pair.second >= 0 && moving[pair.second])) &&
                       playable(a, b, rate);
        stage.bins = a.bins;
        for (std::size_t k = 0; k < stage.bins.size(); ++k) {
            stage.bins[k].low = std::min(a.bins[k].low, b.bins[k].low);
            stage.bins[k].high = std::max(a.bins[k].high, b.bins[k].high);
        }
        const auto& n = path.view.nodes[pair.operation];
        if (n.op == Op::Knob) {
            if (const auto* turn =
                    path.plan.score.events[path.index].turn(static_cast<std::size_t>(n.x)))
                stage.turn = *turn;
        }
        // Path::inputs adds one row per wired operand, in slot order. Index
        // the rows and the operands separately: an operand can be unwired.
        const auto operands = n.inputs();
        std::size_t row = 0;
        for (std::size_t slot = 0; slot < operands.size(); ++slot) {
            const int child = operands[slot];
            if (child < 0) continue;
            auto& input = stage.inputs[row++];
            input.atStart = n.op == Op::Resonate && slot == 3;
            input.value = input.atStart ? readings[child].onset : readings[child].value;
            input.source.knobs = knobs[child];
            if (!input.rightId.empty()) {
                const auto& right = path.view.nodes[n.partner];
                const auto other = right.inputs()[slot];
                input.right = input.atStart ? readings[other].onset : readings[other].value;
                input.rightSource.knobs = knobs[other];
            }
        }
    }
    return Trace{event,
                 rate,
                 length / rate,
                 path.view.peak,
                 cursor / rate,
                 std::move(path.stages),
                 windowSeconds > 0 ? std::optional{window} : std::nullopt};
}

namespace {
using Change = Observation::Change;

Status remove(Path& path, std::string_view address) {
    for (std::size_t i = 0; i < path.stages.size(); ++i) {
        const auto& stage = path.stages[i];
        auto& view = path.view;
        if (stage.id == address) {
            if (!stage.bypass)
                return Error(
                    "music.trace", "this operation cannot be bypassed", "/without",
                    "choose a stage with bypass true, or a mute address on an input to a sum");
            view.change = Change::Bypass;
        }
        for (std::size_t slot = 0; slot < stage.inputs.size(); ++slot)
            if (!stage.inputs[slot].mute.empty() && stage.inputs[slot].mute == address)
                view.change = slot ? Change::MuteB : Change::MuteA;
        if (view.change != Change::None) {
            view.first = path.members[i].first;
            view.second = path.members[i].second;
            return {};
        }
    }
    return stale("/without");
}

Status tap(Path& path, std::string_view address, Comparison& out,
           const std::function<bool()>& cancelled) {
    const auto stage = std::find_if(path.stages.begin(), path.stages.end(),
                                    [&](const auto& s) { return s.id == address; });
    if (stage == path.stages.end()) return stale("/tap");
    if (!stage->sound) return refusal();
    const auto& pair = path.members[static_cast<std::size_t>(stage - path.stages.begin())];
    auto& channels = out.audio.channels;
    const auto rate = out.audio.sampleRate;
    Meter meters[2];
    std::vector<double> frequency(path.view.nodes.size(), -1.);
    for (const auto& n : path.view.nodes)
        if (const int input = frequencyInput(n); input >= 0) frequency[input] = 0;
    const auto& e = path.plan.score.events[path.index];
    const double gain = e.gain * path.plan.score.master;
    const double level[] = {gain * std::sqrt(1 - e.pan), gain * std::sqrt(1 + e.pan)};
    // Match renderEvent's order of operations up to the float conversion.
    const auto taper = [&](std::int64_t i) {
        return std::min(1., (path.frames - 1 - i) / (.002 * rate));
    };
    path.view.collect = [&](int j, std::int64_t start, std::span<const double> block) {
        if (frequency[j] >= 0)
            for (double x : block) frequency[j] = std::max(frequency[j], std::abs(x));
        for (int ch = 0; ch < 2; ++ch) {
            const auto node = ch == 1 && pair.second >= 0 ? pair.second : pair.first;
            if (node != j) continue;
            meters[ch].collect(start, block, path.frames, 0);
            if (meters[ch].peak > 1e6) continue;
            auto i = start;
            for (const auto x : block) {
                channels[ch][i] = static_cast<float>(x * taper(i) * level[ch]);
                ++i;
            }
        }
    };
    SUPPLE_TRY(observe(path.plan, path.index, path.view, nullptr, cancelled));
    const auto moving = path.moving([&](int node) { return frequency[node]; });
    if ((!moving[pair.first] && (pair.second < 0 || !moving[pair.second])) ||
        !playable(meters[0], meters[1], rate))
        return refusal();
    for (int ch = 0; ch < 2; ++ch) {
        const auto& m = meters[ch];
        if (!m.hasOffset()) continue;
        out.dcRemoved = true;
        const auto dc = m.mean(static_cast<double>(path.frames)) * level[ch];
        auto& samples = channels[ch];
        for (std::int64_t i = 0; i < path.frames; ++i) {
            if (i % 16384 == 0 && cancelled && cancelled())
                return Error("job.cancelled", "listening cancelled", {}, "retry when ready");
            const double fade = std::min(1., i / (.002 * rate));
            samples[i] = static_cast<float>((double(samples[i]) - dc * taper(i)) * fade);
        }
    }
    return {};
}
}  // namespace

Result<Comparison> compare(const Program& program, const Strike& strike, Listen mode,
                           std::string_view address, const std::function<bool()>& cancelled) {
    auto selected = select(program, strike);
    if (!selected) return selected.error();
    Path path(*selected->plan, selected->event);
    SUPPLE_TRY(checkWork(path));
    Comparison result;
    result.audio.sampleRate = path.plan.score.sampleRate;
    result.audio.channels.resize(2);
    for (auto& samples : result.audio.channels)
        samples.resize(static_cast<std::size_t>(path.frames));
    if (mode == Listen::Without) {
        SUPPLE_TRY(remove(path, address));
        SUPPLE_TRY(observe(path.plan, path.index, path.view, &result.audio, cancelled));
    } else {
        SUPPLE_TRY(tap(path, address, result, cancelled));
    }
    const double ceiling = mode == Listen::Without
                               ? .95
                               : std::clamp(double(static_cast<float>(path.view.peak)), .03125, .5);
    double peak = 0;
    for (const auto& channel : result.audio.channels)
        for (auto s : channel) peak = std::max(peak, std::abs(double(s)));
    if (peak > ceiling) {
        result.gain = ceiling / peak;
        for (auto& channel : result.audio.channels)
            for (auto& sample : channel) sample = static_cast<float>(double(sample) * result.gain);
    }
    return result;
}

}  // namespace supple::music
