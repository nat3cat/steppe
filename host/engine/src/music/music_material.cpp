// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music/music_material.h"

#include <supple/base/files.h>
#include <supple/base/sha256.h>
#include <supple/commands/script_library.h>
#include <supple/engine/music.h>
#include <supple/host/instance.h>
#include <supple/music/music.h>
#include <map>
#include <mutex>

namespace supple::engine::music_code {
namespace {
namespace fs = std::filesystem;
using Value = json::Value;
bool hex(std::string_view text) { return text.find_first_not_of("0123456789abcdef") == text.npos; }

std::string scriptName(const model::PluginRef& plugin) {
    return "music_" + plugin.id.substr(plugin.id.size() - 32);
}
Error missing() {
    return Error(
        "music.material", "the instrument's recording is missing or has changed",
        "/properties/material",
        "bring the project's instruments into this studio or restore the original recording");
}

fs::path installedFile(const std::string& script, const std::string& digest) {
    // Beside any script the player can find: the library's or the project's. The digest says which
    // recording it is, wherever it lies.
    const auto folders = dsp_commands::scriptFolders();
    if (folders.empty()) return {};
    const auto in = [&](const fs::path& folder) {
        return folder / script / ("material-" + digest + ".wav");
    };
    std::error_code ec;
    for (const auto& folder : folders)
        if (fs::is_regular_file(in(folder), ec)) return in(folder);
    return in(folders.front());
}

Status verify(const fs::path& file, const std::string& digest) {
    std::error_code ec;
    if (!file.is_absolute() || !fs::is_directory(fs::symlink_status(file.parent_path(), ec)) ||
        !fs::is_regular_file(fs::symlink_status(file, ec)) ||
        fs::file_size(file, ec) > music::kMaterialFrames * 8 + 4096 || ec)
        return missing();

    // A knob drag can set the same patch hundreds of times. Cache only a
    // positive check, keyed by the file itself and its change stamp. Never
    // let a slow disk read hold up checks for other instruments.
    static std::map<fs::path, std::string> checked;
    static std::mutex guard;
    auto stamp = fileIdentity(file, true);
    if (stamp) {
        std::lock_guard lock(guard);
        const auto prior = checked.find(file);
        if (prior != checked.end() && prior->second == *stamp) return {};
    }
    const auto hash = sha256File(file);
    if (!hash || *hash != "sha256:" + digest) return missing();
    if (stamp) {
        if (fileIdentity(file, true) != stamp) return missing();
        std::lock_guard lock(guard);
        if (checked.size() >= 256) checked.clear();
        checked[file] = std::move(*stamp);
    }
    return {};
}
}  // namespace

const Value* materialLocation(const Value& patch) {
    const auto* props = patch.isObject() ? patch.find("properties") : nullptr;
    return props && props->isObject() ? props->find("material") : nullptr;
}

std::string materialDigest(std::string_view script, std::string_view location) {
    if (script.size() != 38 || !script.starts_with("music_") || !hex(script.substr(6)) ||
        location.find('\0') != location.npos)
        return {};
    if (location.size() == 104 && location.starts_with("sample:") &&
        location.substr(7, 32) == script.substr(6) && location[39] == ':' &&
        hex(location.substr(40)))
        return std::string(location.substr(40));

    // Do not ask the local OS to interpret a path from a different studio.
    const bool absolute =
        location.starts_with('/') || location.starts_with("\\\\") ||
        (location.size() >= 3 && location[1] == ':' && (location[2] == '/' || location[2] == '\\'));
    if (!absolute) return {};
    const auto split = location.find_last_of("/\\");
    const auto folder = location.substr(0, split);
    if (folder.substr(folder.find_last_of("/\\") + 1) != script) return {};
    const auto leaf = location.substr(split + 1);
    if (leaf.size() != 77 || !leaf.starts_with("material-") || !leaf.ends_with(".wav") ||
        !hex(leaf.substr(9, 64)))
        return {};
    return std::string(leaf.substr(9, 64));
}

Result<fs::path> playerMaterial(const model::PluginRef& plugin, const Value& patch) {
    if (!isMusicInstrument(plugin)) return fs::path{};
    const auto* recording = materialLocation(patch);
    if (!recording || !recording->isString()) return fs::path{};
    const auto script = scriptName(plugin);
    const auto digest = materialDigest(script, recording->asString());
    if (digest.empty()) {
        if (recording->asString().starts_with("sample:")) return missing();
        return fs::path{};
    }
    auto file = installedFile(script, digest);
    SUPPLE_TRY(verify(file, digest));
    return file;
}

Status applyPlayerPatch(host::Instance& in, const model::FxInstance& fx, const Value& patch,
                        std::uint32_t mode, std::string_view serialized) {
    auto file = playerMaterial(fx.plugin, patch);
    if (!file) return file.error();
    if (!file->empty()) {
        auto resolved = patch;
        resolved["properties"]["material"] = file->string();
        return in.setPatch(json::writeCompact(resolved), mode);
    }
    return serialized.empty() ? in.setPatch(json::writeCompact(patch), mode)
                              : in.setPatch(serialized, mode);
}

Result<Value> playerPatch(host::Instance& in, const model::FxInstance& fx, const Value* update) {
    auto text = in.getPatch(false);
    if (!text) return std::move(text).error();
    auto parsed = json::parse(*text);
    if (!parsed || !isMusicInstrument(fx.plugin)) return parsed;
    const auto* actual = materialLocation(*parsed);
    const auto* requested = update ? materialLocation(*update) : nullptr;
    if (!requested && fx.patch) requested = materialLocation(*fx.patch);
    if (requested && requested->isString()) {
        auto script = scriptName(fx.plugin);
        auto digest = materialDigest(script, requested->asString());
        if (!digest.empty()) {
            if (actual && actual->isString() &&
                actual->asString() == installedFile(script, digest).string())
                (*parsed)["properties"]["material"] = *requested;
            else if (!update)
                return Error(
                    "music.material", "the running sampler has a different recording", "/fx",
                    "restore the selected recording and restart the player before capturing it");
        }
    }
    return parsed;
}
}  // namespace supple::engine::music_code
