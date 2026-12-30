// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// item.apply-fx: an item through its take's and track's FX as a new audio take,
// as one edit that a batch or a saved step can hold. item.render-fx: the same
// for many items in a background job.
#include <algorithm>
#include <cmath>

#include "app/background_job.h"
#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "project/media_files.h"
#include "project/new_media.h"
#include "project/spliced_takes.h"
#include "render/made_from.h"
#include "render/render_view.h"
#include "supple/model/active_take.h"
#include "supple/model/item_edits.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {

constexpr const char* kLayFirst = "lay the clip on the timeline first (item.add {clip})";

struct ApplyFxArgs {
    std::string item, mode = "take";
};
struct ApplyFxResult {
    std::string take, source, path;
};
struct RenderFxArgs {
    std::vector<Id> items, takes;
    std::string mode = "take";
    bool deleteFx = false;
};
struct Print {
    Id item;
    model::MediaSource source;
};
struct RenderFxCommit {
    RenderFxArgs asked;
    std::string expected;
    std::vector<Print> prints;
};

schema::Schema<std::string> modeArg() {
    return schema::string().pattern("^(take|replace)$", "take or replace");
}

// An item to render and the take it is rendered from.
struct Part {
    Id item, take;
};

Result<Part> partOf(const model::Session& s, Id item, std::optional<Id> take,
                    const std::string& path) {
    SUPPLE_TRY(checkUnlocked(s, item, path));
    const model::Item& it = *s.items.find(item);
    if (!take) take = it.activeTake;
    const model::Take* heard = take ? s.takes.find(*take) : nullptr;
    if (!heard || !heard->source)
        return Error("take.empty", item.str() + " has no take with material", path,
                     "record or import into it first");
    return Part{item, *take};
}

std::string nameOf(const model::Session& s, const Part& part, const char* otherwise) {
    const std::string& name = s.takes.find(part.take)->name;
    return name.empty() ? otherwise : name;
}

struct Alone {
    model::Session session;
    std::set<Id> leftOut;  // of its items (OfflineSettings)
};
// The item alone, as its take and FX shape it: other items on the track not
// heard, its own fades and gain left for playback.
Result<Alone> alone(const model::Session& s, const Part& part) {
    model::EditTxn view(s, s.version);
    const model::Item& own = *s.items.find(part.item);
    std::set<Id> others;
    for (const auto& e : s.items)
        if (e.value->track == own.track && e.id != part.item) others.insert(e.id);
    view.modify<model::Item>(part.item, [&](model::Item& x) {
        x.activeTake = part.take;
        x.mute = false;
        x.gainDb = 0;
    });
    auto session = view.commit();
    if (!session) return std::move(session).error();
    return Alone{std::move(*session), std::move(others)};
}

// Passes a render on to its file and hears whether there is any sound in it.
class HeardSink final : public FrameSink {
  public:
    explicit HeardSink(FrameSink& to) : to_(to) {}
    bool heard() const { return heard_; }
    Status begin(double sampleRate, std::size_t channels, std::int64_t atMost) override {
        channels_ = channels;
        return to_.begin(sampleRate, channels, atMost);
    }
    Status write(const float* const* in, std::size_t count) override {
        for (std::size_t c = 0; c < channels_ && !heard_; ++c)
            heard_ = std::any_of(in[c], in[c] + count, [](float v) { return v != 0; });
        return to_.write(in, count);
    }

  private:
    FrameSink& to_;
    std::size_t channels_ = 0;
    bool heard_ = false;
};

struct Warned {
    std::string code, message;
};

// The part's render as a new file of `media`. `render` takes a session and
// settings, as RenderHost::render.
template <class Render>
Result<std::vector<Warned>> print(const model::Session& s, const Part& part, NewMedia& media,
                                  Render render, OfflineSettings settings = {},
                                  const std::function<bool()>& cancelled = {}) {
    auto view = alone(s, part);
    if (!view) return std::move(view).error();
    settings.leftOut = std::move(view->leftOut);
    settings.unfaded = {part.item};
    const model::Item& it = *s.items.find(part.item);
    const model::ItemSpan span = model::itemSpan(s, it);
    settings.applyMasterPlayrate = false;
    settings.track = it.track;
    settings.tap = model::Tap::PreFader;
    settings.startSeconds = span.startSec;
    settings.endSeconds = span.endSec;
    std::vector<Warned> warnings;
    SUPPLE_TRY(media.add(
        nameOf(s, part, "item") + " fx",
        [&](FrameSink& to) -> Status {
            HeardSink sink(to);
            settings.sink = &sink;
            auto rendered = render(view->session, settings);
            if (!rendered) return std::move(rendered).error();
            for (auto& w : rendered->warnings) warnings.push_back({"render.warning", std::move(w)});
            if (!sink.heard())
                warnings.push_back({"render.silent",
                                    "the render is silent: a MIDI take needs an instrument on "
                                    "its track"});
            return {};
        },
        cancelled));
    return warnings;
}

// What renders of a session's items are prints of. It is worked out for all of them at once.
class PrintedOf {
  public:
    explicit PrintedOf(const model::Session& s)
        : session_(s), owners_(session_), spliced_(session_, owners_, s.project->sampleRate) {}

    Result<std::vector<model::PrintedAudio>> operator()(const Part& part) const {
        const model::Item& item = *session_.items.find(part.item);
        if (item.activeTake == part.take && !item.mute)
            return spliced_.printsOf({part.take}, model::itemSpan(session_, item).startSec, false);
        auto view = alone(session_, part);  // in which it is heard
        if (!view) return std::move(view).error();
        return PrintedOf(view->session)(part);
    }

  private:
    const model::Session session_;
    const model::TakeOwners owners_;
    const detail::SplicedTakes spliced_;
};

// The rendered file as the item's new take, heard.
Result<ApplyFxResult> putTake(EngineApp& engine, const Part& part, bool replace,
                              model::MediaSource file, const PrintedOf& printed) {
    const model::Session s = engine.view();
    model::EditTxn& t = engine.txn();
    const std::string path = detail::mediaFile(s, file, engine.projectDir()).string();
    auto prints = printed(part);
    if (!prints) return std::move(prints).error();
    file.prints = std::move(*prints);
    const Id source = t.create(std::move(file));
    model::Take take;
    take.source = source;
    take.name = nameOf(s, part, "Take") + " (FX)";
    const Id made = t.create(std::move(take));
    if (replace) {
        SUPPLE_TRY(checkTakesLeave(s, {&part.take, 1}, "/item"));
        model::removeTakes(t, {&part.take, 1});
    }
    t.modify<model::Item>(part.item, [&](model::Item& x) {
        auto at = std::find(x.takes.begin(), x.takes.end(), part.take);
        if (replace && at != x.takes.end())
            *at = made;
        else
            x.takes.push_back(made);
        x.activeTake = made;
    });
    return ApplyFxResult{made.str(), source.str(), path};
}

Result<ApplyFxResult> itemApplyFx(const ApplyFxArgs& a, Context& ctx) {
    SUPPLE_TRY(refuseClip(a.item, "/item", kLayFirst));
    EngineApp& engine = app(ctx);
    const model::Session s = engine.view();
    auto item = existing<model::Item>(s, a.item, "/item");
    if (!item) return std::move(item).error();
    auto part = partOf(s, *item, {}, "/item");
    if (!part) return std::move(part).error();
    NewMedia media(engine);
    auto warnings =
        print(s, *part, media, [&](const model::Session& session, const OfflineSettings& settings) {
            return engine.renderSession(session, settings);
        });
    if (!warnings) return std::move(warnings).error();
    for (auto& w : *warnings) ctx.warn(w.code, w.message);
    return media.attach(engine, [&](std::vector<model::MediaSource> files) {
        return putTake(engine, *part, a.mode == "replace", std::move(files.front()), PrintedOf(s));
    });
}

// --- item.render-fx

Error stale() {
    return Error("item.render_fx_stale",
                 "the items, or what their render read (a plug-in, a route's source, a track "
                 "feeding theirs), changed while they rendered",
                 "/items", "render them again once the edits are done");
}

Result<std::vector<Part>> partsOf(const model::Session& s, const RenderFxArgs& a) {
    SUPPLE_TRY(refuseClipIds(a.items, "/items", kLayFirst));
    std::vector<Part> parts;
    for (std::size_t i = 0; i < a.items.size(); ++i) {
        const std::string path = "/items/" + std::to_string(i);
        auto item = existing<model::Item>(s, a.items[i].str(), path);
        if (!item) return std::move(item).error();
        if (std::ranges::count(a.items.begin(), a.items.begin() + static_cast<std::ptrdiff_t>(i),
                               *item))
            return Error("item.selection", item->str() + " is there twice", path,
                         "name each item once");
        const auto& own = s.items.find(*item)->takes;
        const auto asked = std::ranges::find_first_of(own, a.takes);
        auto part = partOf(s, *item, asked == own.end() ? std::optional<Id>() : *asked, path);
        if (!part) return std::move(part).error();
        parts.push_back(*part);
    }
    for (std::size_t i = 0; i < a.takes.size(); ++i)
        if (std::ranges::none_of(parts, [&](const Part& p) { return p.take == a.takes[i]; }))
            return Error("take.unknown", a.takes[i].str() + " is not a take of these items",
                         "/takes/" + std::to_string(i), "name one take of an item in items");
    return parts;
}

// What the renders were made from, so an edit to any of it makes them stale. The
// other items on a part's track may change, but for what the part goes on from or to.
std::string fingerprint(const model::Session& s, const std::vector<Part>& parts,
                        const RenderFxArgs& a) {
    std::string out = model::itemEditFingerprint(s, a.items);
    for (const Part& part : parts) {
        auto view = alone(s, part);
        if (!view) return out + ";" + view.error().code;
        const Id track = s.items.find(part.item)->track;
        out += ";" + printFingerprint(std::move(view->session), track, view->leftOut);
    }
    return out;
}

struct Printed {
    NewMedia media;
    InputFiles inputs;
    std::vector<Warned> warnings;
};

// The worker's part: a file for each item, in their order.
Result<Printed> printAll(const RenderHost& host, const model::Session& s,
                         const std::vector<Part>& parts, NewMedia media, const JobRun& run) {
    const auto cancelled = [&run] { return run.cancelled(); };
    std::set<Id> takes;
    for (const Part& part : parts) takes.insert(part.take);
    auto inputs = InputFiles::read(s, takes, host.projectDir, cancelled);
    if (!inputs) return std::move(inputs).error();
    std::vector<Warned> all;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        OfflineSettings settings;
        run.follow(settings, "Rendering items", i, parts.size());
        auto warnings = print(
            s, parts[i], media,
            [&](const model::Session& session, const OfflineSettings& with) {
                return host.render(session, with);
            },
            std::move(settings), cancelled);
        if (!warnings) return std::move(warnings).error();
        for (auto& w : *warnings) {
            const std::string item = parts[i].item.str() + ": ";
            all.push_back({w.code, w.message.starts_with(item) ? w.message : item + w.message});
        }
    }
    if (!inputs->unchanged()) return stale();
    return Printed{std::move(media), std::move(*inputs), std::move(all)};
}

schema::Schema<RenderFxArgs> renderFxSchema() {
    return schema::object<RenderFxArgs>("item_render_fx_args")
        .field("items", &RenderFxArgs::items, schema::arrayOf(model::idSchema()).minItems(1))
        .field("takes", &RenderFxArgs::takes,
               schema::arrayOf(model::idSchema())
                   .doc("Takes of these items to render in place of the heard ones."))
        .defaultValue(std::vector<Id>{})
        .field("mode", &RenderFxArgs::mode, modeArg())
        .defaultValue(std::string("take"))
        .field("delete_fx", &RenderFxArgs::deleteFx,
               schema::boolean().doc("Then remove the main chains of the items' tracks."))
        .defaultValue(false)
        .build();
}

schema::Schema<RenderFxCommit> renderFxCommitSchema() {
    auto print = schema::object<Print>("item_print")
                     .field("item", &Print::item, model::idSchema())
                     .field("source", &Print::source, model::schemaOf<model::MediaSource>())
                     .build();
    return schema::object<RenderFxCommit>("item_render_fx_commit")
        .field("asked", &RenderFxCommit::asked, renderFxSchema())
        .field("expected", &RenderFxCommit::expected)
        .field("prints", &RenderFxCommit::prints, schema::arrayOf(print))
        .build();
}

Result<json::Value> itemRenderFxCommit(const RenderFxCommit& a, Context& ctx) {
    EngineApp& engine = app(ctx);
    const model::Session s = engine.view();
    auto parts = partsOf(s, a.asked);
    if (!parts) return std::move(parts).error();
    auto named = a.asked.items;
    named.insert(named.end(), a.asked.takes.begin(), a.asked.takes.end());
    const auto described = [&](const model::Session& session, const std::vector<Id>& ids) {
        const auto takes = ids.begin() + static_cast<std::ptrdiff_t>(a.asked.items.size());
        RenderFxArgs asked = a.asked;
        asked.items.assign(ids.begin(), takes);
        asked.takes.assign(takes, ids.end());
        const auto there = partsOf(session, asked);
        return there ? fingerprint(session, *there, asked) : there.error().code;
    };
    if (!stillAsRendered(engine, a.expected, named, described)) return stale();
    auto out = json::Value::object({{"items", json::Value::array()}});
    std::set<Id> tracks;
    const PrintedOf printed(s);
    for (const Part& part : *parts) {
        const auto print = std::ranges::find(a.prints, part.item, &Print::item);
        if (print == a.prints.end())
            return Error("item.render_fx_media", "no render of " + part.item.str(), "/prints",
                         "run item.render-fx again");
        SUPPLE_TRY(checkedMedia(engine, print->source));
        auto made = putTake(engine, part, a.asked.mode == "replace", print->source, printed);
        if (!made) return std::move(made).error();
        out["items"].push_back(json::Value::object({{"item", part.item.str()},
                                                    {"take", made->take},
                                                    {"source", made->source},
                                                    {"path", made->path}}));
        tracks.insert(s.items.find(part.item)->track);
    }
    if (a.asked.deleteFx)
        for (const Id track : tracks)
            for (const Id fx : s.tracks.find(track)->chain) model::removeFx(engine.txn(), fx);
    return out;
}

Result<json::Value> itemRenderFx(const RenderFxArgs& a, Context& ctx) {
    EngineApp& engine = app(ctx);
    const model::Session s = engine.view();
    auto parts = partsOf(s, a);
    if (!parts) return std::move(parts).error();
    auto host = RenderHost::of(engine, !s.fx.empty());
    if (!host) return std::move(host).error();
    MadeFrom from(s, [a](const model::Session& read) {
        const auto now = partsOf(read, a);
        return now ? fingerprint(read, *now, a) : now.error().code;
    });
    RenderFxCommit commit{a, {}, {}};
    for (const Part& part : *parts) commit.prints.push_back({part.item, {}});
    auto work = [host = std::move(*host), s, parts = std::move(*parts),
                 media = NewMedia(engine)](const JobRun& run) mutable {
        return printAll(host, s, parts, std::move(media), run);
    };
    auto publish = [&engine, &dispatcher = ctx.service<cmd::Dispatcher>(), origin = ctx.origin(),
                    from = std::move(from),
                    commit = std::move(commit)](Printed made) mutable -> Result<json::Value> {
        const auto expected = from.in(engine.view());
        if (!expected || !made.inputs.unchanged()) return stale();
        commit.expected = *expected;
        auto done = made.media.attach(engine, [&](std::vector<model::MediaSource> files) {
            for (std::size_t i = 0; i < files.size(); ++i)
                commit.prints[i].source = std::move(files[i]);
            return dispatcher.execute(
                {"item.render-fx.commit", renderFxCommitSchema().encode(commit), origin});
        });
        if (!done || made.warnings.empty()) return done;
        json::Value& warnings = (*done)["warnings"];
        if (!warnings.isArray()) warnings = json::Value::array();
        for (const Warned& w : made.warnings)
            warnings.push_back(json::Value::object({{"code", w.code}, {"message", w.message}}));
        return done;
    };
    return json::Value::object(
        {{"job", startJob(ctx, std::move(work), std::move(publish), stale())}});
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
        "if they should not apply twice. It answers when the render is done: for long or many "
        "items item.render-fx does this in the background.";
    c.tags = {"take", "item", "render"};
    c.args = schema::object<ApplyFxArgs>("item_apply_fx_args")
                 .field("item", &ApplyFxArgs::item, timelineItemArg())
                 .field("mode", &ApplyFxArgs::mode, modeArg())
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

    const std::vector<cmd::ErrorSpec> errors = {
        {"item.render_fx_stale", "the items, or what their render read, changed meanwhile",
         "render them again once the edits are done"},
        {"take.empty", "an item's take has no material", "record or import into it first"},
        {"take.unknown", "a take that is not one of the items'", "name a take of an item in items"},
        {"item.selection", "an item is named twice", "name each item once"}};
    Command<RenderFxCommit, json::Value> commit("item.render-fx.commit", Kind::Edit,
                                                cmd::Exposure::Internal);
    commit.summary = "Attach items' finished FX renders as one replayable edit.";
    commit.args = renderFxCommitSchema();
    commit.errors = errors;
    commit.run = itemRenderFxCommit;
    addChecked(registry, std::move(commit));

    Command<RenderFxArgs, json::Value> job("item.render-fx", Kind::Action);
    job.summary = "Render items through their take and track FX in a background job.";
    job.description =
        "item.apply-fx for any number of items of any length, without waiting for it: each is "
        "rendered alone, and all of them change in one undo step when the last is done. "
        "delete_fx then removes the main chains of the items' tracks, which the renders went "
        "through (with mode replace the old takes' own FX go with them). job.get returns "
        "{items: [{item, take, source, path}], warnings}.";
    job.tags = {"take", "item", "render"};
    job.args = renderFxSchema();
    job.errors = errors;
    job.examples = {{"Print the bass through its instrument and remove that",
                     j(R"({"items":["it_1"],"mode":"replace","delete_fx":true})"),
                     j(R"({"job":"<any>"})"), "song_with_fx"}};
    job.run = itemRenderFx;
    registry.add(std::move(job));
}

}  // namespace supple::engine
