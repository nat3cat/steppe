// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "appearance.h"
#include <supple/base/paths.h>

#include <cstdlib>

#include "supple/base/files.h"
#include "supple/json/parse.h"
#include "supple/json/write.h"

namespace supple::gui {

std::filesystem::path Appearance::defaultFile(std::string_view slug) {
    if (const auto root = paths::config(); !root.empty()) return root / slug / "appearance.json";
    return {};
}

Appearance Appearance::load(const std::filesystem::path& file) {
    Appearance a;
    std::error_code ec;
    if (file.empty() || !std::filesystem::exists(file, ec)) return a;
    auto bytes = readFile(file);
    if (!bytes) return a;
    auto doc =
        json::parse(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()));
    if (!doc || !doc->isObject()) return a;
    if (const json::Value* mode = doc->find("mode"); mode && mode->isString())
        a.dark = mode->asString() != "light";
    if (const json::Value* accent = doc->find("accent"); accent && accent->isString()) {
        if (auto known = ui::accentFrom(accent->asString())) a.accent = *known;
    } else if (const json::Value* p = doc->find("palette"); p && p->isString()) {
        // Written before the accent picker: the warm palette was tangerine's
        // orange, ink a blue (cobalt is the nearest).
        if (p->asString() == "ink") a.accent = ui::Accent::Cobalt;
    }
    return a;
}

Status Appearance::save(const std::filesystem::path& file) const {
    if (file.empty()) return Error("appearance.file", "no config directory (HOME is not set)");
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    auto doc = json::Value::object({{"schema", "supple.appearance/1.0"},
                                    {"mode", dark ? "dark" : "light"},
                                    {"accent", std::string(ui::accentName(accent))}});
    return writeFileAtomic(file, json::writeCanonical(doc) + "\n");
}

}  // namespace supple::gui
