// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/views/track_layout.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <tuple>
#include <utility>

#include "supple/views/envelope_lane.h"

namespace supple::views {
namespace {

float clampHeight(float h) {
    return std::clamp(h, TrackLayout::kMinHeight, TrackLayout::kMaxHeight);
}

}  // namespace

std::vector<model::Id> stripOrder(const model::Session& session, bool visibleOnly) {
    std::vector<model::Id> order;
    std::function<void(model::Id)> walk = [&](model::Id id) {
        const model::Track* t = session.tracks.find(id);
        if (!t) return;
        if (t->type != model::StripType::Master) order.push_back(id);
        if (visibleOnly && t->folderCompact == 2) return;
        for (model::Id child : t->children) walk(child);
    };
    for (model::Id m : session.project->masters) walk(m);
    for (model::Id m : session.project->masters) order.push_back(m);
    return order;
}

std::set<model::Id> masterLanes(const model::Session& session) {
    std::set<model::Id> masters, out;
    for (const auto& e : session.tracks)
        if (e.value->type == model::StripType::Master) {
            masters.insert(e.id);
            if (e.value->record.armed) out.insert(e.id);
        }
    for (const auto& e : session.items)
        if (masters.contains(e.value->track)) out.insert(e.value->track);
    return out;
}

std::vector<model::Id> reorderGroup(const model::Session& session, model::Id track,
                                    const std::function<bool(model::Id)>& selected) {
    const model::Track* t = session.tracks.find(track);
    const model::Track* parent = t && t->parent ? session.tracks.find(*t->parent) : nullptr;
    if (!parent || !selected || !selected(track)) return {track};
    std::vector<model::Id> group;
    for (model::Id id : parent->children)
        if (const model::Track* s = session.tracks.find(id); s && (id == track || selected(id)))
            group.push_back(id);
    return group;
}

std::vector<TrackMove> reorderMoves(const model::Session& session, model::Id track,
                                    const std::function<bool(model::Id)>& selected,
                                    std::optional<model::Id> before) {
    const model::Track* t = session.tracks.find(track);
    if (!t || t->type == model::StripType::Master || !t->parent) return {};
    const model::Track* parent = session.tracks.find(*t->parent);
    if (!parent) return {};
    const std::vector<model::Id> group = reorderGroup(session, track, selected);
    auto inGroup = [&](model::Id id) {
        return std::find(group.begin(), group.end(), id) != group.end();
    };
    if (before && inGroup(*before)) return {};
    std::vector<model::Id> rest;
    for (model::Id id : parent->children)
        if (!inGroup(id)) rest.push_back(id);
    std::optional<std::size_t> at;
    if (before) {
        const model::Track* b = session.tracks.find(*before);
        if (!b || b->parent != t->parent) return {};
        if (const auto found = std::find(rest.begin(), rest.end(), *before); found != rest.end())
            at = static_cast<std::size_t>(found - rest.begin());
    } else
        at = rest.size();
    if (!at) return {};
    std::vector<model::Id> order = rest;
    order.insert(order.begin() + static_cast<std::ptrdiff_t>(*at), group.begin(), group.end());
    if (order == parent->children) return {};
    // Last first, each in front of what follows it in the new order: the
    // tracks after it are already where they end up.
    std::vector<TrackMove> moves;
    std::vector<model::Id> now = parent->children;
    for (auto g = group.rbegin(); g != group.rend(); ++g) {
        const auto next = std::find(order.begin(), order.end(), *g) + 1;
        std::erase(now, *g);
        const auto to = next == order.end() ? now.end() : std::find(now.begin(), now.end(), *next);
        const auto index = static_cast<std::size_t>(to - now.begin());
        now.insert(now.begin() + static_cast<std::ptrdiff_t>(index), *g);
        moves.push_back({*g, index});
    }
    return moves;
}

bool TrackLayout::show(const model::Session& session, std::uint64_t generation) {
    const bool replaced = generation != generation_;
    if (!replaced && session.version == indexed_) return false;
    // Everything planRows and the row heights read.
    auto same = [&](const auto&... collections) {
        return ((session.*collections).sameStorage(session_.*collections) && ...);
    };
    const bool planned =
        !replaced && indexed_ != kNever && session.project->masters == session_.project->masters &&
        same(&model::Session::tracks, &model::Session::groups, &model::Session::items,
             &model::Session::takes, &model::Session::envelopes, &model::Session::modulations,
             &model::Session::fx, &model::Session::routes, &model::Session::racks,
             &model::Session::modules);
    if (!session_.items.sameStorage(session.items) || !session_.clips.sameStorage(session.clips))
        takeOwners_.reset();
    if (!session_.items.sameStorage(session.items) || !session_.takes.sameStorage(session.takes))
        takeFx_.reset();
    generation_ = generation;
    indexed_ = session.version;
    session_ = session;
    if (planned) return false;

    bool changed = replaced;
    if (auto rows = planRows(); replaced || rows != rows_) {
        changed = true;
        rows_ = std::move(rows);
        trackRows_.clear();
        envRows_.clear();
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            if (!rows_[i].lane()) trackRows_[rows_[i].track] = i;
            if (rows_[i].env) envRows_[*rows_[i].env] = i;
        }
    }
    // Drop overrides for tracks that are gone (they would never be read again).
    std::erase_if(heights_,
                  [&](const auto& entry) { return !session_.tracks.contains(entry.first); });
    pruneExpanded();
    if (!placeRows() && !changed) return false;
    ++rebuilds_;
    if (onChanged) onChanged();
    return true;
}

std::vector<TrackRow> TrackLayout::planRows() const {
    // The strip that holds each effect, made for the first effect asked about.
    std::optional<std::map<model::Id, model::Id>> chains;
    auto stripOf = [&](model::Id fx) -> std::optional<model::Id> {
        if (!chains) {
            chains.emplace();
            for (const auto& track : session_.tracks)
                for (const auto* chain : {&track.value->chain, &track.value->inputChain})
                    for (model::Id effect : *chain) chains->insert({effect, track.id});
        }
        const auto found = chains->find(fx);
        return found == chains->end() ? std::nullopt : std::optional(found->second);
    };
    // The strip or group whose row a target's lane goes under.
    auto ownerOf = [&](model::Id object) -> std::optional<model::Id> {
        switch (object.kind) {
            case model::Kind::Track:
            case model::Kind::Group:
                return object;
            case model::Kind::Fx: {
                if (const auto strip = stripOf(object)) return strip;
                // An item's take FX automate on the item's track, in timeline
                // position. A clip's take FX are in clip time: no lane here.
                const auto owner = takeFxOwner(object);
                const model::Item* item = owner ? session_.items.find(owner->first) : nullptr;
                return item ? std::optional(item->track) : std::nullopt;
            }
            case model::Kind::Route: {  // the strip it leaves; hardware inputs have none
                const model::Route* route = session_.routes.find(object);
                return route ? route->from.track : std::nullopt;
            }
            case model::Kind::Module: {  // its rack's home channel (ADR-0062)
                const model::RackModule* m = session_.modules.find(object);
                const model::Rack* rack = m ? session_.racks.find(m->rack) : nullptr;
                return rack ? std::optional(rack->track) : std::nullopt;
            }
            default:
                return std::nullopt;
        }
    };
    // A lane per target: a visible envelope's, or a modulated parameter's
    // whose routes ask for one (ADR-0096 `lane`), with its envelope if any.
    // Envelopes' lanes come first in their order, then modulated ones'.
    struct Lane {
        int order;
        std::optional<model::Id> env;
        model::EnvTarget target;
        auto key() const {
            return std::tuple(order, !env.has_value(), env, target.object, target.param);
        }
        bool operator<(const Lane& o) const { return key() < o.key(); }
    };
    std::map<model::Id, std::vector<Lane>> lanes;
    std::set<std::pair<model::Id, std::string>> laned, modulated;
    for (const auto& envelope : session_.envelopes) {
        if (!envelope.value->visible) continue;
        const model::EnvTarget& target = envelope.value->target;
        const auto owner = ownerOf(target.object);
        if (!owner || !scaleOf(*envelope.value)) continue;
        lanes[*owner].push_back({envOrder(*envelope.value), envelope.id, target});
        laned.emplace(target.object, target.param);
    }
    for (const auto& m : session_.modulations)
        if (m.value->lane) modulated.emplace(m.value->target.object, m.value->target.param);
    for (const auto& [object, param] : modulated) {
        if (laned.contains({object, param})) continue;
        model::Envelope probe;
        probe.target = {object, param};
        const auto owner = ownerOf(object);
        if (!owner || !scaleOf(probe)) continue;
        // A hidden envelope on the target still gives its lane the curve.
        std::optional<model::Id> env;
        for (const auto& e : session_.envelopes)
            if (e.value->target == probe.target) env = e.id;
        lanes[*owner].push_back({envOrder(probe), env, probe.target});
    }
    for (auto& [track, entries] : lanes) std::sort(entries.begin(), entries.end());

    std::vector<TrackRow> rows;
    auto addLanes = [&](model::Id id, model::StripType type, int depth) {
        if (const auto found = lanes.find(id); found != lanes.end())
            for (const Lane& lane : found->second)
                rows.push_back({id, type, depth, lane.target, lane.env});
    };
    const std::set<model::Id> shownMasters = masterLanes(session_);
    std::size_t number = 0;
    std::function<void(model::Id, int)> visit = [&](model::Id id, int depth) {
        const model::Track* t = session_.tracks.find(id);
        if (!t) return;
        const bool master = t->type == model::StripType::Master;
        // A master has a row only as its lane: armed or holding items (ADR-0056).
        const bool row = (!master || shownMasters.contains(id)) && !t->hiddenTcp;
        if (row)
            rows.push_back({id, t->type, depth, std::nullopt, std::nullopt, master ? 0 : ++number});
        // Master strip rows are otherwise hidden, but their visible automation
        // lanes precede the master's children, including the global playrate lane.
        if (row || master) addLanes(id, t->type, depth);
        if (t->folderCompact == 2) return;  // a collapsed folder hides its children
        // A master's children stay at its depth, lane or not.
        for (model::Id c : t->children) visit(c, row && !master ? depth + 1 : depth);
    };
    for (const auto& g : session_.groups)
        if (g.value->vca) addLanes(g.id, model::StripType::Buss, 0);
    for (model::Id master : session_.project->masters) visit(master, 0);
    return rows;
}

void TrackLayout::setTakesExpanded(model::Id item, bool on) {
    const model::Item* it = session_.items.find(item);
    if (on && (!it || it->takes.size() < 2)) return;
    if (on ? !expanded_.insert(item).second : expanded_.erase(item) == 0) return;
    heightsChanged();
}

void TrackLayout::clearTakesExpanded() {
    if (expanded_.empty()) return;
    expanded_.clear();
    heightsChanged();
}

void TrackLayout::rename(const Selection::Renamed& now) {
    std::map<model::Id, float> heights;
    for (const auto& [track, height] : heights_)
        if (const auto to = now(track)) heights.emplace(*to, height);
    heights_ = std::move(heights);
    std::set<model::Id> expanded;
    for (const model::Id item : expanded_)
        if (const auto to = now(item)) expanded.insert(*to);
    expanded_ = std::move(expanded);
}

void TrackLayout::pruneExpanded() {
    std::erase_if(expanded_, [&](model::Id id) {
        const model::Item* it = session_.items.find(id);
        return !it || it->takes.size() < 2;
    });
}

std::optional<std::size_t> TrackLayout::indexOf(model::Id track) const {
    const auto found = trackRows_.find(track);
    return found == trackRows_.end() ? std::nullopt : std::optional(found->second);
}

std::optional<std::pair<model::Id, model::Id>> TrackLayout::takeFxOwner(model::Id fx) const {
    if (!takeFx_) {
        takeFx_.emplace();
        for (const auto& item : session_.items)
            for (model::Id take : item.value->takes)
                if (const model::Take* tk = session_.takes.find(take))
                    for (model::Id effect : tk->chain) takeFx_->insert({effect, {item.id, take}});
    }
    const auto found = takeFx_->find(fx);
    return found == takeFx_->end() ? std::nullopt : std::optional(found->second);
}

const model::Item* TrackLayout::activeItem(model::Id take) const {
    if (!takeOwners_) takeOwners_.emplace(session_);
    const auto owner = takeOwners_->of(take);
    const auto* item = owner ? session_.items.find(*owner) : nullptr;
    return item && item->activeTake == take ? item : nullptr;
}

std::optional<std::size_t> TrackLayout::indexOfEnv(model::Id env) const {
    const auto found = envRows_.find(env);
    return found == envRows_.end() ? std::nullopt : std::optional(found->second);
}

std::optional<EnvScale> TrackLayout::scaleOf(const model::EnvTarget& target) const {
    model::Envelope probe;
    probe.target = target;
    return scaleOf(probe);
}

std::optional<std::size_t> TrackLayout::indexOfTarget(const model::EnvTarget& target) const {
    for (std::size_t i = 0; i < rows_.size(); ++i)
        if (rows_[i].target == target) return i;
    return std::nullopt;
}

std::optional<EnvScale> TrackLayout::scaleOf(const model::Envelope& env) const {
    if (auto mixer = envScale(env)) return mixer;
    if ((env.target.object.kind == model::Kind::Fx ||
         env.target.object.kind == model::Kind::Module) &&
        pluginScales)
        return pluginScales(env);
    return std::nullopt;
}

float TrackLayout::envHeight() const { return clampHeight(std::max(28.0f, globalHeight_ * 0.6f)); }

void TrackLayout::setGlobalHeight(float h) {
    const float clamped = clampHeight(h);
    if (clamped == globalHeight_) return;
    globalHeight_ = clamped;
    heightsChanged();
}

void TrackLayout::adjustAllTrackHeights(float delta) {
    if (delta == 0 || !std::isfinite(delta)) return;
    const float global = clampHeight(globalHeight_ + delta);
    const auto expanded = expandedTakeCounts();
    auto heights = heights_;
    for (const auto& entry : session_.tracks) {
        const auto& track = *entry.value;
        if (track.type == model::StripType::Master && !indexOf(entry.id)) continue;
        float share = delta;
        if (const auto found = expanded.find(entry.id); found != expanded.end())
            share /= static_cast<float>(found->second);
        const float height = clampHeight(baseHeight(entry.id) + share);
        const float inherited = track.folderCompact == 1 ? clampHeight(global * 0.5f) : global;
        // Retain explicit overrides; default rows can keep following global
        // zoom. Compact and expanded rows need an override for an equal step.
        if (hasTrackHeight(entry.id) || height != inherited) heights[entry.id] = height;
    }
    if (global == globalHeight_ && heights == heights_) return;
    globalHeight_ = global;
    heights_ = std::move(heights);
    heightsChanged();
}

void TrackLayout::setTrackHeight(model::Id track, float h) {
    if (h <= 0)
        heights_.erase(track);
    else
        heights_[track] = clampHeight(h);
    heightsChanged();
}

void TrackLayout::clearTrackHeights() {
    heights_.clear();
    heightsChanged();
}

float TrackLayout::baseHeight(model::Id track) const {
    if (auto it = heights_.find(track); it != heights_.end()) return it->second;
    const model::Track* t = session_.tracks.find(track);
    if (t && t->folderCompact == 1) return clampHeight(globalHeight_ * 0.5f);
    return globalHeight_;
}

std::map<model::Id, std::size_t> TrackLayout::expandedTakeCounts() const {
    std::map<model::Id, std::size_t> counts;
    for (model::Id id : expanded_)
        if (const model::Item* it = session_.items.find(id))
            counts[it->track] = std::max(counts[it->track], it->takes.size());
    return counts;
}

void TrackLayout::heightsChanged() {
    placeRows();
    if (onChanged) onChanged();
}

bool TrackLayout::placeRows() {
    std::vector<float> heights, offsets;
    heights.reserve(rows_.size());
    offsets.reserve(rows_.size());
    // Rows holding an expanded item: a lane per take, each as tall as the row.
    const auto spread = expandedTakeCounts();
    float y = 0;
    for (const TrackRow& r : rows_) {
        float h = r.lane() ? envHeight() : baseHeight(r.track);
        if (!r.lane())
            if (const auto found = spread.find(r.track); found != spread.end())
                h = std::max(h, kTakeBar + static_cast<float>(found->second) * h);
        offsets.push_back(y);
        heights.push_back(h);
        y += h;
    }
    const bool changed = heights != rowHeights_;
    rowHeights_ = std::move(heights);
    yOffsets_ = std::move(offsets);
    contentHeight_ = y;
    return changed;
}

std::optional<std::size_t> TrackLayout::rowAt(float y) const {
    if (y < 0 || y >= contentHeight_) return std::nullopt;
    const auto next = std::upper_bound(yOffsets_.begin(), yOffsets_.end(), y);
    return static_cast<std::size_t>(next - yOffsets_.begin()) - 1;
}

std::size_t countTracks(const model::Session& session) {
    std::size_t n = 0;
    for (const auto& e : session.tracks) n += e.value->type != model::StripType::Master;
    return n;
}

}  // namespace supple::views
