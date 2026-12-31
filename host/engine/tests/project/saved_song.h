// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Changes to a saved song's JSON that make it one that another program wrote.
#pragma once

#include <functional>
#include <string>
#include <string_view>

#include "supple/base/sha256.h"
#include "supple/json/value.h"
#include "supple/json/write.h"

namespace saved_song {
using namespace supple;

// Gives a file with branches the hash of its main that it has now.
inline void signMain(json::Value& song) {
    json::Value* branches = song.asObject().find("branches");
    if (!branches) return;
    json::Value main = song;
    for (const char* apart : {"branches", "autosaved_through"}) main.asObject().erase(apart);
    (*branches)["main_hash"] = "sha256:" + sha256Hex(json::writeCanonical(main));
}

// Every object in `value`, itself included.
inline void forEachObject(json::Value& value, const std::function<void(json::Value&)>& visit) {
    if (value.isArray())
        for (json::Value& one : value.asArray()) forEachObject(one, visit);
    if (!value.isObject()) return;
    visit(value);
    for (auto& [key, one] : value.asObject()) forEachObject(one, visit);
}

// The recorded arguments of `command`, wherever it is in the history.
inline void forEachStep(json::Value& song, std::string_view command,
                        const std::function<void(json::Value& args)>& visit) {
    forEachObject(song, [&](json::Value& step) {
        const json::Value* name = step.find("command");
        if (name && name->isString() && name->asString() == command && step.find("args"))
            visit(step["args"]);
    });
}
}  // namespace saved_song
