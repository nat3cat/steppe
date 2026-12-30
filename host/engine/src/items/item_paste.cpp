// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// item.paste: copies items to other places, from the project or from the version they
// were copied from. A version is an id space of its own: it is read by its own ids, and
// history records only what the paste took from its destination.
#include <algorithm>
#include <map>
#include <optional>
#include <set>

#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "supple/model/schemas.h"
#include "supple/model/take_copy.h"
#include "supple/time/timeline.h"

namespace supple::engine {
namespace {

struct PastePlacement {
    std::string item, track;
    double position = 0;
    std::optional<double> fadeIn, fadeOut;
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
            .field("fade_in", &PastePlacement::fadeIn,
                   schema::number().min(0).doc("Seconds, in place of the item's own."))
            .field("fade_out", &PastePlacement::fadeOut,
                   schema::number().min(0).doc("Seconds, in place of the item's own."))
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
        model::MediaSource fresh = *md;
        fresh.prints.clear();  // until bindPrints knows the files
        return restored[id] = txn.create(std::move(fresh));
    }

    // Tells the files that were brought back what they are prints of, as far as this history has
    // it: what else was printed nothing here goes on into.
    void bindPrints() {
        const auto brought = restored;
        for (const auto& [id, fresh] : brought) {
            auto prints = source.media.find(id)->prints;
            std::erase_if(prints, [&](model::PrintedAudio& part) {
                if (const auto found = restored.find(part.source); found != restored.end()) {
                    part.source = found->second;
                    return false;
                }
                const auto bound = bindings.find(part.source);
                const auto here = bound == bindings.end() ? origin(part.source) : bound->second;
                if (!here || !now.media.contains(*here)) return true;
                part.source = *here;
                return false;
            });
            if (!prints.empty())
                txn.modify<model::MediaSource>(
                    fresh, [&](model::MediaSource& md) { md.prints = std::move(prints); });
        }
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
        // What it was warped with is told by the files that this history has.
        std::erase_if(tk.warpedWith, [&](model::StretchedFile& file) {
            const auto here = origin(file.source);
            if (!here || !now.media.contains(*here)) return true;
            file.source = *here;
            return false;
        });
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

// The version the items were copied from. A replayed paste (`receipt`) brings the
// bindings the first one made; the others are matched by the branches' history.
Result<Clipboard> openClipboard(EngineApp& app, const model::Session& now, const ItemPasteArgs& a,
                                bool receipt) {
    const auto number = static_cast<std::uint64_t>(*a.version);
    const model::Version* version = app.versions().version(number);
    if (!version || !version->session)
        return Error("history.version", "no version " + std::to_string(number), "/version",
                     "recopy the items from a version still listed by history.list");
    Clipboard out{*version->session, now, app.txn(), receipt, {}, {}, {}};
    if (!receipt) out.history = app.versions().correspondence(number);
    for (const auto& b : a.bindings) {
        const auto source = Id::parse(b.source);
        if (!source || source->kind != b.use.kind || !out.bindings.emplace(*source, b.use).second)
            return changed("binding");
    }
    return out;
}

// The plug-ins on the takes of the items to paste.
Result<std::set<Id>> takeEffects(const model::Session& s,
                                 const std::vector<PastePlacement>& items) {
    std::set<Id> fx;
    for (std::size_t i = 0; i < items.size(); ++i) {
        auto id = existing<model::Item>(s, items[i].item, "/items/" + std::to_string(i) + "/item");
        if (!id) return std::move(id).error();
        for (Id take : s.items.find(*id)->takes)
            if (const auto* t = s.takes.find(take)) fx.insert(t->chain.begin(), t->chain.end());
    }
    return fx;
}

// Pastes items of `source`, the clipboard's session or the project itself, into the
// project as it was, `now`.
class ItemPaster {
  public:
    ItemPaster(EngineApp& app, const model::Session& source, const model::Session& now,
               Clipboard* clipboard)
        : app_(app), txn_(app.txn()), source_(source), now_(now), clipboard_(clipboard) {}

    Result<Id> paste(const PastePlacement& p, const std::string& path) {
        auto item = existing<model::Item>(source_, p.item, path + "/item");
        if (!item) return std::move(item).error();
        auto track = existing<model::Track>(now_, p.track, path + "/track");
        if (!track) return std::move(track).error();
        const model::Item& original = *source_.items.find(*item);
        SUPPLE_TRY(checkItemTrack(now_, *track, original.takes, path + "/track", &source_));
        model::Item copy = original;
        copy.track = *track;
        model::placeItem(now_, copy, p.position, lengthAt(original, p.position));
        if (p.fadeIn) copy.fadeIn.length = *p.fadeIn;
        if (p.fadeOut) copy.fadeOut.length = *p.fadeOut;
        copy.takes.clear();
        copy.activeTake.reset();
        for (Id id : original.takes) {
            auto fresh = pasteTake(id, path + "/item");
            if (!fresh) return std::move(fresh).error();
            copy.takes.push_back(*fresh);
            if (original.activeTake == id) copy.activeTake = *fresh;
        }
        carryTakeLanes(app_, source_, original, copy.takes, p.position);
        return txn_.create(std::move(copy), clipboard_ ? std::nullopt : std::optional(*item));
    }

  private:
    // In beats at `position`: what its timebase keeps, beats or seconds, on the tempo
    // map there is now.
    double lengthAt(const model::Item& item, double position) const {
        const model::ItemSpan span = model::itemSpan(source_, item);
        if (model::itemTimebase(source_, item) == model::Timebase::Beats)
            return source_.timeMap->beatAt(span.endSec) - span.startBeat;
        return now_.timeMap->beatAt(now_.timeMap->secondsAt(position) + span.endSec -
                                    span.startSec) -
               position;
    }

    Result<Id> pasteTake(Id id, const std::string& path) {
        auto original = dangling<model::Take>(source_, id, path);
        if (!original) return std::move(original).error();
        model::Take take = **original;
        if (clipboard_)
            SUPPLE_TRY(clipboard_->prepare(take));
        else
            unpoolCopiedSource(take, source_, txn_);
        return copyTake(source_, txn_, id, std::move(take));
    }

    EngineApp& app_;
    model::EditTxn& txn_;
    const model::Session &source_, &now_;
    Clipboard* clipboard_;
};

Result<ItemPasteResult> paste(const ItemPasteArgs& a, Context& ctx, bool receipt) {
    for (std::size_t k = 0; k < a.items.size(); ++k)
        SUPPLE_TRY(refuseClip(
            a.items[k].item, "/items/" + std::to_string(k) + "/item",
            "copy clips with clip.duplicate, or lay one on the timeline with item.add {clip}"));
    EngineApp& app = engine::app(ctx);
    const model::Session now = app.view();
    if (receipt && (!a.version || !app.history().replaying())) return changed("clipboard record");
    // A merge may have rewritten the ids of a paste recorded without its bindings.
    if (a.version && app.history().replaying() && !receipt)
        return Error("history.version", "this paste predates recorded clipboard bindings",
                     "/version", "copy the items into the destination branch again");
    std::optional<Clipboard> clipboard;
    model::Session source = now;
    if (a.version) {
        auto opened = openClipboard(app, now, a, receipt);
        if (!opened) return std::move(opened).error();
        clipboard.emplace(std::move(*opened));
        auto fx = takeEffects(clipboard->source, a.items);
        if (!fx) return std::move(fx).error();
        auto view = clipboard->processing(*fx, ctx);
        if (!view) return std::move(view).error();
        source = std::move(*view);
    }
    ItemPaster paster(app, source, now, clipboard ? &*clipboard : nullptr);
    ItemPasteResult out;
    for (std::size_t i = 0; i < a.items.size(); ++i) {
        auto item = paster.paste(a.items[i], "/items/" + std::to_string(i));
        if (!item) return std::move(item).error();
        out.items.push_back(item->str());
    }
    if (clipboard) clipboard->bindPrints();
    if (clipboard && !receipt) {
        auto recorded = a;
        for (const auto& [id, use] : clipboard->bindings)
            recorded.bindings.push_back({id.str(), use});
        app.history().record(std::string(model::kPasteStep), pasteSchema(true).encode(recorded));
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
        "edited. items: [{item, track, position, fade_in?, fade_out?}] (beats; channels only). "
        "Takes, fades, take FX and MIDI are copied; missing audio sources are restored. A paste "
        "across branches "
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

    Command<ItemPasteArgs, ItemPasteResult> logged(std::string(model::kPasteStep), Kind::Edit,
                                                   cmd::Exposure::Internal);
    logged.summary = "Replay a paste from the original clipboard version.";
    logged.args = pasteSchema(true);
    logged.result = result;
    logged.run = [](const ItemPasteArgs& a, Context& ctx) { return paste(a, ctx, true); };
    addChecked(registry, std::move(logged));
}
}  // namespace supple::engine
