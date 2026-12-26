// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/host/presets.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <system_error>

#include "platform.h"
#include "preset_reading.h"
#include "scan.h"
#include "supple/base/ascii.h"
#include "supple/base/hash.h"
#include "supple/base/paths.h"

namespace supple::host {
namespace fs = std::filesystem;

namespace {

constexpr std::string_view kSchema = "supple.plugin-presets/1.0";

// A name as a part of the path of a preset folder. Empty: it cannot be one.
fs::path folderName(std::string text) {
    for (char& c : text)
        if (std::string_view("\\*?/:<>|").find(c) != std::string_view::npos) c = '_';
    if (text == "." || text == "..") return {};
    return platform::pathFromText(text);
}

void addFiles(const PluginInfo& info, const PresetFolder& root, const std::function<bool()>& over,
              PresetListing& out) {
    const fs::path vendor = folderName(info.vendor), name = folderName(info.name);
    if (vendor.empty() || name.empty()) return;
    const fs::path folder = root.path / vendor / name;
    std::vector<fs::path> files;
    if (!filesBelow(folder, kMaxPresetFiles, over, files)) out.truncated = true;
    for (const fs::path& file : files) {
        if (!paths::extensionIs(file, ".vstpreset")) continue;
        if (over() || out.presets.size() >= kMaxPresets) {
            out.truncated = true;
            return;
        }
        if (!vstPresetIsFor(file, info)) continue;
        out.presets.push_back({.kind = NativePreset::Kind::VstFile,
                               .name = platform::pathText(file.stem()),
                               .group = groupBelow(file, folder),
                               .factory = root.factory,
                               .location = platform::pathText(file)});
    }
}

PresetListing discovered(const PluginInfo& info, const PresetScanOptions& options) {
    PresetListing none;
    const fs::path bridge = readerExecutable(options.bridgeExecutable);
    if (bridge.empty()) {
        none.problem = Error("host.presets.unsupervised",
                             "a plug-in's presets are read by the plugin bridge, which is missing",
                             "/bridge", "install the bridge beside the application");
        return none;
    }
    const ReaderTask task{{"--presets", platform::pathText(info.path), info.id},
                          "host.presets",
                          "preset search",
                          "list its presets again",
                          options.timeoutMs,
                          options.maxOutputBytes,
                          options.cancelled};
    auto answer = askReader(bridge, task);
    if (!answer) {
        none.problem = std::move(answer).error();
        return none;
    }
    auto found = parsePresetsReply(answer->reply, task.invalidOutput());
    if (found && answer->failed) found = task.invalidOutput();
    if (found) return std::move(*found);
    none.problem = std::move(found).error();
    return none;
}

}  // namespace

std::string NativePreset::id() const {
    Fnv1a all;
    all.word(static_cast<std::uint64_t>(kind)).text(location).word(0).text(key);
    // In the same place of a list another bank has another program.
    if (kind == Kind::Vst3Program) all.word(0).text(name);
    const std::uint64_t hash = all.value();
    char text[17];
    std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(hash));
    return text;
}

bool filesBelow(const fs::path& folder, std::size_t most, const std::function<bool()>& over,
                std::vector<fs::path>& files) {
    std::error_code ec;
    if (!fs::is_directory(folder, ec)) return true;
    bool all = true;
    const std::size_t before = files.size();
    for (fs::recursive_directory_iterator
             it(folder, fs::directory_options::skip_permission_denied, ec),
         end;
         it != end; it.increment(ec)) {
        if (ec) break;
        if (files.size() - before >= most || over()) {
            all = false;
            break;
        }
        if (it.depth() + 1 >= kMaxPresetDepth && it->is_directory(ec)) {
            it.disable_recursion_pending();
            all = false;
        }
        if (it->is_regular_file(ec)) files.push_back(it->path());
        ec.clear();
    }
    std::sort(files.begin() + static_cast<std::ptrdiff_t>(before), files.end());
    return all;
}

std::string groupBelow(const fs::path& file, const fs::path& folder) {
    const fs::path within = file.parent_path().lexically_relative(folder);
    const std::u8string text = within.generic_u8string();
    return text == u8"." ? std::string()
                         : std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

json::Value presetsReply(const Result<PresetListing>& found) {
    auto reply = json::Value::object({{"schema", kSchema}});
    if (!found) {
        const Error& e = found.error();
        reply["error"] = json::Value::object(
            {{"code", e.code}, {"message", e.message}, {"path", e.path}, {"hint", e.hint}});
        return reply;
    }
    auto presets = json::Value::array();
    for (const NativePreset& p : found->presets)
        presets.push_back(json::Value::object({{"kind", static_cast<std::int64_t>(p.kind)},
                                               {"name", p.name},
                                               {"group", p.group},
                                               {"factory", p.factory},
                                               {"location", p.location},
                                               {"key", p.key}}));
    reply["presets"] = std::move(presets);
    reply["truncated"] = found->truncated;
    return reply;
}

Result<PresetListing> parsePresetsReply(const json::Value& reply, const Error& invalid) {
    const auto text = [](const json::Value& in, const char* name) -> const std::string* {
        const auto* v = in.find(name);
        return v && v->isString() ? &v->asString() : nullptr;
    };
    const auto* schema = text(reply, "schema");
    if (!schema || *schema != kSchema) return invalid;
    if (const auto* error = reply.find("error")) {
        const auto *code = text(*error, "code"), *message = text(*error, "message"),
                   *path = text(*error, "path"), *hint = text(*error, "hint");
        if (!code || code->empty() || !message || !path || !hint) return invalid;
        return Error(*code, *message, *path, *hint);
    }
    const auto* presets = reply.find("presets");
    const auto* truncated = reply.find("truncated");
    if (!presets || !presets->isArray() || presets->size() > kMaxPresets || !truncated ||
        !truncated->isBool())
        return invalid;
    PresetListing out;
    out.truncated = truncated->asBool();
    for (const json::Value& item : presets->asArray()) {
        const auto *name = text(item, "name"), *group = text(item, "group"),
                   *location = text(item, "location"), *key = text(item, "key");
        const auto *kind = item.find("kind"), *factory = item.find("factory");
        if (!name || name->empty() || !group || !location || !key || !kind || !kind->isInt() ||
            !factory || !factory->isBool())
            return invalid;
        const auto which = static_cast<NativePreset::Kind>(kind->asInt());
        if (which != NativePreset::Kind::ClapFile && which != NativePreset::Kind::ClapInternal)
            return invalid;
        out.presets.push_back({which, *name, *group, factory->asBool(), *location, *key});
    }
    return out;
}

PresetListing findPresets(const PluginInfo& info, const PresetScanOptions& options) {
    PresetListing out;
    if (info.format == "vst3") {
        const auto over = [&, until = std::chrono::steady_clock::now() +
                                      std::chrono::milliseconds(options.timeoutMs)] {
            return std::chrono::steady_clock::now() >= until ||
                   (options.cancelled && options.cancelled());
        };
        for (const PresetFolder& root :
             options.folders.empty() ? platform::presetFolders() : options.folders)
            addFiles(info, root, over, out);
    } else {
        out = discovered(info, options);
    }
    // In the order the plug-in or its files give them, but those of a group together.
    std::ranges::stable_sort(out.presets, {},
                             [](const NativePreset& p) { return ascii::lower(p.group); });
    return out;
}

}  // namespace supple::host
