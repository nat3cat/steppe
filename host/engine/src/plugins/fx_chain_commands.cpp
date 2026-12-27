// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// FX chain presets: ordered, canonical documents independent of session ids.
// File actions never create history; a load validates first and commits once.
#include "commands/command_helpers.h"
#include "plugins/fx_presets.h"
#include "project/preset_store.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {

constexpr std::string_view kSchema = "supple.fx-chain/1.0";

struct SaveArgs {
    std::string track, name, chain = "main";
    bool replace = false;
};

struct LoadArgs {
    std::string track;
    std::optional<std::string> name, path;
    std::string chain = "main", mode = "append";
    std::optional<std::vector<json::Value>> effects;
};

struct SaveResult {
    std::string path;
    std::int64_t effects = 0;
};

struct LoadResult {
    std::vector<std::string> effects;
};

struct ChainEntry {
    std::string name, path;
    std::int64_t effects = 0;
};

struct ListResult {
    std::vector<ChainEntry> chains;
};

struct NameArgs {
    std::string name;
};

struct PathResult {
    std::string path;
};

struct Document {
    std::string schema, name;
    std::vector<json::Value> effects;
};

const schema::Schema<Document>& documentSchema() {
    static const auto value =
        schema::object<Document>("fx_chain")
            .field("schema", &Document::schema,
                   schema::string().pattern("^supple\\.fx-chain/1\\.0$", "supple.fx-chain/1.0"))
            .field("name", &Document::name, schema::string().minLength(1))
            .field("effects", &Document::effects)
            .build();
    return value;
}

PresetStore chainStore(const EngineApp& app) {
    return {app.options().chainDir,
            {"FX chain preset", "chain.name", "chain.exists", "chain.unknown", "fx.chain.list"}};
}

Result<Document> readDocument(const fs::path& path) {
    auto decoded = readPreset(path, documentSchema());
    if (!decoded) return decoded;
    if (decoded->effects.empty())
        return Error("chain.empty", path.string() + " contains no effects", "/effects",
                     "save a nonempty FX chain");
    for (std::size_t i = 0; i < decoded->effects.size(); ++i) {
        auto fx = model::schemaOf<model::FxInstance>().decode(decoded->effects[i]);
        const std::string at = "/effects/" + std::to_string(i);
        if (!fx) {
            auto error = std::move(fx).error();
            if (error.code == "fx.oversampling") error.code = "chain.invalid";
            error.path.insert(0, at);
            return error;
        }
        if (fx->patch.has_value() == fx->state.has_value())
            return Error("chain.invalid", "effect needs exactly one patch or state", at + "/state",
                         "provide patch for a semantic plugin or base64 state for a plain plugin; "
                         "omit the other field");
    }
    return decoded;
}

Result<SaveResult> fxChainSave(const SaveArgs& a, cmd::Context& ctx) {
    auto& app = ctx.service<EngineApp>();
    const PresetStore store = chainStore(app);
    SUPPLE_TRY(store.checkNewName(a.name));
    const auto s = app.view();
    auto track = existing<model::Track>(s, a.track, "/track");
    if (!track) return std::move(track).error();
    const auto& strip = *s.tracks.find(*track);
    const auto& chain = a.chain == "input" ? strip.inputChain : strip.chain;
    if (chain.empty())
        return Error("chain.empty", "the " + a.chain + " chain has no effects", "/chain",
                     "add effects before saving");
    std::vector<schema::Warning> unread;
    auto effects = detail::encodeEffects(app, s, chain, &unread);
    if (!effects) return std::move(effects).error();
    for (const auto& w : unread) ctx.warn(w.code, w.message, w.path);
    const Document doc{std::string(kSchema), a.name, std::move(*effects)};
    auto file = store.save(a.name, documentSchema().encode(doc), a.replace);
    if (!file) return std::move(file).error();
    return SaveResult{file->string(), static_cast<std::int64_t>(doc.effects.size())};
}

void addFxChainSave(cmd::Registry& registry) {
    cmd::Command<SaveArgs, SaveResult> c("fx.chain.save", cmd::Kind::Action);
    c.summary = "Save an ordered FX chain as a named preset.";
    c.description =
        "Save main (default) or input FX to the user's chains directory. Preserves semantic "
        "patches or opaque base64 state, as running plug-ins hold it now. Refuses empty "
        "chains; replace: true explicitly overwrites an existing name. warnings: running "
        "plug-ins whose current state could not be read; the preset has the state each had "
        "before.";
    c.tags = {"fx", "presets"};
    c.args =
        schema::object<SaveArgs>("fx_chain_save_args")
            .field("track", &SaveArgs::track, schema::string().pattern("^tr_[0-9]+$", "track id"))
            .field("name", &SaveArgs::name, schema::string().minLength(1))
            .field("chain", &SaveArgs::chain,
                   schema::string().pattern("^(main|input)$", "main or input"))
            .defaultValue(std::string("main"))
            .field("replace", &SaveArgs::replace)
            .defaultValue(false)
            .build();
    c.result = schema::object<SaveResult>("fx_chain_save_result")
                   .field("path", &SaveResult::path)
                   .field("effects", &SaveResult::effects, schema::integer().min(0))
                   .build();
    c.errors = {
        {"chain.name", "invalid preset name", "use a name without path separators"},
        {"chain.empty", "the chain has no effects", "add effects before saving"},
        {"chain.exists", "the name already exists", "choose another name or set replace: true"}};
    c.examples = {{"Save the bass chain", j(R"({"track":"tr_1","name":"Bass"})"),
                   j(R"({"path":"<any>","effects":2})"), "song_with_chain"}};
    c.run = fxChainSave;
    addChecked(registry, std::move(c));
}

const schema::Schema<LoadArgs>& loadSchema() {
    static const auto value =
        schema::object<LoadArgs>("fx_chain_load_args")
            .field("track", &LoadArgs::track, schema::string().pattern("^tr_[0-9]+$", "track id"))
            .field("name", &LoadArgs::name, schema::string().minLength(1))
            .field("path", &LoadArgs::path, schema::string().minLength(1))
            .field("chain", &LoadArgs::chain,
                   schema::string().pattern("^(main|input)$", "main or input"))
            .defaultValue(std::string("main"))
            .field("mode", &LoadArgs::mode,
                   schema::string().pattern("^(append|replace)$", "append or replace"))
            .defaultValue(std::string("append"))
            .field("effects", &LoadArgs::effects,
                   schema::arrayOf(schema::any())
                       .doc("Recorded in history: what the preset held, which a merge adds "
                            "instead of the preset."))
            .build();
    return value;
}

Result<std::vector<detail::PreparedFx>> effectsToLoad(EngineApp& app, const LoadArgs& a) {
    if (a.effects) return detail::recordedEffects(app, *a.effects, "/effects");
    SUPPLE_TRY(app.history().unrecorded("the chain"));
    if (a.name.has_value() == a.path.has_value())
        return Error("chain.source", "give exactly one of name or path", "/name",
                     "use fx.chain.list to find a saved name");
    auto path = a.name ? chainStore(app).find(*a.name) : Result<fs::path>(app.resolve(*a.path));
    if (!path) return std::move(path).error();
    auto doc = readDocument(*path);
    if (!doc) return std::move(doc).error();
    return detail::prepareEffects(app, doc->effects, "/effects");
}

Result<LoadResult> fxChainLoad(const LoadArgs& a, cmd::Context& ctx) {
    auto& app = ctx.service<EngineApp>();
    const auto s = app.view();
    auto target = existing<model::Track>(s, a.track, "/track");
    if (!target) return std::move(target).error();
    auto ready = effectsToLoad(app, a);
    if (!ready) return std::move(ready).error();
    if (!a.effects) {
        LoadArgs recorded = a;
        recorded.effects = detail::recordEffects(*ready);
        ctx.setResolvedArgs(loadSchema().encode(recorded));
    }
    const auto* strip = s.tracks.find(*target);
    auto chain = a.chain == "input" ? strip->inputChain : strip->chain;
    if (a.mode == "replace") {
        for (Id id : chain) model::removeFx(app.txn(), id);
        chain.clear();
    }
    LoadResult result;
    result.effects = detail::installEffects(app, *ready, chain);
    app.txn().modify<model::Track>(*target, [&](model::Track& track) {
        (a.chain == "input" ? track.inputChain : track.chain) = chain;
    });
    return result;
}

void addFxChainLoad(cmd::Registry& registry) {
    cmd::Command<LoadArgs, LoadResult> c("fx.chain.load", cmd::Kind::Edit);
    c.summary = "Append or replace a track's FX chain from a preset in one undo step.";
    c.description =
        "Give exactly one of name (in the user's chains directory) or path (relative to the "
        "work directory). mode defaults to append; replace removes the target chain, its "
        "envelopes and key routes. Validates every plugin and state before changing the model.";
    c.tags = {"fx", "presets"};
    c.args = loadSchema();
    c.result = schema::object<LoadResult>("fx_chain_load_result")
                   .field("effects", &LoadResult::effects)
                   .build();
    c.errors = {
        {"chain.source", "name/path missing or both given", "give exactly one of name or path"},
        {"chain.plugin_missing", "a saved plugin is not installed",
         "install the named plugin or choose another preset"},
        {"fx.state_missing", "no kept version holds a recorded state",
         "load the preset by its name"}};
    c.examples = {{"Load a saved bass chain",
                   j(R"({"track":"tr_1","name":"Bass","mode":"replace"})"),
                   j(R"({"effects":["<any>","<any>"]})"), "song_with_saved_chain"}};
    c.run = fxChainLoad;
    addChecked(registry, std::move(c));
}

Result<ListResult> fxChainList(const NoArgs&, cmd::Context& ctx) {
    auto files = chainStore(app(ctx)).files();
    if (!files) return std::move(files).error();
    ListResult result;
    for (const fs::path& file : *files) {
        if (auto doc = readDocument(file))
            result.chains.push_back({PresetStore::nameOf(file), file.string(),
                                     static_cast<std::int64_t>(doc->effects.size())});
        else
            ctx.warn("chain.invalid", file.string() + ": " + doc.error().message);
    }
    return result;
}

void addFxChainList(cmd::Registry& registry) {
    cmd::Command<NoArgs, ListResult> c("fx.chain.list", cmd::Kind::Query);
    c.summary = "List saved FX chain presets by name, path and effect count.";
    c.description =
        "Lists valid supple.fx-chain/1.0 files, sorted by name and path. Invalid documents are "
        "skipped with warnings. See fx.chain.save and fx.chain.load.";
    c.tags = {"fx", "presets"};
    c.args = schema::object<NoArgs>("fx_chain_list_args").build();
    const auto entrySchema = schema::object<ChainEntry>("fx_chain_entry")
                                 .field("name", &ChainEntry::name)
                                 .field("path", &ChainEntry::path)
                                 .field("effects", &ChainEntry::effects, schema::integer().min(0))
                                 .build();
    c.result = schema::object<ListResult>("fx_chain_list_result")
                   .field("chains", &ListResult::chains, schema::arrayOf(entrySchema))
                   .build();
    c.examples = {{"List presets", j("{}"), j(R"({"chains":[]})"), "empty"}};
    c.run = fxChainList;
    addChecked(registry, std::move(c));
}

void addFxChainDelete(cmd::Registry& registry) {
    cmd::Command<NameArgs, PathResult> c("fx.chain.delete", cmd::Kind::Action);
    c.summary = "Delete a saved FX chain preset by name.";
    c.description =
        "Removes the preset file from the user's chains directory. Tracks that loaded it keep "
        "their effects.";
    c.tags = {"fx", "presets"};
    c.args = schema::object<NameArgs>("fx_chain_delete_args")
                 .field("name", &NameArgs::name, schema::string().minLength(1))
                 .build();
    c.result = schema::object<PathResult>("fx_chain_delete_result")
                   .field("path", &PathResult::path)
                   .build();
    c.errors = {{"chain.unknown", "no preset has that name", "use a name from fx.chain.list"}};
    c.examples = {{"Delete the bass chain", j(R"({"name":"Bass"})"), j(R"({"path":"<any>"})"),
                   "song_with_saved_chain"}};
    c.run = [](const NameArgs& a, cmd::Context& ctx) -> Result<PathResult> {
        auto file = chainStore(app(ctx)).remove(a.name);
        if (!file) return std::move(file).error();
        return PathResult{file->string()};
    };
    addChecked(registry, std::move(c));
}

}  // namespace

void registerFxChainCommands(cmd::Registry& registry) {
    addFxChainSave(registry);
    addFxChainLoad(registry);
    addFxChainList(registry);
    addFxChainDelete(registry);
}

}  // namespace supple::engine
