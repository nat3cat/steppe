// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the rack window's files share.
#pragma once

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <utility>

#include "rack_window.h"
#include "supple/json/get.h"
#include "supple/ui/forms.h"

namespace supple::gui::rack_detail {

inline const cmd::Origin kOrigin{cmd::Origin::Type::Ui, "gui", {}};

// The window's text prompt, over `where` and at least as wide as it.
inline void openPrompt(ui::Root& root, std::string id, std::string text, const ui::Rect& where,
                       std::function<bool(const std::string&)> submit) {
    ui::openTextPrompt(root, {.id = std::move(id),
                              .text = std::move(text),
                              .anchor = {where.x, where.y, where.w, 0},
                              .width = std::max(where.w, 160.0f),
                              .height = 31,
                              .submit = std::move(submit)});
}

// The ids a command's result lists under `key`.
inline std::set<model::Id> idsIn(const json::Value& result, const char* key) {
    std::set<model::Id> out;
    for (const auto& x : json::items(result, key))
        if (auto id = x.isString() ? model::Id::parse(x.asString()) : std::nullopt) out.insert(*id);
    return out;
}

// Where a command puts something in the rack: whole units.
inline void place(json::Value& args, ui::Point at) {
    args["x"] = std::round(static_cast<double>(at.x));
    args["y"] = std::round(static_cast<double>(at.y));
}

json::Value listOf(const auto& ids) {
    json::Value out = json::Value::array();
    for (model::Id id : ids) out.push_back(id.str());
    return out;
}

// The outputs rack.capture reads: the first pitch and gate, and a velocity.
struct NoteOutputs {
    std::string pitch, gate, velocity;
};
std::optional<NoteOutputs> noteOutputs(const rack::ModuleType& type);

}  // namespace supple::gui::rack_detail
