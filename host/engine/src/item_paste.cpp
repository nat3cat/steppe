// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A clipboard version is a separate ID space. Read it by its original keys and
// record just the references a paste borrows from its destination.
#include <algorithm>
#include "command_helpers.h"
#include "owner_args.h"
#include "supple/model/schemas.h"
#include "supple/model/take_copy.h"
#include "supple/time/timeline.h"

namespace supple::engine {
namespace {

struct PastePlacement {
    std::string item, track;
    double position = 0;
};

struct Binding {
    std::string source;
    Id use;
};

struct ItemPasteArgs {
    std::optional<std::int64_t> version;
    std::vector<PastePlacement> items;
    std::vector<Binding> bindings;
};

struct ItemPasteResult {
    std::vector<std::string> items;
};

schema::Schema<ItemPasteArgs> pasteSchema(bool receipt) {
    // In the internal history step 'item' and 'source' are keys in the saved
    // version. Leave them as strings. The destination 'track' and 'use' are
    // ID fields, remapped on every replay, including a merge of a merge.
    auto placement =
        schema::object<PastePlacement>("paste_placement")
            .field("item", &PastePlacement::item, receipt ? schema::string() : timelineItemArg())
            .field("track", &PastePlacement::track, idArg("tr", "Track"))
            .field("position", &PastePlacement::position, schema::number().min(0))
            .build();
    auto args = schema::object<ItemPasteArgs>("item_paste_args");
    args.field("version", &ItemPasteArgs::version, schema::integer().min(1));
    args.field("items", &ItemPasteArgs::items, schema::arrayOf(placement));
    if (receipt) {
        auto binding = schema::object<Binding>("paste_binding")
                           .field("source", &Binding::source, schema::string())
                           .field("use", &Binding::use, model::idSchema())
                           .build();
        args.field("bindings", &ItemPasteArgs::bindings, schema::arrayOf(binding));
    }
    return args.build();
}

Error changed(std::string what) {
    return Error("item.source", "the copied " + std::move(what) + " no longer matches this branch",
                 "/version",
                 "undo the paste on the source branch and copy the items again on the destination");
}

bool sameAudio(const model::MediaSource& a, const model::MediaSource& b) {
    if (!a.hash.empty() && !b.hash.empty()) return a.hash == b.hash;
    return a.path == b.path && a.format == b.format && a.sampleRate == b.sampleRate &&
           a.channels == b.channels && a.frames == b.frames;
}

// Reuse is decided at the original paste. Replays must make the same number
// of copies in the same order so later edits address the right objects.
struct Clipboard {
    const model::Session& source;
    const model::Session& now;
    model::EditTxn& txn;
    bool replay;
    model::VersionStore::Correspondence history;
    std::map<Id, Id> bindings, restored;

    std::optional<Id> match(Id id) const {
        if (!replay) return history.match(id);
        if (auto it = bindings.find(id); it != bindings.end()) return it->second;
        return {};
    }

    std::optional<Id> origin(std::optional<Id> id) {
        if (!id) return {};
        const auto target = match(*id);
        if (target) bindings[*id] = *target;
        return target;
    }

    Result<Id> media(Id id) {
        if (const auto found = restored.find(id); found != restored.end()) return found->second;
        const auto* md = source.media.find(id);
        if (!md) return changed("audio");
        auto target = match(id);
        if (target) {
            const auto* present = now.media.find(*target);
            if (!present || !sameAudio(*md, *present)) {
                if (replay) return changed("audio");
                target.reset();
            }
        }
        // The same immutable recording can already have a different ID.
        if (!target && !replay && !md->hash.empty())
            target = model::mediaSourceWithHash(now, md->hash);
        if (target) return bindings[id] = *target;
        return restored[id] = txn.create(*md);
    }

    Result<Id> notes(Id id) {
        const auto* midi = source.midi.find(id);
        if (!midi) return changed("MIDI");
        if (midi->pooled) {
            if (const auto target = match(id)) {
                const auto* pool = now.midi.find(*target);
                if (pool && pool->pooled && pool->sequence == midi->sequence &&
                    pool->musicBase == midi->musicBase)
                    return bindings[id] = *target;
                if (replay) return changed("MIDI pool");
            }
        }
        auto fresh = *midi;
        fresh.pooled = false;
        return txn.create(std::move(fresh));
    }

    Status recipe(std::optional<model::MusicRecipe>& score) {
        if (!score) return {};
        if (auto& part = score->part) part->item = origin(part->item);
        if (auto& input = score->input) {
            input->item = origin(input->item);
            if (const auto bound = model::mediaSourceWithHash(source, input->hash)) {
                auto sound = media(*bound);
                if (!sound) return sound.error();
            }
        }
        return {};
    }

    Status prepare(model::Take& tk) {
        if (tk.source) {
            auto next =
                tk.source->kind == model::Kind::Media ? media(*tk.source) : notes(*tk.source);
            if (!next) return next.error();
            tk.source = *next;
        }
        // A rack capture link (ADR-0156) follows its rack into this history, or is dropped: a
        // copy never renders some other rack that happens to share the id.
        if (tk.rackCapture) {
            if (const auto rack = origin(tk.rackCapture->rack); rack && now.racks.contains(*rack))
                tk.rackCapture->rack = *rack;
            else
                tk.rackCapture.reset();
        }
        return recipe(tk.music);
    }

    // copyTake reads envelopes and routes by their original targets. Project
    // only their external references into the destination's ID space.
    Result<model::Session> processing(const std::set<Id>& fx, Context& ctx) {
        if (fx.empty()) return source;
        model::EditTxn view(source, source.version);
        for (const auto& route : source.modulations) {
            if (!fx.contains(route.value->target.object)) continue;
            const auto module = route.value->source.module;
            if (const auto target = origin(module)) {
                if (*target != module)
                    view.modify<model::Modulation>(route.id,
                                                   [&](auto& m) { m.source.module = *target; });
            } else {
                view.remove<model::Modulation>(route.id);
                ctx.warn("modulation.not_copied",
                         route.id.str() +
                             " was not copied because its Mod Out is on another branch. Route it "
                             "again with modulation.add.",
                         {}, "source");
            }
        }
        for (const auto& e : source.autoItems) {
            const auto* env = source.envelopes.find(e.value->envelope);
            if (!env || !fx.contains(env->target.object)) continue;
            auto ai = *e.value;
            if (ai.pool) {
                const auto id = match(e.id);
                const auto* current = id ? now.autoItems.find(*id) : nullptr;
                if (current && current->pool && current->sourceLength == ai.sourceLength &&
                    current->points == ai.points) {
                    bindings[e.id] = *id;
                    ai.pool = current->pool;
                } else {
                    if (replay && id) return changed("automation pool");
                    ai.pool = 0;
                }
            }
            SUPPLE_TRY(recipe(ai.music));
            view.put(e.id, std::move(ai));
        }
        return view.preview();
    }
};

Result<ItemPasteResult> paste(const ItemPasteArgs& a, Context& ctx, bool receipt) {
    for (std::size_t k = 0; k < a.items.size(); ++k)
        SUPPLE_TRY(refuseClip(
            a.items[k].item, "/items/" + std::to_string(k) + "/item",
            "copy clips with clip.duplicate, or lay one on the timeline with item.add {clip}"));
    EngineApp& eng = app(ctx);
    const auto now = eng.view();
    auto& txn = eng.txn();
    std::optional<Clipboard> clipboard;
    std::optional<model::Session> processing;
    if (receipt && (!a.version || !eng.history().replaying())) return changed("clipboard record");
    if (a.version) {
        // Before the separate history step, a merge could have rewritten the
        // source key itself. It cannot safely be inferred from a legacy step.
        if (eng.history().replaying() && !receipt)
            return Error("history.version", "this paste predates recorded clipboard bindings",
                         "/version", "copy the items into the destination branch again");
        const auto version = static_cast<std::uint64_t>(*a.version);
        const model::Version* v = eng.versions().version(version);
        if (!v || !v->session)
            return Error("history.version", "no version " + std::to_string(version), "/version",
                         "recopy the items from a version still listed by history.list");
        clipboard.emplace(Clipboard{*v->session, now, txn, receipt, {}, {}, {}});
        if (receipt) {
            for (const auto& b : a.bindings) {
                auto source = Id::parse(b.source);
                if (!source || source->kind != b.use.kind ||
                    !clipboard->bindings.emplace(*source, b.use).second)
                    return changed("binding");
            }
        } else
            clipboard->history = eng.versions().correspondence(version);

        std::set<Id> fx;
        for (std::size_t i = 0; i < a.items.size(); ++i) {
            auto id = existing<model::Item>(*v->session, a.items[i].item,
                                            "/items/" + std::to_string(i) + "/item");
            if (!id) return id.error();
            for (auto take : v->session->items.find(*id)->takes)
                if (auto* t = v->session->takes.find(take))
                    fx.insert(t->chain.begin(), t->chain.end());
        }
        auto view = clipboard->processing(fx, ctx);
        if (!view) return view.error();
        processing = std::move(*view);
    }
    const model::Session& s = processing ? *processing : now;
    std::map<Id, std::vector<Id>> copiedTakes;
    ItemPasteResult out;
    for (std::size_t i = 0; i < a.items.size(); ++i) {
        const PastePlacement& p = a.items[i];
        const std::string at = "/items/" + std::to_string(i);
        auto item = existing<model::Item>(s, p.item, at + "/item");
        if (!item) return std::move(item).error();
        auto track = existing<model::Track>(now, p.track, at + "/track");
        if (!track) return std::move(track).error();
        const model::Item& original = *s.items.find(*item);
        SUPPLE_TRY(checkItemTrack(now, *track, original.takes, at + "/track", &s));
        model::Item copy = original;
        // Its length as its timebase kept it in the copied version (beats
        // for beats, seconds otherwise), placed on today's tempo map.
        const model::ItemSpan span = model::itemSpan(s, original);
        const bool beats = model::itemTimebase(s, original) == model::Timebase::Beats;
        copy.track = *track;
        const double lengthBeats = beats ? s.timeMap->beatAt(span.endSec) - span.startBeat
                                         : now.timeMap->beatAt(now.timeMap->secondsAt(p.position) +
                                                               span.endSec - span.startSec) -
                                               p.position;
        model::placeItem(now, copy, p.position, lengthBeats);
        copy.takes.clear();
        copy.activeTake.reset();
        for (Id oldId : original.takes) {
            auto old = dangling<model::Take>(s, oldId, at + "/item");
            if (!old) return std::move(old).error();
            model::Take tk = **old;
            if (clipboard) {
                SUPPLE_TRY(clipboard->prepare(tk));
            } else
                unpoolCopiedSource(tk, s, txn);
            auto cloned = copyTake(s, txn, oldId, std::move(tk));
            if (!cloned) return std::move(cloned).error();
            const Id fresh = *cloned;
            copiedTakes[oldId].push_back(fresh);
            copy.takes.push_back(fresh);
            if (original.activeTake == oldId) copy.activeTake = fresh;
        }
        out.items.push_back(txn.create(std::move(copy)).str());
    }
    for (const auto& [oldId, copies] : copiedTakes) {
        const auto& original = *s.takes.find(oldId);
        if (copies.size() != 1 || original.warpPeers.empty()) continue;
        std::vector<Id> peers;
        for (auto peer : original.warpPeers) {
            const auto found = copiedTakes.find(peer);
            if (found == copiedTakes.end() || found->second.size() != 1) {
                peers.clear();
                break;
            }
            peers.push_back(found->second.front());
        }
        if (peers.size() != original.warpPeers.size()) continue;
        std::sort(peers.begin(), peers.end());
        txn.modify<model::Take>(copies.front(), [&](auto& take) { take.warpPeers = peers; });
    }
    if (clipboard && !receipt) {
        auto recorded = a;
        for (const auto& [id, use] : clipboard->bindings)
            recorded.bindings.push_back({id.str(), use});
        eng.history().record("item.paste.commit", pasteSchema(true).encode(recorded));
    }
    return out;
}
}  // namespace

void registerItemPaste(cmd::Registry& registry) {
    auto result = schema::object<ItemPasteResult>("item_paste_result")
                      .field("items", &ItemPasteResult::items)
                      .build();
    Command<ItemPasteArgs, ItemPasteResult> c("item.paste", Kind::Edit);
    c.summary = "Copy items as they were in a version to tracks and beats.";
    c.description =
        "version: where the items are read (default: now) — a GUI copy or cut remembers the "
        "version, so a paste reproduces the items as copied even after they were removed or "
        "edited. items: [{item, track, position}] (beats; channels only). Takes, fades, "
        "take FX and MIDI are copied; missing audio sources are restored. A paste across branches "
        "keeps score inputs by value. Only a matching origin can be refreshed. A changed or "
        "unrelated MIDI pool becomes an independent copy.";
    c.tags = {"item"};
    c.args = pasteSchema(false);
    c.result = result;
    c.examples = {{"Paste after itself",
                   j(R"({"items":[{"item":"it_1","track":"tr_1","position":16}]})"),
                   j(R"({"items":["it_2"]})"), "song_with_item"}};
    c.run = [](const ItemPasteArgs& a, Context& ctx) { return paste(a, ctx, false); };
    addChecked(registry, std::move(c), {.copies = "items"});

    Command<ItemPasteArgs, ItemPasteResult> logged("item.paste.commit", Kind::Edit,
                                                   cmd::Exposure::Internal);
    logged.summary = "Replay a paste from the original clipboard version.";
    logged.args = pasteSchema(true);
    logged.result = result;
    logged.run = [](const ItemPasteArgs& a, Context& ctx) { return paste(a, ctx, true); };
    addChecked(registry, std::move(logged));
}
}  // namespace supple::engine
