// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// track.duplicate: a strip with everything that belongs to it.
#include <algorithm>
#include <map>

#include "commands/command_helpers.h"
#include "plugins/fx_presets.h"
#include "supple/model/take_copy.h"

namespace supple::engine {
namespace {

struct DuplicateArgs {
    std::vector<std::string> tracks;
};
struct DuplicateResult {
    std::vector<std::string> tracks;
};

class TrackCopier {
  public:
    TrackCopier(EngineApp& app, const model::Session& s, Id source)
        : app_(app), txn_(app.txn()), s_(s), source_(source), original_(*s.tracks.find(source)) {}

    Result<Id> run() {
        SUPPLE_TRY(copyStrip());
        copyRoutes();
        SUPPLE_TRY(copyItems());
        copyEnvelopes();
        copyModulation();
        return ids_.at(source_);
    }

  private:
    // Each plug-in with its settings as it sounds now.
    Result<std::vector<Id>> copyChain(const std::vector<Id>& from) {
        std::vector<Id> out;
        for (const Id id : from) {
            const model::FxInstance* original = s_.fx.find(id);
            if (!original) continue;
            detail::PreparedFx copy{*original, {}};
            SUPPLE_TRY(detail::captureLiveState(app_, id, copy.fx, copy.blob));
            out.push_back(ids_[id] = detail::installEffect(app_, copy));
        }
        return out;
    }

    Status copyStrip() {
        model::Track copy = original_;
        copy.children.clear();
        copy.record.input.reset();
        copy.record.midiInput.reset();
        auto main = copyChain(original_.chain);
        if (!main) return std::move(main).error();
        auto input = copyChain(original_.inputChain);
        if (!input) return std::move(input).error();
        copy.chain = std::move(*main);
        copy.inputChain = std::move(*input);
        const Id fresh = ids_[source_] = txn_.create(copy);
        txn_.modify<model::Track>(*original_.parent, [&](model::Track& parent) {
            const auto at = std::find(parent.children.begin(), parent.children.end(), source_);
            parent.children.insert(at == parent.children.end() ? at : at + 1, fresh);
        });
        return {};
    }

    // Its sends and outputs, and the input it records from; a send into one of
    // its own plug-ins goes to the copy's.
    void copyRoutes() {
        const Id fresh = ids_.at(source_);
        for (const auto& r : s_.routes) {
            const bool out = r.value->from.track == source_;
            const bool recorded = original_.record.input == r.id;
            const bool midiInput = original_.record.midiInput == r.id;
            if (!out && !recorded && !midiInput) continue;
            model::Route route = *r.value;
            if (out) route.from.track = fresh;
            if (route.to.track == source_) route.to.track = fresh;
            if (route.to.fx && ids_.contains(*route.to.fx)) route.to.fx = ids_[*route.to.fx];
            const Id copy = ids_[r.id] = txn_.create(std::move(route));
            if (recorded || midiInput)
                txn_.modify<model::Track>(fresh, [&](model::Track& t) {
                    if (recorded) t.record.input = copy;
                    if (midiInput) t.record.midiInput = copy;
                });
        }
    }

    Status copyItems() {
        for (const auto& e : s_.items) {
            if (e.value->track != source_) continue;
            model::Item item = *e.value;
            item.track = ids_.at(source_);
            item.group.reset();  // a group would tie the copy to the original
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
            txn_.create(std::move(item));
        }
        return {};
    }

    void copyEnvelopes() {
        for (const auto& e : s_.envelopes) {
            const auto to = ids_.find(e.value->target.object);
            if (to == ids_.end()) continue;
            model::Envelope envelope = *e.value;
            envelope.target.object = to->second;
            const Id lane = txn_.create(std::move(envelope));
            for (const auto& ai : s_.autoItems) {
                if (ai.value->envelope != e.id) continue;
                model::AutomationItem item = *ai.value;
                item.envelope = lane;
                txn_.create(std::move(item));
            }
        }
    }

    // Every modulation route whose target is on the track: its fader, pan and
    // width, its sends' levels, its plug-ins; its takes' plug-ins came with
    // copyTake. Not a send into it or its record input, whose levels are
    // applied elsewhere.
    void copyModulation() {
        for (const auto& e : s_.modulations) {
            const Id target = e.value->target.object;
            const auto to = ids_.find(target);
            if (to == ids_.end()) continue;
            if (const model::Route* r =
                    target.kind == model::Kind::Route ? s_.routes.find(target) : nullptr;
                r && r->from.track != source_)
                continue;
            model::Modulation copy = *e.value;
            copy.target.object = to->second;
            txn_.copiedRoute(txn_.create(std::move(copy)), e.id);
        }
    }

    EngineApp& app_;
    model::EditTxn& txn_;
    const model::Session& s_;
    const Id source_;
    const model::Track& original_;
    std::map<Id, Id> ids_;  // the original's objects to their copies
};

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
    for (const Id source : sources) {
        auto copy = TrackCopier(app(ctx), s, source).run();
        if (!copy) return std::move(copy).error();
        result.tracks.push_back(copy->str());
    }
    return result;
}

}  // namespace

void registerTrackDuplicateCommand(cmd::Registry& registry) {
    cmd::Command<DuplicateArgs, DuplicateResult> c("track.duplicate", cmd::Kind::Edit);
    c.summary = "Duplicate channels or busses with their FX, items, sends and automation.";
    c.description =
        "Each copy goes right after its original, under the same parent, with the same "
        "settings and name; its main and input chains (each plugin's settings as it sounds "
        "now, as fx.copy), items and takes (unpooled MIDI copied, audio media shared), sends "
        "and record input, the envelopes on the track, its plugins, sends and takes, and "
        "every modulation route whose target is on the track (its fader, pan, width, sends' "
        "levels and plugins, take FX included). Not copied: a folder's children, sends into "
        "the track, and item groups. Masters cannot be duplicated. One undo step; the "
        "copies' ids in the order given.";
    c.tags = {"track"};
    c.args =
        schema::object<DuplicateArgs>("track_duplicate_args")
            .field("tracks", &DuplicateArgs::tracks,
                   schema::arrayOf(schema::string().pattern("^tr_[0-9]+$", "track id")).minItems(1))
            .build();
    c.result = schema::object<DuplicateResult>("track_duplicate_result")
                   .field("tracks", &DuplicateResult::tracks)
                   .build();
    c.errors = {
        {"track.unknown", "no such track", "use a live id from track.list"},
        {"track.strip_type", "a master cannot be duplicated", "duplicate channels and busses"}};
    c.examples = {{"Duplicate a track with its plugins, item and automation",
                   j(R"({"tracks":["tr_1"]})"), j(R"({"tracks":["tr_2"]})"), "song_with_env"}};
    c.run = trackDuplicate;
    addChecked(registry, std::move(c), {.frozen = EditPolicy::Frozen::Allow, .copies = "tracks"});
}

}  // namespace supple::engine
