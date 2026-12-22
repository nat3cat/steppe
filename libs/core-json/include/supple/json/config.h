// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Settings files: one JSON object per file, with a "schema" of the form
// "name/major.minor". Loading never fails as a whole: what a file holds that
// this version cannot use is skipped and named, and the file is then copied to
// <file>.bak, so that saving the settings does not lose it.
#pragma once

#include <filesystem>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "supple/base/result.h"
#include "supple/json/value.h"

namespace supple::json {

// What a settings file gave. The value is always usable; true when nothing
// in the file was skipped (or there is no file).
template <class T>
struct Loaded {
    T value{};
    std::vector<Error> problems{};  // each message starts with the file's name
    std::filesystem::path copy{};   // where a file with problems was kept

    explicit operator bool() const { return problems.empty(); }
    const Error& error() const { return problems.front(); }
    T& operator*() { return value; }
    const T& operator*() const { return value; }
    T* operator->() { return &value; }
    const T* operator->() const { return &value; }
};

// The document in `file`: `schema` or an earlier minor version of it. Nothing
// when there is no file, or it is of an earlier major version (a format this one
// replaced). Nothing and a problem (config.read, config.json, config.schema or
// config.newer) when it is anything else.
std::optional<Value> readConfig(const std::filesystem::path& file, std::string_view schema,
                                std::vector<Error>& problems);
// Copies a file to <file>.bak, or to <file>.2.bak and on while an earlier copy
// differs. Where the copy is; empty when it could not be made.
std::filesystem::path keepConfigCopy(const std::filesystem::path& file);

// Loads `file` over `defaults`: `read(doc, value, problems)` takes what it can
// from the document and adds an Error for each thing it skips.
template <class T, class Read>
Loaded<T> loadConfig(const std::filesystem::path& file, std::string_view schema, T defaults,
                     Read&& read) {
    Loaded<T> out{std::move(defaults), {}, {}};
    const auto doc = readConfig(file, schema, out.problems);
    if (doc) {
        std::vector<Error> skipped;
        read(*doc, out.value, skipped);
        for (Error& e : skipped) {
            e.message = file.filename().string() + ": " + e.message;
            out.problems.push_back(std::move(e));
        }
    }
    if (!out.problems.empty()) out.copy = keepConfigCopy(file);
    return out;
}

// Writes `doc` whole, making the folder when it is missing. No path: nothing
// is saved (a run that keeps no settings).
Status saveConfig(const std::filesystem::path& file, const Value& doc);

}  // namespace supple::json
