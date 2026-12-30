// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/render_view.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <set>
#include <utility>

#include "project/spliced_takes.h"
#include "supple/base/sha256.h"
#include "supple/model/freeze.h"
#include "supple/model/schemas.h"
#include "supple/model/stretched_together.h"
#include "supple/model/versions.h"

namespace supple::engine {

using model::Id;
using model::Kind;
using model::Session;

namespace {

// The node a route leaves and the one it reaches: a track's, or for a
// module end its rack's (ADR-0062).
std::pair<std::optional<Id>, std::optional<Id>> routeNodes(const Session& s,
                                                           const model::Route& r) {
    auto rackOf = [&](Id module) -> std::optional<Id> {
        const model::RackModule* m = s.modules.find(module);
        return m ? std::optional<Id>(m->rack) : std::nullopt;
    };
    std::optional<Id> from = r.from.module ? rackOf(*r.from.module) : r.from.track;
    std::optional<Id> to = r.to.module ? rackOf(*r.to.module)
                           : r.to.fx   ? model::trackOfFx(s, *r.to.fx)
                                       : r.to.track;
    return {from, to};
}

// The track whose notes a Notes module plays.
Id notesTrack(const Session& s, const model::RackModule& module) {
    const model::Rack* rack = s.racks.find(module.rack);
    return module.source.value_or(rack ? rack->track : model::kMaster);
}

// `to` sounds of `from`. Both are tracks or racks.
struct Feed {
    Id from, to;
};
void addParentSends(const Session& s, std::vector<Feed>& feeds) {
    for (const auto& e : s.tracks)
        if (e.value->parentSend.enabled && e.value->parent)
            feeds.push_back({e.id, *e.value->parent});
}
// All other ways. `modulated`: with what moves something of a node too.
void addSends(const Session& s, bool modulated, const std::function<bool(const model::Route&)>& no,
              std::vector<Feed>& feeds) {
    for (const auto& entry : s.routes) {
        if (no(*entry.value)) continue;
        const auto [from, to] = routeNodes(s, *entry.value);
        if (!to) continue;
        if (from) feeds.push_back({*from, *to});
        // A rack send follows its home channel's mute.
        if (const auto home = model::rackSendHome(s, *entry.value)) feeds.push_back({*home, *to});
    }
    // A modulation's source rack runs before its target (ADR-0096).
    if (modulated) {
        model::ModulationNodes nodes(s);
        for (const auto& entry : s.modulations) {
            const auto node = nodes.of(entry.value->target);
            const model::RackModule* module = s.modules.find(entry.value->source.module);
            if (!node || !module) continue;
            feeds.push_back({module->rack, *node});
            if (const model::Rack* rack = s.racks.find(module->rack))
                feeds.push_back({rack->track, *node});
        }
    }
    // A Notes source includes incoming sends, whose channel node must
    // remain available so its implicit reader edges can be compiled.
    for (const auto& entry : s.modules) {
        const auto& module = *entry.value;
        if (module.type != model::kNotesModule || module.sourceOff || !module.sourceSends) continue;
        feeds.push_back({notesTrack(s, module), module.rack});
    }
}

// What reaches a node directly.
class Feeds {
  public:
    explicit Feeds(std::vector<Feed> feeds) : feeds_(std::move(feeds)) {
        std::ranges::sort(feeds_, {}, &Feed::to);
    }
    auto into(Id node) const { return std::ranges::equal_range(feeds_, node, {}, &Feed::to); }
    // Adds to `reached` what reaches one of `next`, they included.
    void follow(std::vector<Id> next, std::set<Id>& reached) const {
        while (!next.empty()) {
            const Id node = next.back();
            next.pop_back();
            if (!reached.insert(node).second) continue;
            for (const Feed& feed : into(node)) next.push_back(feed.from);
        }
    }

  private:
    std::vector<Feed> feeds_;
};

// The nodes whose sound or notes reach a target, it included, and the tracks whose MIDI items a
// Notes module among them plays.
struct Upstream {
    std::set<Id> keep, midiSources;
};

std::set<Id> notesHeardIn(const Session& s, const std::set<Id>& nodes) {
    std::set<Id> tracks;
    for (const auto& entry : s.modules) {
        const model::RackModule& m = *entry.value;
        if (m.type != model::kNotesModule || m.sourceOff || !nodes.count(m.rack)) continue;
        if (m.source || s.racks.contains(m.rack)) tracks.insert(notesTrack(s, m));
    }
    return tracks;
}

// Whether a route brings notes into a track that is auditioned with others.
bool auditioned(const std::set<Id>& targets, const model::Route& r) {
    return r.midi && r.to.track && targets.contains(*r.to.track);
}

Upstream upstreamOf(const Session& source, const std::set<Id>& targets, bool auditionNotes,
                    bool modulated) {
    std::vector<Feed> feeds;
    addParentSends(source, feeds);
    addSends(
        source, modulated,
        [&](const model::Route& r) { return auditionNotes && auditioned(targets, r); }, feeds);
    Upstream up;
    Feeds(std::move(feeds)).follow({targets.begin(), targets.end()}, up.keep);
    up.midiSources = notesHeardIn(source, up.keep);
    return up;
}

// Takes items out of a private view in which `heard` are played, and nothing of what they own. One
// whose take is stretched with one of these (model::StretchedTogether) stays there, silent.
void leaveOutItems(Session& view, const std::set<Id>& leaving, const std::set<Id>& heard) {
    const auto stay = model::StretchedTogether(view).with(heard);
    std::set<Id> gone;
    model::IdMap<model::Item>::Builder items(view.items);
    for (const Id id : leaving) {
        const auto* entry = view.items.entry(id);
        if (!entry) continue;
        const auto& takes = entry->value->takes;
        if (std::none_of(takes.begin(), takes.end(), [&](Id t) { return stay.contains(t); })) {
            gone.insert(id);
            continue;
        }
        auto silent = std::make_shared<model::Item>(*entry->value);
        silent->activeTake.reset();
        items.put(id, entry->rev, std::move(silent));
    }
    view.items = items.build().where([&](const auto& e) { return !gone.contains(e.id); });
}

// How takes that are heard meet what lies beside them, whether that is heard or left out.
class Meetings {
  public:
    void add(const detail::SplicedTakes& spliced, Id take) {
        ++count_;
        const auto [before, after] = spliced.joins(take);
        const std::string heard = spliced.heardOfOthers(take);
        if (before || after || !heard.empty()) told_ += std::to_string(count_) + " " + heard + "\n";
    }
    std::string hash() const { return told_.empty() ? "" : "," + sha256Hex(told_); }

  private:
    std::size_t count_ = 0;
    std::string told_;
};

// Of the tracks that are printed at once, those that a print of another one reads.
struct ReadByOthers {
    std::set<Id> tracks;  // all of it
    std::set<Id> items;   // at least the notes in its items
};

// What `prints` read of the session.
Session printView(const Session& session, const std::vector<PrintedItem>& prints,
                  const ReadByOthers& read, const SetUp& setUp) {
    model::EditTxn view(session, session.version);
    std::set<Id> alone, played, heard;
    for (const auto& [item, take] : prints) {
        played.insert(item);
        heard.insert(take);
        const Id track = session.items.find(item)->track;
        if (read.tracks.contains(track) || !alone.insert(track).second) continue;
        if (setUp) setUp(view, track);
        view.modify<model::Track>(track, [](model::Track& t) { t = model::printedTrack(t); });
    }
    Session s = view.preview();
    // Where a printed track goes is not read, nor so its place among others.
    model::IdMap<model::Track>::Builder parents(s.tracks);
    for (const auto& e : s.tracks) {
        if (std::ranges::none_of(e.value->children, [&](Id id) { return alone.contains(id); }))
            continue;
        auto parent = std::make_shared<model::Track>(*e.value);
        std::erase_if(parent->children, [&](Id id) { return alone.contains(id); });
        parents.put(e.id, e.rev, std::move(parent));
    }
    s.tracks = parents.build();
    // No envelope or modulation of a strip acts before its fader.
    const auto before = [&](const auto& e) { return !alone.contains(e.value->target.object); };
    s.envelopes = s.envelopes.where(before);
    s.modulations = s.modulations.where(before);
    std::set<Id> leaving;
    for (const auto& e : s.items) {
        if (!alone.contains(e.value->track) || read.items.contains(e.value->track)) {
            if (e.value->activeTake) heard.insert(*e.value->activeTake);
        } else if (!played.contains(e.id)) {
            leaving.insert(e.id);
        }
    }
    if (!leaving.empty()) leaveOutItems(s, leaving, heard);
    return s;
}

// `view`: with all of `tracks` as they are printed.
ReadByOthers readByOthers(const Session& session, const Session& view, const std::set<Id>& tracks) {
    ReadByOthers out;
    if (tracks.contains(model::kMaster)) {  // whose print reads everything
        out.tracks = tracks;
        out.tracks.erase(model::kMaster);
        return out;
    }
    const auto feedsOf = [&](const Session& s) {
        std::vector<Feed> feeds;
        addParentSends(session, feeds);
        addSends(s, true, [](const model::Route&) { return false; }, feeds);
        return Feeds(std::move(feeds));
    };
    const Feeds printed = feedsOf(view), others = feedsOf(session);
    for (const Id track : tracks) {
        std::vector<Id> next;
        for (const Feed& feed : printed.into(track)) next.push_back(feed.from);
        std::set<Id> reached{track};
        others.follow(std::move(next), reached);
        reached.erase(track);
        std::ranges::set_intersection(reached, tracks, std::inserter(out.tracks, out.tracks.end()));
        for (const Id played : notesHeardIn(session, reached))
            if (played != track && tracks.contains(played)) out.items.insert(played);
    }
    return out;
}

}  // namespace

std::set<Id> tracksInto(const Session& source, Id target) {
    const Upstream up = upstreamOf(source, {target}, false, false);
    std::set<Id> tracks = up.midiSources;
    for (Id id : up.keep)
        if (id.kind == Kind::Track) tracks.insert(id);
    return tracks;
}

namespace {
Session upstreamSession(const Session& source, const std::set<Id>& targets, bool auditionNotes) {
    if (targets.contains(model::kMaster)) return source;
    Session s = source;
    auto [keep, midiSources] = upstreamOf(source, targets, auditionNotes, true);
    const bool masterFeedsTarget = keep.count(model::kMaster) != 0;
    keep.insert(model::kMaster);
    // A target's sends toward the master are irrelevant to its tap. Retain a
    // harmless root connection so the compiler still orders the master last.
    const auto kept = [&](const auto& entry) { return keep.count(entry.id) != 0; };
    s.tracks = source.tracks.where(kept);
    model::IdMap<model::Track>::Builder tracks(s.tracks);
    for (const auto& entry : source.tracks) {
        if (!kept(entry)) continue;
        if (entry.id == model::kMaster && !masterFeedsTarget) {
            auto master = std::make_shared<model::Track>(*entry.value);
            master->chain.clear();
            master->mute = false;
            tracks.put(entry.id, entry.rev, std::move(master));
        } else if (entry.value->parent && !keep.count(*entry.value->parent)) {
            auto track = std::make_shared<model::Track>(*entry.value);
            track->parent = model::kMaster;
            track->parentSend.enabled = true;
            tracks.put(entry.id, entry.rev, std::move(track));
        }
    }
    s.tracks = tracks.build();
    const auto gone = [&](Id master) { return !keep.count(master); };
    if (std::ranges::any_of(source.project->masters, gone)) {
        auto project = std::make_shared<model::Project>(*source.project);
        std::erase_if(project->masters, gone);
        s.project = std::move(project);
    }
    s.items = source.items.where([&](const auto& entry) {
        const Id track = entry.value->track;
        return track != model::kMaster && (keep.count(track) || midiSources.count(track));
    });
    s.routes = source.routes.where([&](const auto& entry) {
        const auto [from, to] = routeNodes(source, *entry.value);
        return from && to && keep.count(*from) && keep.count(*to) &&
               !(auditionNotes && auditioned(targets, *entry.value));
    });
    s.racks = source.racks.where(kept);
    // Modulation routes whose source rack or target went with the rest.
    model::ModulationNodes nodes(source);
    s.modulations = source.modulations.where([&](const auto& entry) {
        const auto node = nodes.of(entry.value->target);
        const model::RackModule* module = source.modules.find(entry.value->source.module);
        return node && module && keep.count(*node) && keep.count(module->rack);
    });
    return s;
}

// What renders of `targets` read together.
std::string readHash(const Session& source, const std::set<Id>& targets) {
    const Session s = upstreamSession(source, targets, false);
    std::set<Id> ids;
    for (const auto& e : s.tracks) {
        ids.insert(e.id);
        ids.insert(e.value->chain.begin(), e.value->chain.end());
        ids.insert(e.value->inputChain.begin(), e.value->inputChain.end());
    }
    for (const auto& e : s.items) {
        ids.insert(e.id);
        for (Id takeId : e.value->takes) {
            ids.insert(takeId);
            if (const model::Take* take = s.takes.find(takeId)) {
                if (take->source) ids.insert(*take->source);
                ids.insert(take->chain.begin(), take->chain.end());
            }
        }
    }
    for (const auto& e : s.routes) ids.insert(e.id);
    for (const auto& e : s.racks) ids.insert(e.id);
    for (const auto& e : s.modulations) ids.insert(e.id);
    for (const auto& e : s.modules)
        if (ids.count(e.value->rack)) {
            ids.insert(e.id);
            if (e.value->fx) ids.insert(*e.value->fx);
        }
    for (const auto& e : s.cables)
        if (const auto rack = model::rackOfEnd(s, e.value->from); rack && ids.count(*rack))
            ids.insert(e.id);
    for (const auto& e : s.groups)
        if (std::any_of(e.value->members.begin(), e.value->members.end(),
                        [&](Id member) { return ids.count(member) != 0; }))
            ids.insert(e.id);
    for (const auto& e : s.envelopes)
        if (ids.count(e.value->target.object)) ids.insert(e.id);
    for (const auto& e : s.autoItems)
        if (ids.count(e.value->envelope)) ids.insert(e.id);
    // What lies outside the closure keeps its spelling where something in it is named after
    // it, and so the numbers are in a range that no project reaches.
    std::map<Id, Id> numbers;
    model::Counters counters;
    for (Id id : ids) numbers[id] = Id{id.kind, 0x40000000u + ++counters[id.kind]};
    auto value = json::Value::object({{"project", model::toJson(*s.project)}});
    const auto every = [&](const char* key, const auto& objects) {
        json::Value list = json::Value::array();
        for (const auto& e : objects) list.push_back(model::toJson(*e.value));
        value[key] = std::move(list);
    };
    every("tempo", s.tempo);
    every("meters", s.meters);
    every("context", s.context);
    json::Value objects = json::Value::array();
    const auto append = [&](const auto& map) {
        using T = typename std::decay_t<decltype(*map.begin()->value)>;
        for (const auto& e : map)
            if (ids.count(e.id)) {
                json::Value one;
                if constexpr (std::is_same_v<T, model::MediaSource>) {
                    one = model::toJson(model::soundingMedia(*e.value, ids));
                } else if constexpr (!std::is_same_v<T, model::Track>) {
                    one = model::toJson(*e.value);
                    one.asObject().erase("warped_with");  // told by `stretched` below
                } else {
                    one = model::toJson(model::soundingTrack(*e.value));
                    // Its children outside the closure are not read.
                    json::Value kept = json::Value::array();
                    for (Id child : e.value->children)
                        if (ids.count(child)) kept.push_back(child.str());
                    one["children"] = std::move(kept);
                }
                objects.push_back(numbers.at(e.id).str());
                objects.push_back(model::remapIds(one, model::schemaOf<T>().jsonSchema(), numbers));
            }
    };
    append(s.tracks);
    append(s.groups);
    append(s.items);
    append(s.takes);
    append(s.media);
    append(s.midi);
    append(s.fx);
    append(s.routes);
    append(s.envelopes);
    append(s.autoItems);
    append(s.racks);
    append(s.modules);
    append(s.cables);
    append(s.modulations);
    value["objects"] = std::move(objects);
    // What the kept takes are stretched with, and from where on, which is all that others have
    // to do with how they sound.
    json::Value runs = json::Value::array();
    const model::StretchedTogether together(source);
    std::set<Id> told;
    for (const auto& e : s.takes) {
        if (!ids.contains(e.id) || told.contains(e.id)) continue;
        const model::StretchedRun run = together.of(e.id);
        bool earlier = false;  // than one of them alone would be
        for (const auto& heard : run.takes) {
            told.insert(heard.take);
            const auto& markers = s.takes.find(heard.take)->stretchMarkers;
            earlier |= ids.contains(heard.take) && run.recording && !markers.empty() &&
                       run.from < std::min(0., -markers.front().itemPos);
        }
        if (run.files.size() < 2 && !earlier) continue;
        json::Value one = json::Value::array();
        one.push_back(numbers.at(e.id).str());
        one.push_back(run.from);
        for (const auto& file : run.files) {
            one.push_back(file.offset);
            if (const auto* media = source.media.find(file.source))
                one.push_back(model::toJson(model::soundingMedia(*media, std::set<Id>())));
        }
        runs.push_back(std::move(one));
    }
    if (runs.size()) value["stretched"] = std::move(runs);
    return "sha256:" + sha256Hex(json::writeCompact(value));
}

}  // namespace

Session upstreamSession(const Session& source, Id target, bool auditionNotes) {
    return upstreamSession(source, std::set<Id>{target}, auditionNotes);
}

std::string upstreamFingerprint(const Session& source, Id target, const std::set<Id>& leftOut) {
    if (leftOut.empty()) return readHash(source, {target});
    std::set<Id> heard;
    Meetings met;
    const model::TakeOwners owners(source);
    const detail::SplicedTakes spliced(source, owners, source.project->sampleRate);
    for (const auto& e : source.items) {
        if (!e.value->activeTake || leftOut.contains(e.id)) continue;
        heard.insert(*e.value->activeTake);
        met.add(spliced, *e.value->activeTake);
    }
    Session view = source;
    leaveOutItems(view, leftOut, heard);
    return readHash(view, {target}) + met.hash();
}

std::string printsFingerprint(const Session& session, const std::vector<PrintedItem>& prints,
                              const Spliced& spliced, const SetUp& setUp) {
    std::set<Id> tracks;
    for (const PrintedItem& print : prints) tracks.insert(session.items.find(print.item)->track);
    const ReadByOthers read =
        tracks.size() < 2 ? ReadByOthers{}
                          : readByOthers(session, printView(session, prints, {}, setUp), tracks);
    Meetings met;
    for (const PrintedItem& print : prints) met.add(spliced(print), print.take);
    return readHash(printView(session, prints, read, setUp), tracks) + met.hash();
}

}  // namespace supple::engine
