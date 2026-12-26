// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "app/param_links.h"
#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include "commands/param_ref.h"
#include "midi/midi_turns.h"
#include "supple/engine/fx_queries.h"
#include "supple/engine/music.h"
#include "supple/engine/plugin_library.h"

namespace supple::engine {
using model::Id;

namespace {
// Envelopes and routes store a plug-in parameter by its canonical reference; older files may hold
// another spelling (an id or a name on a semantic plug-in, a name on
// another). They still bind, but a reference that resolves to nothing, one
// that is ambiguous, one in another spelling than the canonical (no lookup
// by parameter finds it), and two envelopes on one parameter are said. A
// missing plug-in is not probed.
void warnReferences(const model::Session& s, PluginLibrary& plugins, FxQueries& fxQueries,
                    std::vector<schema::Warning>& warnings) {
    struct Resolved {
        std::optional<std::uint32_t> id;
        std::string name;
    };
    const auto resolve = [&](const model::EnvTarget& t, const std::string& path,
                             bool envelope) -> std::optional<Resolved> {
        const model::FxInstance* fx = s.fx.find(t.object);
        if (!fx) return std::nullopt;
        auto info = plugins.find(fx->plugin.id);
        if (!info) return std::nullopt;
        auto list = fxQueries.params(*fx);
        auto schema = fxQueries.schema(*fx);
        if (!list || !schema) return std::nullopt;
        const json::Value* described = schema->isObject() ? &*schema : nullptr;
        auto strict = detail::resolveParam(*list, described, t.param, info->name);
        if (strict && strict->canonical != t.param) {
            // Re-added under the same spelling, env.add converts plain points
            // to the key's units; under the key they would be read as its
            // units.
            const std::string what =
                envelope
                    ? "a write, touch or latch pass is not recorded into it and the FX window's "
                      "lane lookup does not find it; remove it (env.remove) and add it again "
                      "with the same points under the same spelling, \"" +
                          t.param + "\" (env.add stores it as " + strict->canonical +
                          (strict->respelled()
                               ? ", converting the points to its units; added under " +
                                     strict->canonical + " itself they would be read as " +
                                     strict->canonical + "'s units"
                               : "") +
                          ")"
                    : "the FX window does not show it on its parameter; remove it "
                      "(modulation.remove) and add it again (modulation.add) to store it as " +
                          strict->canonical;
            warnings.push_back({"param.spelling",
                                t.object.str() + " " + t.param + " (" + strict->name() +
                                    ") is stored in an older spelling, so " + what,
                                path});
        }
        if (strict) return Resolved{strict->id, strict->name()};
        if (strict.error().code == "param.ambiguous") {
            auto first = detail::resolveParam(*list, described, t.param, info->name,
                                              detail::Ambiguity::First);
            warnings.push_back({"param.ambiguous",
                                t.object.str() + " " + t.param + ": " + strict.error().message +
                                    "; the first, " + first->canonical + ", plays; " +
                                    strict.error().hint,
                                path});
            return Resolved{first->id, first->name()};
        }
        warnings.push_back({"param.unresolved",
                            t.object.str() + " " + t.param + ": " + strict.error().message +
                                "; it is kept but not heard",
                            path});
        return std::nullopt;
    };
    std::map<std::pair<model::Id, std::uint32_t>, model::Id> automated;
    for (const auto& e : s.envelopes) {
        if (e.value->target.object.kind != model::Kind::Fx || model::hostControl(e.value->target))
            continue;
        auto r = resolve(e.value->target, "/envelopes/" + e.id.str() + "/target/param", true);
        if (!r || !r->id || !e.value->active) continue;  // only active lanes play
        const auto key = std::make_pair(e.value->target.object, *r->id);
        if (const auto it = automated.find(key); it != automated.end())
            warnings.push_back({"env.duplicate",
                                it->second.str() + " and " + e.id.str() + " both automate " +
                                    e.value->target.object.str() + " " + r->name + "; " +
                                    e.id.str() + " plays. Remove one with env.remove",
                                "/envelopes/" + e.id.str() + "/target/param"});
        automated[key] = e.id;
    }
    for (const auto& e : s.modulations)
        if (e.value->target.object.kind == model::Kind::Fx)
            resolve(e.value->target, "/modulations/" + e.id.str() + "/target/param", false);
}

// Cables into a parameter that nothing can move. The probes go before the open creates the real
// instances.
void warnCables(const model::Session& s, PluginLibrary& plugins, FxQueries& fxQueries,
                std::vector<schema::Warning>& warnings) {
    FxQueries::ModValidation validation{s, {}};
    for (const auto& cable : s.cables) {
        const auto& target = cable.value->to;
        if (target.object.kind != model::Kind::Fx) continue;
        const auto* fx = s.fx.find(target.object);
        // Missing plug-ins remain reopenable, as with strip FX.
        if (!fx || !plugins.find(fx->plugin.id)) continue;
        auto checked = fxQueries.validateMod({}, *fx, target.key,
                                             "/cables/" + cable.id.str() + "/to", {}, &validation);
        if (!checked)
            warnings.push_back({checked.error().code,
                                checked.error().message + "; cable retained but not heard. " +
                                    checked.error().hint,
                                checked.error().path});
    }
}
}  // namespace

void warnParamLinks(const model::Session& s, PluginLibrary& plugins, FxQueries& fx,
                    std::vector<schema::Warning>& warnings) {
    warnCables(s, plugins, fx, warnings);
    warnReferences(s, plugins, fx, warnings);
}

// An envelope, a learn binding or a modulation can be added on one branch
// while its destination changes instruments on another. Both definitions
// may still accept the key. Verify what it controls after replay, including
// the case where a display name now resolves to a different canonical key.
Status replayedLinksFit(const model::Version& source, const model::Session* parent,
                        const model::Session& replayed, const std::map<Id, Id>& remap,
                        FxQueries& fx) {
    const auto mapped = [&](Id id) {
        const auto it = remap.find(id);
        return it == remap.end() ? id : it->second;
    };
    const auto check = [&](const model::EnvTarget& target,
                           const model::EnvTarget& received) -> Status {
        if (target.object.kind != model::Kind::Fx || model::hostControl(target)) return {};
        const auto* before = source.session->fx.find(target.object);
        const auto* after = replayed.fx.find(mapped(target.object));
        if (!before || !after ||
            (before->plugin.id == after->plugin.id &&
             before->plugin.format == after->plugin.format))
            return {};
        const auto conflict = [&] {
            return Error(
                "branch.conflict",
                "the instrument changed under parameter '" + target.param + "' on " +
                    mapped(target.object).str(),
                "/fx", "check the new knob and reconnect it on a branch of the revised instrument");
        };
        if (received.object != mapped(target.object) || received.param != target.param)
            return conflict();
        const auto oldSchema = fx.schema(*before);
        const auto newSchema = fx.schema(*after);
        if (!oldSchema || !newSchema) return conflict();
        const auto control = [&](const json::Value& schema) -> const json::Value* {
            const auto* params = schema.find("params");
            return params ? params->find(target.param) : nullptr;
        };
        const auto* a = control(*oldSchema);
        const auto* b = control(*newSchema);
        if (!a || !b || !a->find("name") || !a->find("type")) return conflict();
        // A new default is fine. Reinterpreting a physical value isn't.
        for (const auto* key : {"name", "type", "min", "max", "curve", "keys", "choices", "unit"}) {
            // The generator reserves the keyboard keys. A user's knob can
            // displace their display labels, never the controls themselves.
            if (std::string_view(key) == "name" && isMusicInstrument(before->plugin) &&
                isMusicInstrument(after->plugin) &&
                (target.param == "output_gain" || target.param == "voice_limit" ||
                 target.param == "key_dynamics" || target.param == "articulation"))
                continue;
            const auto *x = a->find(key), *y = b->find(key);
            if (x ? !y || *x != *y : y != nullptr) return conflict();
        }
        return {};
    };
    for (const auto& change : source.changes) {
        if (change.op == model::Change::Op::Remove) continue;
        const auto id = change.id;
        if (id.kind == model::Kind::Envelope) {
            const auto* old = source.session->envelopes.find(id);
            const auto* now = replayed.envelopes.find(mapped(id));
            if (old && now) SUPPLE_TRY(check(old->target, now->target));
        } else if (id.kind == model::Kind::Modulation) {
            const auto* old = source.session->modulations.find(id);
            const auto* now = replayed.modulations.find(mapped(id));
            if (old && now) SUPPLE_TRY(check(old->target, now->target));
        } else if (id.kind == model::Kind::Fx) {
            const auto* old = source.session->fx.find(id);
            const auto* now = replayed.fx.find(mapped(id));
            if (!old || !now || old->learn.empty()) continue;
            const auto* prior = parent ? parent->fx.find(id) : nullptr;
            for (const auto& link : old->learn) {
                if (prior &&
                    std::find(prior->learn.begin(), prior->learn.end(), link) != prior->learn.end())
                    continue;
                SUPPLE_TRY(check({id, link.param}, {mapped(id), link.param}));
            }
        }
    }
    // In the reverse direction a piano-roll edit can arrive at a voice
    // revised since the fork. Dormant turns stay portable, but a turn
    // bound before replay must still address the same knob afterwards.
    if (std::any_of(source.changes.begin(), source.changes.end(), [](const auto& change) {
            using model::Kind;
            const auto kind = change.id.kind;
            return change.op != model::Change::Op::Remove &&
                   (kind == Kind::Midi || kind == Kind::Take || kind == Kind::Item ||
                    kind == Kind::Clip || kind == Kind::Track);
        })) {
        const auto& song = *source.session;
        for (const auto& track : song.tracks) {
            for (const auto id : track.value->chain) {
                const auto* before = song.fx.find(id);
                const auto* after = replayed.fx.find(mapped(id));
                if (!before || !after || !isMusicInstrument(before->plugin) ||
                    before->plugin.id == after->plugin.id)
                    continue;
                const auto used = detail::channelTurns(song, track.id);
                if (used.empty()) break;
                const auto conflict = [&] {
                    return Error("branch.conflict",
                                 "the instrument changed under note turns on " + mapped(id).str(),
                                 "/fx",
                                 "check the revised knobs and reapply the turns on that branch");
                };
                const auto oldSchema = fx.schema(*before);
                const auto oldList = fx.params(*before);
                if (!oldSchema || !oldList) return conflict();
                const auto oldKnobs = detail::turnParams(*oldSchema, *oldList);
                if (std::none_of(used.begin(), used.end(),
                                 [&](const auto& knob) { return oldKnobs.contains(knob); }))
                    continue;
                if (!isMusicInstrument(after->plugin)) return conflict();
                const auto newSchema = fx.schema(*after);
                const auto newList = fx.params(*after);
                if (!newSchema || !newList) return conflict();
                const auto newKnobs = detail::turnParams(*newSchema, *newList);
                for (const auto& knob : used)
                    if (oldKnobs.contains(knob) && !newKnobs.contains(knob)) return conflict();
            }
        }
    }
    return {};
}
}  // namespace supple::engine
