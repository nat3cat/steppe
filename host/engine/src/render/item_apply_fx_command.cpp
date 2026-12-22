// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// item.apply-fx: an item through its take's and track's FX as a new audio take.
#include <algorithm>
#include <cmath>

#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "project/media_files.h"
#include "project/new_media.h"
#include "supple/model/active_take.h"

namespace supple::engine {
namespace {

struct ApplyFxArgs {
    std::string item, mode = "take";
};
struct ApplyFxResult {
    std::string take, source, path;
};

Result<ApplyFxResult> itemApplyFx(const ApplyFxArgs& a, Context& ctx) {
    SUPPLE_TRY(refuseClip(a.item, "/item",
                          "lay the clip on the timeline first "
                          "(item.add {clip})"));
    EngineApp& engine = app(ctx);
    const model::Session s = engine.view();
    auto item = existing<model::Item>(s, a.item, "/item");
    if (!item) return std::move(item).error();
    SUPPLE_TRY(checkUnlocked(s, *item));
    const model::Item& it = *s.items.find(*item);
    const model::Take* heard = model::activeTake(s, &it);
    if (!heard || !heard->source)
        return Error("take.empty", a.item + " has no take with material", "/item",
                     "record or import into it first");
    // The item alone, as its take and FX shape it: other items on the
    // track silent, its own fades and gain left for playback.
    model::EditTxn render(s, s.version);
    for (const auto& e : s.items)
        if (e.value->track == it.track && e.id != *item)
            render.modify<model::Item>(e.id, [](model::Item& x) { x.mute = true; });
    render.modify<model::Item>(*item, [](model::Item& x) {
        x.mute = false;
        x.gainDb = 0;
        x.fadeIn.length = 0;
        x.fadeOut.length = 0;
    });
    auto alone = render.commit();
    if (!alone) return std::move(alone).error();
    const model::ItemSpan span = model::itemSpan(s, it);
    OfflineSettings settings;
    settings.applyMasterPlayrate = false;
    settings.track = it.track;
    settings.tap = model::Tap::PreFader;
    settings.startSeconds = span.startSec;
    settings.endSeconds = span.endSec;
    auto rendered = engine.renderSession(*alone, settings);
    if (!rendered) return std::move(rendered).error();
    for (const auto& w : rendered->warnings) ctx.warn("render.warning", w);
    float peak = 0;
    for (const auto& ch : rendered->audio.channels)
        for (float v : ch) peak = std::max(peak, std::fabs(v));
    if (peak == 0)
        ctx.warn("render.silent",
                 "the render is silent: a MIDI take needs an instrument on its track");
    NewMedia media(engine);
    SUPPLE_TRY(media.add(rendered->audio, (heard->name.empty() ? "item" : heard->name) + " fx"));
    return media.attach(
        engine, [&](std::vector<model::MediaSource> files) -> Result<ApplyFxResult> {
            model::EditTxn& t = engine.txn();
            const std::string file = detail::mediaFile(s, files[0], engine.projectDir()).string();
            const Id source = t.create(std::move(files[0]));
            model::Take take;
            take.source = source;
            take.name = (heard->name.empty() ? "Take" : heard->name) + " (FX)";
            const Id made = t.create(std::move(take));
            const Id old = *it.activeTake;
            if (a.mode == "replace") {
                SUPPLE_TRY(checkTakesLeave(s, {&old, 1}, "/item"));
                model::removeTakes(t, {&old, 1});
            }
            t.modify<model::Item>(*item, [&](model::Item& x) {
                auto at = std::find(x.takes.begin(), x.takes.end(), old);
                if (a.mode == "replace" && at != x.takes.end())
                    *at = made;
                else
                    x.takes.push_back(made);
                x.activeTake = made;
            });
            return ApplyFxResult{made.str(), source.str(), file};
        });
}

}  // namespace

void registerItemApplyFxCommand(cmd::Registry& registry) {
    Command<ApplyFxArgs, ApplyFxResult> c("item.apply-fx", Kind::Edit);
    c.summary = "Render an item through its take and track FX into a new audio take.";
    c.description =
        "Renders the heard take alone (other items on the track silent) through its take FX "
        "and the track's main chain, before the fader and pan, over the item's span: MIDI "
        "becomes audio through the track's instrument. The file goes to the project's media "
        "folder. mode take: a new take, heard, beside the old one (MIDI stays a take). mode "
        "replace: the new take takes the old one's place. The item's fades and gain still "
        "apply when it plays; the track FX still process the result, so bypass or move them "
        "if they should not apply twice.";
    c.tags = {"take", "item", "render"};
    c.args = schema::object<ApplyFxArgs>("item_apply_fx_args")
                 .field("item", &ApplyFxArgs::item, timelineItemArg())
                 .field("mode", &ApplyFxArgs::mode,
                        schema::string().pattern("^(take|replace)$", "take or replace"))
                 .defaultValue(std::string("take"))
                 .build();
    c.result = schema::object<ApplyFxResult>("item_apply_fx_result")
                   .field("take", &ApplyFxResult::take)
                   .field("source", &ApplyFxResult::source)
                   .field("path", &ApplyFxResult::path)
                   .build();
    c.examples = {{"MIDI through the instrument, as a new take", j(R"({"item":"it_1"})"),
                   j(R"({"take":"<any>","source":"<any>","path":"<any>"})"), "song_with_fx"}};
    c.run = itemApplyFx;
    addChecked(registry, std::move(c));
}

}  // namespace supple::engine
