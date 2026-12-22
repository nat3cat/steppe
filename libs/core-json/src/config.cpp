// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "supple/json/config.h"

#include <charconv>
#include <cstdint>
#include <span>
#include <string>
#include <system_error>

#include "supple/base/files.h"
#include "supple/json/parse.h"
#include "supple/json/write.h"

namespace supple::json {
namespace {

namespace fs = std::filesystem;

struct SchemaVersion {
    std::string_view name;
    int major = 0, minor = 0;
};

std::optional<SchemaVersion> parseSchema(std::string_view text) {
    const auto slash = text.rfind('/');
    if (slash == std::string_view::npos) return std::nullopt;
    SchemaVersion out{text.substr(0, slash), 0, 0};
    const char* const end = text.data() + text.size();
    const auto major = std::from_chars(text.data() + slash + 1, end, out.major);
    if (major.ec != std::errc{} || major.ptr == end || *major.ptr != '.') return std::nullopt;
    const auto minor = std::from_chars(major.ptr + 1, end, out.minor);
    if (minor.ec != std::errc{} || minor.ptr != end) return std::nullopt;
    return out;
}

}  // namespace

std::optional<Value> readConfig(const fs::path& file, std::string_view schema,
                                std::vector<Error>& problems) {
    if (file.empty()) return std::nullopt;
    std::error_code ec;
    if (!fs::exists(file, ec) && !ec) return std::nullopt;
    const std::string name = file.filename().string();
    auto text = readTextFile(file);
    if (!text) {
        problems.push_back(Error("config.read", name + ": " + text.error().message, file.string()));
        return std::nullopt;
    }
    auto doc = parse(*text);
    if (!doc) {
        problems.push_back(
            Error("config.json", name + " is damaged: " + doc.error().message, file.string()));
        return std::nullopt;
    }
    const Value* label = doc->isObject() ? doc->find("schema") : nullptr;
    const auto theirs = label && label->isString() ? parseSchema(label->asString()) : std::nullopt;
    const auto ours = parseSchema(schema);
    if (!theirs || !ours || theirs->name != ours->name) {
        problems.push_back(Error("config.schema",
                                 name + " is not a " + std::string(schema) + " document", "/schema",
                                 "move the file aside; the app writes a new one"));
        return std::nullopt;
    }
    if (theirs->major < ours->major) return std::nullopt;
    if (theirs->major > ours->major || theirs->minor > ours->minor) {
        problems.push_back(Error("config.newer",
                                 name + " is from a newer version (" + label->asString() + ")",
                                 "/schema", "update the app, or go on with the defaults"));
        return std::nullopt;
    }
    return std::move(*doc);
}

fs::path keepConfigCopy(const fs::path& file) {
    const auto bytes = readFile(file);
    if (!bytes) return {};
    constexpr int kMostCopies = 100;
    for (int n = 1; n <= kMostCopies; ++n) {
        fs::path copy = file;
        copy += (n > 1 ? "." + std::to_string(n) : std::string()) + ".bak";
        std::error_code ec;
        if (fs::exists(copy, ec)) {
            if (const auto kept = readFile(copy); kept && *kept == *bytes) return copy;
            continue;
        }
        return writeFileAtomic(copy, std::span<const std::uint8_t>(*bytes)) ? copy : fs::path{};
    }
    return {};
}

Status saveConfig(const fs::path& file, const Value& doc) {
    if (file.empty()) return {};
    return writeFileAtomic(file, writeCanonical(doc) + "\n");
}

}  // namespace supple::json
