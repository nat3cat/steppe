// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "commands/command_validation.h"

#include <algorithm>
#include <set>

#include "automation/cycle_refusals.h"
#include "supple/model/take_copy.h"

namespace supple::engine {
// A locked item refuses every change except being unlocked (item.set
// {locked: false}); its takes and MIDI with it.
Status checkUnlocked(const model::Session& s, model::Id item, std::string path) {
    return checkUnlocked(s, model::FrozenObjects(s), item, std::move(path));
}
Status checkUnlocked(const model::Session& s, const model::FrozenObjects& frozen, model::Id item,
                     std::string path) {
    if (const auto owner = frozen.owner(item)) return model::frozenError(s, *owner, path);
    if (const model::Item* it = s.items.find(item); it && it->locked)
        return Error("item.locked", item.str() + " is locked", std::move(path),
                     "unlock it with item.set {item: \"" + item.str() + "\", locked: false}");
    return {};
}
Status checkUnlockedTake(const model::Session& s, model::Id take, std::string path) {
    // A clip has no lock (ADR-0097); an item's take follows its item.
    if (const auto owner = model::takeOwner(s, take); owner && owner->kind == model::Kind::Item)
        return checkUnlocked(s, *owner, std::move(path));
    return {};
}

Status checkTakesLeave(const model::Session& s, std::span<const model::Id> takes,
                       const std::string& path) {
    const std::set<model::Id> leaving(takes.begin(), takes.end());
    std::set<model::Id> peers;
    for (const model::Id id : takes)
        if (const model::Take* take = s.takes.find(id))
            for (const model::Id peer : take->warpPeers)
                if (!leaving.contains(peer)) peers.insert(peer);
    if (peers.empty()) return {};
    const model::TakeOwners owners(s);
    const model::FrozenObjects frozen(s);
    for (const model::Id peer : peers)
        if (const auto owner = owners.of(peer); owner && owner->kind == model::Kind::Item)
            SUPPLE_TRY(checkUnlocked(s, frozen, *owner, path));
    return {};
}

// Whether `track` may hold an item with these takes (ADR-0056): a channel any
// item, a master audio items only (its prints), a buss none. The takes are
// looked up in `from` (a copied version) when given.
Status checkItemTrack(const model::Session& s, model::Id track, const std::vector<model::Id>& takes,
                      std::string path, const model::Session* from) {
    const model::Track* t = s.tracks.find(track);
    if (!t || t->type == model::StripType::Channel) return {};
    if (t->type == model::StripType::Buss)
        return Error("track.strip_type", "only channels and masters hold items", std::move(path),
                     "put items on a child channel of the buss instead");
    for (model::Id id : takes)
        if (const model::Take* take = (from ? *from : s).takes.find(id);
            take && take->source && take->source->kind != model::Kind::Media)
            return Error("track.strip_type", "a master holds audio items only", std::move(path),
                         "put MIDI on a channel with an instrument; a master's items are "
                         "prints of its mix");
    return {};
}

namespace detail {
void declareEditErrors(std::string_view name, const EditPolicy& policy,
                       std::vector<cmd::ErrorSpec>& errors) {
    const auto declare = [&](cmd::ErrorSpec spec) {
        if (std::none_of(errors.begin(), errors.end(),
                         [&](const cmd::ErrorSpec& e) { return e.code == spec.code; }))
            errors.push_back(std::move(spec));
    };
    if (!policy.copies.empty())
        declare({"modulation.limit", "the copy's routes would pass the project's route limit",
                 "remove routes first (modulation.list), for instance the copied chain's"});
    if (const auto cycle = closesCycle(name))
        declare({"modulation.cycle", cycle->message, cycle->hint});
}

namespace {
bool contains(const std::vector<std::string_view>& names, std::string_view name) {
    return std::find(names.begin(), names.end(), name) != names.end();
}
// Whether an edit of a frozen track's strip leaves its print as it is.
bool stripOnly(const EditPolicy& policy, const json::Value& fields) {
    return policy.frozen == EditPolicy::Frozen::Strip &&
           (policy.stripArgs.empty() ||
            std::all_of(fields.asObject().begin(), fields.asObject().end(), [&](const auto& f) {
                return f.key == "track" || f.key == "bypass_groups" ||
                       contains(policy.stripArgs, f.key);
            }));
}
}  // namespace

Status checkFrozen(const EditPolicy& policy, const model::Session& before, const Fields& fields) {
    if (policy.frozen == EditPolicy::Frozen::Allow ||
        std::none_of(before.tracks.begin(), before.tracks.end(),
                     [](const auto& entry) { return entry.value->freeze.has_value(); }))
        return {};
    static const std::vector<std::string_view> objects{"fx",  "item",  "take", "source",
                                                       "env", "track", "route"};
    for (const auto& field : fields().asObject()) {
        if (!field.value.isString() || !contains(objects, field.key)) continue;
        const auto id = model::Id::parse(field.value.asString());
        const auto owner = id ? model::frozenOwner(before, *id) : std::nullopt;
        if (!owner || (field.key == "track" && stripOnly(policy, fields()))) continue;
        return model::frozenError(before, *owner, "/" + field.key);
    }
    return {};
}

Result<std::vector<model::Id>> linkedPeers(const EditPolicy& policy, const model::Session& before,
                                           const json::Value& fields) {
    const EditPolicy::Linked& how = *policy.linked;
    if (!how.when.empty() && std::none_of(how.when.begin(), how.when.end(), [&](auto name) {
            return fields.find(std::string(name)) != nullptr;
        }))
        return std::vector<model::Id>{};
    const auto id = model::Id::parse(fields.find("item")->asString());
    if (!id || !before.items.contains(*id)) return std::vector<model::Id>{};
    auto linked = model::linkedItems(before, *id);
    std::erase(linked, *id);
    // A linked edit keeps each peer on its track.
    if (const auto* track = fields.find("track");
        !linked.empty() && track && track->asString() != before.items.find(*id)->track.str())
        return Error("group.edit_destination", "linked items require explicit destination mapping",
                     "/track", "move on the same track or set bypass_groups true");
    if (how.changes)
        for (const auto peer : linked) SUPPLE_TRY(checkUnlocked(before, peer));
    return linked;
}

json::Value peerFields(const EditPolicy& policy, json::Value fields) {
    fields["bypass_groups"] = true;
    for (const auto name : policy.linked->own) fields.asObject().erase(std::string(name));
    return fields;
}

// Validate derived values before the invocation succeeds. A Lua caller
// may catch a failure and continue with the rest of the transaction.
Status finishEdit(const EditStep& step, const model::Session& before, const Fields& fields,
                  cmd::Context& ctx, const Fields* finalArgs) {
    auto& app = ctx.service<EngineApp>();
    // The routes this edit's copies made are settled now that the copies are
    // placed: one the destination cannot keep is named in a warning, and a copy
    // past the route limit is refused whole. An original whose copy stays lives
    // on, so a cut (copy, then remove) warns nothing for it (ADR-0096).
    std::vector<model::Id> livesOn;
    if (app.history().open()) {
        for (const model::RouteNotCopied& d : settleCopiedRoutes(app.txn(), false, &livesOn))
            ctx.warn("modulation.not_copied", d.message, "/modulations/" + d.original.str(),
                     std::string(model::reasonWord(d.reason)));
    }
    auto after = app.view();
    if (app.history().open()) {
        const std::size_t routes = after.modulations.size();
        if (routes > model::kMaxModulations && routes > before.modulations.size()) {
            const std::string copied(step.policy.copies);
            return Error("modulation.limit",
                         "the copy would make " + std::to_string(routes) +
                             " modulation routes; a project holds at most " +
                             std::to_string(model::kMaxModulations),
                         !copied.empty() && fields().find(copied) ? "/" + copied : std::string(),
                         "remove at least " + std::to_string(routes - model::kMaxModulations) +
                             " routes first (modulation.list), for instance those of "
                             "the copied chain, which the copy duplicates");
        }
        const auto& joined = app.txn().routesLivingOn();
        livesOn.insert(livesOn.end(), joined.begin(), joined.end());
        SUPPLE_TRY(refuseCycle(step.command, fields, before, after));
    }
    // The transaction removed the routes whose source or target this edit took
    // away; one whose target stopped fitting (a send turned MIDI) goes here.
    if (step.edit && app.history().open() && !step.policy.editsRoutes &&
        (!before.modulations.empty() || !after.modulations.empty())) {
        const auto removed = [&](model::Id route, const model::Modulation& m,
                                 const std::string& why, model::RouteWarningReason reason) {
            ctx.warn("modulation.removed",
                     route.str() + " (" + m.source.module.str() + "." + m.source.input + " to " +
                         m.target.object.str() + " " + m.target.param + ") was removed: " + why,
                     "/modulations/" + route.str(), std::string(model::reasonWord(reason)));
        };
        for (const auto& e : before.modulations) {
            if (after.modulations.contains(e.id)) continue;
            if (std::find(livesOn.begin(), livesOn.end(), e.id) != livesOn.end())
                continue;  // its copy or its twin carries it
            const model::Modulation& m = *e.value;
            if (after.modules.contains(m.source.module))
                removed(e.id, m, "its target " + m.target.object.str() + " was removed",
                        model::RouteWarningReason::TargetRemoved);
            else
                removed(e.id, m, "its source " + m.source.module.str() + " was removed",
                        model::RouteWarningReason::SourceRemoved);
        }
        const auto stranded = model::strandedModulations(after);
        for (const model::StrandedModulation& d : stranded) {
            removed(d.route, *after.modulations.find(d.route), d.why, d.reason());
            app.txn().remove<model::Modulation>(d.route);
        }
        if (!stranded.empty()) after = app.view();
    }
    if (!step.edit) return {};
    SUPPLE_TRY(model::validateFrozenEdit(before, after));
    if (!finalArgs) return {};
    const auto* engine = app.engine();
    return app.txn().validateEdit(engine ? engine->config().sampleRate : 0, *finalArgs);
}

}  // namespace detail
}  // namespace supple::engine
