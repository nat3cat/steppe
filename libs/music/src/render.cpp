// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "budget.h"
#include "buffer.h"
#include "compiler.h"
#include "observer.h"

#include <supple/base/thread.h>
#include <supple/dsp/kernels.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <exception>
#include <memory>
#include <mutex>
#include <numbers>
#include <thread>
#include <utility>

namespace supple::music {
namespace {
Error cancelledError() {
    return Error("job.cancelled", "music render cancelled", {}, "retry when ready");
}
using namespace detail;
constexpr int kBlock = 256;
constexpr double kTau = 2 * std::numbers::pi;
using Block = std::array<double, kBlock>;

// The per-sample code shared with the exported instrument, compiled here as
// C++ and written there as text (CMakeLists.txt, instrument.cpp).
namespace oscillator {
using std::abs;
using std::clamp;
using std::cos;
using std::exp;
using std::floor;
using std::max;
using std::min;
using std::sin;
template <typename T, std::size_t N>
using Array = std::array<T, N>;
constexpr double twoPi = kTau;
#include "edge.inc"
#include "envelope.inc"
#include "formant.inc"
#include "harmonics.inc"
#include "resonate.inc"

// The statement kernels, which the generator writes inline for each node.
struct Filtered {
    double k, band, low;
};
Filtered stateVariable(double& m, double& s, double input, double frequency, double q,
                       double rate) {
    using std::tan;
    constexpr double pi = std::numbers::pi;
#include "state_variable.inc"
    return {k, band, low};
}
double onePole(double& m, double input, double frequency, double rate) {
#include "one_pole.inc"
    return m;
}
template <typename Draw>
double drift(double& from, double& to, double& u, double speed, double rate, Draw bipolar) {
#include "drift.inc"
    return value;
}
}  // namespace oscillator

struct State {
    double memory = 0, second = 0, phase = 0;
    std::uint64_t noise = 0;
};

// Cubic interpolation at arbitrary source times, including backwards
// playback. Check before converting to an integer, even for huge signals.
template <typename Samples>
double cubic(const Samples& samples, double position) {
    if (!(position >= 0 && position < static_cast<double>(samples.size()))) return 0.;
    const auto i = static_cast<std::size_t>(position);
    const double t = position - static_cast<double>(i);
    const double a = i == 0 ? 0. : static_cast<double>(samples[i - 1]);
    const double b = static_cast<double>(samples[i]);
    const double c = i + 1 >= samples.size() ? 0. : static_cast<double>(samples[i + 1]);
    const double d = i + 2 >= samples.size() ? 0. : static_cast<double>(samples[i + 2]);
    return dsp::kernel::catmullRom(a, b, c, d, t);
}
double readMaterial(const audio::AudioData& in, double seconds, int channel) {
    const double position = seconds * in.sampleRate;
    if (!(position >= 0 && position < static_cast<double>(in.frames()))) return 0.;
    const auto read = [&](std::size_t ch) { return cubic(in.channels[ch], position); };
    if (in.channelCount() == 1 || channel == 1) return read(0);
    if (channel == 2) return read(1);
    return .5 * (read(0) + read(1));
}

// One note as the player sees it. A scored event reads these from the plan;
// buffer.render() supplies its own without adding anything to the score.
struct Take {
    const Event& event;
    const std::vector<Node>& nodes;
    std::uint32_t unison = 0;
    std::int64_t noteOff = 0;  // frame of note-off, in the item
};

struct Player {
    const Plan& plan;
    std::vector<State> states;
    std::vector<Block> values;
    // Each component use keeps its fields here, from State::memory onwards.
    std::vector<double> fields;
    // The note's delay memory (delay_pool.h), laid out by delayLayout(): a
    // component use's lanes start at State::second. Laid out again only
    // when the layout changes; every note starts it afresh by age.
    DelayNote delays;
    std::vector<double> delayStages;
    std::int64_t offset = 0, gate = 0;
    const double rate;

    explicit Player(const Plan& p) : plan(p), rate(p.score.sampleRate) {}

    // Each loop operates on a contiguous array. Memory depends on voice
    // complexity, never the product of score length and voice complexity.
    bool block(const Event& note, const Node& n, int index, int count) {
        auto& out = values[index];
        auto& state = states[index];
        const auto& a = values[std::max(0, n.a)];
        const auto& b = values[std::max(0, n.b)];
        const auto fill = [&](double value) { std::fill_n(out.begin(), count, value); };
        const auto map = [&](auto fn) {
            for (int i = 0; i < count; ++i) out[i] = fn(i);
        };
        const auto seconds = [&](int i) { return (offset + i) / rate; };
        switch (n.op) {
            case Op::Stereo:
                return true;  // its two operands are the voice outputs
            case Op::Balance:
                map([&](int i) { return a[i] * std::sqrt(1 + n.x * std::clamp(b[i], -1., 1.)); });
                break;
            case Op::Number:
                fill(n.x);
                break;
            case Op::Time:
                map(seconds);
                break;
            case Op::Travel:
                // Count before stepping, like an oscillator, but never wrap.
                // Summing in frames makes travel(1) exactly the same as t.
                map([&](int i) {
                    const double position = state.memory / rate;
                    state.memory += a[i];
                    return position;
                });
                break;
            case Op::Pitch:
                fill(440 * std::exp2((note.pitch + note.cents * .01 - 69) / 12.));
                break;
            case Op::Velocity:
                fill(note.velocity);
                break;
            case Op::Pressure:
                fill(note.pressure);
                break;
            case Op::Offset:
                fill(note.offset);
                break;
            case Op::ByKey:
                fill(plan.maps[static_cast<std::size_t>(n.x)].values[note.pitch]);
                break;
            case Op::OneShot: {
                const auto length = time::samplesAt(n.a >= 0 ? a[0] : n.x, rate);
                const auto end = note.end - note.start;
                // The output has its own short taper. Account for it here
                // so that a hit ends the same way on a short and a long key.
                map([&](int i) {
                    const auto frame = offset + i + 1;
                    const double fade = std::max(1., std::min(.002 * rate, double(end - frame)));
                    return std::clamp(double(length - frame) / fade, 0., 1.);
                });
                break;
            }
            case Op::Sample:
                map([&](int i) { return readMaterial(*plan.input, a[i], static_cast<int>(n.x)); });
                break;
            case Op::Play: {
                const auto& data = *plan.buffers[static_cast<std::size_t>(n.x)];
                map([&](int i) { return cubic(data.values, a[i] * data.rate); });
                break;
            }
            case Op::Knob: {
                const auto control = static_cast<std::size_t>(n.x);
                const auto* turn = note.turn(control);
                fill(turn ? turn->value : plan.score.controls[control].value);
                break;
            }
            case Op::Add:
                map([&](int i) { return a[i] + b[i]; });
                break;
            case Op::Sub:
                map([&](int i) { return a[i] - b[i]; });
                break;
            case Op::Mul:
                map([&](int i) { return a[i] * b[i]; });
                break;
            case Op::Div:
                map([&](int i) { return a[i] / b[i]; });
                break;
            case Op::Pow:
                map([&](int i) { return std::pow(a[i], b[i]); });
                break;
            case Op::Neg:
                map([&](int i) { return -a[i]; });
                break;
            case Op::Wrap:
                // A tiny negative input can round up to exactly 1. Keep
                // the read inside the loop, even when going backwards.
                map([&](int i) { return std::min(a[i] - std::floor(a[i]), 0.9999999999999999); });
                break;
            case Op::Abs:
                map([&](int i) { return std::abs(a[i]); });
                break;
            case Op::Sin:
                map([&](int i) { return std::sin(a[i]); });
                break;
            case Op::Cos:
                map([&](int i) { return std::cos(a[i]); });
                break;
            case Op::Exp:
                map([&](int i) { return std::exp(a[i]); });
                break;
            case Op::Tanh:
                map([&](int i) { return std::tanh(a[i]); });
                break;
            case Op::Min:
                map([&](int i) { return std::min(a[i], b[i]); });
                break;
            case Op::Max:
                map([&](int i) { return std::max(a[i], b[i]); });
                break;
            case Op::Formant: {
                const auto& width = values[n.c];
                map([&](int i) {
                    const double f = std::clamp(a[i], 10., .5 * rate);
                    const double p = state.memory;
                    const double next = p + f / rate;
                    state.memory = next - std::floor(next);
                    return oscillator::formant(p * kTau, f, b[i], width[i], rate);
                });
                break;
            }
            case Op::Harmonics: {
                const auto& spectrum = plan.spectra[static_cast<std::size_t>(n.x)];
                map([&](int i) {
                    const double p = state.memory;
                    const double dp = std::clamp(a[i] / rate, -.5, .5);
                    state.memory = (p + dp) - std::floor(p + dp);
                    return oscillator::harmonics(p * kTau, dp, spectrum.weights, spectrum.count);
                });
                break;
            }
            case Op::Component: {
                const auto& c = plan.components[static_cast<std::size_t>(n.x)];
                const auto own = std::span(fields).subspan(static_cast<std::size_t>(state.memory),
                                                           c.fields.size());
                const std::array<int, Node::kInputs> from = n.inputs();
                const auto inputs = c.inputs.size();
                std::array<double, Node::kInputs> in{};
                Component::DelayLanes lanes;
                lanes.context = &delays;
                lanes.read = [](void* storage, std::size_t lane, double samples) noexcept {
                    return static_cast<DelayNote*>(storage)->read(static_cast<int>(lane), samples);
                };
                lanes.push = [](void* storage, std::size_t lane, double x) noexcept {
                    static_cast<DelayNote*>(storage)->push(static_cast<int>(lane), x);
                };
                lanes.base = static_cast<std::size_t>(state.second);
                const auto* use = c.delays.empty() ? nullptr : &lanes;
                map([&](int i) {
                    for (std::size_t k = 0; k < inputs; ++k) in[k] = values[from[k]][i];
                    return c.step(own, std::span(in.data(), inputs), rate, use);
                });
                break;
            }
            case Op::Sine:
            case Op::Triangle:
            case Op::Square:
            case Op::Saw:
                map([&](int i) {
                    const double p = state.memory;
                    const double dp = std::clamp(a[i] / rate, -.5, .5);
                    state.memory = (p + dp) - std::floor(p + dp);
                    if (n.op == Op::Sine) return std::sin(p * kTau);
                    if (n.op == Op::Triangle) return 1. - 4 * std::abs(p - .5);
                    const double w = std::abs(dp);
                    using oscillator::edge;
                    if (n.op == Op::Saw) return 2 * p - 1 - edge(p, w);
                    return (p < .5 ? 1. : -1.) + edge(p, w) - edge(p < .5 ? p + .5 : p - .5, w);
                });
                break;
            case Op::Noise:
                map([&](int) { return 2 * randomUnit(state.noise) - 1; });
                break;
            case Op::Drift: {
                const auto bipolar = [&] { return 2 * randomUnit(state.noise) - 1; };
                map([&](int i) {
                    return oscillator::drift(state.memory, state.second, state.phase, a[i], rate,
                                             bipolar);
                });
                break;
            }
            case Op::Attack:
            case Op::Decay:
                map([&](int i) {
                    const double level = std::exp(-seconds(i) / std::max(1e-9, a[i]));
                    return n.op == Op::Attack ? 1 - level : level;
                });
                break;
            case Op::Adsr: {
                // The live envelope before its release. The score knows the
                // release frame in advance and ramps in frames: within a few
                // units in the last place of the live ramp in seconds.
                const auto held = [&](double t) {
                    return oscillator::envelope(t, -1., n.x, n.y, n.z, n.w);
                };
                const double level = held(gate / rate);
                map([&](int i) {
                    const auto elapsed = offset + i - gate;
                    if (elapsed < 0) return held(seconds(i));
                    return n.w == 0 ? 0. : level * std::max(0., 1 - elapsed / (rate * n.w));
                });
                break;
            }
            case Op::Resonate: {
                // The mode keeps its level in the note's state between blocks.
                // Its cached coefficients start each block empty, so the first
                // sample computes them (pitch and ring are clamped above zero).
                const auto& ring = values[n.c];
                oscillator::Mode mode;
                mode.re = state.memory;
                mode.im = state.second;
                map([&](int i) {
                    const double strike = n.d >= 0 ? values[n.d][i] : 0.;
                    return oscillator::resonate(mode, a[i], b[i], ring[i], strike, offset + i == 0,
                                                rate);
                });
                state.memory = mode.re;
                state.second = mode.im;
                break;
            }
            case Op::Bandpass:
            case Op::ResonantLowpass:
            case Op::ResonantHighpass: {
                // Trapezoidal state-variable filter. Frequency and resonance
                // are audio-rate signals, even under modulation.
                const auto& q = values[n.c];
                map([&](int i) {
                    const auto [k, band, low] = oscillator::stateVariable(
                        state.memory, state.second, a[i], b[i], q[i], rate);
                    if (n.op == Op::Bandpass) return k * band;
                    if (n.op == Op::ResonantLowpass) return low;
                    return a[i] - k * band - low;
                });
                break;
            }
            case Op::Lowpass:
            case Op::Highpass:
                map([&](int i) {
                    const double low = oscillator::onePole(state.memory, a[i], b[i], rate);
                    return n.op == Op::Lowpass ? low : a[i] - low;
                });
                break;
        }
        for (int i = 0; i < count; ++i)
            if (!std::isfinite(out[i])) return false;
        return true;
    }

    Status play(size_t index, audio::AudioData& audio, const std::function<bool()>& cancelled,
                bool solo = false, audio::AudioData* sends = nullptr) {
        return perform<false>(index, &audio, cancelled, solo, sends, nullptr);
    }

    // A comparison keeps every upstream computation in the same order.
    // Only the wire at this site changes. With a normal render the compiler
    // drops the observation path, including all per-sample checks.
    template <bool inspect>
    Status perform(size_t index, audio::AudioData* audio, const std::function<bool()>& cancelled,
                   bool solo, audio::AudioData* sends, Observation* view) {
        const Take take{plan.score.events[index],
                        inspect ? view->nodes : plan.voices[plan.eventVoice[index]].nodes,
                        plan.unison[index], plan.noteOff[index]};
        return run<inspect, false>(take, audio, cancelled, solo, sends, view, nullptr, nullptr);
    }

    // The voice's own output from frame 0, before the end taper, gain, pan,
    // master and sends. `right` is null for a mono voice.
    Status capture(const Take& take, double* left, double* right,
                   const std::function<bool()>& cancelled) {
        return run<false, true>(take, nullptr, cancelled, true, nullptr, nullptr, left, right);
    }

    template <bool inspect, bool raw>
    Status run(const Take& take, audio::AudioData* audio, const std::function<bool()>& cancelled,
               bool solo, audio::AudioData* sends, Observation* view, double* rawLeft,
               double* rawRight) {
        const auto& event = take.event;
        const auto& nodes = take.nodes;
        const auto& root = nodes.back();
        const auto mono = static_cast<int>(nodes.size()) - 1;
        const auto l = root.op == Op::Stereo ? root.a : mono;
        const auto r = root.op == Op::Stereo ? root.b : mono;
        states.assign(nodes.size(), {});
        values.resize(nodes.size());
        // Every note starts each component use from its declared fields,
        // and its delay lanes from silence.
        fields.clear();
        std::size_t lane = 0;
        for (size_t j = 0; j < nodes.size(); ++j) {
            if (nodes[j].op != Op::Component) continue;
            const auto& c = plan.components[static_cast<std::size_t>(nodes[j].x)];
            states[j].memory = static_cast<double>(fields.size());
            states[j].second = static_cast<double>(lane);
            lane += c.delays.size();
            fields.insert(fields.end(), c.init.begin(), c.init.end());
        }
        if (lane > 0) {
            auto layout = delayLayout(plan, nodes);
            // Compilation admitted the voice; refuse rather than assume.
            if (auto ok = checkDelayLayout(layout); !ok)
                return Error(ok.error()).at("/source").withLoc({event.line, 1});
            if (layout != delayStages) {
                delays.prepare(layout, rate);
                delayStages = std::move(layout);
            }
            delays.start();
        }
        // Keep a hit stable when an earlier note or a tonal partial is added.
        std::uint64_t noise = 0;
        for (size_t j = 0; j < states.size(); ++j) {
            if (nodes[j].op != Op::Noise && nodes[j].op != Op::Drift) continue;
            const auto salt = (static_cast<std::uint64_t>(event.start) << 32) |
                              (static_cast<std::uint64_t>(event.pitch) << 24) |
                              (static_cast<std::uint64_t>(take.unison) << 10) | noise++;
            states[j].noise = plan.seed * 0x9e3779b97f4a7c15ULL + salt;
            if (nodes[j].op == Op::Drift) {
                states[j].memory = 2 * randomUnit(states[j].noise) - 1;
                states[j].second = 2 * randomUnit(states[j].noise) - 1;
            }
        }
        const double left = event.gain * plan.score.master * std::sqrt(1 - event.pan);
        const double right = event.gain * plan.score.master * std::sqrt(1 + event.pan);
        gate = take.noteOff - event.start;
        const auto length = event.end - event.start;
        for (offset = 0; offset < length; offset += kBlock) {
            if (cancelled && cancelled()) return cancelledError();
            const int count = static_cast<int>(std::min<std::int64_t>(kBlock, length - offset));
            for (int j = 0; j < static_cast<int>(nodes.size()); ++j) {
                if constexpr (inspect) {
                    if (j == view->first || j == view->second) {
                        const auto& n = nodes[j];
                        const bool omitFirst = view->change == Observation::Change::MuteA;
                        const auto& input = values[omitFirst ? n.b : n.a];
                        if (omitFirst && n.op == Op::Sub) {
                            for (int i = 0; i < count; ++i) values[j][i] = -input[i];
                        } else
                            std::copy_n(input.begin(), count, values[j].begin());
                        continue;
                    }
                }
                if (!block(event, nodes[j], j, count))
                    return Error("music.signal", "a signal produced a non-finite sample", "/source",
                                 "check division, powers and exponential ranges")
                        .withLoc({nodes[j].line, 1});
                if constexpr (inspect) {
                    if (view->collect && nodes[j].op != Op::Stereo)
                        view->collect(j, offset,
                                      {values[j].data(), static_cast<std::size_t>(count)});
                }
            }
            if constexpr (raw) {
                for (int i = 0; i < count; ++i) {
                    const auto x = values[l][i];
                    const auto y = values[r][i];
                    if (std::max(std::abs(x), std::abs(y)) > 1e6)
                        return Error("music.signal", "signal magnitude exceeds 1e6", "/source",
                                     "scale the voice to approximately -1..1")
                            .withLoc({event.line, 1});
                    rawLeft[offset + i] = x;
                    if (rawRight) rawRight[offset + i] = y;
                }
                continue;
            }
            for (int i = 0; i < count; ++i) {
                const auto frame = (solo ? 0 : event.start) + offset + i;
                // Short end taper even on an un-enveloped oscillator. Preserve
                // sharp attacks for drums and the first few samples of noise.
                const auto taper = std::min(1., (length - 1 - offset - i) / (.002 * rate));
                const auto x = values[l][i] * taper;
                const auto y = values[r][i] * taper;
                if (std::max(std::abs(x), std::abs(y)) > 1e6)
                    return Error("music.signal", "signal magnitude exceeds 1e6", "/source",
                                 "scale the voice to approximately -1..1")
                        .withLoc({event.line, 1});
                if constexpr (inspect) {
                    view->peak =
                        std::max(view->peak, std::max(std::abs(x * left), std::abs(y * right)));
                    if (!audio) continue;
                }
                audio->channels[0][frame] += static_cast<float>(x * left);
                audio->channels[1][frame] += static_cast<float>(y * right);
                if (sends) {
                    sends->channels[0][frame] += static_cast<float>(x * left * event.send);
                    sends->channels[1][frame] += static_cast<float>(y * right * event.send);
                }
            }
        }
        return {};
    }
};

// A diffuse stereo tail. Orthogonal feedback preserves energy before the
// per-line gain and high-frequency damping. The delay lengths are deliberately
// unrelated to the score's tempo. No unbounded ring-out past the item.
struct Room {
    struct Line {
        std::vector<double> ring;
        size_t at = 0;
        double gain = 0, damped = 0;
    };
    std::array<Line, 8> lines;
    explicit Room(double rate, double seconds) {
        constexpr double ms[] = {27.31, 31.71, 36.53, 39.29, 43.61, 47.93, 51.73, 58.79};
        for (int i = 0; i < 8; ++i) {
            const double delay = ms[i] * .001;
            lines[i].ring.resize(static_cast<size_t>(std::round(rate * delay)));
            lines[i].gain = std::pow(.001, delay / seconds);
        }
    }
    void tick(float& left, float& right, double wet) {
        double sum = 0, l = 0, r = 0;
        for (int i = 0; i < 8; ++i) {
            auto& line = lines[i];
            line.damped += .65 * (line.ring[line.at] - line.damped);
            if (std::abs(line.damped) < 1e-30) line.damped = 0;
            sum += line.damped;
            (i & 1 ? r : l) += (i & 2 ? 1 : -1) * line.damped;
        }
        for (int i = 0; i < 8; ++i) {
            auto& line = lines[i];
            const double input = static_cast<double>(i & 4 ? left : right) * .5;
            line.ring[line.at] = input + (sum * .25 - line.damped) * line.gain;
            if (++line.at == line.ring.size()) line.at = 0;
        }
        left += static_cast<float>(wet * l * .5);
        right += static_cast<float>(wet * r * .5);
    }
};

Status effects(const Plan& p, audio::AudioData& out, const std::function<bool()>& cancelled,
               const audio::AudioData* sends) {
    if (!p.roomWet && !p.echoWet) return {};
    std::optional<Room> room;
    if (p.roomWet) room.emplace(out.sampleRate, p.roomTime);
    const auto frames = out.frames();
    const auto delay = static_cast<size_t>(std::round(out.sampleRate * p.echoTime));
    std::vector<std::array<double, 2>> ring;
    if (p.echoWet && delay < frames) ring.resize(delay);
    size_t at = 0;
    for (size_t i = 0; i < frames; ++i) {
        if ((i % 4096) == 0 && cancelled && cancelled()) return cancelledError();
        const auto& input = sends ? *sends : out;
        float l = input.channels[0][i], r = input.channels[1][i];
        if (!ring.empty()) {
            const auto [a, b] = ring[at];
            ring[at] = {static_cast<double>(l) + p.echoFeedback * b,
                        static_cast<double>(r) + p.echoFeedback * a};
            if (++at == delay) at = 0;
            l += static_cast<float>(p.echoWet * b);
            r += static_cast<float>(p.echoWet * a);
        }
        if (room) room->tick(l, r, p.roomWet);
        // A short source can end in the middle of an effect tail.
        const auto taper = static_cast<float>(
            std::min(1., static_cast<double>(frames - 1 - i) / (.002 * out.sampleRate)));
        if (sends) {
            l = out.channels[0][i] + (l - input.channels[0][i]);
            r = out.channels[1][i] + (r - input.channels[1][i]);
        }
        out.channels[0][i] = l * taper;
        out.channels[1][i] = r * taper;
    }
    return {};
}
}  // namespace

Status detail::observe(const Plan& plan, std::size_t event, Observation& view,
                       audio::AudioData* audio, const std::function<bool()>& cancelled) {
    return Player(plan).perform<true>(event, audio, cancelled, true, nullptr, &view);
}

namespace detail {
namespace {
constexpr const char* kRenderExample =
    "use buffer.render(signal, seconds [, {key='A4', velocity=1, pressure=0, offset=0, "
    "gate=seconds}])";
constexpr std::int64_t kRenderFrames = kMaxFrames;

// The voice reachable from `root`, without leaving it in the plan: a
// capture is data, and the score keeps the voices its events play.
// Rendering the same signal again charges no further expansion, but its
// lowering counts as work once the lowered nodes pass the expansion limit.
Voice captureVoice(lua_State* L, int root) {
    auto& b = builder(L);
    if (const auto it = b.compiled.find(root); it != b.compiled.end())
        return b.plan.voices[static_cast<std::size_t>(it->second)];
    return std::move(b.lower(L, root).voice);
}
}  // namespace

// buffer.render(signal, seconds [, options]): one note of `signal` from its
// onset, sample for sample what the player computes for a scored note at
// frame 0, before the end taper, gain, pan, master and effects. Returns one
// buffer, or left and right buffers for a stereo signal, at the score's rate.
int renderBuffer(lua_State* L) {
    arity(L, 2, 3, kRenderExample);
    auto& b = builder(L);
    const double rate = b.plan.score.sampleRate;
    const double seconds = range(L, 2, 0, 86400, "seconds must be greater than 0");
    const auto frames = time::samplesAt(seconds, rate);
    if (frames < 1) argumentError(L, 2, "seconds must cover at least one sample");
    if (frames > kRenderFrames)
        return bufferError(L, "music.limit", "a rendered buffer holds at most 12000000 frames",
                           "render a shorter note, or render sections and join them");
    if (!lua_isnoneornil(L, 3) && !lua_istable(L, 3))
        argumentError(L, 3, "expected an options table, e.g. {key='C4', velocity=.8}");
    const bool named = options(L, 3, {"key", "velocity", "pressure", "offset", "gate"},
                               "render options are key, velocity, pressure, offset and gate");
    const auto supplied = [&](int slot) { return named && !lua_isnoneornil(L, slot); };
    const double semitones = supplied(3) ? tunedPitch(L, 3) : 69.;
    const int key = static_cast<int>(std::round(semitones));
    Event event{0, 0, key, 1, 0, 1, line(L), {}, 0, frames};
    event.cents = (semitones - key) * 100;
    if (supplied(4)) event.velocity = range(L, 4, 0, 1, "velocity must be 0..1");
    if (supplied(5)) event.pressure = range(L, 5, 0, 1, "pressure must be 0..1");
    if (supplied(6)) event.offset = range(L, 6, 0, 86400, "offset must be 0..86400 seconds");
    std::int64_t gate = frames;
    if (supplied(7))
        gate = time::samplesAt(range(L, 7, 0, 86400, "gate must be 0..86400 seconds"), rate);
    const int root = signal(L, 1);
    const Voice voice = captureVoice(L, root);
    if (!supplied(3) && !voice.keys.all())
        return bufferError(L, "music.key", "this voice is mapped by key",
                           "give the key to render, e.g. {key='C4'}");
    if (!voice.keys.test(static_cast<std::size_t>(key)))
        return bufferError(L, "music.key",
                           "MIDI key " + std::to_string(key) + " is not in this voice's by_key map",
                           "choose one of the mapped keys or give by_key a fallback");
    if (event.offset != 0 && !voice.usesOffset)
        return bufferError(L, "music.offset", "the voice does not use offset",
                           "try sample(offset + t)");
    const bool stereo = voice.nodes.back().op == Op::Stereo;
    // Delays are checked before anything is allocated for them.
    const auto layout = delayLayout(b.plan, voice);
    if (!layout.empty())
        if (auto ok = checkDelayLayout(layout); !ok)
            return bufferError(L, ok.error().code.c_str(), ok.error().message,
                               ok.error().hint.c_str());
    // The player's scratch: one block per node, its state, component fields
    // and the note's delay memory.
    std::size_t fields = 0;
    for (const auto& n : voice.nodes)
        if (n.op == Op::Component)
            fields += b.plan.components[static_cast<std::size_t>(n.x)].init.size();
    const double scratch =
        static_cast<double>(voice.nodes.size()) * (sizeof(Block) + sizeof(State)) +
        static_cast<double>(fields) * sizeof(double) +
        (layout.empty() ? 0. : static_cast<double>(delayScratchBytes(layout, rate)));
    const double result = (stereo ? 2. : 1.) * static_cast<double>(frames) * sizeof(double);
    admitBuffer(L, static_cast<double>(frames) * static_cast<double>(voice.work), result + scratch);

    std::shared_ptr<BufferData> left, right;
    Status status;
    bool exhausted = false;
    try {
        left = newBuffer(L, static_cast<std::size_t>(frames), rate);
        if (stereo) right = newBuffer(L, static_cast<std::size_t>(frames), rate);
        const Take take{event, voice.nodes, 0, gate};
        status = Player(b.plan).capture(take, left->values.data(),
                                        right ? right->values.data() : nullptr, b.cancelled);
    } catch (const std::bad_alloc&) {
        exhausted = true;
    }
    if (exhausted)
        return bufferError(L, "music.memory", "out of memory while rendering a signal",
                           "render a shorter note");
    if (!status) {
        const auto& e = status.error();
        auto message = e.message;
        if (e.loc && e.loc->line != event.line)
            message += " (signal made on line " + std::to_string(e.loc->line) + ")";
        return bufferError(L, e.code.c_str(), message, e.hint.c_str());
    }
    pushBuffer(L, std::move(left), "buffer.render");
    if (!stereo) return 1;
    pushBuffer(L, std::move(right), "buffer.render");
    return 2;
}
}  // namespace detail

Result<audio::AudioData> renderEvent(const Program& program, size_t index,
                                     const std::function<bool()>& cancelled) {
    const auto& p = *program.plan_;
    if (index >= p.score.events.size())
        return Error("music.event", "event outside the score", "/event",
                     "choose an event from music.check with outline true");
    const auto& event = p.score.events[index];
    const auto frames = event.end - event.start;
    // One note has the same limits in a job.
    if (frames < 1 || frames > kMaxFrames ||
        static_cast<std::uint64_t>(frames) * p.voices[p.eventVoice[index]].work > kWorkLimit)
        return Error("music.limit", "event too long for a preview", "/event", "use a shorter note");
    audio::AudioData out;
    out.sampleRate = p.score.sampleRate;
    out.channels.resize(2);
    for (auto& channel : out.channels) channel.resize(frames);
    SUPPLE_TRY(Player(p).play(index, out, cancelled, true));
    return out;
}

namespace {
// Thresholds and bounds: docs/specs/music-parallel.md.
// Rendering notes in parallel pays off only when there is enough work to
// hide thread start-up. Below this a render keeps the single-thread path.
constexpr std::uint64_t kParallelWork = 24000000;  // about 40 ms on one core
constexpr std::uint64_t kWorkPerHelper = 12000000;
constexpr unsigned kMaxHelpers = 8;
// Rendered notes waiting for their turn may use this much memory, or as much
// as the output itself if that is larger, up to the ceiling. A longer note
// forces direct rendering into the output.
constexpr std::size_t kScratchFloor = 64 * kMiB, kScratchCeiling = 256 * kMiB;
// The calling thread polls cancellation at least this often while adding a
// long note, and every kCancelPoll while it waits for the next one.
constexpr std::size_t kMixChunk = std::size_t{1} << 16;
constexpr auto kCancelPoll = std::chrono::milliseconds(2);

std::size_t outputBytes(const Plan& p) {
    const bool sends = p.separateSend && (p.echoWet || p.roomWet);
    return static_cast<std::size_t>(p.score.frames) * 2 * sizeof(float) * (sends ? 2 : 1);
}
std::size_t scratchBudget(const Plan& p) {
    return std::clamp(outputBytes(p), kScratchFloor, kScratchCeiling);
}
// Helpers across every concurrent render in the process, so that several
// background jobs never take more than the machine offers.
std::atomic<unsigned> helpersInUse{0};
thread_local ParallelRenderTest* parallelTest = nullptr;

bool canParallelize(const Plan& p) {
    if (p.score.events.size() < 2 ||
        p.score.work < (parallelTest ? parallelTest->minWork : kParallelWork))
        return false;
    if (outputBytes(p) <= scratchBudget(p)) return true;
    // A helper must hold a whole note. Never allocate a note that is larger
    // than the scratch space reserved for the entire queue.
    const auto stride = (p.separateSend && (p.echoWet || p.roomWet) ? 4 : 2) * sizeof(float);
    const auto limit = scratchBudget(p) / stride;
    return std::none_of(p.score.events.begin(), p.score.events.end(), [&](const auto& e) {
        return static_cast<std::size_t>(e.end - e.start) > limit;
    });
}

unsigned helperLimit() {
    // Leave the caller's core and one more for the engine and interface.
    const unsigned cpus = availableCpus();
    return std::min(kMaxHelpers, cpus > 2 ? cpus - 2 : 0);
}

// Reserve up to `want` helpers from the process-wide `limit`.
struct Helpers {
    unsigned count = 0;
    Helpers(unsigned want, unsigned limit) {
        auto used = helpersInUse.load(std::memory_order_relaxed);
        do {
            count = used >= limit ? 0 : std::min(want, limit - used);
        } while (count && !helpersInUse.compare_exchange_weak(used, used + count,
                                                              std::memory_order_relaxed));
    }
    ~Helpers() { helpersInUse.fetch_sub(count, std::memory_order_relaxed); }
    Helpers(const Helpers&) = delete;
    Helpers& operator=(const Helpers&) = delete;
};

// One note rendered on its own from frame zero. Each sample holds exactly the
// float the single-thread path adds to the output, so adding the notes in
// event order reproduces that output bit for bit.
struct Rendered {
    audio::AudioData dry, send;
    Status status;
};

// Helpers claim notes in event order and render them into private scratch.
// The calling thread adds each one to the output in event order, polls the
// caller's cancellation and reports the first failure in event order, as the
// single-thread path does. The caller's callback runs only on the calling
// thread and never while the queue's mutex is held.
// Returns nothing if no helper thread could start, before touching the output.
std::optional<Status> renderParallel(const Plan& p, unsigned helpers, audio::AudioData& result,
                                     audio::AudioData* bus,
                                     const std::function<bool()>& cancelled) {
    const auto& events = p.score.events;
    const std::size_t channels = bus ? 4 : 2;
    const auto frames = [&](std::size_t i) {
        return static_cast<std::size_t>(events[i].end - events[i].start);
    };
    const auto bytes = [&](std::size_t i) { return frames(i) * channels * sizeof(float); };
    const std::size_t budget = scratchBudget(p);
    auto* const test = parallelTest;
    const auto stopRequested = [&] { return cancelled && cancelled(); };

    std::mutex mutex;
    std::condition_variable claimable, finished;
    // The ready queue: notes rendered ahead of their turn, by event index.
    std::vector<std::unique_ptr<Rendered>> slots(events.size());
    std::vector<std::exception_ptr> failures(events.size());
    std::vector<char> ready(events.size());
    std::size_t next = 0, pending = 0, pendingBytes = 0;
    std::atomic<bool> stop{false};
    const std::function<bool()> stopped = [&] { return stop.load(std::memory_order_relaxed); };

    const auto work = [&] {
        Player player(p);
        for (;;) {
            std::size_t i = 0;
            {
                std::unique_lock lock(mutex);
                claimable.wait(lock, [&] {
                    return stop || next == events.size() || pending == 0 ||
                           pendingBytes + bytes(next) <= budget;
                });
                if (stop || next == events.size()) return;
                i = next++;
                ++pending;
                pendingBytes += bytes(i);
            }
            std::unique_ptr<Rendered> slot;
            std::exception_ptr failure;
            try {
                slot = std::make_unique<Rendered>();
                for (auto* out : {&slot->dry, &slot->send}) {
                    if (out == &slot->send && !bus) continue;
                    out->sampleRate = p.score.sampleRate;
                    // Each channel is allocated once, zeroed, in place.
                    out->channels.resize(2);
                    for (auto& channel : out->channels) channel.resize(frames(i));
                }
                slot->status =
                    player.play(i, slot->dry, stopped, true, bus ? &slot->send : nullptr);
            } catch (...) {
                // Keep it for its turn, so that an earlier note's error or
                // cancellation still wins, as on one thread.
                failure = std::current_exception();
            }
            {
                std::lock_guard lock(mutex);
                slots[i] = std::move(slot);
                failures[i] = failure;
                ready[i] = 1;
            }
            if (test) test->rendered.fetch_add(1, std::memory_order_release);
            finished.notify_one();
        }
    };

    std::vector<std::thread> threads;
    // Stops and joins the helpers. A helper mid-note sees `stop` within one
    // block; the queue's notes are freed with `slots` when this returns.
    const auto halt = [&] {
        {
            std::lock_guard lock(mutex);
            stop = true;
        }
        claimable.notify_all();
        for (auto& t : threads) t.join();
        threads.clear();
    };
    struct Join {
        const decltype(halt)& stopAll;
        ~Join() { stopAll(); }
    } join{halt};
    try {
        for (unsigned t = 0; t < helpers; ++t) threads.emplace_back(work);
    } catch (const std::system_error&) {
        if (threads.empty()) return std::nullopt;
    }
    if (test) test->renders.fetch_add(1, std::memory_order_relaxed);

    const auto add = [&](const audio::AudioData& from, audio::AudioData& to, std::size_t start,
                         std::size_t at, std::size_t count) {
        for (std::size_t c = 0; c < 2; ++c) {
            const auto* in = from.channels[c].data() + at;
            auto* out = to.channels[c].data() + start + at;
            for (std::size_t f = 0; f < count; ++f) out[f] += in[f];
        }
    };
    for (std::size_t committed = 0; committed < events.size(); ++committed) {
        // Polled before every note, even one already in the queue, so that a
        // fast helper pool cannot carry the mixdown past a cancellation.
        if (stopRequested()) return cancelledError();
        std::unique_ptr<Rendered> slot;
        std::exception_ptr failure;
        {
            std::unique_lock lock(mutex);
            while (!finished.wait_for(lock, kCancelPoll, [&] { return ready[committed] != 0; })) {
                lock.unlock();
                const bool cancel = stopRequested();
                lock.lock();
                if (cancel) return cancelledError();
            }
            slot = std::move(slots[committed]);
            failure = std::exchange(failures[committed], nullptr);
        }
        if (failure) std::rethrow_exception(failure);
        SUPPLE_TRY(slot->status);
        const auto start = static_cast<std::size_t>(events[committed].start);
        const auto length = frames(committed);
        for (std::size_t at = 0; at < length; at += kMixChunk) {
            if (at && stopRequested()) return cancelledError();
            const auto count = std::min(kMixChunk, length - at);
            add(slot->dry, result, start, at, count);
            if (bus) add(slot->send, *bus, start, at, count);
        }
        slot.reset();
        {
            std::lock_guard lock(mutex);
            --pending;
            pendingBytes -= bytes(committed);
        }
        claimable.notify_all();
    }
    return okStatus();
}
}  // namespace

detail::ParallelRenderTest::ParallelRenderTest(unsigned count, std::uint64_t threshold)
    : helpers(count), minWork(threshold) {
    parallelTest = this;
}
detail::ParallelRenderTest::~ParallelRenderTest() { parallelTest = nullptr; }

std::size_t detail::renderMemory(const Plan& p) {
    std::size_t echo = 0;
    if (p.echoWet)
        echo = std::min(static_cast<std::size_t>(std::round(p.score.sampleRate * p.echoTime)),
                        static_cast<std::size_t>(std::max<std::int64_t>(p.score.frames, 0))) *
               sizeof(std::array<double, 2>);
    // Each player (the caller and every helper) holds one note's delay
    // memory, at most the largest voice's: up to 8 s of lines at the score's
    // rate, so it is counted rather than assumed small.
    std::size_t delays = 0;
    for (const auto& voice : p.voices) {
        const auto layout = delayLayout(p, voice);
        if (!layout.empty())
            delays = std::max(
                delays, static_cast<std::size_t>(delayScratchBytes(layout, p.score.sampleRate)));
    }
    // Assume the parallel path: whether helpers are free is not known yet.
    const bool parallel = canParallelize(p);
    return outputBytes(p) + echo + (parallel ? scratchBudget(p) : 0) +
           delays * (parallel ? kMaxHelpers + 1 : 1);
}

std::size_t renderMemory(const Program& program) { return detail::renderMemory(*program.plan_); }

std::optional<Error> detail::renderRefusal(const Plan& p, bool job) {
    const auto& score = p.score;
    const auto& budget = budgetFor(job);
    // A call can be repeated as a job, if that would do.
    const auto refuse = [&](const char* code, std::string message, const char* path,
                            std::string hint) {
        if (!job && !renderRefusal(p, true)) hint = "set job to true, or " + hint;
        return Error(code, std::move(message), path, std::move(hint));
    };
    const auto frames = budget.maxFrames(score.sampleRate);
    if (score.frames < 1 || score.frames > frames)
        return refuse("music.length",
                      "a performance needs 1.." + std::to_string(frames) + " audio frames",
                      "/length",
                      score.midi ? "write the MIDI take, or shorten the item to preview its sound"
                                 : "split long performances into shorter items");
    if (score.work > budget.renderWork) {
        auto message = "score needs " + std::to_string(score.work) + " node samples (limit " +
                       std::to_string(budget.renderWork) + ")";
        std::optional<SourceLoc> at;
        if (!score.costs.empty()) {
            const auto& first = score.costs.front();
            message += ". " +
                       (first.instrument.empty() ? "voice at line " + std::to_string(first.line)
                                                 : first.instrument) +
                       " uses " + std::to_string(first.samples);
            at = SourceLoc{first.line, 1};
        }
        auto error = refuse("music.limit", std::move(message), "/source",
                            "compare voice_costs from music.check, then shorten notes, releases or "
                            "oneshot lengths, or simplify the busiest voices");
        error.loc = at;
        return error;
    }
    if (const auto memory = renderMemory(p); memory > kRenderBytes)
        return refuse(
            "music.limit",
            "the render needs " + mebibytes(memory) + " (limit " + mebibytes(kRenderBytes) + ")",
            "/length", "shorten the item or lower the project sample rate");
    if (score.events.empty() && !score.midi)
        return refuse("music.empty", "the score schedules no events", "/source",
                      "call play(signal,0,'C4',1), emit(signal,0,1) or note(0,'C4',1)");
    return std::nullopt;
}

std::optional<Error> renderRefusal(const Program& program, bool job) {
    return detail::renderRefusal(*program.plan_, job);
}

Result<audio::AudioData> render(const Program& program, const std::function<bool()>& cancelled) {
    PoolHold returned;
    return render(program, cancelled, 0, returned);
}

Result<audio::AudioData> render(const Program& program, const std::function<bool()>& cancelled,
                                std::size_t keepBytes, PoolHold& hold) {
    hold = {};
    const auto& p = *program.plan_;
    if (!p.score.curve.empty())
        return Error("music.output", "an automation curve has no sound by itself", "/env",
                     "listen to the lane on its track");
    if (auto refused = detail::renderRefusal(p, p.job)) return std::move(*refused);
    // Past the call budget, hold the render's memory in the jobs' pool until
    // the output is returned, or with `hold` until the caller lets it go.
    std::optional<detail::Reservation> reserved;
    if (detail::renderRefusal(p, false)) {
        // What the caller keeps afterwards shares the render's bytes, so a
        // score the pool can render alone can also be published alone.
        const auto memory = detail::renderMemory(p);
        auto taken = detail::Reservation::take(
            std::max(memory, keepBytes),
            keepBytes > memory ? "rendering and publishing this score" : "rendering this score");
        if (!taken) return std::move(taken).error();
        reserved = std::move(*taken);
    }
    audio::AudioData result;
    result.sampleRate = p.score.sampleRate;
    result.channels.resize(2);
    for (auto& channel : result.channels) channel.resize(p.score.frames);
    std::optional<audio::AudioData> sends;
    if (p.separateSend && (p.echoWet || p.roomWet)) sends = result;
    auto* bus = sends ? &*sends : nullptr;
    const auto events = p.score.events.size();
    // In production the work decides how many helpers to ask for and the
    // machine how many it gets; a test hook may decide both.
    const auto* test = parallelTest;
    const auto want = static_cast<unsigned>(
        std::min({std::uint64_t{kMaxHelpers}, static_cast<std::uint64_t>(events),
                  test ? std::uint64_t{test->helpers} : p.score.work / kWorkPerHelper}));
    std::optional<Helpers> helpers;
    if (canParallelize(p)) helpers.emplace(want, test ? kMaxHelpers : helperLimit());
    bool parallel = false;
    if (helpers && helpers->count > 1) {
        if (auto status = renderParallel(p, helpers->count, result, bus, cancelled)) {
            SUPPLE_TRY(*status);
            parallel = true;
        }
    }
    helpers.reset();
    if (!parallel) {
        Player player(p);
        for (size_t i = 0; i < events; ++i)
            SUPPLE_TRY(player.play(i, result, cancelled, false, bus));
    }
    SUPPLE_TRY(effects(p, result, cancelled, bus));
    if (reserved) hold.share_ = std::make_shared<detail::Reservation>(std::move(*reserved));
    return result;
}

}  // namespace supple::music
