// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "items/import_links.h"

#include <algorithm>
#include <map>

#include "commands/owner_args.h"
#include "supple/model/audio_warp.h"
#include "supple/model/freeze.h"
#include "supple/model/recordings.h"

namespace supple::engine {
using model::Id;
namespace {

class Played {
  public:
    explicit Played(const model::Session& s) : session_(s) {
        const model::FrozenObjects frozen(s);
        const auto add = [&](Id owner, Id track, bool locked) {
            const auto active = ownerActiveTake(s, owner);
            const model::Take* take = active ? s.takes.find(*active) : nullptr;
            if (!take || !take->source || !s.media.find(*take->source)) return;
            by_[*take->source].push_back({owner, track});
            if (locked || model::stretched(*take) || frozen.owner(*take->source))
                settled_.merge(model::recordedWith(s, *take->source));
        };
        for (const auto& e : s.items) add(e.id, e.value->track, e.value->locked);
        for (const auto& e : s.clips) add(e.id, e.value->track, false);
    }
    bool canBeLinked(Id a, Id b) const {
        const auto open = [&](Id file) {
            return by_.contains(file) && !settled_.contains(file) &&
                   session_.media.find(file)->recording != model::kRecordingUnknown;
        };
        if (!open(a) || !open(b)) return false;
        std::set<Id> tracks;
        for (const Id file : {a, b})
            for (const Owner& owner : by_.at(file)) tracks.insert(owner.track);
        return tracks.size() > 1;
    }
    Id by(Id file, const std::set<Id>& made) const {
        const auto& all = by_.at(file);
        const auto own =
            std::ranges::find_if(all, [&](const Owner& owner) { return made.contains(owner.id); });
        return (own == all.end() ? all.front() : *own).id;
    }

  private:
    struct Owner {
        Id id, track;
    };
    const model::Session& session_;
    std::map<Id, std::vector<Owner>> by_;
    std::set<Id> settled_;
};

}  // namespace

std::vector<std::vector<Id>> recordingsToLink(
    const model::Session& s, const std::vector<std::pair<std::string, std::string>>& alike,
    const std::set<Id>& made) {
    if (alike.empty()) return {};
    const Played played(s);
    std::vector<std::set<Id>> recordings;
    for (const auto& [one, other] : alike) {
        const auto a = model::mediaSourceWithHash(s, one), b = model::mediaSourceWithHash(s, other);
        if (!a || !b || model::recordedTogether(s, {*a, *b}) || !played.canBeLinked(*a, *b))
            continue;
        std::set<Id> files{*a, *b};
        std::erase_if(recordings, [&](const std::set<Id>& known) {
            const bool same = known.contains(*a) || known.contains(*b);
            if (same) files.insert(known.begin(), known.end());
            return same;
        });
        recordings.push_back(std::move(files));
    }
    std::ranges::sort(recordings);
    std::vector<std::vector<Id>> out;
    for (const auto& files : recordings) {
        out.emplace_back();
        for (const Id file : files) out.back().push_back(played.by(file, made));
    }
    return out;
}

}  // namespace supple::engine
