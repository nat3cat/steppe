// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/lua/source.h>
#include "compiler.h"
#include "harmonic_edit.h"
#include "observer.h"

namespace supple::music {
namespace {
using detail::Harmonics;
using detail::Inspector;
using detail::Node;
using detail::Op;
using detail::Plan;
using detail::StageToken;
struct Choice {
    Op op;
    std::string_view name;
};

std::span<const Choice> family(const Node& n) {
    static constexpr Choice oscillators[] = {
        {Op::Sine, "sine"}, {Op::Triangle, "triangle"}, {Op::Saw, "saw"}, {Op::Square, "square"}};
    static constexpr Choice filters[] = {{Op::Lowpass, "lowpass"}, {Op::Highpass, "highpass"}};
    static constexpr Choice resonant[] = {{Op::ResonantLowpass, "lowpass"},
                                          {Op::Bandpass, "bandpass"},
                                          {Op::ResonantHighpass, "highpass"}};
    // A two-argument bandpass supplies Q=1 internally. Dropping it would
    // also change the number of inlets and the order of the filter.
    if (n.implicitQ) return {};
    for (auto group : {std::span<const Choice>(oscillators), std::span<const Choice>(filters),
                       std::span<const Choice>(resonant)})
        for (auto c : group)
            if (c.op == n.op) return group;
    return {};
}

using lua::source::Token;
constexpr std::size_t kTrials = 4;
std::vector<Token> calls(std::string_view source, int line, std::string_view name) {
    using lua::source::Kind;
    std::vector<Token> result;
    lua::source::Scanner scan(source);
    std::optional<Token> pending;
    std::string_view previous;
    while (auto t = scan.next()) {
        if (t->kind == Kind::Comment || t->kind == Kind::LongComment) continue;
        auto text = source.substr(t->begin, t->end - t->begin);
        if (pending && text == "(") result.push_back(*pending);
        if (result.size() > kTrials || t->loc.line > line) break;
        pending.reset();
        if (t->loc.line == line && t->kind == Kind::Name && text == name && previous != "." &&
            previous != ":" && previous != "function")
            pending = *t;
        previous = text;
    }
    return result;
}

// Check the graph *before* identical expressions are shared. Two adjacent
// sine(pitch) calls can be one oscillator in the player. Changing one can
// legitimately split that oscillator or make it join a different one.
bool exact(const Plan& a, const Plan& b, int id, Op op, const Harmonics* shape,
           std::span<const StageToken> changes) {
    const auto& nodes = a.wiring->nodes;
    if (nodes.size() != b.wiring->nodes.size() || a.voices.size() != b.voices.size() ||
        a.score.events.size() != b.score.events.size() || !detail::samePerformance(a, b))
        return false;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        auto expected = nodes[i];
        const bool target = static_cast<int>(i) == id || static_cast<int>(i) == nodes[id].partner;
        if (target) expected.op = op;
        const auto& actual = b.wiring->nodes[i];
        if (expected.op == Op::Harmonics) {
            if (actual.op != Op::Harmonics) return false;
            // Identical spectra share a table. An edit can split or
            // reunite them and renumber every later table in the plan.
            const auto& wanted =
                target && shape ? *shape : a.spectra[static_cast<std::size_t>(expected.x)];
            if (wanted != b.spectra[static_cast<std::size_t>(actual.x)]) return false;
            expected.x = actual.x;
        }
        if (expected != actual) return false;
    }
    for (std::size_t i = 0; i < a.voices.size(); ++i)
        if (a.voices[i].original != b.voices[i].original) return false;
    for (std::size_t i = 0; i < a.score.events.size(); ++i) {
        auto e = a.score.events[i];
        const auto column = e.column;
        for (const auto& [at, after] : changes)
            if (e.line == at.loc.line && column > at.loc.column)
                e.column += static_cast<int>(after.size()) - static_cast<int>(at.end - at.begin);
        if (e != b.score.events[i]) return false;
    }
    return true;
}

void countUses(const Plan& plan, int id, StageEdit& edit) {
    const auto& nodes = plan.wiring->nodes;
    std::vector<bool> changed(nodes.size());
    changed[id] = true;
    if (nodes[id].partner >= 0) changed[nodes[id].partner] = true;
    for (std::size_t i = 0; i < nodes.size(); ++i)
        for (int child : nodes[i].inputs())
            if (child >= 0 && changed[child]) changed[i] = true;
    const auto uses = [&](int voice) { return bool(changed[plan.voices[voice].original]); };
    for (const auto& [name, voice] : plan.instruments)
        if (uses(voice)) edit.instruments.push_back(name);
    for (int voice : plan.eventVoice)
        if (uses(voice)) ++edit.events;
}
}  // namespace

bool TraceStage::hasWeightList(std::string_view source) const {
    if (harmonics.empty() || harmonics.size() > Harmonics::kMax) return false;
    const auto sites = calls(source, line, "harmonics");
    if (sites.size() > kTrials) return false;
    // With no change requested the literal reader checks just the shape.
    Harmonics h;
    h.count = static_cast<int>(harmonics.size());
    for (const auto& site : sites)
        if (detail::harmonicTokens(source, site, h, h)) return true;
    return false;
}

std::vector<std::string> detail::alternatives(const Node& n) {
    std::vector<std::string> names;
    for (auto c : family(n))
        if (c.op != n.op) names.emplace_back(c.name);
    return names;
}

namespace {
Result<StageTrial> changeStage(std::string_view source, const Context& context,
                               const Strike& strike, std::string_view address,
                               std::string_view operation, std::span<const HarmonicLevel> levels,
                               const std::function<bool()>& cancelled) {
    // Compare what is written. A temporary word can otherwise mask a
    // change to the selected event. Apply it only to the proven trial.
    auto written = context;
    written.tryWord.reset();
    auto original = compile(source, written, cancelled);
    if (!original) return original.error();
    auto id = detail::stageOrigin(*original, strike, address);
    if (!id) return id.error();
    const auto& a = Inspector::plan(*original);
    const auto& n = a.wiring->nodes[*id];
    std::string_view name;
    auto op = n.op;
    for (auto c : family(n)) {
        if (c.op == n.op) name = c.name;
        if (c.name == operation) op = c.op;
    }
    std::optional<Harmonics> shape;
    if (operation == "harmonics" && op == Op::Harmonics) {
        name = operation;
        auto changed = detail::changeLevels(a.spectra[static_cast<std::size_t>(n.x)], levels);
        if (!changed) return changed.error();
        shape = *changed;
    } else if (op == n.op)
        return Error("music.stage", "this operation isn't an alternative for this stage",
                     "/swap/op", "choose one of the alternatives in music.trace");
    auto refuse = [&](std::string message) {
        return Error("music.stage", std::move(message), "/swap/stage",
                     shape ? "edit the weights in the code or open the exported instrument"
                           : "edit the code or put the call on a line of its own")
            .withLoc({n.line, 1});
    };
    auto matches = calls(source, n.line, name);
    if (matches.empty())
        return refuse("couldn't find a direct call to " + std::string(name) + " on this line");
    if (matches.size() > kTrials)
        return refuse("too many calls to " + std::string(name) + " on this line");
    // Lua supplies a line, not a byte column. Prove a replacement by
    // compiling each candidate in its own bounded VM, one at a time.
    bool literal = false;
    for (const auto& token : matches) {
        if (cancelled && cancelled())
            return Error("job.cancelled", "music compilation cancelled", {}, "retry when ready");
        std::vector<StageToken> changes;
        if (shape) {
            auto weights = detail::harmonicTokens(source, token,
                                                  a.spectra[static_cast<std::size_t>(n.x)], *shape);
            if (!weights || weights->empty()) continue;
            changes = std::move(*weights);
            literal = true;
        } else
            changes.push_back({token, std::string(operation)});
        // Multiple weights still make a single source patch. Keep
        // everything between them, including comments and line endings.
        const auto& first = changes.front().at;
        auto pos = first.begin;
        std::string after;
        for (const auto& [at, replacement] : changes) {
            after += source.substr(pos, at.begin - pos);
            after += replacement;
            pos = at.end;
        }
        const auto before = source.substr(first.begin, pos - first.begin);
        std::string edited(source);
        edited.replace(first.begin, before.size(), after);
        auto trial = detail::buildPlan(edited, written, cancelled);
        if (!trial) {
            if (trial.error().code == "job.cancelled") return trial.error();
            continue;
        }
        const auto& b = *trial;
        if (!exact(a, b, *id, op, shape ? &*shape : nullptr, changes)) continue;
        if (a.score.work <= kWorkLimit && b.score.work > kWorkLimit)
            return refuse("the new sound would put the score over the render limit");
        StageEdit edit{first.loc, std::string(before), std::move(after), 0, {}};
        countUses(a, *id, edit);
        if (context.tryWord) SUPPLE_TRY(detail::tryWord(trial->score, *context.tryWord));
        return StageTrial{Inspector::finish(std::move(*trial)), std::move(edit)};
    }
    if (shape && !literal)
        return refuse("these harmonics need a list of numbers written directly in the call");
    return refuse("changing this call would also change something else or stop the score playing");
}
}  // namespace

Result<StageTrial> tryStage(std::string_view source, const Context& context, const Strike& strike,
                            std::string_view address, std::string_view operation,
                            const std::function<bool()>& cancelled) {
    return changeStage(source, context, strike, address, operation, {}, cancelled);
}

Result<StageTrial> tryHarmonics(std::string_view source, const Context& context,
                                const Strike& strike, std::string_view address,
                                std::span<const HarmonicLevel> levels,
                                const std::function<bool()>& cancelled) {
    return changeStage(source, context, strike, address, "harmonics", levels, cancelled);
}
}  // namespace supple::music
