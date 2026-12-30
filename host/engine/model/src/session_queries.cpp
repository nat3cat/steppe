// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Questions about a session that more than one library asks.
#include "supple/model/follow.h"
#include "supple/model/launcher.h"
#include "supple/model/session.h"

#include <algorithm>
#include <array>
#include <set>
#include <tuple>

#include "supple/model/schemas.h"

namespace supple::model {

std::vector<Id> midiFollowers(const Session& s, Id track, std::optional<Id> source) {
    std::vector<Id> out;
    for (const auto& entry : s.modules) {
        const auto& module = *entry.value;
        if (module.type != kNotesModule || module.sourceOff || !module.sourceSends ||
            module.rack == source)
            continue;
        const auto* home = s.racks.find(module.rack);
        if (module.source.value_or(home ? home->track : kMaster) == track) out.push_back(entry.id);
    }
    return out;
}

std::optional<Id> rackSendHome(const Session& s, const Route& r) {
    if (r.midi || !r.from.module || !r.to.track) return std::nullopt;
    const auto* to = s.tracks.find(*r.to.track);
    const auto* module = s.modules.find(*r.from.module);
    const auto* rack = module ? s.racks.find(module->rack) : nullptr;
    if (!to || to->type == StripType::Channel || !rack) return std::nullopt;
    return rack->track;
}

std::optional<Id> recordInput(const Track& channel) {
    return channel.record.midiInput ? channel.record.midiInput : channel.record.input;
}

const Route* midiInputRoute(const Session& s, Id track) {
    const auto* t = s.tracks.find(track);
    if (!t) return nullptr;
    const auto id = recordInput(*t);
    const auto* route = id ? s.routes.find(*id) : nullptr;
    return route && route->from.midiDevice ? route : nullptr;
}

std::vector<Id> modulationsInto(const Session& s, Id fx) {
    std::vector<Id> out;
    for (const auto& e : s.modulations)
        if (e.value->target.object == fx) out.push_back(e.id);
    return out;
}

bool sameModulations(const Session& s, Id a, Id b) {
    using Key = std::tuple<Id, std::string, std::string, double, bool, bool>;
    const auto keys = [&](Id fx) {
        std::vector<Key> out;
        for (const auto& e : s.modulations) {
            const Modulation& m = *e.value;
            if (m.target.object == fx)
                out.emplace_back(m.source.module, m.source.input, m.target.param, m.depth,
                                 m.enabled, m.lane);
        }
        std::sort(out.begin(), out.end());
        return out;
    };
    return keys(a) == keys(b);
}

std::optional<Id> trackOfChainFx(const Session& s, Id fx) {
    for (const auto& e : s.tracks)
        if (std::find(e.value->chain.begin(), e.value->chain.end(), fx) != e.value->chain.end() ||
            std::find(e.value->inputChain.begin(), e.value->inputChain.end(), fx) !=
                e.value->inputChain.end())
            return e.id;
    return std::nullopt;
}

std::optional<TakeFxOwner> takeFxOwner(const Session& s, Id fx) {
    const auto find = [&](const std::vector<Id>& takes) -> std::optional<Id> {
        for (Id take : takes)
            if (const Take* tk = s.takes.find(take))
                if (std::find(tk->chain.begin(), tk->chain.end(), fx) != tk->chain.end())
                    return take;
        return std::nullopt;
    };
    for (const auto& e : s.items)
        if (auto take = find(e.value->takes)) return TakeFxOwner{*take, e.id, e.value->track};
    for (const auto& e : s.clips)
        if (auto take = find(e.value->takes)) return TakeFxOwner{*take, e.id, e.value->track};
    return std::nullopt;
}

bool takeFxPlays(const Session& s, const TakeFxOwner& owner) {
    if (const Item* item = owner.owner.kind == Kind::Item ? s.items.find(owner.owner) : nullptr)
        return !item->mute && item->activeTake == owner.take;
    if (const Clip* clip = owner.owner.kind == Kind::Clip ? s.clips.find(owner.owner) : nullptr)
        return clip->activeTake == owner.take;
    return false;
}

std::optional<Id> trackOfTakeFx(const Session& s, Id fx) {
    if (auto owner = takeFxOwner(s, fx)) return owner->track;
    return std::nullopt;
}

std::optional<Id> modulationTargetNode(const Session& s, const EnvTarget& target) {
    const Id o = target.object;
    if (o.kind == Kind::Fx) {
        if (auto track = trackOfChainFx(s, o)) return track;
        return trackOfTakeFx(s, o);
    }
    if (o.kind == Kind::Track && s.tracks.contains(o)) return o;
    if (const Route* r = o.kind == Kind::Route ? s.routes.find(o) : nullptr) {
        if (r->from.track) return r->from.track;
        if (r->from.module)
            if (const RackModule* m = s.modules.find(*r->from.module)) return m->rack;
    }
    return std::nullopt;
}

std::optional<Id> ModulationNodes::of(const EnvTarget& target) {
    if (target.object.kind != Kind::Fx) return modulationTargetNode(s_, target);
    if (!fxTracks_) {
        fxTracks_.emplace();
        for (const auto& e : s_.tracks)
            for (const auto* chain : {&e.value->chain, &e.value->inputChain})
                for (const Id fx : *chain) fxTracks_->emplace(fx, e.id);
        const auto add = [&](const auto& owners) {
            for (const auto& e : owners)
                for (const Id id : e.value->takes)
                    if (const Take* take = s_.takes.find(id))
                        for (const Id fx : take->chain) fxTracks_->emplace(fx, e.value->track);
        };
        add(s_.items);
        add(s_.clips);
    }
    const auto found = fxTracks_->find(target.object);
    return found == fxTracks_->end() ? std::nullopt : std::optional(found->second);
}

std::optional<Id> trackOfFx(const Session& s, Id fx) {
    for (const auto& e : s.tracks)
        if (std::find(e.value->chain.begin(), e.value->chain.end(), fx) != e.value->chain.end())
            return e.id;
    return std::nullopt;
}

std::optional<Id> moduleOfFx(const Session& s, Id fx) {
    for (const auto& e : s.modules)
        if (e.value->fx == fx) return e.id;
    return std::nullopt;
}

std::optional<Id> rackOfEnd(const Session& s, const CableEnd& end) {
    std::optional<Id> module = end.object;
    if (end.object.kind == Kind::Fx)
        module = moduleOfFx(s, end.object);
    else if (end.object.kind != Kind::Module)
        return std::nullopt;
    const RackModule* m = module ? s.modules.find(*module) : nullptr;
    return m ? std::optional<Id>(m->rack) : std::nullopt;
}

std::optional<CableEnd> CableEnd::parse(std::string_view text) {
    const auto dot = text.find('.');
    if (dot == std::string_view::npos || dot + 1 >= text.size()) return std::nullopt;
    auto id = Id::parse(text.substr(0, dot));
    if (!id || (id->kind != Kind::Module && id->kind != Kind::Fx)) return std::nullopt;
    const std::string_view key = text.substr(dot + 1);
    for (char c : key)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return std::nullopt;
    if (key.front() < 'a' || key.front() > 'z') {
        if (id->kind != Kind::Fx || key.find_first_not_of("0123456789") != std::string_view::npos)
            return std::nullopt;
    }
    return CableEnd{*id, std::string(key)};
}

std::string moduleLabel(const Session& s, Id module) {
    const RackModule* m = s.modules.find(module);
    if (!m) return module.str();
    if (!m->label.empty()) return m->label;
    const bool out = m->type == kOutModule, in = m->type == kInModule;
    if (!out && !in) return {};
    std::size_t place = 0;
    for (const auto& e : s.modules) {
        if (e.value->rack != m->rack || e.value->type != m->type) continue;
        ++place;
        if (e.id == module) break;
    }
    return std::string(out ? "Out " : "In ") + std::to_string(place);
}

std::string rackLabel(const Session& s, Id rack) {
    const Rack* r = s.racks.find(rack);
    if (!r) return rack.str();
    return r->name.empty() ? trackLabel(s, r->track) : r->name;
}

bool sendsTo(const Session& s, Id from, Id to) {
    for (const auto& e : s.routes) {
        const Route& r = *e.value;
        if (r.from.track != from || r.to.track != to || r.to.fx) continue;
        if (std::all_of(r.channels.from.begin(), r.channels.from.end(),
                        [](int c) { return c <= 2; }))
            return true;
    }
    return false;
}

namespace {
std::string_view labelPrefix(StripType type) {
    switch (type) {
        case StripType::Channel:
            return "ch_";
        case StripType::Buss:
            return "buss_";
        case StripType::Master:
            return "mstr_";
    }
    return "ch_";
}
}  // namespace

std::string trackLabel(const Session& s, Id track) {
    const Track* t = s.tracks.find(track);
    if (!t) return track.str();
    if (!t->name.empty()) return t->name;
    if (track == kMaster) return "Master";
    std::size_t place = 0;
    for (const auto& e : s.tracks) {
        if (e.value->type != t->type || e.id == kMaster) continue;
        ++place;
        if (e.id == track) break;
    }
    return std::string(labelPrefix(t->type)) + std::to_string(place);
}

std::string nextTrackName(const Session& s, StripType type) {
    std::set<std::string> taken;
    for (const auto& e : s.tracks) taken.insert(trackLabel(s, e.id));
    for (std::size_t n = 1;; ++n) {
        std::string name = std::string(labelPrefix(type)) + std::to_string(n);
        if (!taken.contains(name)) return name;
    }
}

std::string nextTrackColor(const Session& s) {
    // The search below starts at the first colour, so that one must be a hue.
    static_assert(kTrackColors.front() != "grey", "the palette starts with a hue");
    std::array<std::size_t, kTrackColors.size()> used{};
    for (const auto& e : s.tracks)
        if (const auto at = std::find(kTrackColors.begin(), kTrackColors.end(), e.value->color);
            at != kTrackColors.end())
            ++used[static_cast<std::size_t>(at - kTrackColors.begin())];
    std::size_t best = 0;
    for (std::size_t i = 1; i < kTrackColors.size(); ++i)
        if (kTrackColors[i] != "grey" && used[i] < used[best]) best = i;
    return std::string(kTrackColors[best]);
}

std::optional<Id> mediaSourceWithHash(const Session& s, std::string_view hash) {
    if (hash.empty()) return std::nullopt;  // an unhashed source is not an identity
    for (const auto& e : s.media)
        if (e.value->hash == hash) return e.id;
    return std::nullopt;
}

}  // namespace supple::model
