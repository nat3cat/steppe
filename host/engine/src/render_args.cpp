// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render_args.h"

#include <algorithm>
#include <array>
#include <set>

#include "supple/engine/app.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {
schema::Schema<RenderSelectors> selectorSchema() {
    return schema::object<RenderSelectors>("render selectors")
        .field("master", &RenderSelectors::master,
               schema::string()
                   .pattern("^tr_[0-9]+$", "master id")
                   .doc("Mix: one master for this call (default: the settings' masters, "
                        "else tr_0)"))
        .field("branch", &RenderSelectors::branch,
               schema::string().doc("Render this branch's head (default: the current one)"))
        .field("version", &RenderSelectors::version,
               schema::integer().min(0).doc("Render the session as of this version "
                                            "(history.list); the render queue pins its renders"))
        .field("name", &RenderSelectors::name,
               schema::string().doc("A file name instead of the pattern, for this call"))
        .field("operation", &RenderSelectors::operation,
               schema::enumeration<rs::Source>({{rs::Source::Mix, "mix"},
                                                {rs::Source::Stems, "stems"},
                                                {rs::Source::Regions, "regions"}})
                   .doc("Dry run and render.settings: mix, stems or regions (default: tracks or "
                        "regions given, else the settings' source)"))
        .field("regions", &RenderSelectors::regions,
               schema::arrayOf(schema::string().pattern("^rg_[0-9]+$", "region id"))
                   .doc("Regions: region ids (default: all, with the render matrix)"))
        .field("tracks", &RenderSelectors::tracks,
               schema::arrayOf(schema::string().pattern("^tr_[0-9]+$", "track id"))
                   .doc("Stems: track ids (sets stems.tracks for this call)"))
        .field("format", &RenderSelectors::format,
               rs::formatSchema().doc("Sets outputs[0].format for this call"))
        .field("bit_depth", &RenderSelectors::bitDepth,
               schema::integer().range(16, 32).doc("Sets outputs[0].bit_depth for this call"))
        .field("secondary", &RenderSelectors::secondary,
               schema::any().doc("Replaces outputs[1] ({format, bit_depth}), or \"none\" removes "
                                 "it, for this call"))
        .field("mode", &RenderSelectors::mode,
               schema::enumeration<rs::StemMode>({{rs::StemMode::Isolated, "isolated"},
                                                  {rs::StemMode::ThroughMaster, "through_master"}})
                   .doc("Sets stems.mode for this call"))
        .field("tap", &RenderSelectors::tap,
               schema::enumeration<rs::StemTap>({{rs::StemTap::PostFader, "post_fader"},
                                                 {rs::StemTap::PreFader, "pre_fader"},
                                                 {rs::StemTap::PreFx, "pre_fx"}})
                   .doc("Sets stems.tap for this call"))
        .field("target", &RenderSelectors::target,
               schema::number().doc("Sets normalize.target for this call"))
        .field("analyze", &RenderSelectors::analyze,
               schema::enumeration<RenderAnalyze>(
                   {{RenderAnalyze::Summary, "summary"}, {RenderAnalyze::Full, "full"}})
                   .doc("Mix: a supple.analysis-report/1.0 inline"))
        .field("performance", &RenderSelectors::performance,
               schema::any().doc("Mix, stems: play a launcher performance: \"captured\", a "
                                 "captured_performance, or {from: \"launcher\", start_beat, "
                                 "end_beat}; its range replaces bounds"))
        .field("job", &RenderSelectors::job)
        .defaultValue(false)
        .omitIfDefault()
        .field("as_heard", &RenderSelectors::asHeard,
               schema::boolean().doc("With performance: refuse unless it renders as heard"))
        .defaultValue(false)
        .omitIfDefault()
        .field("include_audio", &RenderSelectors::includeAudio)
        .defaultValue(false)
        .omitIfDefault()
        .field("preview", &RenderSelectors::preview)
        .defaultValue(false)
        .omitIfDefault()
        .build();
}
}  // namespace

schema::Schema<RenderArgs> renderArgsSchema() {
    static const schema::Schema<RenderArgs> s = [] {
        const auto selectors = selectorSchema();
        const auto settings = rs::settingsSchema();
        std::set<std::string> selectorNames, settingNames;
        auto spec = json::Value::object(
            {{"type", "object"}, {"title", "render_args"}, {"properties", json::Value::object()}});
        for (const auto& [names, exported] : {std::pair{&settingNames, settings.jsonSchema()},
                                              std::pair{&selectorNames, selectors.jsonSchema()}})
            for (const auto& p : exported.find("properties")->asObject()) {
                names->insert(p.key);
                spec["properties"][p.key] = p.value;
            }
        spec["additionalProperties"] = false;
        auto decode = [selectors, settings, selectorNames, settingNames](
                          const json::Value& v, RenderArgs& out, schema::DecodeCtx& c,
                          const std::string& p) {
            if (!v.isObject()) {
                schema::wrongType(c, p, "object");
                return false;
            }
            json::Value a = json::Value::object(), b = json::Value::object();
            bool ok = true;
            for (const auto& m : v.asObject()) {
                if (selectorNames.count(m.key))
                    a[m.key] = m.value;
                else if (settingNames.count(m.key))
                    b[m.key] = m.value;
                else {
                    c.error("schema.unknown_member", "unknown member \"" + m.key + "\"",
                            json::pointerJoin(p, m.key),
                            "use the render settings (session-model §1.10) or the selectors "
                            "branch, version, master, name, operation, regions, tracks, "
                            "performance, as_heard, job, include_audio, preview");
                    ok = false;
                }
            }
            if (auto migrated = rs::migrateLegacy(b, p); !migrated) {
                c.error(migrated.error().code, migrated.error().message, migrated.error().path,
                        migrated.error().hint);
                return false;
            }
            ok &= selectors.decodeInto(a, out.sel, c, p);
            ok &= settings.decodeInto(b, out.settings, c, p);
            return ok;
        };
        auto encode = [selectors, settings](const RenderArgs& a) {
            json::Value out = settings.encode(a.settings);
            const json::Value chosen = selectors.encode(a.sel);
            for (const auto& m : chosen.asObject()) out[m.key] = m.value;
            return out;
        };
        return schema::Schema<RenderArgs>("render arguments", decode, encode, spec);
    }();
    return s;
}

Error renderArgsError(std::string message, std::string path, std::string hint) {
    return Error("render.args", std::move(message), std::move(path), std::move(hint));
}

Result<model::Session> sessionToRender(EngineApp& app, const std::optional<std::string>& branch,
                                       std::optional<std::int64_t> version) {
    if (version) {
        if (branch)
            return Error("render.source", "give branch or version, not both", "/version",
                         "choose either branch or version and omit the other selector");
        const model::Version* v = app.versions().version(static_cast<std::uint64_t>(*version));
        if (!v || !v->session)
            return Error("history.version", "no version " + std::to_string(*version), "/version",
                         "history.list shows the versions");
        return *v->session;
    }
    if (!branch) return app.view();
    auto head = app.versions().head(*branch);
    if (!head)
        return Error("branch.unknown", "unknown branch " + *branch, "/branch", "use branch.list");
    return *head;
}

namespace {
std::string layerNote(const RenderOrigins& from, const std::string& field) {
    const auto it = from.find(field);
    if (it == from.end() || it->second == "args") return "";
    return it->second == "project"   ? " (from the project's render settings)"
           : it->second == "default" ? " (from your render default)"
                                     : "";
}
}  // namespace

Status checkRenderSettings(const rs::Settings& e, rs::Source operation, const RenderOrigins& from) {
    const auto& outputs = *e.outputs;
    for (std::size_t i = 0; i < outputs.size(); ++i) {
        const auto& o = outputs[i];
        const std::string at = "/outputs/" + std::to_string(i);
        const auto bits = o.bitDepth.value_or(0);
        const bool lossy = o.format == rs::Format::Mp3 || o.format == rs::Format::Vorbis;
        if (lossy && o.bitDepth)
            return renderArgsError(std::string(rs::formatName(o.format)) + " has no bit depth" +
                                       layerNote(from, "outputs"),
                                   at + "/bit_depth", "remove bit_depth from this output");
        if ((o.format == rs::Format::Aiff || o.format == rs::Format::Flac) && bits == 32)
            return renderArgsError(std::string(rs::formatName(o.format)) + " is 16 or 24 bit" +
                                       layerNote(from, "outputs"),
                                   at + "/bit_depth", "use 16 or 24 (32-bit float is WAV only)");
        const auto rate = outputSampleRate(o, static_cast<int>(*e.sampleRate));
        if (o.format == rs::Format::Mp3) {
            static constexpr std::array<std::int64_t, 9> kRates{8000,  11025, 12000, 16000, 22050,
                                                                24000, 32000, 44100, 48000};
            if (std::find(kRates.begin(), kRates.end(), rate) == kRates.end())
                return renderArgsError(
                    "MP3 cannot be " + std::to_string(rate) + " Hz" + layerNote(from, "outputs"),
                    at + "/sample_rate",
                    "use 8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100 or "
                    "48000, or leave sample_rate out");
        }
        if (o.format == rs::Format::Vorbis && rate > 192000)
            return renderArgsError("Ogg Vorbis is at most 192000 Hz" + layerNote(from, "outputs"),
                                   at + "/sample_rate", "use a lower sample_rate or leave it out");
    }
    const bool trims = e.trim && (*e.trim->start || *e.trim->end);
    if (*e.seamlessLoop) {
        if (!(*e.tailS > 0))
            return renderArgsError(
                "a seamless loop needs a tail to fold" + layerNote(from, "seamless_loop"),
                "/seamless_loop", "set tail_s above 0, e.g. 2");
        if (trims)
            return renderArgsError("a seamless loop cannot be trimmed" + layerNote(from, "trim"),
                                   "/trim", "turn trim.start and trim.end off for seamless loops");
        if (operation == rs::Source::Regions && *e.handlesS > 0)
            return renderArgsError(
                "a seamless loop cannot have handles" + layerNote(from, "handles_s"), "/handles_s",
                "set handles_s to 0 for seamless loops");
    }
    if (operation == rs::Source::Stems && *e.normalize->scope == rs::Scope::Master &&
        e.limitTruePeakDb)
        return renderArgsError("stems that share the master's gain cannot be limited one by one" +
                                   layerNote(from, "limit_true_peak_db"),
                               "/limit_true_peak_db",
                               "remove limit_true_peak_db, or normalize each stem (scope: file)");
    return okStatus();
}

namespace {
// The listening copy (ADR-0105): MP3, 160 kbps constant bit rate, at the
// chain rate when MP3 has it (else the nearest MPEG rate, outputSampleRate).
rs::Output previewOutput() {
    rs::Output o;
    o.format = rs::Format::Mp3;
    rs::Mp3 mp3;
    mp3.mode = rs::Mp3Mode::Cbr;
    mp3.bitrateKbps = 160;
    o.mp3 = mp3;
    return o;
}

Status applyOutputs(const RenderSelectors& sel, const rs::Settings& args, rs::Settings& e,
                    RenderOrigins& from) {
    if (args.outputs && (sel.format || sel.bitDepth || sel.secondary))
        return renderArgsError("give outputs or format/bit_depth/secondary, not both", "/outputs",
                               "describe every file in outputs, e.g. [{\"format\":\"flac\"}]");
    if (sel.format || sel.bitDepth) {
        auto& first = e.outputs->front();
        if (sel.format && *sel.format != first.format) {
            rs::Output changed;
            changed.format = *sel.format;
            first = changed;
        }
        if (sel.bitDepth) first.bitDepth = *sel.bitDepth;
        from["outputs"] = "args";
    }
    if (sel.secondary) {
        if (sel.secondary->isString() && sel.secondary->asString() == "none")
            e.outputs->resize(1);
        else {
            schema::DecodeCtx ctx;
            rs::Output second;
            if (!sel.secondary->isObject() ||
                !rs::outputSchema().decodeInto(*sel.secondary, second, ctx, "/secondary")) {
                if (!ctx.errors.empty()) return ctx.errors.front();
                return Error("render.secondary",
                             "secondary must be {format, bit_depth} or \"none\"", "/secondary",
                             "e.g. {\"format\": \"flac\", \"bit_depth\": 16}");
            }
            e.outputs->resize(1);
            e.outputs->push_back(second);
        }
        from["outputs"] = "args";
    }
    return {};
}

// One listening copy, without the delivery extras.
Status applyPreview(const RenderSelectors& sel, const rs::Settings& args, rs::Settings& e,
                    RenderOrigins& from) {
    if (!sel.preview) return {};
    if (args.outputs || sel.format || sel.bitDepth || sel.secondary)
        return renderArgsError(
            "preview sets the output; give preview or outputs, format, "
            "bit_depth or secondary, not both",
            args.outputs   ? "/outputs"
            : sel.format   ? "/format"
            : sel.bitDepth ? "/bit_depth"
                           : "/secondary",
            "drop preview for a delivery render, or drop the output arguments");
    e.outputs = std::vector<rs::Output>{previewOutput()};
    e.metadata.reset();
    e.report = false;
    from["outputs"] = "args";
    from["metadata"] = "args";
    from["report"] = "args";
    return {};
}
}  // namespace

Result<ResolvedSettings> resolveRenderArgs(EngineApp& app, const model::Session& s,
                                           const RenderArgs& a) {
    ResolvedSettings r;
    rs::Settings args = a.settings;
    if ((args.startBeat || args.endBeat) && !args.bounds) args.bounds = rs::Bounds::Custom;
    auto user = loadRenderDefault(app);
    if (!user) {
        auto error = std::move(user).error();
        error.hint = "fix or delete the render default (render.preset.delete {default: true}): " +
                     error.hint;
        return error;
    }
    r.userDefault = *user;
    r.effective =
        resolveRenderSettings(args, projectRenderSettings(*s.project),
                              user->value_or(rs::Settings{}), builtInRenderSettings(s), &r.from);
    auto& e = r.effective;
    const auto& sel = a.sel;
    SUPPLE_TRY(applyOutputs(sel, args, e, r.from));
    SUPPLE_TRY(applyPreview(sel, args, e, r.from));
    if (sel.mode || sel.tap || sel.tracks) {
        if (sel.mode) e.stems->mode = sel.mode;
        if (sel.tap) e.stems->tap = sel.tap;
        if (sel.tracks) e.stems->tracks = sel.tracks;
        r.from["stems"] = "args";
    }
    if (sel.target && !(args.normalize && args.normalize->target)) {
        e.normalize->target = sel.target;
        r.from["normalize"] = "args";
    }
    completeRenderSettings(e);
    return r;
}

}  // namespace supple::engine
