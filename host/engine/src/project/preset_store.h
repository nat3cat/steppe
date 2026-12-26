// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The user's saved presets of one kind (FX chains, templates, plug-in, rack and
// render presets): a folder with a canonical JSON file, <name>.json, for each.
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

#include "supple/base/files.h"
#include "supple/base/result.h"
#include "supple/json/parse.h"
#include "supple/json/value.h"
#include "supple/schema/schema.h"

namespace supple::engine {

// What the errors call a kind of preset.
struct PresetKind {
    const char* noun;     // "FX chain preset"
    const char* badName;  // error codes
    const char* exists;
    const char* unknown;
    const char* list;  // the command that lists the names
};

class PresetStore {
  public:
    // Room for a plug-in with its samples in its state: as much as is parsed, and as the
    // sandbox's hold.
    static constexpr std::size_t kMaxBytes = json::ParseOptions{}.maxBytes;

    PresetStore(std::filesystem::path folder, const PresetKind& kind)
        : folder_(std::move(folder)), kind_(kind) {}

    // A new preset's name works as a file name on every platform.
    Status checkNewName(const std::string& name) const;
    // Where the preset of that name is or would be. Names saved before, or put
    // there by hand, only need to stay inside the folder.
    Result<std::filesystem::path> path(const std::string& name) const;
    // The file of a preset that exists.
    Result<std::filesystem::path> find(const std::string& name) const;
    // Without `replace`, a preset of the name is refused, also when another
    // process saves it meanwhile.
    Result<std::filesystem::path> save(const std::string& name, const json::Value& document,
                                       bool replace) const;
    // Never reads the file, so a damaged preset goes too; of a link, the link.
    Result<std::filesystem::path> remove(const std::string& name) const;
    // Every preset's file, by name; none without the folder.
    Result<std::vector<std::filesystem::path>> files() const;

    // A file's name is the preset's: what find() and a list call it.
    static std::string nameOf(const std::filesystem::path& file) { return file.stem().string(); }

  private:
    std::filesystem::path folder_;
    PresetKind kind_;
};

template <class T>
Result<T> readPreset(const std::filesystem::path& file, const schema::Schema<T>& schema) {
    auto text = readTextFile(file, PresetStore::kMaxBytes);
    if (!text) return std::move(text).error();
    auto document = json::parse(*text);
    if (!document) return std::move(document).error();
    return schema.decode(*document);
}

}  // namespace supple::engine
