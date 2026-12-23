// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// clap-reset-check <plugin.clap> [plugin-id] [--stepped]
//
// CLAP's contract: reset() clears all processing state (filters, oscillators,
// envelopes, LFOs, smoothers, delay lines) and keeps the parameter values. The
// sandbox and the engine reuse one instance across renders, so a render must
// depend only on the state set for it, never on the render before it.
//
// This drives the real host library the way host/sandbox/src/render.cpp does
// (reset(), flush the queued parameter changes, start, process a whole second,
// stop) and requires two renders that end in the same state to be
// bit-identical:
//
//   A: state S1, activate, render 1 s; state S2, reset(), render 1 s
//   B: fresh instance, state S2, activate, render 1 s
//
// A's second render and B's render must match exactly, at block 256 and again
// at block 64, and so must the read-only values each reports at its end (its
// meters and readouts, which a reset must clear of the render before).
//
// An activation starts afresh too: at block 256, A is activated again as it
// is, then goes back to S1, plays a second activated at another sample rate,
// and activated again at the first rate in S2 must once more match B. Each
// render leaves the sustain pedal down and the pitch wheel up as it ends.
// Every stock plugin registers this as plugin.<id>.reset.
//
// --stepped also moves every writable stepped parameter (switches, choices)
// off its default, the same way in S1 and S2, for a plugin whose default
// state leaves its processing switched off (an EQ with every band off). A
// switch that silences the plugin by itself (a mute) stays at its default,
// since the reference render has to carry signal. A sidechain, disconnected
// in the default run, has a signal in the stepped run. Choosing both an
// external source and key monitoring would otherwise audition a missing cable.
// Exit 0 = every plugin in the file passed.
#include <clap/clap.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>

#include "clap_tool.h"

using namespace supple;
using tool::kSampleRate;
using tool::Timed;

namespace {

constexpr double kOtherRate = 44100.0;

// An instrument needs notes; the exact figure does not matter as long as both
// renders are given the same one. A pair low down too, where a drum map's
// kick and snare are (GM's 36 and 38), for a plugin that plays only there.
std::vector<Timed> makeNotes() {
    std::vector<Timed> events = {
        {0, tool::note(true, 60, -1)},     {24000, tool::note(false, 60, -1)},
        {24000, tool::note(true, 67, -1)}, {47998, tool::note(false, 67, -1)},
        {0, tool::note(true, 38, -1)},     {24000, tool::note(false, 38, -1)},
        {24000, tool::note(true, 36, -1)}, {47998, tool::note(false, 36, -1)}};
    for (const auto& [status, one, two] : {std::array<int, 3>{0xB0, 64, 127}, {0xE0, 0, 112}}) {
        host::Event e;
        e.kind = host::Event::Kind::Midi;
        e.midi[0] = static_cast<std::uint8_t>(status);
        e.midi[1] = static_cast<std::uint8_t>(one);
        e.midi[2] = static_cast<std::uint8_t>(two);
        events.push_back({47999, e});
    }
    tool::sortEvents(events);
    return events;
}

struct Capture : tool::Capture {
    std::vector<double> readouts;  // every read-only parameter, as the render ends
};

// One "render" in the sandbox's sense: reset, deliver the queued parameter
// changes, start, process a second, stop. The output is the block stream the
// plugin produced, latency included (identical for both instances). Without
// `reset`, just after an activation: a host need not reset what it has only
// just activated.
Capture renderSecond(host::Instance& in, const tool::Stimulus& stimulus, std::uint32_t block,
                     const std::vector<Timed>& events, bool reset = true) {
    if (reset) in.reset();
    in.flushParams();
    Capture out{tool::render(in, stimulus, events, {block}), {}};
    for (const auto& p : in.params())
        if (p.flags & CLAP_PARAM_IS_READONLY)
            out.readouts.push_back(in.paramValue(p.id).valueOr(0.0));
    return out;
}

// The first read-only value the two captures report differently, or -1.
int firstReadoutDifference(const Capture& a, const Capture& b) {
    if (a.readouts.size() != b.readouts.size()) return 0;
    for (std::size_t i = 0; i < a.readouts.size(); ++i)
        if (a.readouts[i] != b.readouts[i]) return static_cast<int>(i);
    return -1;
}

// Whether a render of S2 is the reference's; `detail` says where not.
bool matches(const Capture& c, const Capture& reference, const char* when, std::string& detail) {
    if (!c.ok) {
        detail += std::string("; the S2 render ") + when + " reported a processing error";
        return false;
    }
    const auto differing = c.firstDifference(reference);
    if (differing >= 0) {
        detail += std::string("; the S2 render ") + when + " differs from sample " +
                  std::to_string(differing);
        return false;
    }
    const int readout = firstReadoutDifference(c, reference);
    if (readout >= 0) {
        detail += std::string("; the S2 render ") + when + " ends with read-only value " +
                  std::to_string(readout) + " different";
        return false;
    }
    return true;
}

bool stepped = false;  // --stepped

bool connectKey(host::Instance& in) {
    return !stepped || in.sidechainChannels() == 0 || in.setSidechainActive(true).ok();
}

std::vector<host::ParamInfo> paramsOf(host::Instance& in, bool wantStepped) {
    auto params = tool::writableParams(in, false);
    std::erase_if(params, [&](const host::ParamInfo& p) {
        return ((p.flags & CLAP_PARAM_IS_STEPPED) != 0) != wantStepped;
    });
    return params;
}

// The next step up from a stepped parameter's default, or the one below at the top.
double nextStep(const host::ParamInfo& p) {
    const double up = std::round(p.def) + 1.0;
    return up <= p.max ? up : std::max(p.min, std::round(p.def) - 1.0);
}

// A value this parameter's default is not, so that the "before" state is
// genuinely different from the "after" state.
double nonDefaultValue(const host::ParamInfo& p) {
    for (double fraction : {0.25, 0.75, 0.5}) {
        const double v = p.min + (p.max - p.min) * fraction;
        if (v != p.def) return v;
    }
    return p.def;  // min == max: nothing to vary
}

// Whether moving this one parameter alone to `value` silences the plugin. It builds a fresh
// instance and renders a second for each parameter, which dominates the run of a plugin with many
// switches and choices (Pollard's 82 cost 164 instances, each decoding its samples), so the
// answers are kept per parameter in `known` and the second block size reuses the first's. Whether
// one parameter mutes a plugin does not depend on the host's block: the block-size check
// (clap-block-check) is what pins that.
using Silences = std::map<std::uint32_t, bool>;

bool silences(const host::PluginInfo& info, std::uint32_t block, const host::ParamInfo& p,
              double value, const tool::Stimulus& stimulus, const std::vector<Timed>& notes) {
    auto in = host::Instance::create(info, {});
    if (!in || !connectKey(**in) || !(*in)->activate(kSampleRate, 1, block).ok() ||
        !(*in)->setParam(p.id, value).ok())
        return false;
    const Capture c = renderSecond(**in, stimulus, block, notes);
    return c.ok && c.peak() <= 0.0;
}

bool applyAll(host::Instance& in, const std::vector<host::ParamInfo>& params,
              const std::vector<double>& values, std::string& error) {
    for (std::size_t i = 0; i < params.size(); ++i) {
        auto status = in.setParam(params[i].id, values[i]);
        if (!status.ok()) {
            error = params[i].name + ": " + status.error().toString();
            return false;
        }
    }
    return true;
}

// Compares the two instances at one block size. `detail` carries what the
// comparison actually covered (parameter count, peaks, the first differing
// sample) so a failure can be read without reproducing it.
bool compareAtBlock(const host::PluginInfo& info, std::uint32_t block, int pass, Silences& known,
                    std::string& detail) {
    const tool::Stimulus stimulus(static_cast<std::int64_t>(kSampleRate));

    auto a = host::Instance::create(info, {});
    auto b = host::Instance::create(info, {});
    if (!a || !b) {
        detail = "create failed";
        return false;
    }
    if ((*a)->audioOutputChannels() < 1 || (*b)->audioOutputChannels() < 1) {
        detail = "the plugin has no audio output";
        return false;
    }
    const auto params = paramsOf(**a, false);
    const auto steps = stepped ? paramsOf(**a, true) : std::vector<host::ParamInfo>{};
    // An instrument (or anything with no audio input) is only driven by notes.
    const auto notes = tool::wantsNotes(info, **a) ? makeNotes() : std::vector<Timed>{};

    // S1 moves every continuous parameter off its default; S2 is the default
    // state a fresh instance already holds, so the reference render is the
    // plugin's own normal state (an audible one, whatever the plugin is).
    std::vector<double> s1, s2;
    s1.reserve(params.size());
    s2.reserve(params.size());
    bool differ = false;
    for (const auto& p : params) {
        s1.push_back(nonDefaultValue(p));
        s2.push_back(std::clamp(p.def, p.min, p.max));
        differ = differ || s1.back() != s2.back();
    }

    std::vector<double> moved;
    for (const auto& p : steps) {
        const double v = nextStep(p);
        auto seen = known.find(p.id);
        if (seen == known.end())
            seen = known.emplace(p.id, silences(info, block, p, v, stimulus, notes)).first;
        moved.push_back(seen->second ? std::clamp(p.def, p.min, p.max) : v);
    }

    // Switches first, while inactive: some (oversampling, a lookahead) take
    // effect only as the plugin is activated.
    std::string error;
    const auto activateWith = [&](host::Instance& in, double rate,
                                  const std::vector<double>& values) {
        in.deactivate();
        if (!connectKey(in)) {
            detail += "sidechain activation failed";
            return false;
        }
        if (!applyAll(in, params, values, error)) {
            detail += "setParam failed: " + error;
            return false;
        }
        const auto status = in.activate(rate, 1, block);
        if (!status.ok()) detail += "activate failed: " + status.error().toString();
        return status.ok();
    };
    if (!applyAll(**a, steps, moved, error) || !applyAll(**b, steps, moved, error)) {
        detail = "setParam failed: " + error;
        return false;
    }
    if (!activateWith(**a, kSampleRate, s1) || !activateWith(**b, kSampleRate, s2)) return false;
    const Capture before = renderSecond(**a, stimulus, block, notes);
    if (!before.ok) {
        detail = "the first render reported a processing error";
        return false;
    }
    if (!applyAll(**a, params, s2, error)) {
        detail = "setParam failed: " + error;
        return false;
    }
    const Capture afterReset = renderSecond(**a, stimulus, block, notes);
    const Capture fresh = renderSecond(**b, stimulus, block, notes);
    if (!fresh.ok) {
        detail = "the reference render reported a processing error";
        return false;
    }

    char summary[256];
    std::snprintf(summary, sizeof(summary),
                  "[pass %d block %u] %zu continuous params, %zu stepped moved, peaks %.9g/%.9g",
                  pass, block, params.size(), steps.size(), afterReset.peak(), fresh.peak());
    detail = summary;

    // Guard against a comparison that proves nothing: the reference has to
    // carry signal, and moving every parameter off its default has to be
    // audible somewhere in the render. A plugin that only listens (an
    // analyser) sounds the same in any state; its readouts, which keep what
    // the render before heard unless a reset clears it, are the comparison.
    if (fresh.peak() <= 0.0) {
        detail += "; the reference render is silent";
        return false;
    }
    if (differ && before.firstDifference(fresh) < 0 && fresh.readouts.empty()) {
        detail += "; the S1 and S2 renders are identical, so the comparison proves nothing";
        return false;
    }

    if (!matches(afterReset, fresh, "after reset", detail)) return false;
    if (pass > 0) return true;

    if (!activateWith(**a, kSampleRate, s2)) return false;
    if (!matches(renderSecond(**a, stimulus, block, notes, false), fresh, "activated as it was",
                 detail))
        return false;
    if (!activateWith(**a, kOtherRate, s1)) return false;
    renderSecond(**a, stimulus, block, notes);
    if (!activateWith(**a, kSampleRate, s2)) return false;
    return matches(renderSecond(**a, stimulus, block, notes, false), fresh, "activated again",
                   detail);
}

void testPlugin(const host::PluginInfo& info) {
    Silences known;  // shared by the two passes
    for (int pass = 0; pass < 2; ++pass) {
        const std::uint32_t block = pass == 0 ? 256u : 64u;
        std::string detail;
        const bool ok = compareAtBlock(info, block, pass, known, detail);
        std::string what =
            "a render depends only on the state set for it (block " + std::to_string(block) + ")";
        if (!detail.empty()) what += ": " + detail;
        tool::check(ok, what);
    }
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    const auto flag = std::find(args.begin(), args.end(), "--stepped");
    stepped = flag != args.end();
    if (stepped) args.erase(flag);
    return tool::checkPlugins("clap-reset-check", args, testPlugin);
}
