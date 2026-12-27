// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// track.duplicate: strips with everything that belongs to them, so that each copy plays by itself
// what its original does.
#include <algorithm>
#include <map>
#include <set>

#include "commands/command_helpers.h"
#include "launcher/clip_conversion.h"
#include "plugins/fx_presets.h"
#include "rack/rack_links.h"
#include "supple/model/take_copy.h"

namespace supple::engine {
namespace {

struct DuplicateArgs {
    std::vector<std::string> tracks;
    std::optional<bool> whole;
};
struct DuplicateResult {
    std::vector<std::string> tracks;
};

// Copies `strips` (a buss before what is in it) as one arrangement of their own: whatever one
// copied object says of another, its copy says of the other's copy.
class StripCopier {
  public:
    StripCopier(Context& ctx, const model::Session& s, std::vector<Id> strips, bool whole)
        : ctx_(ctx),
          app_(app(ctx)),
          txn_(app_.txn()),
          s_(s),
          strips_(std::move(strips)),
          whole_(whole) {}

    Status run() {
        for (const Id strip : strips_) SUPPLE_TRY(copyStrip(strip));
        if (whole_) SUPPLE_TRY(copyRacks());
        copyRoutes();
        SUPPLE_TRY(copyItems());
        if (whole_) {
            SUPPLE_TRY(copyClips());
            copyGroups();
        }
        model::copyEnvelopesInto(s_, txn_, copies_);
        copyModulation();
        if (whole_) joinCopies();
        return {};
    }

    Id copyOf(Id original) const { return copies_.at(original); }

  private:
    bool copied(const std::optional<Id>& id) const { return id && copies_.contains(*id); }
    void follow(std::optional<Id>& id) const {
        if (copied(id)) id = copies_.at(*id);
    }
    void follow(Id& id) const {
        if (const auto it = copies_.find(id); it != copies_.end()) id = it->second;
    }

    // A plug-in with its settings as it sounds now.
    Result<Id> copyFx(Id id) {
        detail::PreparedFx copy{*s_.fx.find(id), {}};
        SUPPLE_TRY(detail::captureLiveState(app_, id, copy.fx, copy.blob));
        return copies_[id] = detail::installEffect(app_, copy, id);
    }

    Result<std::vector<Id>> copyChain(const std::vector<Id>& from) {
        std::vector<Id> out;
        for (const Id id : from) {
            if (!s_.fx.contains(id)) continue;
            auto fresh = copyFx(id);
            if (!fresh) return std::move(fresh).error();
            out.push_back(*fresh);
        }
        return out;
    }

    // Right after its original, or in the copy of its buss.
    Status copyStrip(Id strip) {
        const model::Track& original = *s_.tracks.find(strip);
        model::Track copy = original;
        copy.children.clear();
        copy.record.input.reset();
        copy.record.midiInput.reset();
        auto main = copyChain(original.chain);
        if (!main) return std::move(main).error();
        auto input = copyChain(original.inputChain);
        if (!input) return std::move(input).error();
        copy.chain = std::move(*main);
        copy.inputChain = std::move(*input);
        const bool inside = copied(original.parent);
        follow(copy.parent);
        const Id parent = *copy.parent;
        const Id fresh = copies_[strip] = txn_.create(std::move(copy), strip);
        txn_.modify<model::Track>(parent, [&](model::Track& p) {
            const auto at =
                inside ? p.children.end() : std::find(p.children.begin(), p.children.end(), strip);
            p.children.insert(at == p.children.end() ? at : at + 1, fresh);
        });
        return {};
    }

    // The racks that live on the strips. The settings of a module go on naming what is not copied.
    Status copyRacks() {
        const auto racks = std::count_if(s_.racks.begin(), s_.racks.end(),
                                         [&](const auto& r) { return copied(r.value->track); });
        if (racks == 0) return {};
        if (s_.racks.size() + static_cast<std::size_t>(racks) > model::kMaxRacks)
            return Error("rack.limit",
                         "a project holds at most " + std::to_string(model::kMaxRacks) + " racks",
                         "/tracks", "remove racks (rack.remove) first, or copy fewer tracks");
        for (const auto& r : s_.racks) {
            if (!copied(r.value->track)) continue;
            model::Rack rack = *r.value;
            follow(rack.track);
            copies_[r.id] = txn_.create(std::move(rack), r.id);
        }
        for (const auto& m : s_.modules) {
            if (!copied(m.value->rack)) continue;
            model::RackModule module = *m.value;
            follow(module.rack);
            follow(module.source);
            if (module.fx) {
                auto fx = copyFx(*module.fx);
                if (!fx) return std::move(fx).error();
                module.fx = *fx;
            }
            copies_[m.id] = txn_.create(std::move(module), m.id);
        }
        for (const auto& c : s_.cables) {
            if (!copied(c.value->from.object)) continue;
            model::Cable cable = *c.value;
            follow(cable.from.object);
            follow(cable.to.object);
            txn_.create(std::move(cable), c.id);
        }
        return {};
    }

    // What a strip and its racks send, the input it records, and what keys its plug-ins or plays
    // into its racks. Other sends into a strip stay the original's: a second effect return would
    // double what is sent to the first. What goes into a frozen track is in its print, which takes
    // nothing more.
    void copyRoutes() {
        const model::FrozenObjects frozen(s_);
        for (const auto& r : s_.routes) {
            const model::RouteEnd& from = r.value->from;
            const model::RouteEnd& to = r.value->to;
            const model::Track* target = to.track ? s_.tracks.find(*to.track) : nullptr;
            const bool audioInput = target && target->record.input == r.id;
            const bool midiInput = target && target->record.midiInput == r.id;
            if (audioInput && copied(from.module) && !copied(to.track)) {
                ctx_.warn("track.not_copied",
                          "the copy of " + from.module->str() + " plays into no track: " +
                              to.track->str() + " has one input, and keeps the original",
                          "/routes/" + r.id.str());
                continue;
            }
            const bool input = copied(to.track) && (audioInput || midiInput);
            const bool sent = copied(from.track) || copied(from.module);
            const bool heard = whole_ && (copied(to.fx) || copied(to.module));
            if (!input && !sent && !heard) continue;
            const bool within = copied(to.track) || copied(to.fx) || copied(to.module);
            if (const auto print = within ? std::nullopt : frozen.owner(r.id)) {
                ctx_.warn("track.not_copied",
                          "the copy leaves out what " + r.id.str() + " sends into " + print->str() +
                              ", which is frozen",
                          "/routes/" + r.id.str());
                continue;
            }
            model::Route route = *r.value;
            for (model::RouteEnd* end : {&route.from, &route.to}) {
                follow(end->track);
                follow(end->fx);
                follow(end->module);
            }
            const Id copy = copies_[r.id] = txn_.create(std::move(route), r.id);
            if (!input) continue;
            inputs_.insert(r.id);
            txn_.modify<model::Track>(copies_.at(*to.track), [&](model::Track& t) {
                if (audioInput) t.record.input = copy;
                if (midiInput) t.record.midiInput = copy;
            });
        }
    }

    Status copyItems() {
        for (const auto& e : s_.items) {
            if (!copied(e.value->track)) continue;
            model::Item item = *e.value;
            follow(item.track);
            if (item.group) item.group = groupOfCopies(*item.group);
            item.takes.clear();
            for (const Id id : e.value->takes) {
                const model::Take* original = s_.takes.find(id);
                if (!original) continue;
                model::Take take = *original;
                unpoolCopiedSource(take, s_, txn_);
                auto copy = copyTake(s_, txn_, id, std::move(take));
                if (!copy) return std::move(copy).error();
                item.takes.push_back(*copy);
                if (e.value->activeTake == id) item.activeTake = *copy;
            }
            copies_[e.id] = txn_.create(std::move(item), e.id);
        }
        return {};
    }

    // The items of a group are one again among the copies, and not with the originals.
    std::optional<Id> groupOfCopies(Id group) {
        if (!whole_) return std::nullopt;
        const auto it = itemGroups_.find(group);
        if (it != itemGroups_.end()) return it->second;
        // The token is an id that nothing has: a merge renumbers it with the others.
        const Id fresh = txn_.create(model::TrackGroup{}, group);
        txn_.remove<model::TrackGroup>(fresh);
        return itemGroups_[group] = fresh;
    }

    // Each into the same scene: a new track's cells are free.
    Status copyClips() {
        const auto clips = std::count_if(s_.clips.begin(), s_.clips.end(),
                                         [&](const auto& c) { return copied(c.value->track); });
        if (clips == 0) return {};
        if (s_.clips.size() + static_cast<std::size_t>(clips) > model::kMaxClips)
            return Error("clip.limit",
                         "a project holds at most " + std::to_string(model::kMaxClips) + " clips",
                         "/tracks", "remove clips (clip.remove) first, or copy fewer tracks");
        for (const auto& e : s_.clips) {
            if (!copied(e.value->track)) continue;
            model::Clip clip = *e.value;
            follow(clip.track);
            auto takes = copyTakesFor(txn_, s_, e.value->takes, false, {}, "/tracks");
            if (!takes) return std::move(takes).error();
            for (std::size_t i = 0; i < takes->size(); ++i)
                if (e.value->activeTake == e.value->takes[i]) clip.activeTake = (*takes)[i];
            clip.takes = std::move(*takes);
            copies_[e.id] = txn_.create(std::move(clip), e.id);
        }
        return {};
    }

    // The tracks a group reaches, through the VCAs that follow it too.
    void reach(Id group, std::set<Id>& groups, std::set<Id>& tracks) const {
        const model::TrackGroup* g = s_.groups.find(group);
        if (!g || !groups.insert(group).second) return;
        tracks.insert(g->members.begin(), g->members.end());
        if (g->vca)
            for (const Id follower : g->vca->followers) reach(follower, groups, tracks);
    }

    // A group whose tracks are all copied is copied with them, so that an edit of the originals
    // leaves the copies alone. The copies of single tracks join the group, whose VCA is part of
    // how loud they are.
    void copyGroups() {
        for (const auto& g : s_.groups) {
            std::set<Id> groups, tracks;
            reach(g.id, groups, tracks);
            if (!tracks.empty() &&
                std::all_of(tracks.begin(), tracks.end(), [&](Id t) { return copied(t); }))
                copies_[g.id] = txn_.create(*g.value, g.id);
        }
        const auto mapAll = [&](std::vector<Id>& ids) {
            for (Id& id : ids) follow(id);
        };
        const auto addCopies = [&](std::vector<Id>& ids) {
            const std::vector<Id> originals = ids;
            for (const Id id : originals)
                if (copied(id)) ids.push_back(copies_.at(id));
        };
        for (const auto& g : s_.groups) {
            const auto edit = [&](model::TrackGroup& group, const auto& change) {
                change(group.members);
                if (group.vca) change(group.vca->followers);
            };
            if (copied(g.id)) {
                txn_.modify<model::TrackGroup>(copies_.at(g.id),
                                               [&](auto& group) { edit(group, mapAll); });
                continue;
            }
            model::TrackGroup joined = *g.value;
            edit(joined, addCopies);
            if (joined != *g.value) txn_.put<model::TrackGroup>(g.id, std::move(joined));
        }
    }

    // Every modulation route whose target was copied: a fader, pan or width, a send's level, a
    // plug-in; the takes' plug-ins came with copyTake. Not the level of an input, which nothing
    // modulates.
    void copyModulation() {
        auto targets = copies_;
        std::erase_if(targets, [&](const auto& copy) { return inputs_.contains(copy.first); });
        copyRoutesInto(s_, txn_, targets);
    }

    // What the copies say of something that was copied as well: the Mod Out that moves them, the
    // item a score listened to, the rack a take was captured from.
    void joinCopies() {
        const std::vector<Id> made = txn_.created();
        const model::Session now = txn_.preview();
        const auto listen = [&](std::optional<model::MusicRecipe>& music) {
            if (!music) return;
            if (music->input) follow(music->input->item);
            if (music->part) follow(music->part->item);
        };
        for (const Id id : made) {
            if (const auto* m = now.modulations.find(id); m && copied(m->source.module))
                txn_.modify<model::Modulation>(id, [&](auto& r) { follow(r.source.module); });
            if (const auto* a = now.autoItems.find(id); a && a->music)
                txn_.modify<model::AutomationItem>(id, [&](auto& item) { listen(item.music); });
            if (const auto* t = now.takes.find(id); t && (t->music || t->rackCapture))
                txn_.modify<model::Take>(id, [&](model::Take& take) {
                    listen(take.music);
                    if (take.rackCapture && copied(take.rackCapture->rack))
                        relink(*take.rackCapture, now, id);
                });
        }
    }

    // A capture's link follows its rack. What it says was heard stays true or stale, part by part.
    void relink(model::RackCapture& link, const model::Session& now, Id take) {
        const auto owner = [](const model::Session& s, auto&& holds) -> std::optional<Id> {
            for (const auto& i : s.items)
                if (holds(i)) return i.id;
            return {};
        };
        const auto item = owner(now, [&](const auto& i) {
            return std::find(i.value->takes.begin(), i.value->takes.end(), take) !=
                   i.value->takes.end();
        });
        const auto original = owner(s_, [&](const auto& i) {
            const auto it = copies_.find(i.id);
            return item && it != copies_.end() && it->second == *item;
        });
        const auto& modules = *app_.modules();
        const auto was = rack_capture::fingerprint(modules, s_, link, original);
        follow(link.rack);
        for (auto& [role, port] : link.ports)
            if (auto end = model::CableEnd::parse(port)) {
                follow(end->object);
                port = end->str();
            }
        const auto is = rack_capture::fingerprint(modules, now, link, item);
        for (const auto part :
             {&model::RackCaptureFingerprint::rack, &model::RackCaptureFingerprint::automation,
              &model::RackCaptureFingerprint::timing, &model::RackCaptureFingerprint::inputs})
            if (link.fingerprint.*part == was.*part) link.fingerprint.*part = is.*part;
    }

    Context& ctx_;
    EngineApp& app_;
    model::EditTxn& txn_;
    const model::Session& s_;
    const std::vector<Id> strips_;
    const bool whole_;
    std::map<Id, Id> copies_;      // the originals' objects to their copies; not takes
    std::map<Id, Id> itemGroups_;  // the items' group tokens
    std::set<Id> inputs_;          // of copies_, the routes that are a track's input
};

// `strip` and, below it, what it holds, in the order they are shown.
void addBranch(const model::Session& s, Id strip, std::vector<Id>& out) {
    out.push_back(strip);
    for (const Id child : s.tracks.find(strip)->children) addBranch(s, child, out);
}

Result<DuplicateResult> trackDuplicate(const DuplicateArgs& a, cmd::Context& ctx) {
    const auto s = app(ctx).view();
    std::vector<Id> sources;
    for (std::size_t i = 0; i < a.tracks.size(); ++i) {
        const std::string at = "/tracks/" + std::to_string(i);
        auto id = existing<model::Track>(s, a.tracks[i], at);
        if (!id) return std::move(id).error();
        if (s.tracks.find(*id)->type == model::StripType::Master)
            return Error("track.strip_type", "a master cannot be duplicated", at,
                         "duplicate channels and busses");
        if (std::find(sources.begin(), sources.end(), *id) == sources.end()) sources.push_back(*id);
    }
    DuplicateResult result;
    if (!*a.whole) {
        for (const Id source : sources) {
            StripCopier copier(ctx, s, {source}, false);
            SUPPLE_TRY(copier.run());
            result.tracks.push_back(copier.copyOf(source).str());
        }
        return result;
    }
    // One in a buss that is copied comes with the buss, and only there.
    std::vector<Id> strips;
    for (const Id source : sources) {
        auto above = s.tracks.find(source)->parent;
        while (above && std::find(sources.begin(), sources.end(), *above) == sources.end())
            above = s.tracks.find(*above)->parent;
        if (!above) addBranch(s, source, strips);
    }
    StripCopier copier(ctx, s, std::move(strips), true);
    SUPPLE_TRY(copier.run());
    for (const Id source : sources) result.tracks.push_back(copier.copyOf(source).str());
    return result;
}

}  // namespace

void registerTrackDuplicateCommand(cmd::Registry& registry) {
    cmd::Command<DuplicateArgs, DuplicateResult> c("track.duplicate", cmd::Kind::Edit);
    c.summary = "Duplicate channels or busses with all that belongs to them.";
    c.description =
        "Each copy goes right after its original, under the same parent, with the same "
        "settings and name, and plays by itself what the original does: its chains (each "
        "plugin's settings as it sounds now, as fx.copy), items, launcher clips and takes "
        "(unpooled MIDI copied, audio media shared), racks, sends and record input, what keys its "
        "plugins and plays into its racks, and the envelopes and modulation of all of these. A "
        "buss brings the tracks in it. Tracks copied together refer to each other's copies: "
        "a send, a key or a rack between them joins the copies. The copy is in the same "
        "groups and VCAs; a group whose tracks are all copied gets a copy of its own. Not copied: "
        "other sends into the track, what its racks modulate elsewhere, and, with a warning "
        "(track.not_copied), a rack's Out into a track that isn't copied, which has one input, "
        "and what goes into a frozen one. "
        "whole: false copies the strips alone, without the tracks in a buss, racks, clips, key "
        "inputs and groups. Masters cannot be duplicated. One undo step; the "
        "copies' ids in the order given.";
    c.tags = {"track"};
    c.args =
        schema::object<DuplicateArgs>("track_duplicate_args")
            .field("tracks", &DuplicateArgs::tracks,
                   schema::arrayOf(schema::string().pattern("^tr_[0-9]+$", "track id")).minItems(1))
            .field("whole", &DuplicateArgs::whole,
                   schema::boolean().doc("Bring racks, clips, key inputs, groups and the tracks in "
                                         "a buss too; default true"))
            .build();
    c.result = schema::object<DuplicateResult>("track_duplicate_result")
                   .field("tracks", &DuplicateResult::tracks)
                   .build();
    c.errors = {
        {"track.unknown", "no such track", "use a live id from track.list"},
        {"track.strip_type", "a master cannot be duplicated", "duplicate channels and busses"},
        {"rack.limit", "the copies' racks would pass the project's limit",
         "remove racks first, or copy fewer tracks"},
        {"clip.limit", "the copies' clips would pass the project's limit",
         "remove clips first, or copy fewer tracks"}};
    c.examples = {{"Duplicate a track with its plugins, item and automation",
                   j(R"({"tracks":["tr_1"]})"), j(R"({"tracks":["tr_2"]})"), "song_with_env"}};
    // Said in what a branch replays: a step that doesn't say was recorded by a build that copied
    // the strips alone, and has to make the same objects again.
    c.resolve = [](DuplicateArgs& a, Context& ctx) -> Status {
        if (!a.whole) a.whole = !app(ctx).history().replaying();
        return {};
    };
    c.run = trackDuplicate;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow, .copies = "tracks"});
}

}  // namespace supple::engine
