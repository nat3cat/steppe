// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "supple/rack/schedule.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <functional>
#include <limits>
#include <queue>
#include <utility>

#include "supple/rack/components.h"
#include "supple/rack/host_modules.h"

namespace supple::rack {

namespace {
constexpr std::int64_t kHookBudget = std::int64_t{1} << 22;
constexpr std::int64_t kFrameBudget = 65536;
// The largest sample a cable carries: no signal comes near it, and sums and
// products of a few such samples, or one as a float, are still finite.
constexpr double kLargestSample = 1e30;

// Samples that are not finite, or past any signal, become 0. Modules read
// their inputs unchecked: a bad sample would stay in the state of every
// filter and delay it reaches.
void clean(double* samples, int frames) SUPPLE_RT {
    const auto good = [](double x) { return std::abs(x) <= kLargestSample; };
    std::uint64_t bad = 0;
    for (int f = 0; f < frames; ++f) bad |= static_cast<std::uint64_t>(!good(samples[f]));
    if (!bad) return;
    for (int f = 0; f < frames; ++f)
        if (!good(samples[f])) samples[f] = 0.0;
}
}  // namespace

Schedule::~Schedule() = default;

std::unique_ptr<Schedule> Schedule::build(Patch patch, std::string* error) {
    auto fail = [&](std::string message) -> std::unique_ptr<Schedule> {
        if (error) *error = std::move(message);
        return nullptr;
    };
    auto s = std::unique_ptr<Schedule>(new Schedule());
    const int count = static_cast<int>(patch.modules.size());
    s->modules_.resize(patch.modules.size());
    for (int m = 0; m < count; ++m) {
        const Patch::Module& pm = patch.modules[static_cast<std::size_t>(m)];
        ModulePlan& plan = s->modules_[static_cast<std::size_t>(m)];
        plan.instance = pm.instance;
        plan.bypass = pm.bypass;
        plan.automation = pm.automation;
        if (!pm.instance) continue;
        const ModuleType& t = pm.instance->type();
        plan.inputs.resize(t.inputs().size());
        for (std::size_t k = 0; k < plan.inputs.size(); ++k)
            plan.inputs[k].normal.assign(kGrid, t.input(static_cast<int>(k)).normal);
        plan.automated.assign(t.params().size(), std::numeric_limits<double>::quiet_NaN());
        plan.outputs.assign(t.outputs().size(), std::vector<double>(kPortFrames, 0.0));
        plan.channels.assign(t.outputs().size(), 1);
        plan.lastChannels.assign(t.outputs().size(), kChannels);
        plan.passed.assign(t.inputs().size(), 0);
        for (const auto& [index, curve] : pm.automation)
            if (index < 0 || static_cast<std::size_t>(index) >= t.params().size() || !curve)
                return fail("automation of a parameter module " + std::to_string(pm.id) +
                            " does not have");
    }

    // Cables: into inputs and parameters; the graph they make.
    std::vector<std::vector<int>> next(patch.modules.size());
    std::vector<Patch::Cable> kept;
    for (const Patch::Cable& c : patch.cables) {
        if (c.from < 0 || c.from >= count || c.to < 0 || c.to >= count)
            return fail("a cable joins a module the rack does not have");
        const Instance* from = patch.modules[static_cast<std::size_t>(c.from)].instance;
        const Instance* to = patch.modules[static_cast<std::size_t>(c.to)].instance;
        if (!from || !to) continue;  // a missing type: its cables carry nothing
        if (c.output < 0 || static_cast<std::size_t>(c.output) >= from->type().outputs().size())
            return fail("a cable leaves an output " + from->type().id() + " does not have");
        if (c.own) {
            if (!to->host() || c.index < 0)
                return fail("a cable reaches what " + to->type().id() + " does not have");
        } else if (c.param) {
            if (c.index < 0 || static_cast<std::size_t>(c.index) >= to->type().params().size())
                return fail("a cable reaches a parameter " + to->type().id() + " does not have");
            const sd::ParamModel& p = to->type().params()[static_cast<std::size_t>(c.index)];
            if (p.kind == sd::ParamModel::Kind::Toggle || p.output)
                return fail("a cable cannot move " + p.key + " (a toggle or a meter)");
        } else if (c.index < 0 || static_cast<std::size_t>(c.index) >= to->type().inputs().size()) {
            return fail("a cable reaches an input " + to->type().id() + " does not have");
        }
        kept.push_back(c);
        next[static_cast<std::size_t>(c.from)].push_back(c.to);
    }
    patch.cables = std::move(kept);

    // The modules that feed each other, each group in id (index) order.
    const std::vector<int> component = components(next);
    std::vector<std::vector<int>> groups;
    for (int v = 0; v < count; ++v) {
        const auto c = static_cast<std::size_t>(component[static_cast<std::size_t>(v)]);
        if (c >= groups.size()) groups.resize(c + 1);
        groups[c].push_back(v);
    }

    // The groups in topological order, the lowest id first among those
    // ready (Kahn's algorithm with a heap).
    const std::size_t nc = groups.size();
    std::vector<std::vector<int>> cnext(nc);
    std::vector<int> indegree(nc, 0);
    std::vector<char> self(nc, 0);
    for (const Patch::Cable& c : patch.cables) {
        const int a = component[static_cast<std::size_t>(c.from)];
        const int b = component[static_cast<std::size_t>(c.to)];
        if (a == b) {
            self[static_cast<std::size_t>(a)] = 1;
            continue;
        }
        cnext[static_cast<std::size_t>(a)].push_back(b);
        ++indegree[static_cast<std::size_t>(b)];
    }
    using Ready = std::pair<int, int>;  // (lowest module index, component)
    std::priority_queue<Ready, std::vector<Ready>, std::greater<>> ready;
    for (std::size_t c = 0; c < nc; ++c)
        if (indegree[c] == 0) ready.push({groups[c].front(), static_cast<int>(c)});
    while (!ready.empty()) {
        const int c = ready.top().second;
        ready.pop();
        Step step;
        step.modules = groups[static_cast<std::size_t>(c)];
        step.group = step.modules.size() > 1 || self[static_cast<std::size_t>(c)];
        s->steps_.push_back(std::move(step));
        for (int d : cnext[static_cast<std::size_t>(c)])
            if (--indegree[static_cast<std::size_t>(d)] == 0)
                ready.push({groups[static_cast<std::size_t>(d)].front(), d});
    }

    // Each cable's source; a cable inside a group that does not run forward
    // in id order carries the previous frame.
    s->feedback_.assign(patch.cables.size(), false);
    for (std::size_t k = 0; k < patch.cables.size(); ++k) {
        const Patch::Cable& c = patch.cables[k];
        const bool loop = component[static_cast<std::size_t>(c.from)] ==
                              component[static_cast<std::size_t>(c.to)] &&
                          s->steps_.size() > 0;
        const bool feedback = loop && c.from >= c.to;
        s->feedback_[k] = feedback;
        Source src{static_cast<int>(k), c.from, c.output, feedback, c.amount};
        ModulePlan& to = s->modules_[static_cast<std::size_t>(c.to)];
        if (c.own) {
            const auto i = static_cast<std::size_t>(c.index);
            if (to.own.size() <= i) to.own.resize(i + 1, Source{.cable = -1});
            to.own[i] = src;
        } else if (c.param) {
            const auto i = static_cast<std::size_t>(c.index);
            if (to.params.empty()) to.params.resize(to.automated.size());
            auto& param = to.params[i];
            param.sources.push_back(src);
            const auto& model = to.instance->type().params()[i];
            param.modulation = to.instance->prepareModulation(i);
            param.octaves = model.unit == sd::ParamModel::Unit::Hertz;
            param.scale = to.instance->params_[i].scale;
            param.low = model.min * param.scale;
            param.high = model.max * param.scale;
        } else
            to.inputs[static_cast<std::size_t>(c.index)].sources.push_back(src);
    }
    for (ModulePlan& m : s->modules_)
        for (InputPlan& in : m.inputs) {
            in.direct = in.sources.size() == 1 && !in.sources.front().feedback;
            if (!in.sources.empty() && !in.direct) in.sum.assign(kPortFrames, 0.0);
        }
    s->findTimekeepers(next);
    s->carry_.assign(patch.cables.size(), {});
    s->carryChannels_.assign(patch.cables.size(), 0);
    s->zero_.assign(2 * kGrid, 0.0);
    s->spare_.assign(kGrid, 0.0);
    s->patch_ = std::move(patch);
    return s;
}

void Schedule::findTimekeepers(const std::vector<std::vector<int>>& next) {
    std::vector<char> driven(modules_.size(), 0);
    std::vector<int> open;
    const auto reach = [&](int m) {
        if (!std::exchange(driven[static_cast<std::size_t>(m)], char{1})) open.push_back(m);
    };
    for (std::size_t m = 0; m < modules_.size(); ++m)
        if (modules_[m].instance && modules_[m].instance->type().id() == host::kTransport)
            reach(static_cast<int>(m));
    while (!open.empty()) {
        const int m = open.back();
        open.pop_back();
        for (const int to : next[static_cast<std::size_t>(m)]) reach(to);
    }
    using Port = sd::PortModel::Signal;
    for (ModulePlan& m : modules_) {
        if (!m.instance || m.bypass) continue;
        const ModuleType& t = m.instance->type();
        const int clock = t.input("clock"), reset = t.input("reset");
        if (clock < 0 || reset < 0 || t.input(clock).signal != Port::Gate ||
            t.input(reset).signal != Port::Gate)
            continue;
        if (std::any_of(t.ports().begin(), t.ports().end(),
                        [](const sd::PortModel& p) { return p.output && p.signal == Port::Audio; }))
            continue;
        const auto& sources = m.inputs[static_cast<std::size_t>(clock)].sources;
        m.driven = std::any_of(sources.begin(), sources.end(), [&](const Source& s) {
            return driven[static_cast<std::size_t>(s.module)] != 0;
        });
        if (!m.driven && !sources.empty()) continue;
        m.clock = clock;
        m.reset = reset;
        m.held.assign(m.outputs.size() * kChannels, 0.0);
        m.idle = m.held;
        m.heldChannels.assign(m.outputs.size(), 1);
    }
}

void Schedule::read(const ModulePlan& m, int frame, std::vector<double>& to) SUPPLE_RT {
    for (std::size_t o = 0; o < m.outputs.size(); ++o)
        for (int c = 0; c < kChannels; ++c) {
            const int k = m.channels[o] == 1 ? 0 : c;
            to[o * kChannels + static_cast<std::size_t>(c)] =
                k < m.channels[o] ? m.outputs[o][static_cast<std::size_t>(k * kGrid + frame)] : 0.0;
        }
}

void Schedule::rewind() SUPPLE_RT {
    const int last = std::max(0, lastFrames_ - 1);
    for (ModulePlan& m : modules_) {
        if (!m.instance) continue;
        if (HostModule* const host = m.instance->host()) host->rewind();
        // One that has not run yet, or began afresh, is at its first step.
        if (m.reset < 0 || m.instance->first_ || !(m.driven || m.instance->record().countsSong))
            continue;
        if (lastFrames_ > 0) {  // else carry() found them
            read(m, last, m.held);
            std::copy(m.channels.begin(), m.channels.end(), m.heldChannels.begin());
        }
        HostContext standing = moments_[m.moment].context;
        standing.transport.playing = standing.grid.playing = false;
        static constexpr double kHigh = 1.0;
        run(m, last, 1, standing, &kHigh);
        read(m, last, m.idle);
        bool plays = false;
        for (std::size_t o = 0; o < m.outputs.size(); ++o)
            for (int c = 0; c < kChannels; ++c)
                plays = plays ||
                        (gate(m, o) && m.idle[o * kChannels + static_cast<std::size_t>(c)] >= 0.5);
        if (plays) {
            m.instance->restart();
            beginBlock(m, standing.position, 1, false);
            run(m, last, 1, standing, zero_.data());
            read(m, last, m.idle);
            m.instance->restart();
        }
        std::copy(m.heldChannels.begin(), m.heldChannels.end(), m.channels.begin());
        std::fill(m.lastChannels.begin(), m.lastChannels.end(), kChannels);
        m.waits = m.rewound = true;
    }
}

bool Schedule::gate(const ModulePlan& m, std::size_t output) SUPPLE_RT {
    return m.instance->type().output(static_cast<int>(output)).signal ==
           sd::PortModel::Signal::Gate;
}

void Schedule::hold(ModulePlan& m, int f0, int n) SUPPLE_RT {
    const auto at = [](std::size_t o, int c)
                        SUPPLE_RT { return o * kChannels + static_cast<std::size_t>(c); };
    // A tick is a step, or a gate that opens. Without a cable so is any new value;
    // with one it may come from the other inputs.
    const script::Input& clock = m.instance->inputMember(m.clock);
    const auto steps = [&](int f) SUPPLE_RT {
        for (int c = 0; m.driven && c < clock.channels(); ++c)
            if (clock[c][f] >= 0.5) return true;
        for (std::size_t o = 0; o < m.outputs.size(); ++o)
            for (int c = 0; c < m.channels[o]; ++c) {
                const double now = m.outputs[o][static_cast<std::size_t>(c * kGrid + f0 + f)];
                const double idle = m.idle[at(o, c)];
                if (gate(m, o) ? now >= 0.5 && idle < 0.5 : !m.driven && now != idle) return true;
            }
        return false;
    };
    int first = 0;
    while (first < n && !steps(first)) ++first;
    m.waits = first == n;
    for (std::size_t o = 0; o < m.outputs.size(); ++o) {
        double* const buffer = m.outputs[o].data() + f0;
        if (gate(m, o)) {
            // A gate that was open closes for a frame, so the first step's rises.
            for (int c = 0; m.rewound && c < m.channels[o]; ++c)
                if (m.held[at(o, c)] >= 0.25) buffer[c * kGrid] = 0.0;
            continue;
        }
        if (m.waits) m.channels[o] = m.heldChannels[o];
        m.lastChannels[o] = std::max(m.lastChannels[o], m.channels[o]);
        for (int c = 0; c < m.channels[o]; ++c)
            std::fill_n(buffer + c * kGrid, first, m.held[at(o, c)]);
    }
    m.rewound = false;
}

const double* Schedule::output(int module, int output) const {
    return modules_[static_cast<std::size_t>(module)]
        .outputs[static_cast<std::size_t>(output)]
        .data();
}
int Schedule::outputChannels(int module, int output) const {
    return modules_[static_cast<std::size_t>(module)].channels[static_cast<std::size_t>(output)];
}

void Schedule::align(const Alignment& alignment) {
    const auto at = [](int index) { return static_cast<std::size_t>(index); };
    moments_.assign(1, Moment{});
    for (std::size_t m = 0; m < modules_.size(); ++m) {
        const std::int64_t late = alignment.input[m];
        auto moment = std::find_if(moments_.begin(), moments_.end(),
                                   [&](const Moment& known) { return known.late == late; });
        if (moment == moments_.end()) moment = moments_.insert(moment, Moment{late, {}});
        modules_[m].late = late;
        modules_[m].moment = static_cast<std::size_t>(moment - moments_.begin());
    }
    taps_.clear();
    for (ModulePlan& m : modules_) m.lines.clear();
    const auto tapOf = [&](const Source& s) -> int {
        const std::int64_t delay = alignment.delay[at(s.cable)];
        if (delay <= 0) return -1;
        auto& lines = modules_[at(s.module)].lines;
        auto line = std::find_if(lines.begin(), lines.end(),
                                 [&](const Line& known) { return known.output == s.output; });
        if (line == lines.end()) {
            line = lines.insert(line, Line{});
            line->output = s.output;
        }
        for (const int known : line->taps)
            if (taps_[at(known)].delay == delay) return known;
        taps_.push_back({delay, std::vector<double>(kPortFrames, 0.0), 1});
        line->taps.push_back(static_cast<int>(taps_.size()) - 1);
        return line->taps.back();
    };
    for (ModulePlan& m : modules_) {
        for (InputPlan& in : m.inputs)
            for (Source& s : in.sources) s.tap = tapOf(s);
        for (ParamPlan& param : m.params)
            for (Source& s : param.sources) s.tap = tapOf(s);
        for (Source& s : m.own)
            if (s.cable >= 0) s.tap = tapOf(s);
    }
    for (ModulePlan& m : modules_)
        for (Line& line : m.lines) {
            std::int64_t longest = 0;
            for (const int tap : line.taps) longest = std::max(longest, taps_[at(tap)].delay);
            // Behind the longest wait: the rest of its grid interval, and the
            // block that is being written.
            const auto frames = static_cast<std::size_t>(
                std::bit_ceil(static_cast<std::uint64_t>(longest) + 2 * std::uint64_t{kGrid}));
            line.samples.assign(frames * kChannels, 0.0);
            line.channels.assign(frames, 0);
        }
}

void Schedule::carry(Schedule& previous) SUPPLE_RT {
    const auto before = [&](std::size_t module) SUPPLE_RT -> ModulePlan* {
        const auto& known = previous.patch_.modules;  // in id order
        const auto id = patch_.modules[module].id;
        const auto at = std::lower_bound(known.begin(), known.end(), id,
                                         [](const auto& m, auto want) { return m.id < want; });
        return at == known.end() || at->id != id
                   ? nullptr
                   : &previous.modules_[static_cast<std::size_t>(at - known.begin())];
    };
    for (std::size_t m = 0; m < modules_.size(); ++m) {
        ModulePlan* const was = before(m);
        if (!was) continue;
        if (ModulePlan& now = modules_[m];
            now.reset >= 0 && was->reset >= 0 && now.instance == was->instance) {
            if (previous.lastFrames_ > 0) {
                read(*was, previous.lastFrames_ - 1, now.held);
                std::copy(was->channels.begin(), was->channels.end(), now.heldChannels.begin());
            } else {
                std::swap(now.held, was->held);
                std::swap(now.heldChannels, was->heldChannels);
            }
            std::swap(now.idle, was->idle);
            now.waits = was->waits;
            now.rewound = was->rewound;
        }
        for (Line& line : modules_[m].lines)
            for (Line& old : was->lines)
                if (old.output == line.output && old.channels.size() == line.channels.size()) {
                    std::swap(line.samples, old.samples);
                    std::swap(line.channels, old.channels);
                    line.written = old.written;
                }
    }
    for (std::size_t k = 0; k < feedback_.size(); ++k) {
        if (!feedback_[k]) continue;
        const auto from = static_cast<std::size_t>(patch_.cables[k].from);
        const ModulePlan* const was = before(from);
        const auto output = static_cast<std::size_t>(patch_.cables[k].output);
        if (!was || output >= was->outputs.size()) continue;
        if (previous.lastFrames_ > 0) {
            keep(k, *was, output, previous.lastFrames_);
        } else {  // it has not run: what it was handed itself
            const Patch& old = previous.patch_;
            for (std::size_t j = 0; j < old.cables.size(); ++j) {
                if (!previous.feedback_[j] || old.cables[j].output != patch_.cables[k].output ||
                    &previous.modules_[static_cast<std::size_t>(old.cables[j].from)] != was)
                    continue;
                carry_[k] = previous.carry_[j];
                carryChannels_[k] = previous.carryChannels_[j];
                break;
            }
        }
        // What the cable feeds is as wide in the first frame, which comes before `from` has run.
        modules_[from].channels[output] = was->channels[output];
    }
}

void Schedule::keep(std::size_t cable, const ModulePlan& from, std::size_t output,
                    int frames) SUPPLE_RT {
    const int channels = from.channels[output];
    carryChannels_[cable] = channels;
    for (int c = 0; c < channels; ++c)
        carry_[cable][static_cast<std::size_t>(c)] =
            from.outputs[output][static_cast<std::size_t>(c * kGrid + frames - 1)];
}

void Schedule::wait(ModulePlan& m, int phase, int n) SUPPLE_RT {
    for (Line& line : m.lines) {
        const auto frames = static_cast<std::int64_t>(line.channels.size());
        const auto slot = [frames](std::int64_t frame)
                              SUPPLE_RT { return static_cast<std::size_t>(frame & (frames - 1)); };
        const auto channel = [&](int c) SUPPLE_RT { return line.samples.data() + c * frames; };
        const std::int64_t now = line.written;
        const int width = m.channels[static_cast<std::size_t>(line.output)];
        const double* played = m.outputs[static_cast<std::size_t>(line.output)].data();
        for (int f = 0; f < n; ++f) line.channels[slot(now + f)] = static_cast<std::uint8_t>(width);
        for (int c = 0; c < width; ++c)
            for (int f = 0; f < n; ++f) channel(c)[slot(now + f)] = played[c * kGrid + f];
        line.written = now + n;
        for (const int index : line.taps) {
            Tap& tap = taps_[static_cast<std::size_t>(index)];
            // As many channels as the output had anywhere in what is this grid
            // interval for the tap: the same however the host splits it. A
            // channel is 0 in the frames in which the output did not have it.
            const auto had = [&](std::int64_t frame) SUPPLE_RT {
                return frame < 0 ? 0 : static_cast<int>(line.channels[slot(frame)]);
            };
            const std::int64_t interval = now - phase - tap.delay;
            int fewest = kChannels, most = 1;
            for (std::int64_t frame = interval; frame < std::min(interval + kGrid, now + n);
                 ++frame) {
                fewest = std::min(fewest, had(frame));
                most = std::max(most, had(frame));
            }
            tap.channels = most;
            const std::int64_t first = now - tap.delay;
            for (int c = 0; c < most; ++c) {
                double* to = tap.samples.data() + c * kGrid;
                for (int f = 0; f < n; ++f)
                    to[f] = c < fewest || c < had(first + f) ? channel(c)[slot(first + f)] : 0.0;
            }
        }
    }
}

Schedule::Signal Schedule::signal(const Source& s) const SUPPLE_RT {
    if (s.tap >= 0) {
        const Tap& tap = taps_[static_cast<std::size_t>(s.tap)];
        return {tap.samples.data(), tap.channels};
    }
    const ModulePlan& src = modules_[static_cast<std::size_t>(s.module)];
    const auto o = static_cast<std::size_t>(s.output);
    return {src.outputs[o].data(), src.channels[o]};
}

double Schedule::value(const Source& s, int c, int f) const SUPPLE_RT {
    if (s.feedback && f == 0) {
        const int ch = carryChannels_[static_cast<std::size_t>(s.cable)];
        const int k = ch == 1 ? 0 : c;
        return k < ch ? carry_[static_cast<std::size_t>(s.cable)][static_cast<std::size_t>(k)]
                      : 0.0;
    }
    const Signal from = signal(s);
    const int k = from.channels == 1 ? 0 : c;
    if (k >= from.channels) return 0.0;
    return from.samples[k * kGrid + (s.feedback ? f - 1 : f)];
}

double Schedule::own(int module, int index, int frame, int channel) const SUPPLE_RT {
    const auto& own = modules_[static_cast<std::size_t>(module)].own;
    if (static_cast<std::size_t>(index) >= own.size()) return 0.0;
    const Source& s = own[static_cast<std::size_t>(index)];
    if (s.cable < 0) return 0.0;
    // As into a knob: a mono output reaches every channel, one with several only those.
    const int channels = signal(s).channels;
    if (channels > 1 && channel >= channels) return 0.0;
    const double x = s.amount * value(s, channels > 1 ? channel : 0, frame);
    return std::isfinite(x) ? std::clamp(x, -1.0, 1.0) : 0.0;
}

double HostContext::own(int index, int frame, int channel) const SUPPLE_RT {
    return schedule ? schedule->own(module, index, first + frame, channel) : 0.0;
}

void Schedule::beginBlock(ModulePlan& m, std::int64_t grid, int frames,
                          bool sampleAutomation) SUPPLE_RT {
    if (!m.instance) return;
    Instance& in = *m.instance;
    if (sampleAutomation) {
        for (const auto& [index, curve] : m.automation)
            m.automated[static_cast<std::size_t>(index)] = curve->at(grid, m.late);
    }
    const bool changed = in.beginParams(m.automated, frames);
    if (!changed || in.host() || m.bypass || in.status().silent.load(std::memory_order_relaxed))
        return;
    if (auto hook = in.type().code()->update()) {
        sd::CurrentScope scope(&in.record());
        in.record().budget = kHookBudget;
        hook(&in.record(), in.self());
    }
}

void Schedule::run(ModulePlan& m, int f0, int n, const HostContext& ctx,
                   const double* reset) SUPPLE_RT {
    if (!m.instance) return;
    Instance& in = *m.instance;
    int width = 1;
    for (std::size_t k = 0; k < m.inputs.size(); ++k) {
        InputPlan& ip = m.inputs[k];
        script::Input& port = in.inputMember(static_cast<int>(k));
        if (ip.sources.empty()) {
            sd::PortBinding::bindInput(port, ip.normal.data() + f0, zero_.data(), 0, 0, n);
            continue;
        }
        if (ip.direct) {
            const Signal from = signal(ip.sources.front());
            sd::PortBinding::bindInput(port, from.samples + f0, zero_.data(),
                                       from.channels == 1 ? 0 : kGrid, from.channels, n);
            width = std::max(width, from.channels);
            continue;
        }
        int ch = 0;
        for (const Source& s : ip.sources) ch = std::max(ch, signal(s).channels);
        ch = std::max(ch, 1);
        for (int c = 0; c < ch; ++c)
            for (int f = f0; f < f0 + n; ++f) {
                double x = 0.0;
                for (const Source& s : ip.sources) x += value(s, c, f);
                ip.sum[static_cast<std::size_t>(c * kGrid + f)] = x;
            }
        sd::PortBinding::bindInput(port, ip.sum.data() + f0, zero_.data(), ch == 1 ? 0 : kGrid, ch,
                                   n);
        width = std::max(width, ch);
    }
    if (reset) {
        script::Input& clock = in.inputMember(m.clock);
        sd::PortBinding::bindInput(clock, zero_.data(), zero_.data(), 0, clock.channels(), n);
        // Without a cable, as none asks for it: a module whose Reset also clears what was played
        // into it can tell the two apart.
        sd::PortBinding::bindInput(in.inputMember(m.reset), reset, zero_.data(), 0, 0, n);
    }
    // A reused instance can enter a schedule without its old cables.
    // Otherwise leave ordinary, uncabled blocks entirely on their base values.
    if (m.params.empty() && in.modulated_) {
        for (auto& state : in.params_)
            sd::ParamBinding::setModulation(*state.member, nullptr, 0, 0);
    }
    in.modulated_ = !m.params.empty();
    if (n == 1) in.bindGlides(f0, 1);  // feedback groups take one frame at a time
    for (std::size_t i = 0; i < m.params.size(); ++i) {
        ParamPlan& pp = m.params[i];
        script::Param& p = in.paramMember(static_cast<int>(i));
        if (!pp.modulation) {
            sd::ParamBinding::setModulation(p, nullptr, 0, 0);
            continue;
        }
        const double* glide = in.params_[i].ramp();
        int ch = 0;
        for (const Source& s : pp.sources) ch = std::max(ch, signal(s).channels);
        ch = std::max(ch, 1);
        double* mod = pp.modulation;
        for (int c = 0; c < ch; ++c)
            for (int f = f0; f < f0 + n; ++f) {
                double x = 0.0;
                for (const Source& s : pp.sources) x += s.amount * value(s, c, f);
                const double base = glide ? glide[f] : p.value();
                const double v = pp.octaves ? base * std::exp2(x) : base + x * pp.scale;
                mod[c * kGrid + f] = std::isfinite(v) ? std::clamp(v, pp.low, pp.high) : base;
            }
        sd::ParamBinding::setModulation(p, mod + f0, kGrid, ch);
        pp.channels = ch;
        width = std::max(width, ch);
    }
    in.record().channels = width;
    for (std::size_t o = 0; o < m.outputs.size(); ++o) {
        double* buf = m.outputs[o].data();
        const int clear = std::min(kChannels, std::max(width, m.lastChannels[o]));
        for (int c = 0; c < clear; ++c) std::fill_n(buf + c * kGrid + f0, n, 0.0);
        sd::PortBinding::bindOutput(in.outputMember(static_cast<int>(o)), buf + f0, spare_.data(),
                                    kGrid, width, n);
    }
    if (m.bypass) {
        // Each output takes the first input of its kind not passed already.
        std::fill(m.passed.begin(), m.passed.end(), 0);
        const ModuleType& t = in.type();
        for (std::size_t o = 0; o < m.outputs.size(); ++o) {
            const sd::PortModel& out = t.output(static_cast<int>(o));
            for (std::size_t k = 0; k < m.inputs.size(); ++k) {
                if (m.passed[k] || t.input(static_cast<int>(k)).signal != out.signal) continue;
                m.passed[k] = 1;
                const script::Input& port = in.inputMember(static_cast<int>(k));
                const int ch = std::max(1, port.channels());
                script::Output& dst = in.outputMember(static_cast<int>(o));
                dst.setChannels(ch);
                for (int c = 0; c < ch; ++c)
                    for (int f = 0; f < n; ++f) dst[c][f] = port[c][f];
                break;
            }
        }
    } else if (HostModule* host = in.host()) {
        HostContext c = ctx;
        c.instance = &in;
        c.frames = n;
        c.offset = ctx.offset + f0;
        c.position = ctx.position + f0;
        c.grid.offset = ctx.grid.offset + f0;
        c.schedule = this;
        c.module = static_cast<int>(&m - modules_.data());
        c.first = f0;
        host->process(c);
    } else if (!in.status().silent.load(std::memory_order_relaxed)) {
        if (auto process = in.type().code()->processFrames()) {
            sd::Instance& record = in.record();
            const std::uint32_t before =
                record.status.budgetExceeded.load(std::memory_order_relaxed);
            // transport() as ever: the call's start, which a feedback
            // group's per-frame calls share; gridTransport() exact.
            record.transport = ctx.transport;
            record.gridTransport = ctx.grid;
            record.gridTransport.offset = ctx.grid.offset + f0;  // a feedback group's frame
            record.countsSong = false;
            {
                sd::CurrentScope scope(&record);
                record.budget = kFrameBudget * n;
                process(&record, in.self(), n);
            }
            if (record.status.budgetExceeded.load(std::memory_order_relaxed) != before) {
                // Stopped by its budget: silent until reset or reloaded.
                record.status.silent.store(true, std::memory_order_relaxed);
                for (std::size_t o = 0; o < m.outputs.size(); ++o)
                    for (int c = 0; c < kChannels; ++c)
                        std::fill_n(m.outputs[o].data() + c * kGrid + f0, n, 0.0);
            }
        }
    }
    for (std::size_t o = 0; o < m.outputs.size(); ++o) {
        m.channels[o] = sd::PortBinding::channels(in.outputMember(static_cast<int>(o)));
        m.lastChannels[o] = std::max(m.channels[o], width);
        for (int c = 0; c < m.channels[o]; ++c) clean(m.outputs[o].data() + c * kGrid + f0, n);
    }
    if (m.waits && !reset) hold(m, f0, n);
}

void Schedule::bindWholeBlock(ModulePlan& m, int n) SUPPLE_RT {
    if (!m.instance) return;
    m.instance->bindGlides(0, n);
    for (std::size_t i = 0; i < m.params.size(); ++i)
        if (const ParamPlan& pp = m.params[i]; pp.modulation)
            sd::ParamBinding::setModulation(m.instance->paramMember(static_cast<int>(i)),
                                            pp.modulation, kGrid, pp.channels);
}

void Schedule::restart() SUPPLE_RT {
    for (ModulePlan& m : modules_) {
        for (auto& out : m.outputs) std::fill(out.begin(), out.end(), 0.0);
        std::fill(m.channels.begin(), m.channels.end(), 1);
        std::fill(m.lastChannels.begin(), m.lastChannels.end(), kChannels);
        for (Line& line : m.lines) line.written = 0;
        m.waits = m.rewound = false;
    }
    for (auto& carried : carry_) carried.fill(0.0);
    std::fill(carryChannels_.begin(), carryChannels_.end(), 0);
    // The next block samples every automation curve, even mid-grid.
    expected_ = INT64_MIN;
    lastFrames_ = 0;
}

void Schedule::process(std::int64_t position, int frames, Clock& clock) SUPPLE_RT {
    if (frames <= 0) return;
    int done = 0;
    while (done < frames) {
        const std::int64_t pos = position + done;
        const int phase = static_cast<int>(((pos % kGrid) + kGrid) % kGrid);
        const int n = std::min(frames - done, kGrid - phase);
        for (Moment& moment : moments_) {
            HostContext& ctx = moment.context;
            ctx.frames = n;
            ctx.offset = done;
            ctx.position = pos;
            // The transport at the call's start, as transport() has always
            // given it (a module's saved source computes from it), and at the
            // grid interval's start with how far into it this call starts, from
            // which a frame's song position is computed alike however host
            // blocks split the interval (gridTransport()).
            ctx.transport = clock.callTransport(pos, moment.late);
            ctx.grid = clock.transport(pos - phase, moment.late);
            ctx.grid.offset = phase;
        }
        // Host blocks may split one grid interval into several calls. Keep
        // its sampled automation target while smoothing still advances every
        // frame. A first call or locate samples the grid containing its start.
        const bool sampleAutomation =
            phase == 0 || lastFrames_ == 0 || (done == 0 && position != expected_);
        for (ModulePlan& m : modules_) beginBlock(m, pos - phase, n, sampleAutomation);
        for (const Step& step : steps_) {
            const auto play = [&](int module, int first, int count) SUPPLE_RT {
                ModulePlan& m = modules_[static_cast<std::size_t>(module)];
                run(m, first, count, moments_[m.moment].context);
            };
            if (!step.group) {
                play(step.modules.front(), 0, n);
            } else {
                for (int f = 0; f < n; ++f)
                    for (int mi : step.modules) play(mi, f, 1);
                // Only feedback groups bind one-frame slices: telemetry reads the
                // whole block's last frame.
                for (int mi : step.modules)
                    bindWholeBlock(modules_[static_cast<std::size_t>(mi)], n);
            }
            for (int mi : step.modules) wait(modules_[static_cast<std::size_t>(mi)], phase, n);
        }
        for (std::size_t k = 0; k < feedback_.size(); ++k)
            if (feedback_[k])
                keep(k, modules_[static_cast<std::size_t>(patch_.cables[k].from)],
                     static_cast<std::size_t>(patch_.cables[k].output), n);
        for (ModulePlan& m : modules_) {
            if (!m.instance) continue;
            for (std::size_t o = 0; o < m.outputs.size(); ++o)
                sd::PortBinding::bindOutput(m.instance->outputMember(static_cast<int>(o)),
                                            m.outputs[o].data(), spare_.data(), kGrid,
                                            m.channels[o], n);
            m.instance->observe(n);
            m.instance->publish(n);
        }
        lastFrames_ = n;
        done += n;
    }
    expected_ = position + frames;
}

}  // namespace supple::rack
