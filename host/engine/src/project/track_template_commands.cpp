// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Track templates: a strip's settings and its FX chains as a file of their own.
#include "commands/command_helpers.h"
#include "plugins/fx_presets.h"
#include "project/preset_store.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {

constexpr std::string_view kSchema = "supple.track-template/1.0";

struct TemplateDoc {
    std::string schema, name;
    json::Value track = json::Value::object();
    std::vector<json::Value> chain, inputChain;
};

struct TemplateSaveArgs {
    std::string track, name;
    bool replace = false;
};

struct SaveResult {
    std::string path;
    std::int64_t effects = 0;
};

struct TemplateLoadArgs {
    std::optional<std::string> name, path, parent;
    std::optional<TemplateDoc> document;
};

struct TemplateLoadResult {
    std::string track;
    std::vector<std::string> effects;
};

struct TemplateEntry {
    std::string name, path;
    std::int64_t effects = 0;
};

struct TemplateListResult {
    std::vector<TemplateEntry> templates;
};

struct NameArgs {
    std::string name;
};

struct PathResult {
    std::string path;
};

const schema::Schema<TemplateDoc>& templateSchema() {
    static const auto value = schema::object<TemplateDoc>("track_template")
                                  .field("schema", &TemplateDoc::schema,
                                         schema::string().pattern("^supple\\.track-template/1\\.0$",
                                                                  "supple.track-template/1.0"))
                                  .field("name", &TemplateDoc::name, schema::string().minLength(1))
                                  .field("track", &TemplateDoc::track)
                                  .field("chain", &TemplateDoc::chain)
                                  .field("input_chain", &TemplateDoc::inputChain)
                                  .build();
    return value;
}

PresetStore templateStore(const EngineApp& app) {
    return {app.options().templateDir,
            {"track template", "template.name", "template.exists", "template.unknown",
             "track.template.list"}};
}

// What a template keeps of the strip itself; pan mode, law and chain MIDI only
// when they are not the defaults.
json::Value trackSettings(const model::Track& strip) {
    json::Value track = json::Value::object();
    track["type"] = strip.type == model::StripType::Channel ? "channel" : "buss";
    track["name"] = strip.name;
    track["channels"] = strip.channels;
    track["color"] = strip.color;
    track["notes"] = strip.notes;
    track["volume_db"] = strip.volumeDb;
    track["pan"] = strip.pan;
    const model::Track plain;
    if (strip.panMode != plain.panMode)
        track["pan_mode"] = strip.panMode == model::PanMode::Dual ? "dual" : "width";
    if (strip.width != plain.width) track["width"] = strip.width;
    if (strip.panLeft != plain.panLeft) track["pan_left"] = strip.panLeft;
    if (strip.panRight != plain.panRight) track["pan_right"] = strip.panRight;
    if (strip.panLaw) track["pan_law"] = model::panLawSchema().encode(*strip.panLaw);
    if (strip.chainMidi != plain.chainMidi)
        track["chain_midi"] = model::chainMidiSchema().encode(strip.chainMidi);
    static constexpr const char* kMonitor[] = {"off", "on", "auto"};
    track["monitor"] = kMonitor[static_cast<std::size_t>(strip.record.monitor) % 3];
    return track;
}

Result<SaveResult> trackTemplateSave(const TemplateSaveArgs& a, cmd::Context& ctx) {
    auto& app = ctx.service<EngineApp>();
    const PresetStore store = templateStore(app);
    SUPPLE_TRY(store.checkNewName(a.name));
    const auto s = app.view();
    auto track = existing<model::Track>(s, a.track, "/track");
    if (!track) return std::move(track).error();
    const model::Track& strip = *s.tracks.find(*track);
    if (strip.type == model::StripType::Master)
        return Error("track.strip_type", "a master is not a template", "/track",
                     "save a channel or a buss");
    TemplateDoc doc{std::string(kSchema), a.name, trackSettings(strip), {}, {}};
    std::vector<schema::Warning> unread;
    auto main = detail::encodeEffects(app, s, strip.chain, &unread);
    if (!main) return std::move(main).error();
    auto input = detail::encodeEffects(app, s, strip.inputChain, &unread);
    if (!input) return std::move(input).error();
    for (const auto& w : unread) ctx.warn(w.code, w.message, w.path);
    doc.chain = std::move(*main);
    doc.inputChain = std::move(*input);
    auto file = store.save(a.name, templateSchema().encode(doc), a.replace);
    if (!file) return std::move(file).error();
    return SaveResult{file->string(),
                      static_cast<std::int64_t>(doc.chain.size() + doc.inputChain.size())};
}

void addTrackTemplateSave(cmd::Registry& registry) {
    cmd::Command<TemplateSaveArgs, SaveResult> c("track.template.save", cmd::Kind::Action);
    c.summary = "Save a track (settings and FX chains) as a named track template.";
    c.description =
        "Writes a supple.track-template/1.0 file to the user's track-templates directory: "
        "the track's type, name, colour, notes, level, pan and monitoring, and its main and "
        "input chains as fx.chain.save stores them (semantic patches or base64 state, as "
        "running plug-ins hold it now, with its warnings). Not routing or items. replace: "
        "true overwrites an existing name.";
    c.tags = {"track", "presets"};
    c.args = schema::object<TemplateSaveArgs>("track_template_save_args")
                 .field("track", &TemplateSaveArgs::track,
                        schema::string().pattern("^tr_[0-9]+$", "track id"))
                 .field("name", &TemplateSaveArgs::name, schema::string().minLength(1))
                 .field("replace", &TemplateSaveArgs::replace)
                 .defaultValue(false)
                 .build();
    c.result = schema::object<SaveResult>("track_template_save_result")
                   .field("path", &SaveResult::path)
                   .field("effects", &SaveResult::effects, schema::integer().min(0))
                   .build();
    c.examples = {{"Save the bass track", j(R"({"track":"tr_1","name":"Bass"})"),
                   j(R"({"path":"<any>","effects":2})"), "song_with_chain"}};
    c.run = trackTemplateSave;
    addChecked(registry, std::move(c));
}

const schema::Schema<TemplateLoadArgs>& templateLoadSchema() {
    static const auto value =
        schema::object<TemplateLoadArgs>("track_template_load_args")
            .field("name", &TemplateLoadArgs::name, schema::string().minLength(1))
            .field("path", &TemplateLoadArgs::path, schema::string().minLength(1))
            .field("parent", &TemplateLoadArgs::parent,
                   schema::string().pattern("^tr_[0-9]+$", "track id"))
            .field("template", &TemplateLoadArgs::document,
                   templateSchema().doc("Recorded in history: the template as it was, which a "
                                        "merge adds instead of the file."))
            .build();
    return value;
}

Result<TemplateDoc> templateToLoad(EngineApp& app, const TemplateLoadArgs& a) {
    if (a.document) return *a.document;
    SUPPLE_TRY(app.history().unrecorded("the template"));
    if (a.name.has_value() == a.path.has_value())
        return Error("template.source", "give exactly one of name or path", "/name",
                     "use track.template.list to find a saved name");
    auto path = a.name ? templateStore(app).find(*a.name) : Result<fs::path>(app.resolve(*a.path));
    if (!path) return std::move(path).error();
    return readPreset(*path, templateSchema());
}

Result<TemplateLoadResult> trackTemplateLoad(const TemplateLoadArgs& a, cmd::Context& ctx) {
    auto& app = ctx.service<EngineApp>();
    auto doc = templateToLoad(app, a);
    if (!doc) return std::move(doc).error();
    const auto prepare = a.document ? detail::recordedEffects : detail::prepareEffects;
    auto main = prepare(app, doc->chain, "/chain");
    if (!main) return std::move(main).error();
    auto input = prepare(app, doc->inputChain, "/input_chain");
    if (!input) return std::move(input).error();
    if (!a.document) {
        TemplateLoadArgs recorded = a;
        recorded.document = *doc;
        recorded.document->chain = detail::recordEffects(*main);
        recorded.document->inputChain = detail::recordEffects(*input);
        ctx.setResolvedArgs(templateLoadSchema().encode(recorded));
    }
    auto field = [&](const char* key) { return doc->track.find(key); };
    json::Value add = json::Value::object();
    const json::Value* type = field("type");
    add["type"] = type && type->isString() ? type->asString() : std::string("channel");
    if (const json::Value* name = field("name"); name && name->isString())
        add["name"] = name->asString();
    if (const json::Value* channels = field("channels")) add["channels"] = *channels;
    if (a.parent) add["parent"] = *a.parent;
    auto added = invokeCommand("track.add", std::move(add), ctx);
    if (!added) return std::move(added).error();
    const std::string track = (*added)["track"].asString();
    auto set = json::Value::object({{"track", track}});
    for (const char* key : {"color", "notes", "volume_db", "pan", "pan_mode", "width", "pan_left",
                            "pan_right", "pan_law", "chain_midi"})
        if (const json::Value* v = field(key); v && !v->isNull()) set[key] = *v;
    const bool channel = !type || !type->isString() || type->asString() == "channel";
    if (const json::Value* v = field("monitor"); channel && v && v->isString()) set["monitor"] = *v;
    auto changed = invokeCommand("track.set", std::move(set), ctx);
    if (!changed) return std::move(changed).error();
    const Id id = *model::Id::parse(track);
    const model::Track& strip = *app.view().tracks.find(id);
    std::vector<Id> chain = strip.chain, inputChain = strip.inputChain;
    TemplateLoadResult result;
    result.track = track;
    for (auto& e : detail::installEffects(app, *main, chain)) result.effects.push_back(e);
    for (auto& e : detail::installEffects(app, *input, inputChain)) result.effects.push_back(e);
    app.txn().modify<model::Track>(id, [&](model::Track& t) {
        t.chain = chain;
        t.inputChain = inputChain;
    });
    return result;
}

void addTrackTemplateLoad(cmd::Registry& registry) {
    cmd::Command<TemplateLoadArgs, TemplateLoadResult> c("track.template.load", cmd::Kind::Edit);
    c.summary = "Add a track from a track template (settings and FX) in one undo step.";
    c.description =
        "Give exactly one of name (in the user's track-templates directory) or path. parent "
        "defaults to the master. Every plugin and state is checked before the model changes.";
    c.tags = {"track", "presets"};
    c.args = templateLoadSchema();
    c.result = schema::object<TemplateLoadResult>("track_template_load_result")
                   .field("track", &TemplateLoadResult::track)
                   .field("effects", &TemplateLoadResult::effects)
                   .build();
    c.examples = {{"Add the saved bass track", j(R"({"name":"Bass"})"),
                   j(R"({"track":"<any>","effects":["<any>","<any>"]})"),
                   "song_with_saved_template"}};
    c.errors = {{"fx.state_missing", "no kept version holds a recorded state",
                 "load the template by its name"}};
    c.run = trackTemplateLoad;
    addChecked(registry, std::move(c));
}

Result<TemplateListResult> trackTemplateList(const NoArgs&, cmd::Context& ctx) {
    auto files = templateStore(app(ctx)).files();
    if (!files) return std::move(files).error();
    TemplateListResult result;
    for (const fs::path& file : *files) {
        if (auto doc = readPreset(file, templateSchema()))
            result.templates.push_back(
                {PresetStore::nameOf(file), file.string(),
                 static_cast<std::int64_t>(doc->chain.size() + doc->inputChain.size())});
        else
            ctx.warn("template.invalid", file.string() + ": " + doc.error().message);
    }
    return result;
}

void addTrackTemplateList(cmd::Registry& registry) {
    cmd::Command<NoArgs, TemplateListResult> c("track.template.list", cmd::Kind::Query);
    c.summary = "List saved track templates by name, path and effect count.";
    c.tags = {"track", "presets"};
    c.args = schema::object<NoArgs>("track_template_list_args").build();
    auto entry = schema::object<TemplateEntry>("track_template_entry")
                     .field("name", &TemplateEntry::name)
                     .field("path", &TemplateEntry::path)
                     .field("effects", &TemplateEntry::effects, schema::integer().min(0))
                     .build();
    c.result = schema::object<TemplateListResult>("track_template_list_result")
                   .field("templates", &TemplateListResult::templates, schema::arrayOf(entry))
                   .build();
    c.examples = {{"None yet", j("{}"), j(R"({"templates":[]})"), "empty"}};
    c.run = trackTemplateList;
    addChecked(registry, std::move(c));
}

void addTrackTemplateDelete(cmd::Registry& registry) {
    cmd::Command<NameArgs, PathResult> c("track.template.delete", cmd::Kind::Action);
    c.summary = "Delete a saved track template by name.";
    c.tags = {"track", "presets"};
    c.args = schema::object<NameArgs>("track_template_delete_args")
                 .field("name", &NameArgs::name, schema::string().minLength(1))
                 .build();
    c.result = schema::object<PathResult>("track_template_delete_result")
                   .field("path", &PathResult::path)
                   .build();
    c.errors = {
        {"template.unknown", "no template has that name", "use a name from track.template.list"}};
    c.examples = {{"Delete the bass track", j(R"({"name":"Bass"})"), j(R"({"path":"<any>"})"),
                   "song_with_saved_template"}};
    c.run = [](const NameArgs& a, cmd::Context& ctx) -> Result<PathResult> {
        auto file = templateStore(app(ctx)).remove(a.name);
        if (!file) return std::move(file).error();
        return PathResult{file->string()};
    };
    addChecked(registry, std::move(c));
}

}  // namespace

void registerTrackTemplateCommands(cmd::Registry& registry) {
    addTrackTemplateSave(registry);
    addTrackTemplateLoad(registry);
    addTrackTemplateList(registry);
    addTrackTemplateDelete(registry);
}

}  // namespace supple::engine
