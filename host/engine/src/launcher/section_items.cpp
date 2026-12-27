// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "launcher/section_items.h"

#include <algorithm>
#include <utility>

#include "launcher/clip_conversion.h"
#include "launcher/scene_launch.h"
#include "launcher/section_bars.h"
#include "midi/heard_midi.h"
#include "supple/model/audio_warp.h"
#include "supple/model/env_shape.h"
#include "supple/model/follow.h"
#include "supple/model/item_edits.h"
#include "supple/model/launcher.h"
#include "supple/model/session_edits.h"

namespace supple::engine {
namespace {

using model::Id;

std::string idList(const std::vector<Id>& ids) {
    std::string out;
    for (Id id : ids) out += (out.empty() ? "" : ", ") + id.str();
    return out;
}

const model::Take* heardTake(const model::Session& s, const model::Item& item) {
    return item.activeTake ? s.takes.find(*item.activeTake) : nullptr;
}
bool isAudio(const model::Session& s, Id item) {
    const model::Take* take = heardTake(s, *s.items.find(item));
    return take && model::clipKindOf(*take) == model::ClipKind::Audio;
}
bool isMidi(const model::Session& s, Id item) {
    const model::Take* take = heardTake(s, *s.items.find(item));
    return take && model::clipKindOf(*take) == model::ClipKind::Midi;
}

// The take's mute automation, silent for its first `beats`.
void muteUntil(model::EditTxn& t, Id take, double beats) {
    const auto muted = [beats](model::Envelope& env) {
        if (!env.active) env.points.clear();
        env.active = true;
        for (auto& p : env.points) p.pos -= beats;
        model::startAtZero(env.points);
        for (auto& p : env.points) p.pos += beats;
        const double after = env.points.empty() ? 0.0 : env.points.front().value;
        if (env.points.empty() || env.points.front().pos > beats)
            env.points.insert(env.points.begin(), {beats, after, model::PointShape::Square, 0});
        env.points.insert(env.points.begin(), {0, 1, model::PointShape::Square, 0});
    };
    for (const auto& e : t.all<model::Envelope>())
        if (e.value->target == model::EnvTarget{take, "mute"}) {
            t.modify<model::Envelope>(e.id, muted);
            return;
        }
    model::Envelope env;
    env.target = {take, "mute"};
    muted(env);
    t.create(std::move(env));
}

}  // namespace

SectionItems::SectionItems(const model::Session& s, double startBeat, double endBeat)
    : s_(s), work_(s, s.version), start_(startBeat), end_(endBeat) {}

std::vector<Id> SectionItems::overlapping(Id track) const {
    std::vector<std::pair<double, Id>> found;
    for (const auto& e : s_.items) {
        if (e.value->track != track) continue;
        const double from = model::itemSpan(s_, *e.value).startBeat;
        if (from < end_ - kEps && model::itemEndBeat(s_, *e.value) > start_ + kEps)
            found.emplace_back(from, e.id);
    }
    std::sort(found.begin(), found.end());
    std::vector<Id> out;
    for (const auto& [from, id] : found) out.push_back(id);
    return out;
}

Status SectionItems::read(bool pooled) {
    std::vector<Refusal> refusals;
    for (Id track : tracksInDisplayOrder(s_)) {
        auto ids = overlapping(track);
        if (s_.tracks.find(track)->type == model::StripType::Master) {
            onMasters_.insert(onMasters_.end(), ids.begin(), ids.end());
            continue;
        }
        if (ids.size() > 1)
            std::erase_if(ids, [&](Id id) {
                if (!s_.items.find(id)->mute) return false;
                muted_.push_back(id);
                return true;
            });
        if (ids.empty()) continue;
        for (Id id : ids) {
            work_.modify<model::Item>(id, [](model::Item& item) {
                item.locked = false;
                item.group.reset();
            });
            if (pooled)
                for (Id take : s_.items.find(id)->takes)
                    if (const auto& source = s_.takes.find(take)->source;
                        source && source->kind == model::Kind::Midi)
                        work_.modify<model::MidiSource>(
                            *source, [](model::MidiSource& midi) { midi.pooled = true; });
        }
        if (auto refused = join(track, std::move(ids))) refusals.push_back(std::move(*refused));
    }
    pieces_ = work_.preview();
    if (refusals.empty()) return {};
    std::string message, hint;
    std::vector<Id> consolidate;
    for (Refusal& r : refusals) {
        message += (message.empty() ? "" : "; ") + r.message;
        if (r.consolidate.empty() && hint.find(r.hint) == std::string::npos) hint += r.hint + "; ";
        consolidate.insert(consolidate.end(), r.consolidate.begin(), r.consolidate.end());
    }
    if (!consolidate.empty())
        hint += "consolidate each track's items first (item.consolidate: " + idList(consolidate) +
                "); ";
    return Error(refusals.front().code, message, "/region", hint + "or capture a smaller region");
}

// Makes one item of a channel's and notes it.
std::optional<SectionItems::Refusal> SectionItems::join(Id track, std::vector<Id> ids) {
    const Id first = ids.front();
    if (auto refused = healed(track, ids)) return refused;
    for (Id& id : ids)
        if (auto refused = cut(id)) return refused;
    const model::Session now = work_.preview();
    const model::Item& item = *now.items.find(ids.front());
    const double late = model::itemSpan(now, item).startBeat - start_;
    if (ids.size() == 1 && (late <= kEps || item.takes.empty())) {
        items_.push_back({ids.front(), first});
        return {};
    }
    const bool midi = isMidi(now, ids.front());
    if (ids.size() == 1 && (!midi || silentBefore(item, late))) {
        if (auto refused = startEarlier(ids.front())) return refused;
        items_.push_back({ids.front(), first});
        return {};
    }
    // Several, or one that would play its source from further back: what is heard is written anew.
    if (ids.size() == 1)
        work_.modify<model::Item>(ids.front(), [](model::Item& it) {
            it.takes = {it.activeTake.value_or(it.takes.front())};
        });
    if (auto merged = detail::mergeMidi(work_.preview(), work_, ids, start_); !merged)
        return Refusal{merged.error().code, merged.error().message, merged.error().hint, {}};
    items_.push_back({ids.front(), first, true});
    return {};
}

// Several items: pieces of one audio item become it again. MIDI items are merged when they are cut.
std::optional<SectionItems::Refusal> SectionItems::healed(Id track, std::vector<Id>& ids) {
    if (ids.size() < 2) return {};
    const model::Session now = work_.preview();
    if (std::ranges::all_of(ids, [&](Id id) { return isAudio(now, id); }))
        if (auto groups = model::healingGroups(now, ids); groups && groups->size() == 1) {
            const model::HealGroup& group = groups->front();
            work_.put<model::Item>(ids.front(), group.item);
            for (const auto& [id, env] : group.envelopes) work_.put<model::Envelope>(id, env);
            ids.resize(1);
            return {};
        }
    const bool plainMidi = std::ranges::all_of(ids, [&](Id id) {
        return isMidi(now, id) && heardTake(now, *now.items.find(id))->chain.empty();
    });
    if (plainMidi) return {};
    return Refusal{"scene.capture.items",
                   track.str() + " has " + std::to_string(ids.size()) + " items in the section (" +
                       idList(ids) + "), and a clip holds one",
                   {},
                   ids};
}

// What of the item is in the section.
std::optional<SectionItems::Refusal> SectionItems::cut(Id& id) {
    const model::Session now = work_.preview();
    const model::Item& item = *now.items.find(id);
    const auto span = model::itemSpan(now, item);
    const auto& map = *now.timeMap;
    const double late = map.secondsAt(start_) - span.startSec,
                 left = span.endSec - map.secondsAt(end_);
    const bool atStart =
        span.startBeat<start_ - kEps, atEnd = model::itemEndBeat(now, item)> end_ + kEps;
    const bool fades = isAudio(now, id);  // a MIDI item's play nothing
    if (fades && atStart && item.fadeIn.length > late)
        return Refusal{"scene.capture.fade",
                       id.str() + " is still fading in at the section's start",
                       {},
                       {id}};
    if (fades && atEnd && item.fadeOut.length > left)
        return Refusal{"scene.capture.fade",
                       id.str() + " is already fading out at the section's end",
                       {},
                       {id}};
    if (atStart) {
        auto parts = model::splitItem(work_, id, start_);
        if (!parts)
            return Refusal{parts.error().code, parts.error().message, parts.error().hint, {}};
        id = parts->second;
    }
    if (atEnd)
        if (auto parts = model::splitItem(work_, id, end_); !parts)
            return Refusal{parts.error().code, parts.error().message, parts.error().hint, {}};
    return {};
}

// Whether every take is silent for the `beats` of its source before the item.
bool SectionItems::silentBefore(const model::Item& item, double beats) const {
    if (item.loop) return false;
    return std::ranges::all_of(item.takes, [&](Id id) {
        const model::Take& take = *work_.get<model::Take>(id);
        if (!take.source || take.startOffset < 1e-9) return true;
        const auto* midi = work_.get<model::MidiSource>(*take.source);
        if (!midi) return false;
        const double from = take.startOffset - beats * take.playrate, ppq = midi->sequence.ppq;
        return std::ranges::none_of(midi->sequence.notes, [&](const midi::Note& n) {
            return static_cast<double>(n.start) < take.startOffset * ppq - .5 &&
                   static_cast<double>(n.start + n.length) > from * ppq;
        });
    });
}

// The item from the section's start on, silent up to where it was.
std::optional<SectionItems::Refusal> SectionItems::startEarlier(Id id) {
    const model::Session now = work_.preview();
    const model::Item& item = *now.items.find(id);
    const auto span = model::itemSpan(now, item);
    const double beats = span.startBeat - start_, startSec = now.timeMap->secondsAt(start_);
    const bool audio = isAudio(now, id), silent = silentBefore(item, beats);
    if (audio && item.fadeIn.length > 0)
        return Refusal{
            "scene.capture.fade",
            id.str() + " fades in after the section's start, and a clip does so at its own",
            {},
            {id}};
    for (Id takeId : item.takes) {
        const model::Take& take = *now.takes.find(takeId);
        if (!silent && !take.chain.empty())
            return Refusal{"scene.capture.items",
                           id.str() +
                               " starts after the section's start, and its take's effects "
                               "would hear what its source has before it",
                           {},
                           {id}};
        for (const auto& e : now.envelopes)
            if (e.value->target.object == takeId) {
                work_.modify<model::Envelope>(e.id, [&](model::Envelope& env) {
                    for (auto& p : env.points) p.pos += beats;
                });
                for (const auto& ai : now.autoItems)
                    if (ai.value->envelope == e.id)
                        work_.modify<model::AutomationItem>(
                            ai.id, [&](model::AutomationItem& a) { a.position += beats; });
            }
        work_.modify<model::Take>(takeId, [&](model::Take& t) {
            if (audio)
                model::rebaseAudioTake(t, startSec - span.startSec,
                                       model::loopSeconds(now, item, take));
            else
                t.startOffset -= beats * t.playrate;
        });
        if (!silent) muteUntil(work_, takeId, beats);
    }
    work_.modify<model::Item>(
        id, [&](model::Item& it) { model::placeItemSeconds(now, it, startSec, span.endSec); });
    return {};
}

}  // namespace supple::engine
