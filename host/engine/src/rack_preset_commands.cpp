// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Rack presets, saved and factory (rack.md §7.1).
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <set>

#include "command_helpers.h"
#include "fx_presets.h"
#include "rack_commands.h"
#include "rack_preset.h"
#include "supple/base/ascii.h"
#include "supple/engine/app.h"
#include "supple/json/write.h"

namespace supple::engine {
namespace {

namespace fs = std::filesystem;
using cmd::Context;
using cmd::Kind;
using model::Id;

struct SaveArgs {
    std::string rack, name;
    std::optional<std::vector<std::string>> modules;
    std::optional<std::string> description;
    std::optional<bool> replace;
};
struct LoadArgs {
    std::string rack;
    std::optional<std::string> name, path, io;
    std::optional<double> x, y;
};
struct ListArgs {
    std::optional<std::string> query;
    std::optional<bool> factory;
};
struct NameArgs {
    std::string name;
};

Result<fs::path> presetPath(const EngineApp& app, const std::string& name) {
    const bool bad = name.empty() || name.size() > 200 || name == "." || name == ".." ||
                     name.front() == ' ' || name.back() == ' ' || name.back() == '.' ||
                     std::any_of(name.begin(), name.end(), [](unsigned char c) {
                         return c < 32 || std::strchr("/\\:*?\"<>|", c) != nullptr;
                     });
    if (bad)
        return Error("rack.preset_name", "\"" + name + "\" is not a preset name", "/name",
                     "use 1-200 characters without / \\ : * ? \" < > | or control characters, "
                     "not ending in a space or a dot: \"Wobble Bass\"");
    return app.rackPresetDir() / (name + ".json");
}

// The modules `names`, by default all of the rack's, without repeats, by id.
Result<std::vector<Id>> modulesToSave(const model::Session& s, Id rack,
                                      const std::optional<std::vector<std::string>>& names) {
    std::set<Id> ids;
    for (std::size_t k = 0; names && k < names->size(); ++k) {
        const std::string at = "/modules/" + std::to_string(k);
        auto id = existing<model::RackModule>(s, (*names)[k], at);
        if (!id) return std::move(id).error();
        if (s.modules.find(*id)->rack != rack)
            return Error("rack.preset", (*names)[k] + " is not in " + rack.str(), at,
                         "rack.get " + rack.str() + " lists its modules");
        ids.insert(*id);
    }
    if (!names)
        for (const auto& m : s.modules)
            if (m.value->rack == rack) ids.insert(m.id);
    if (ids.empty())
        return Error("rack.preset", "nothing to save", names ? "/modules" : "/rack",
                     "add modules first (module.add)");
    return std::vector<Id>(ids.begin(), ids.end());
}

Result<json::Value> saveRackPreset(const SaveArgs& a, Context& ctx) {
    EngineApp& e = app(ctx);
    auto path = presetPath(e, a.name);
    if (!path) return std::move(path).error();
    const model::Session s = e.view();
    auto rack = existing<model::Rack>(s, a.rack, "/rack");
    if (!rack) return std::move(rack).error();
    auto ids = modulesToSave(s, *rack, a.modules);
    if (!ids) return std::move(ids).error();
    std::vector<schema::Warning> unread;
    auto preset = rackPresetOf(e, s, *ids, unread);
    if (!preset) return std::move(preset).error();
    preset->name = a.name;
    preset->description = a.description.value_or("");
    for (const auto& w : unread) ctx.warn(w.code, w.message, w.path);
    const std::string text = json::writeCanonical(preset->toJson()) + "\n";
    if (text.size() > RackPreset::kMaxBytes)
        return Error("rack.preset", "the preset exceeds 64 MiB", "/modules",
                     "save fewer plugin modules");
    std::error_code ec;
    fs::create_directories(path->parent_path(), ec);
    if (auto written = detail::writePreset(*path, text, a.replace.value_or(false)); !written) {
        Error error = written.error();
        if (error.code == "chain.exists") {
            error.code = "rack.preset_exists";
            error.message = "a rack preset named \"" + a.name + "\" exists";
        }
        return error;
    }
    return json::Value::object({{"path", path->string()},
                                {"modules", static_cast<std::int64_t>(preset->modules.size())},
                                {"cables", static_cast<std::int64_t>(preset->cables.size())}});
}

void addPresetSave(cmd::Registry& registry) {
    auto c = rackCommand<SaveArgs>("rack.preset.save", Kind::Action,
                                   "Save a rack's modules and cables as a preset.");
    c.description =
        "modules: which (default the whole rack); the cables among them come too. Plugin "
        "modules keep their plug-in's settings as it holds them now (warnings: one whose "
        "state could not be read keeps the state saved before), and the source of your own "
        "(library) modules goes with them. A Notes module's source track, MIDI learn, "
        "envelopes, sends and the channels an Out feeds stay with the project. Saved by name "
        "in the user's rack presets; replace: true overwrites one.";
    c.args = schema::object<SaveArgs>("rack_preset_save_args")
                 .field("rack", &SaveArgs::rack, idOf("rk", "Rack"))
                 .field("name", &SaveArgs::name, schema::string().minLength(1))
                 .field("modules", &SaveArgs::modules, schema::arrayOf(idOf("mo", "Module")))
                 .field("description", &SaveArgs::description)
                 .field("replace", &SaveArgs::replace)
                 .build();
    c.examples = {{"Save the whole rack", j(R"({"rack": "rk_1", "name": "Gated VCA"})"),
                   j(R"({"path": "<any>", "modules": 3, "cables": 1})"), "song_with_rack"}};
    c.errors = {{"rack.preset_name", "not a usable name", "a name without path characters"},
                {"rack.preset_exists", "a preset has the name", "replace: true or a new name"}};
    c.run = saveRackPreset;
    addChecked(registry, std::move(c));
}

// A name is the user's preset, or else a factory patch's.
Result<RackPreset> presetNamed(const EngineApp& app, const std::string& name) {
    auto path = presetPath(app, name);
    if (!path) return std::move(path).error();
    std::error_code ec;
    if (fs::is_regular_file(*path, ec)) return RackPreset::read(*path);
    if (const RackPreset* factory = factoryRackPreset(name)) return *factory;
    return Error("rack.preset", "no rack preset named \"" + name + "\"", "/name",
                 "rack.preset.list shows the saved and factory names");
}

void addPresetLoad(cmd::Registry& registry) {
    auto c = rackCommand<LoadArgs>("rack.preset.load", Kind::Edit,
                                   "Add a saved preset's modules and cables to a rack.");
    c.description =
        "name (rack.preset.list: a saved preset, or else a factory patch) or path (a "
        "preset file). x, y: the group's top-left "
        "(default right of the rack's modules). io: join (default) gives the preset's Out "
        "and In modules' cables to the rack's own Outs and Ins in order, so a whole patch "
        "sounds at once (extra ones are added); add makes new ones. Notes modules play the "
        "rack's channel. Your own modules the preset carries are written into the library "
        "when it lacks them (installed lists them). Every embedded source must compile "
        "and declare its sources key as ModuleInfo.id before any module is installed. "
        "Knobs and cables the module types no "
        "longer have are left out with a warning (warnings); a module type or plug-in that "
        "is not installed is an error, and the rack does not change.";
    c.args =
        schema::object<LoadArgs>("rack_preset_load_args")
            .field("rack", &LoadArgs::rack, idOf("rk", "Rack"))
            .field("name", &LoadArgs::name, schema::string().minLength(1))
            .field("path", &LoadArgs::path, schema::string().minLength(1))
            .field("x", &LoadArgs::x, rackCoordinate())
            .field("y", &LoadArgs::y, rackCoordinate())
            .field("io", &LoadArgs::io, schema::string().pattern("^(join|add)$", "join or add"))
            .build();
    c.examples = {
        {"Load a saved patch into a new rack", j(R"({"rack": "rk_2", "name": "Gated VCA"})"),
         j(R"({"modules": ["mo_5", "mo_6"], "cables": ["cb_2"]})"), "song_with_rack_preset"}};
    c.errors = {
        {"rack.preset_source", "name and path both or neither", "give one"},
        {"rack.unknown_type", "the preset needs a module type that is not installed",
         "module.write it, or load another preset"},
        {"chain.plugin_missing", "the preset needs a plug-in that is not installed", "install it"},
        {"rack.preset_module", "an embedded source does not compile or has another id",
         "fix its source and ModuleInfo.id to match the sources entry"},
        {"rack.preset_invalid", "not a rack preset", "save it again"}};
    c.run = [](const LoadArgs& a, Context& ctx) -> Result<json::Value> {
        EngineApp& e = app(ctx);
        if (a.name.has_value() == a.path.has_value())
            return Error("rack.preset_source", "give name or path, one of them", "/name",
                         "rack.preset.list shows the saved names");
        auto preset = a.name ? presetNamed(e, *a.name) : RackPreset::read(e.resolve(*a.path));
        if (!preset) return std::move(preset).error();
        auto rack = existing<model::Rack>(e.view(), a.rack, "/rack");
        if (!rack) return std::move(rack).error();
        return loadRackPreset(e, {*preset, *rack, a.io != "add", a.x, a.y});
    };
    addChecked(registry, std::move(c));
}

// A preset as rack.preset.list shows it; nullopt when the query leaves it out.
std::optional<json::Value> presetRow(const RackPreset& p, const std::string& query) {
    if (!ascii::containsIgnoreCase(p.name, query) &&
        !ascii::containsIgnoreCase(p.description, query))
        return std::nullopt;
    auto row = json::Value::object({{"name", p.name},
                                    {"modules", static_cast<std::int64_t>(p.modules.size())},
                                    {"cables", static_cast<std::int64_t>(p.cables.size())}});
    if (!p.description.empty()) row["description"] = p.description;
    std::set<std::string> kinds;
    for (const auto& m : p.modules) kinds.insert(m.type);
    json::Value types = json::Value::array();
    for (const auto& kind : kinds) types.push_back(kind);
    row["types"] = std::move(types);
    return row;
}

Result<json::Value> listRackPresets(const ListArgs& a, Context& ctx) {
    const std::string query = a.query.value_or("");
    std::vector<std::pair<std::string, json::Value>> rows;  // by name, then path
    json::Value warnings = json::Value::array();
    std::set<std::string> saved;  // file names: loading by name reads <name>.json first
    std::error_code ec;
    for (fs::directory_iterator it(app(ctx).rackPresetDir(), ec), end; !ec && it != end;
         it.increment(ec)) {
        std::error_code kind;
        if (!it->is_regular_file(kind) || it->path().extension() != ".json") continue;
        if (a.factory == true) {
            saved.insert(it->path().stem().string());
            continue;
        }
        auto preset = RackPreset::read(it->path());
        if (!preset) {
            warnings.push_back(json::Value::object({{"code", preset.error().code},
                                                    {"message", preset.error().message},
                                                    {"path", it->path().string()}}));
            continue;
        }
        saved.insert(it->path().stem().string());
        auto row = presetRow(*preset, query);
        if (!row) continue;
        (*row)["path"] = it->path().string();
        rows.emplace_back(preset->name + '\0' + it->path().string(), std::move(*row));
    }
    if (a.factory != false)
        for (const RackPreset& preset : factoryRackPresets()) {
            if (saved.contains(preset.name)) continue;
            auto row = presetRow(preset, query);
            if (!row) continue;
            (*row)["factory"] = true;
            rows.emplace_back(preset.name + '\0', std::move(*row));
        }
    std::sort(rows.begin(), rows.end(),
              [](const auto& x, const auto& y) { return x.first < y.first; });
    json::Value presets = json::Value::array();
    for (auto& r : rows) presets.push_back(std::move(r.second));
    auto out = json::Value::object({{"presets", std::move(presets)}});
    if (!warnings.asArray().empty()) out["warnings"] = std::move(warnings);
    return out;
}

void addPresetList(cmd::Registry& registry) {
    auto c = rackCommand<ListArgs>("rack.preset.list", Kind::Query,
                                   "List rack presets, saved and factory: names and contents.");
    c.description =
        "query: a part of the name or description. factory: true lists only the factory "
        "patches that ship with the app, false only the saved ones (default both). Each "
        "preset: name, path (a saved one's) or factory: true, description, its module and "
        "cable counts and its module types. A saved preset hides a factory patch of its "
        "name. Files that are not rack presets are skipped with a warning (warnings).";
    c.args = schema::object<ListArgs>("rack_preset_list_args")
                 .field("query", &ListArgs::query)
                 .field("factory", &ListArgs::factory)
                 .build();
    c.examples = {{"The saved presets", j(R"({"factory": false})"),
                   j(R"({"presets": [{"name": "Gated VCA", "path": "<any>",
                         "modules": 3, "cables": 1,
                         "types": ["com.suppleaudio.rack.notes", "com.suppleaudio.rack.out",
                                   "com.suppleaudio.rack.vca"]}]})"),
                   "song_with_rack_preset"},
                  {"A factory patch", j(R"({"query": "Ink Wash", "factory": true})"),
                   j(R"({"presets": [{"name": "Ink Wash", "factory": true,
                         "description": "<any>", "modules": 7, "cables": 13,
                         "types": ["com.suppleaudio.rack.adsr", "com.suppleaudio.rack.filter",
                                   "com.suppleaudio.rack.notes", "com.suppleaudio.rack.out",
                                   "com.suppleaudio.rack.panorama", "com.suppleaudio.rack.table",
                                   "com.suppleaudio.rack.vca"]}]})"),
                   "song_with_rack"}};
    c.run = listRackPresets;
    addChecked(registry, std::move(c));
}

Result<json::Value> deleteRackPreset(const NameArgs& a, Context& ctx) {
    auto path = presetPath(app(ctx), a.name);
    if (!path) return std::move(path).error();
    std::error_code ec;
    if (!fs::is_regular_file(fs::symlink_status(*path, ec))) {
        if (factoryRackPreset(a.name))
            return Error("rack.preset_factory",
                         "\"" + a.name + "\" is a factory patch, which cannot be deleted", "/name",
                         "save a preset under its name to keep your own version in its place");
        return Error("rack.preset", "no rack preset named \"" + a.name + "\"", "/name",
                     "rack.preset.list shows the saved names");
    }
    if (!fs::remove(*path, ec) || ec)
        return Error("rack.preset", "cannot delete " + path->string() + ": " + ec.message(),
                     "/name", "check the folder's permissions");
    return json::Value::object({{"path", path->string()}});
}

void addPresetDelete(cmd::Registry& registry) {
    auto c =
        rackCommand<NameArgs>("rack.preset.delete", Kind::Action, "Delete a saved rack preset.");
    c.args = schema::object<NameArgs>("rack_preset_delete_args")
                 .field("name", &NameArgs::name, schema::string().minLength(1))
                 .build();
    c.examples = {{"Delete a preset", j(R"({"name": "Gated VCA"})"), j(R"({"path": "<any>"})"),
                   "song_with_rack_preset"}};
    c.errors = {{"rack.preset", "no saved preset of that name", "rack.preset.list"},
                {"rack.preset_factory", "a factory patch cannot be deleted",
                 "save your own version under its name instead"}};
    c.run = deleteRackPreset;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerRackPresetCommands(cmd::Registry& registry) {
    addPresetSave(registry);
    addPresetLoad(registry);
    addPresetList(registry);
    addPresetDelete(registry);
}

}  // namespace supple::engine
