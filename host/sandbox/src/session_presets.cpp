// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A session's presets: the user's files, and a plug-in's own factory patches.
#include <algorithm>
#include <cctype>
#include <optional>
#include <tuple>
#include <utility>

#include "session_impl.h"
#include "supple/base/files.h"
#include "supple/base/paths.h"
#include "supple/clap/semantic_params.h"
#include "supple/json/parse.h"

namespace supple::sandbox {

namespace fs = std::filesystem;

namespace {
// Room for a plug-in with its samples in its state: as much as is parsed, and as the DAW's hold.
constexpr std::size_t kMaxPreset = json::ParseOptions{}.maxBytes;

bool validPresetName(std::string_view n) {
    if (n.empty() || n.size() > 64 || n.front() == '.' || n.front() == ' ') return false;
    return std::all_of(n.begin(), n.end(), [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == ' ' || c == '_' || c == '.' ||
               c == '+' || c == '-';
    });
}

// A preset in the folder earlier versions used for `plugin` (which other
// plugins' IDs could share), when the file there is that plugin's.
std::optional<fs::path> legacyPreset(const fs::path& root, const std::string& plugin,
                                     std::string_view name) {
    const fs::path path = root / paths::legacyIdFolder(plugin) / (std::string(name) + ".json");
    auto text = readTextFile(path, kMaxPreset);
    auto doc = text ? json::parse(*text) : Result<json::Value>(text.error());
    const json::Value* id = doc && doc->isObject() ? doc->find("plugin") : nullptr;
    if (!id || !id->isString() || id->asString() != plugin) return std::nullopt;
    return path;
}
}  // namespace

Result<fs::path> Session::presetSave(std::string_view id, std::string_view name,
                                     std::span<const std::string> tags, std::string_view notes) {
    auto lr = loaded(id);
    if (!lr) return std::move(lr).error();
    Loaded& l = **lr;
    if (!validPresetName(name))
        return Error("sandbox.preset_name", "invalid preset name '" + std::string(name) + "'",
                     "/name",
                     "1-64 characters from A-Z a-z 0-9 space _ . + -, not starting "
                     "with '.' or a space");
    auto doc = json::Value::object({{"schema", "supple.preset/1.0"},
                                    {"plugin", l.info.id},
                                    {"plugin_name", l.info.name},
                                    {"name", std::string(name)}});
    json::Value t = json::Value::array();
    for (const auto& tag : tags) t.push_back(tag);
    doc["tags"] = std::move(t);
    doc["notes"] = std::string(notes);
    if (l.info.semantic) {
        auto p = patchGet(id, false);
        if (!p) return std::move(p).error();
        doc["patch"] = std::move(*p);
    } else {
        auto s = l.instance->saveState();
        if (!s) return std::move(s).error();
        doc["state"] = base64Encode(*s);
    }
    const fs::path path =
        options_.presetDir / paths::idFolder(l.info.id) / (std::string(name) + ".json");
    const std::string text = json::writeCanonical(doc) + "\n";
    if (text.size() > kMaxPreset)
        return Error("sandbox.preset_size",
                     l.info.name + "'s settings exceed the " + std::to_string(kMaxPreset >> 20) +
                         " MiB of a preset",
                     "/instance", "load less into the plugin");
    SUPPLE_TRY(writeFileAtomic(path, text));
    // A copy of the same name in the older folder would shadow nothing, but
    // would still be listed.
    if (auto older = legacyPreset(options_.presetDir, l.info.id, name)) {
        std::error_code ec;
        fs::remove(*older, ec);
    }
    return path;
}

Result<std::string> Session::presetLoad(std::string_view id, std::string_view name, bool factory) {
    auto lr = loaded(id);
    if (!lr) return std::move(lr).error();
    Loaded& l = **lr;
    if (factory) {
        auto patches = l.instance->factoryPatches();
        if (!patches) return std::move(patches).error();
        std::vector<std::string> names;
        for (const auto& patch : patches->asArray()) {
            const auto& candidate = patch.find("name")->asString();
            if (candidate == name) {
                SUPPLE_TRY(
                    l.instance->setPatch(json::writeCanonical(patch), CLAP_SUPPLE_SET_REPLACE));
                return l.instance->describe(true);
            }
            names.push_back(candidate);
        }
        return Error("sandbox.unknown_preset",
                     "no factory preset '" + std::string(name) + "' for " + l.info.name, "/name",
                     names.empty()
                         ? "this plugin has no factory patches; use source: user for saved presets"
                         : closestHint(name, names, "preset.list with source: factory"));
    }
    if (!validPresetName(name))
        return Error("sandbox.preset_name", "invalid preset name '" + std::string(name) + "'",
                     "/name", "see preset.list");
    fs::path path = options_.presetDir / paths::idFolder(l.info.id) / (std::string(name) + ".json");
    std::error_code ec;
    bool found = fs::exists(path, ec);
    if (!found)
        if (auto older = legacyPreset(options_.presetDir, l.info.id, name)) {
            path = *older;
            found = true;
        }
    if (!found) {
        auto list = presetList(l.info.id);
        std::vector<std::string> names;
        if (list)
            for (const auto& p : *list) names.push_back(p.name);
        return Error("sandbox.unknown_preset",
                     "no preset '" + std::string(name) + "' for " + l.info.name, "/name",
                     names.empty() ? "no presets saved for this plugin yet"
                                   : closestHint(name, names, "preset.list"));
    }
    auto text = readTextFile(path, kMaxPreset);
    if (!text) return std::move(text).error();
    auto doc = json::parse(*text);
    if (!doc || !doc->isObject())
        return Error("sandbox.preset_corrupt", path.string() + " is not a valid preset file");
    if (const auto* schema = doc->find("schema");
        schema && (!schema->isString() || schema->asString() != "supple.preset/1.0"))
        return Error("sandbox.preset_schema", "unsupported preset schema", "/schema",
                     "use supple.preset/1.0 or a legacy preset without schema");
    if (const auto* version = doc->find("version");
        version && (!version->isNumber() || version->asDouble() != 1.0))
        return Error("sandbox.preset_version", "unsupported preset version", "/version",
                     "use version 1 or omit version for legacy presets");
    const json::Value* plugin = doc->find("plugin");
    if (!plugin || !plugin->isString() || plugin->asString() != l.info.id)
        return Error("sandbox.preset_plugin", "preset belongs to another plugin", "/name");
    if (const json::Value* patch = doc->find("patch")) {
        auto st = l.instance->setPatch(json::writeCompact(*patch), CLAP_SUPPLE_SET_REPLACE);
        if (!st) return std::move(st).error();
        return l.instance->describe(true);
    }
    const json::Value* state = doc->find("state");
    if (!state || !state->isString())
        return Error("sandbox.preset_corrupt", path.string() + " has neither patch nor state");
    auto bytes = base64Decode(state->asString());
    if (!bytes) return std::move(bytes).error();
    SUPPLE_TRY(l.instance->loadState(*bytes));
    return std::string("loaded preset ") + std::string(name);
}

Result<std::vector<PresetInfo>> Session::presetList(std::string_view plugin, bool factory) {
    std::vector<PresetInfo> out;
    if (factory) {
        if (plugin.empty())
            return Error("sandbox.preset_plugin", "factory preset listing needs a plugin id",
                         "/plugin", "provide plugin from plugin.list and source: factory");
        host::Instance* in = nullptr;
        for (const auto& [id, l] : instances_)
            if (l->info.id == plugin) {
                in = l->instance.get();
                break;
            }
        std::unique_ptr<host::Instance> probe;
        if (!in) {
            auto info = findPlugin(plugin);
            if (!info) return std::move(info).error();
            auto made = host::Instance::create(*info, options_.identity);
            if (!made) return std::move(made).error();
            probe = std::move(*made);
            in = probe.get();
        }
        auto patches = in->factoryPatches();
        if (!patches) return std::move(patches).error();
        for (const auto& patch : patches->asArray()) {
            PresetInfo p;
            p.plugin = in->info().id;
            p.name = patch.find("name")->asString();
            p.readOnly = true;
            if (const auto* tags = patch.find("tags"); tags && tags->isArray())
                for (const auto& t : tags->asArray())
                    if (t.isString()) p.tags.push_back(t.asString());
            out.push_back(std::move(p));
        }
        return out;
    }
    std::error_code ec;
    if (!fs::is_directory(options_.presetDir, ec)) return out;
    for (const auto& dir : fs::directory_iterator(options_.presetDir, ec)) {
        if (!dir.is_directory()) continue;
        if (!plugin.empty() && dir.path().filename() != paths::idFolder(plugin) &&
            dir.path().filename() != paths::legacyIdFolder(plugin))
            continue;
        for (const auto& f : fs::directory_iterator(dir.path(), ec)) {
            if (f.path().extension() != ".json") continue;
            auto text = readTextFile(f.path(), kMaxPreset);
            if (!text) continue;
            auto doc = json::parse(*text);
            if (!doc || !doc->isObject()) continue;
            const json::Value* id = doc->find("plugin");
            const json::Value* name = doc->find("name");
            if (!id || !id->isString() || !name || !name->isString()) continue;
            if (!plugin.empty() && id->asString() != plugin) continue;
            PresetInfo p;
            p.plugin = id->asString();
            p.name = name->asString();
            p.path = f.path();
            if (const json::Value* tags = doc->find("tags"); tags && tags->isArray())
                for (const auto& t : tags->asArray())
                    if (t.isString()) p.tags.push_back(t.asString());
            out.push_back(std::move(p));
        }
    }
    // A plugin's own folder before the older one it may share with others.
    const auto older = [](const PresetInfo& p) {
        return p.path.parent_path().filename() != paths::idFolder(p.plugin);
    };
    std::sort(out.begin(), out.end(), [&](const PresetInfo& a, const PresetInfo& b) {
        return std::tuple(a.plugin, a.name, older(a)) < std::tuple(b.plugin, b.name, older(b));
    });
    out.erase(std::unique(out.begin(), out.end(),
                          [](const PresetInfo& a, const PresetInfo& b) {
                              return a.plugin == b.plugin && a.name == b.name;
                          }),
              out.end());
    return out;
}

}  // namespace supple::sandbox
