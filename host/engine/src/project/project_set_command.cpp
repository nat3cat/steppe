// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// project.set: names, console summing, pan law, timebase, timecode and render settings.
#include "commands/command_helpers.h"
#include "supple/model/render_settings.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {
namespace rs = model::render;

struct TimecodeArgs {
    std::optional<sync::FrameRate> rate;
    std::optional<std::string> start;
};

struct ProjectSetArgs {
    std::optional<std::string> name, title, author, notes;
    std::optional<bool> console9;
    std::optional<model::ConsoleAlgorithm> consoleEncode, consoleDecode;
    std::optional<TimecodeArgs> timecode;
    std::optional<model::PanLaw> panLaw;
    std::optional<rs::Settings> render;
    std::optional<model::Timebase> timebase;
    std::optional<std::uint64_t> historyBudgetBytes;
};

// The render settings as the model describes them, with its ID metadata, which a merge replays
// through. Members from before schema 2.3 (format, bit_depth, secondary, tail_ms) are migrated.
schema::Schema<rs::Settings> renderSchema() {
    auto described = model::schemaOf<model::Project>().jsonSchema()["properties"]["render"];
    described.asObject().erase("default");  // left out, the settings stay as they are
    return {"render settings",
            [](const json::Value& v, rs::Settings& out, schema::DecodeCtx& ctx,
               const std::string& path) {
                json::Value current = v;
                if (auto migrated = rs::migrateLegacy(current, path); !migrated) {
                    ctx.error(migrated.error().code, migrated.error().message,
                              migrated.error().path, migrated.error().hint);
                    return false;
                }
                return rs::settingsSchema().decodeInto(current, out, ctx, path);
            },
            rs::toJson, std::move(described)};
}

template <class T>
bool names(const model::Session& s, const std::string& text) {
    const auto id = Id::parse(text);
    return id && model::Traits<T>::map(s).contains(*id);
}

// Whether the regions, tracks and masters the settings name are there.
Status checkRenderTargets(const model::Session& s, const rs::Settings& settings) {
    if (settings.matrix)
        for (const auto& [region, tracks] : *settings.matrix) {
            if (region != "project" && !names<model::Region>(s, region))
                return Error("render.matrix", "unknown matrix region " + region, "/render/matrix",
                             "use region.add first");
            for (const auto& track : tracks)
                if (!names<model::Track>(s, track))
                    return Error("render.matrix", "unknown matrix track " + track, "/render/matrix",
                                 "use track.list");
        }
    if (settings.stems && settings.stems->tracks)
        for (const auto& track : *settings.stems->tracks)
            if (!names<model::Track>(s, track))
                return Error("track.unknown", "unknown stem track " + track, "/render/stems/tracks",
                             "use track.list");
    if (settings.masters)
        for (const auto& master : *settings.masters)
            if (!names<model::Track>(s, master) ||
                s.tracks.find(*Id::parse(master))->type != model::StripType::Master)
                return Error("render.masters", "not a master: " + master, "/render/masters",
                             "list master ids from track.list (type master)");
    return {};
}

// `now` with the members given; the other keeps its value and must still fit.
Result<sync::TimecodeMapping> changedTimecode(const sync::TimecodeMapping& now,
                                              const TimecodeArgs& a) {
    sync::TimecodeMapping next = now;
    if (a.rate) next.rate = *a.rate;
    if (a.start) {
        auto label = sync::parse(*a.start, next.rate);
        if (!label)
            return Error("timecode.start", label.error().message, "/timecode/start",
                         label.error().hint);
        next.start = *label;
    } else if (!sync::valid(next.start, next.rate)) {
        const std::string rate(sync::rateName(next.rate));
        return Error("timecode.start",
                     "the start " + sync::format(next.start, now.rate) + " is not a timecode at " +
                         rate + " fps",
                     "/timecode/start",
                     "set start with the rate, e.g. {\"rate\": \"" + rate +
                         "\", \"start\": \"00:00:00:00\"}");
    }
    return next;
}

// The items that inherit the project's timebase keep their place under the new one.
void retimeInherited(model::EditTxn& t, const model::Session& s, model::Timebase to) {
    for (const auto& e : s.items) {
        const model::Track* track = s.tracks.find(e.value->track);
        if (e.value->timebase != model::ItemTimebase::Track ||
            (track && track->timebase != model::TrackTimebase::Project))
            continue;
        t.modify<model::Item>(
            e.id, [&](model::Item& item) { model::retimeItem(s, item, s.project->timebase, to); });
    }
}

Result<Empty> setProject(const ProjectSetArgs& a, Context& ctx) {
    const model::Session s = app(ctx).view();
    model::EditTxn& t = app(ctx).txn();
    model::Project p = t.project();
    if (a.name) p.name = *a.name;
    if (a.title) p.title = *a.title;
    if (a.author) p.author = *a.author;
    if (a.notes) p.notes = *a.notes;
    if (a.console9 && (a.consoleEncode || a.consoleDecode))
        return Error("project.console_conflict",
                     "console9 cannot be combined with console_encode or console_decode",
                     "/console9",
                     "send console_encode and console_decode (e.g. \"none\" for "
                     "linear), or console9 alone");
    if (a.console9) p.setConsole9(*a.console9);
    if (a.consoleEncode) p.consoleEncode = *a.consoleEncode;
    if (a.consoleDecode) p.consoleDecode = *a.consoleDecode;
    if (a.panLaw) p.panLaw = *a.panLaw;
    if (a.timecode) {
        auto timecode = changedTimecode(p.timecode, *a.timecode);
        if (!timecode) return std::move(timecode).error();
        p.timecode = *timecode;
    }
    if (a.historyBudgetBytes) p.historyBudgetBytes = *a.historyBudgetBytes;
    if (a.render) {
        SUPPLE_TRY(checkRenderTargets(s, *a.render));
        p.render = rs::toJson(*a.render);
    }
    if (a.timebase && *a.timebase != p.timebase) {
        retimeInherited(t, s, *a.timebase);
        p.timebase = *a.timebase;
    }
    t.setProject(std::move(p));
    return Empty{};
}

void addProjectSet(cmd::Registry& registry) {
    Command<ProjectSetArgs, Empty> c("project.set", Kind::Edit);
    c.summary = "Set project name, notes, console summing, pan law, timebase or timecode.";
    c.description =
        "console_encode (every strip's and send's encode) and console_decode (every buss's "
        "and master's input decode): none (linear), console9 (default), original, sin_asin, "
        "console6, console7, bshifty or console_zero. All eight are level-matched at unity "
        "staging, and any encode may pair with any decode: a matched pair is the console's "
        "own sound, a mismatched pair deliberate coloration, not transparent. console9 is "
        "the older switch: true is console9 both ways, false none both ways; it cannot be "
        "combined with console_encode or console_decode. A change crossfades over 10 ms. "
        "timebase: what items follow when the tempo changes, for items and tracks that "
        "inherit it — beats (default), time or beats_position; they keep their place now. "
        "timecode: the frame rate (23.976, 24, 25, 29.97df, 29.97 or 30; default 30) and "
        "start, the timecode at project time 0 (default 00:00:00:00), which MTC and LTC "
        "sync and output use; either member alone keeps the other.";
    c.tags = {"project"};
    c.args =
        schema::object<ProjectSetArgs>("project_set_args")
            .elsewhere("tempo", "the tempo is set with tempo.set")
            .elsewhere("bpm", "the tempo is set with tempo.set")
            .elsewhere("meter", "the meter is set with timesig.set")
            .elsewhere("time_signature", "the meter is set with timesig.set")
            .elsewhere("key", "the key is set with key.set")
            .field("name", &ProjectSetArgs::name)
            .field("title", &ProjectSetArgs::title)
            .field("author", &ProjectSetArgs::author)
            .field("notes", &ProjectSetArgs::notes)
            .field("console9", &ProjectSetArgs::console9,
                   schema::boolean().doc("Shorthand: true is console9 both ways, false "
                                         "none (linear) both ways"))
            .field("console_encode", &ProjectSetArgs::consoleEncode,
                   model::consoleAlgorithmSchema().doc("Every strip's and send's console encode"))
            .field("console_decode", &ProjectSetArgs::consoleDecode,
                   model::consoleAlgorithmSchema().doc("Every buss's and master's console decode"))
            .field("pan_law", &ProjectSetArgs::panLaw,
                   model::panLawSchema().doc(
                       "Channels' and busses' pan law unless a track sets its own: db "
                       "is the centre's cut (0, -2.5, -3, -4.5 or -6; default 0); "
                       "boost keeps the centre at 0 dB and raises the sides instead"))
            .field("history_budget_bytes", &ProjectSetArgs::historyBudgetBytes,
                   schema::integerOf<std::uint64_t>().min(1).doc(
                       "Estimated retained history byte budget; default 1 GiB. Leases and "
                       "branch boundaries may exceed it."))
            .field("render", &ProjectSetArgs::render, renderSchema())
            .field("timebase", &ProjectSetArgs::timebase, model::timebaseSchema())
            .field("timecode", &ProjectSetArgs::timecode,
                   schema::object<TimecodeArgs>("timecode_args")
                       .field("rate", &TimecodeArgs::rate, model::frameRateSchema())
                       .field("start", &TimecodeArgs::start,
                              schema::string().doc(
                                  "HH:MM:SS:FF, \";\" before the frames in drop-frame"))
                       .build())
            .build();
    c.examples = {{"Name it", j(R"({"name": "Demo"})"), j("{}"), "empty"},
                  {"EBU timecode starting at one hour",
                   j(R"({"timecode": {"rate": "25", "start": "01:00:00:00"}})"), j("{}"), "empty"},
                  {"Pan with the -3 dB law, boosting the sides",
                   j(R"({"pan_law": {"db": -3, "boost": true}})"), j("{}"), "empty"},
                  {"Console 6 encode into a Console Zero decode",
                   j(R"({"console_encode": "console6", "console_decode": "console_zero"})"),
                   j("{}"), "empty"}};
    c.errors = {{"project.console_conflict",
                 "console9 was given with console_encode or console_decode",
                 "send console_encode/console_decode, or console9 alone"}};
    c.sets = cmd::Sets::Values;
    c.run = setProject;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerProjectSetCommand(cmd::Registry& registry) { addProjectSet(registry); }

}  // namespace supple::engine
