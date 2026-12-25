// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "project/preset_store.h"

#include <algorithm>
#include <cstdint>
#include <span>

#include "supple/base/paths.h"
#include "supple/json/write.h"

namespace supple::engine {
namespace fs = std::filesystem;
Status PresetStore::checkNewName(const std::string& name) const {
    if (paths::isPortableName(name)) return {};
    return Error(kind_.badName, "\"" + name + "\" cannot name a " + kind_.noun, "/name",
                 "use 1-200 characters without / \\ : * ? \" < > | or control characters, not "
                 "starting or ending with a space or a dot: \"Wobble Bass\"");
}

Result<fs::path> PresetStore::path(const std::string& name) const {
    if (name.empty() || name == "." || name == ".." || name.size() > paths::kLongestName ||
        std::any_of(name.begin(), name.end(),
                    [](unsigned char c) { return c < 32 || c == '/' || c == '\\'; }))
        return Error(kind_.badName, "\"" + name + "\" cannot name a " + kind_.noun, "/name",
                     std::string(kind_.list) + " shows the saved names");
    return folder_ / (name + ".json");
}

Result<fs::path> PresetStore::find(const std::string& name) const {
    auto file = path(name);
    if (!file) return file;
    std::error_code ec;
    if (fs::is_regular_file(*file, ec)) return file;
    return Error(kind_.unknown, std::string("no ") + kind_.noun + " named \"" + name + "\"",
                 "/name", std::string(kind_.list) + " shows the saved names");
}

Result<fs::path> PresetStore::save(const std::string& name, const json::Value& document,
                                   bool replace) const {
    SUPPLE_TRY(checkNewName(name));
    const std::string text = json::writeCanonical(document) + "\n";
    if (text.size() > kMaxBytes)
        return Error("preset.size",
                     std::string("the ") + kind_.noun + " exceeds " +
                         std::to_string(kMaxBytes >> 20) + " MiB",
                     "/name", "save fewer plug-ins, or ones with a smaller state");
    std::error_code ec;
    fs::create_directories(folder_, ec);
    if (ec)
        return Error("preset.folder", "cannot make " + folder_.string() + ": " + ec.message(), "",
                     "check the folder's permissions");
    const fs::path file = folder_ / (name + ".json");
    const std::span bytes(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    auto written = replace ? writeFileAtomic(file, bytes) : writeFileNew(file, bytes);
    if (written) return file;
    if (written.error().code != "file.exists") return std::move(written).error();
    return Error(kind_.exists, std::string("a ") + kind_.noun + " named \"" + name + "\" exists",
                 "/name", "choose another name or set replace: true");
}

Result<fs::path> PresetStore::remove(const std::string& name) const {
    auto file = path(name);
    if (!file) return file;
    std::error_code ec;
    if (fs::remove(*file, ec)) return file;
    if (ec)
        return Error("preset.folder", "cannot delete " + file->string() + ": " + ec.message(),
                     "/name", "check the folder's permissions");
    return Error(kind_.unknown, std::string("no ") + kind_.noun + " named \"" + name + "\"",
                 "/name", std::string(kind_.list) + " shows the saved names");
}

Result<std::vector<fs::path>> PresetStore::files() const {
    std::vector<fs::path> files;
    std::error_code ec;
    if (!fs::exists(folder_, ec)) return files;
    for (const auto& entry : listFolder(folder_, ec))
        if (entry.path().extension() == ".json") files.push_back(entry.path());
    if (ec)
        return Error("preset.folder", "cannot list " + folder_.string() + ": " + ec.message(), "",
                     "check the folder's permissions");
    std::sort(files.begin(), files.end(),
              [](const fs::path& a, const fs::path& b) { return nameOf(a) < nameOf(b); });
    return files;
}

}  // namespace supple::engine
