// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/lua/source.h>
#include "compiler.h"
#include "observer.h"

namespace supple::music {
namespace {
using detail::Inspector;
using detail::Node;
using detail::Op;
using detail::Plan;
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
std::vector<Token> calls(std::string_view source, const Node& n, std::string_view name) {
    using lua::source::Kind;
    std::vector<Token> result;
    lua::source::Scanner scan(source);
    std::optional<Token> pending;
    std::string_view previous;
    while (auto t = scan.next()) {
        if (t->kind == Kind::Comment || t->kind == Kind::LongComment) continue;
        auto text = source.substr(t->begin, t->end - t->begin);
        if (pending && text == "(") result.push_back(*pending);
        if (result.size() > kTrials || t->loc.line > n.line) break;
        pending.reset();
        if (t->loc.line == n.line && t->kind == Kind::Name && text == name && previous != "." &&
            previous != ":" && previous != "function")
            pending = *t;
        previous = text;
    }
    return result;
}

// Check the graph *before* identical expressions are shared. Two adjacent
// sine(pitch) calls can be one oscillator in the player. Changing one can
// legitimately split that oscillator or make it join a different one.
bool exact(const Plan& a, const Plan& b, int id, Op op, const Token& at, int shift) {
    const auto& nodes = a.wiring->nodes;
    if (nodes.size() != b.wiring->nodes.size() || a.voices.size() != b.voices.size() ||
        a.score.events.size() != b.score.events.size() || !detail::sameArrangement(a, b))
        return false;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        auto expected = nodes[i];
        if (static_cast<int>(i) == id || static_cast<int>(i) == nodes[id].partner) expected.op = op;
        if (expected != b.wiring->nodes[i]) return false;
    }
    for (std::size_t i = 0; i < a.voices.size(); ++i)
        if (a.voices[i].original != b.voices[i].original) return false;
    for (std::size_t i = 0; i < a.score.events.size(); ++i) {
        auto e = a.score.events[i];
        if (e.line == at.loc.line && e.column > at.loc.column) e.column += shift;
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

std::vector<std::string> detail::alternatives(const Node& n) {
    std::vector<std::string> names;
    for (auto c : family(n))
        if (c.op != n.op) names.emplace_back(c.name);
    return names;
}

Result<StageTrial> tryStage(std::string_view source, const Context& context, const Strike& strike,
                            std::string_view address, std::string_view operation,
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
    if (op == n.op)
        return Error("music.stage", "this operation isn't an alternative for this stage",
                     "/swap/op", "choose one of the alternatives in music.trace");
    auto refuse = [&](std::string message) {
        return Error("music.stage", std::move(message), "/swap/stage",
                     "edit the code or put the call on a line of its own")
            .withLoc({n.line, 1});
    };
    auto matches = calls(source, n, name);
    if (matches.empty())
        return refuse("couldn't find a direct call to " + std::string(name) + " on this line");
    if (matches.size() > kTrials)
        return refuse("too many calls to " + std::string(name) + " on this line");
    // Lua supplies a line, not a byte column. Prove a replacement by
    // compiling each candidate in its own bounded VM, one at a time.
    for (const auto& token : matches) {
        if (cancelled && cancelled())
            return Error("job.cancelled", "music compilation cancelled", {}, "retry when ready");
        std::string edited(source);
        edited.replace(token.begin, name.size(), operation);
        auto trial = detail::buildPlan(edited, written, cancelled);
        if (!trial) {
            if (trial.error().code == "job.cancelled") return trial.error();
            continue;
        }
        const auto& b = *trial;
        if (!exact(a, b, *id, op, token,
                   static_cast<int>(operation.size()) - static_cast<int>(name.size())))
            continue;
        if (a.score.work <= kWorkLimit && b.score.work > kWorkLimit)
            return refuse("the new sound would put the score over the render limit");
        StageEdit edit{token.loc, std::string(name), std::string(operation), 0, {}};
        countUses(a, *id, edit);
        if (context.tryWord) SUPPLE_TRY(detail::tryWord(trial->score, *context.tryWord));
        return StageTrial{Inspector::finish(std::move(*trial)), std::move(edit)};
    }
    return refuse("changing this call would also change something else or stop the score playing");
}
}  // namespace supple::music
