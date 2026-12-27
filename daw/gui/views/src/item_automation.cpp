// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What goes along with items besides the items: the automation of their tracks over them
// (ItemGestures::automationFollows), and the points that a marquee selected with them.
#include <algorithm>
#include <map>
#include <set>

#include "item_gestures_internal.h"
#include "supple/model/automation_move.h"
#include "supple/model/freeze.h"
#include "supple/model/groups.h"
#include "supple/model/take_owner.h"

namespace supple::views {
namespace {

// Whether an envelope goes with one of the items by itself: it is on a take or its plug-ins.
bool onItem(const model::Session& s, const model::EnvTarget& target,
            const std::vector<ItemGestures::Goes>& items) {
    std::optional<model::Id> owner;
    if (target.object.kind == model::Kind::Take) {
        if (const auto held = model::takeOwner(s, target.object)) owner = *held;
    } else if (const auto fx = model::takeFxOwner(s, target.object)) {
        owner = fx->owner;
    }
    return owner && std::ranges::any_of(items, [&](const auto& i) { return i.item == *owner; });
}

// The items with those that their tracks' edit groups take along, each on its own track.
std::vector<ItemGestures::Goes> withPeers(const model::Session& s,
                                          std::vector<ItemGestures::Goes> items, bool copy) {
    if (s.groups.empty()) return items;
    std::set<model::Id> seen;
    for (const auto& goes : items) seen.insert(goes.item);
    for (std::size_t i = 0, named = items.size(); i < named; ++i)
        for (const model::Id id : model::linkedItems(s, items[i].item)) {
            const model::Item* peer = itemOf(s, id);
            if (!peer || (peer->locked && !copy) || !seen.insert(id).second) continue;
            auto goes = items[i];
            goes.item = id;
            goes.track = peer->track;
            items.push_back(std::move(goes));
        }
    return items;
}

// Whether a piece (env.copy) has more than one value.
bool drawn(const json::Value& piece) {
    const json::Value* items = piece.find("items");
    const auto& points = piece.find("points")->asArray();
    return (items && !items->asArray().empty()) || std::ranges::any_of(points, [&](const auto& p) {
               return *p.find("value") != *points[0].find("value");
           });
}

}  // namespace

std::vector<ItemGestures::Stretch> ItemGestures::stretchesOver(
    const std::vector<Goes>& items) const {
    std::vector<Stretch> out;
    if (!automationFollows) return out;
    const model::Session& s = view_.session();
    std::map<model::Id, bool> automated;
    for (const Goes& goes : items) {
        const model::Item* item = itemOf(s, goes.item);
        if (!item) continue;
        const auto [track, fresh] = automated.try_emplace(item->track, false);
        if (fresh) track->second = model::hasAutomation(s, item->track);
        if (!track->second) continue;
        const double from = startBeat(s, *item);
        out.push_back({item->track, goes.track, from, from + lengthBeats(s, *item), goes.to,
                       model::itemTimebase(s, *item) != model::Timebase::Beats});
    }
    if (!mixedSelection()) return out;
    // Where the marquee took points of the track too, all it went over goes: what lies between two
    // items with the first of them, so that each still goes where its item does.
    const time::TimeMap& map = *s.timeMap;
    for (const auto& entry : pointSel_) {
        const model::Envelope* env = s.envelopes.find(entry.first);
        const auto picked = selectedPoints(entry.first);
        const auto track = env ? model::automationTrack(s, env->target) : std::nullopt;
        std::vector<Stretch*> on;
        for (Stretch& stretch : out)
            if (stretch.track == track) on.push_back(&stretch);
        if (on.empty() || picked.empty()) continue;
        std::ranges::stable_sort(on, {}, &Stretch::from);
        for (std::size_t i = 0; i + 1 < on.size(); ++i)
            on[i]->to = std::max(on[i]->to, on[i + 1]->from);
        on.back()->to = std::max(on.back()->to, picked.back().pos);  // in time order
        Stretch& first = *on.front();
        if (picked.front().pos >= first.from) continue;
        const auto place = [&](double beat) { return first.seconds ? map.secondsAt(beat) : beat; };
        const auto beat = [&](double at) { return first.seconds ? map.beatAt(at) : at; };
        double lead = place(first.from) - place(picked.front().pos);
        if (first.at) {  // nothing before the start
            lead = std::min(lead, place(*first.at));
            first.at = std::max(0.0, beat(place(*first.at) - lead));
        }
        first.from = beat(place(first.from) - lead);
    }
    return out;
}

ItemGestures::Along ItemGestures::automationAlong(const std::vector<Goes>& named, bool copy) const {
    Along out;
    if (named.empty()) return out;
    const model::Session& s = view_.session();
    const std::vector<Goes> items = withPeers(s, named, copy);
    const std::vector<Stretch> stretches = stretchesOver(items);
    const Goes& first = items.front();
    const model::Item* item = itemOf(s, first.item);
    const double by = item && first.to ? *first.to - startBeat(s, *item) : 0;
    EnvEdits edits;
    for (model::Id id : mixedSelection() ? pointEnvelopes() : std::vector<model::Id>{}) {
        const model::Envelope& env = *s.envelopes.find(id);
        const auto picked = selectedPoints(id);
        auto shifted = picked;
        for (model::EnvPoint& point : shifted) point.pos += by;
        if (onItem(s, env.target, items)) {
            // A take's own lane counts from its item's start.
            out.points[id] = env.target.object.kind == model::Kind::Take || copy ? picked : shifted;
            continue;
        }
        const auto track = model::automationTrack(s, env.target);
        const auto taken = std::ranges::find_if(
            stretches, [&](const Stretch& stretch) { return stretch.track == track; });
        if (taken != stretches.end()) {
            if (taken->track == taken->toTrack) out.points[id] = copy ? picked : shifted;
            continue;
        }
        std::vector<model::EnvPoint> room;
        const auto& points = beatPoints(s, env, room);
        EnvEdit edit;
        if (!first.to)
            edit = views::deletePoints(points, picked);
        else if (copy)
            edit = views::pastePoints(points, views::copyPoints(points, picked, {}, {}),
                                      shifted.front().pos, {}, {});
        else
            edit = views::movePoints(points, picked, by, 0, {});
        out.points[id] = copy ? picked : edit.selected;
        edits.push_back({id, std::move(edit)});
    }
    out.steps = pointSteps(edits);
    if (stretches.empty()) return out;
    json::Value list = json::Value::array();
    for (const Stretch& stretch : stretches) {
        auto to = json::Value::object(
            {{"track", stretch.track.str()}, {"from", stretch.from}, {"to", stretch.to}});
        if (stretch.at) to["at"] = *stretch.at;
        if (stretch.at && stretch.toTrack != stretch.track) to["to_track"] = stretch.toTrack.str();
        if (stretch.seconds) to["keeps"] = "time";
        list.push_back(std::move(to));
    }
    auto args = json::Value::object({{"stretches", std::move(list)}});
    if (copy) args["copy"] = true;
    out.steps.push_back({"env.move", std::move(args)});
    return out;
}

Status ItemGestures::placeItem(model::Id id, double beat) {
    const model::Item* item = itemOf(view_.session(), id);
    if (!item || !run) return {};
    Along along = automationAlong({{id, beat, item->track}}, false);
    along.steps.insert(
        along.steps.begin(),
        {"item.move", json::Value::object({{"item", id.str()}, {"position", beat}})});
    if (auto r = run("Move item", along.steps); !r) return std::move(r).error();
    if (!along.points.empty()) keepPoints(std::move(along.points));
    return {};
}

void ItemGestures::keepPoints(PointSelection points) {
    selectPoints(std::move(points), pointEnv_);
    mixed_ = !selection().empty() && !pointSel_.empty();
}

void ItemGestures::copyAutomation(Clip& c) const {
    const model::Session& s = view_.session();
    std::vector<Goes> items;
    double start = c.items.front().position;
    for (const auto& entry : c.items) {
        items.push_back({entry.item, std::nullopt, entry.track});
        start = std::min(start, entry.position);
    }
    const std::vector<Stretch> stretches = stretchesOver(items);
    if (!stretches.empty() && run) {
        json::Value list = json::Value::array();
        for (const Stretch& stretch : stretches) {
            auto of = json::Value::object(
                {{"track", stretch.track.str()}, {"from", stretch.from}, {"to", stretch.to}});
            if (stretch.seconds) of["keeps"] = "time";
            list.push_back(std::move(of));
        }
        auto copied = run("Copy automation",
                          {{"env.copy", json::Value::object({{"stretches", std::move(list)}})}});
        if (!copied && onError) onError(copied.error());
        for (std::size_t i = 0; copied && i < stretches.size(); ++i) {
            const auto entry = std::ranges::find(c.items, stretches[i].track, &Clip::Entry::track);
            c.automation.push_back({stretches[i].track, entry->channelOffset,
                                    stretches[i].from - start,
                                    (*copied)["stretches"].asArray()[i]["pieces"]});
        }
    }
    for (model::Id id : mixedSelection() ? pointEnvelopes() : std::vector<model::Id>{}) {
        const model::Envelope& env = *s.envelopes.find(id);
        const auto track = model::automationTrack(s, env.target);
        const auto frame = envFrame(view_, id, env);
        if (!frame || onItem(s, env.target, items) ||
            std::ranges::any_of(stretches, [&](const Stretch& t) { return t.track == track; }))
            continue;
        const auto picked = selectedPoints(id);
        std::vector<model::EnvPoint> room;
        c.points.now = c.now;
        c.points.parts.push_back({id,
                                  views::copyPoints(beatPoints(s, env, room), picked, frame->scale,
                                                    envUnit(env, frame->scale)),
                                  frame->offsetBeats + picked.front().pos - start});
    }
}

std::vector<EditStep> ItemGestures::automationPaste(
    const Clip& c, double at,
    const std::function<std::optional<model::Id>(std::ptrdiff_t channelOffset)>& target) const {
    const model::Session& s = view_.session();
    // The points first: they are put into their envelopes as those are now.
    std::vector<EditStep> steps = pointSteps(pointPastes(c.points, at, std::nullopt));
    json::Value pieces = json::Value::array();
    std::size_t left = 0, held = 0;
    const model::FrozenObjects frozen(s);
    for (const Clip::Automation& from : c.automation) {
        const auto track = automationFollows ? target(from.channelOffset) : std::nullopt;
        const model::Track* strip = track ? s.tracks.find(*track) : nullptr;
        if (!strip) continue;  // its items are dropped too
        for (const json::Value& copied : from.pieces.asArray()) {
            json::Value piece = copied;
            const std::string& param = piece["param"].asString();
            bool here = false, print = false;
            if (piece.find("track")) {
                piece["track"] = track->str();
                here = strip->type != model::StripType::Master || param == "volume" ||
                       param == "pan" || param == "mute";
            } else if (track == c.now(from.track)) {
                // Its plug-in, rack or send may have gone since.
                for (const char* kind : {"fx", "route", "module"})
                    if (const json::Value* id = piece.find(kind)) {
                        const auto was = model::Id::parse(id->asString());
                        const auto object = was ? c.now(*was) : std::nullopt;
                        if (!object) continue;
                        here = model::automationTrack(s, {*object, param}) == *track;
                        print = frozen.owner(*object) || frozen.rackHome(*object);
                        piece[kind] = object->str();
                    }
            }
            if (!here || print) {
                (here ? held : left) += drawn(piece);
                continue;
            }
            piece["at"] = std::max(0.0, at + from.at);
            pieces.push_back(std::move(piece));
        }
    }
    if (held > 0 && onNotice)
        onNotice(std::to_string(held) + (held == 1 ? " lane" : " lanes") +
                 " of sends not pasted: the track they play into is frozen");
    if (left > 0 && onNotice)
        onNotice(std::to_string(left) + (left == 1 ? " lane" : " lanes") +
                 " of plug-ins, racks and sends not pasted: this track has no such control");
    if (!pieces.asArray().empty())
        steps.push_back({"env.paste", json::Value::object({{"pieces", std::move(pieces)}})});
    return steps;
}

}  // namespace supple::views
