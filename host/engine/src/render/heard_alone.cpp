// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/heard_alone.h"

#include <algorithm>
#include <cstdint>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

#include "supple/time/timeline.h"

namespace supple::engine {

using model::Id;

void hearAlone(model::EditTxn& view, const PrintedItem& print) {
    view.modify<model::Item>(print.item, [&](model::Item& x) {
        x.activeTake = print.take;
        x.mute = false;
        x.gainDb = 0;
    });
}

HeardAlone::View::View(model::Session s, const model::TakeOwners& owners)
    : session(std::move(s)), spliced(session, owners, session.project->sampleRate) {}

HeardAlone::HeardAlone(const model::Session& s, std::span<const PrintedItem> prints) : owners_(s) {
    views_.emplace_back(s, owners_);
    std::map<Id, Id> others;  // the takes of those that it plays otherwise
    std::set<Id> tracks;
    for (const auto& [id, take] : prints) {
        const model::Item& item = *s.items.find(id);
        if (item.activeTake == take && !item.mute) continue;
        others.emplace(id, take);
        tracks.insert(item.track);
    }
    if (others.empty()) return;
    // Items meet only within a stretch of their track that has no gap. So one of each such stretch
    // goes into a view, with the rest of the stretch around it. Those that were recorded with
    // others meet what they do together with them, whatever track they are on: these have a view
    // of all items.
    const auto recorded = [&](const model::Item& item) {
        const auto* take = item.activeTake ? s.takes.find(*item.activeTake) : nullptr;
        const auto* media = take && take->source ? s.media.find(*take->source) : nullptr;
        return media && (!media->recording.empty() || !media->prints.empty());
    };
    struct Place {
        Id track;
        std::int64_t begin, end;
        const model::IdMap<model::Item>::Entry* entry;
    };
    std::vector<Place> places;
    for (const auto& e : s.items) {
        if (!tracks.contains(e.value->track)) continue;
        const model::ItemSpan span = model::itemSpan(s, *e.value);
        const double rate = s.project->sampleRate;
        places.push_back({e.value->track, time::samplesAt(span.startSec, rate),
                          time::samplesAt(span.endSec, rate), &e});
    }
    std::ranges::sort(places, [](const Place& a, const Place& b) {
        return std::tie(a.track, a.begin, a.entry->id) < std::tie(b.track, b.begin, b.entry->id);
    });
    std::vector<std::vector<Place>> around;  // of each view
    std::vector<std::vector<PrintedItem>> heard;
    std::vector<PrintedItem> among;
    for (auto from = places.begin(); from != places.end();) {
        auto to = from;
        for (std::int64_t end = from->end;
             to != places.end() && to->track == from->track && to->begin <= end; ++to)
            end = std::max(end, to->end);
        const auto plays = [&](const Place& place) {
            const auto other = others.find(place.entry->id);
            if (other == others.end()) return recorded(*place.entry->value);
            model::Item item = *place.entry->value;
            item.activeTake = other->second;
            return recorded(item);
        };
        if (std::any_of(from, to, plays)) {
            for (; from != to; ++from)
                if (const auto other = others.find(from->entry->id); other != others.end())
                    among.push_back({other->first, other->second});
            continue;
        }
        std::size_t view = 0;
        for (auto at = from; at != to; ++at) {
            const auto other = others.find(at->entry->id);
            if (other == others.end()) continue;
            if (around.size() == view) {
                around.emplace_back();
                heard.emplace_back();
            }
            around[view].insert(around[view].end(), from, to);
            heard[view].push_back({other->first, other->second});
            in_.emplace(other->first, views_.size() + view++);
        }
        from = to;
    }
    for (std::size_t view = 0; view < around.size(); ++view) {
        std::set<Id> near;
        for (const Place& place : around[view]) near.insert(place.entry->id);
        model::Session part = s;
        part.clips = {};
        part.items = s.items.where([&](const auto& e) { return near.contains(e.id); });
        model::EditTxn txn(part, s.version);
        for (const PrintedItem& print : heard[view]) hearAlone(txn, print);
        views_.emplace_back(txn.preview(), owners_);
    }
    for (const PrintedItem& print : among) {
        in_.emplace(print.item, views_.size());
        model::Session all = s;
        all.clips = {};
        model::EditTxn txn(all, s.version);
        hearAlone(txn, print);
        views_.emplace_back(txn.preview(), owners_);
    }
}

const detail::SplicedTakes& HeardAlone::spliced(const PrintedItem& print) const {
    const auto other = in_.find(print.item);
    return views_[other == in_.end() ? 0 : other->second].spliced;
}

}  // namespace supple::engine
