// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "launcher/launcher_args.h"

#include <algorithm>

namespace supple::engine {
std::vector<Id> scenesInOrder(const model::Session& s) {
    std::vector<Id> out;
    for (const auto& e : s.scenes) out.push_back(e.id);
    std::stable_sort(out.begin(), out.end(),
                     [&](Id a, Id b) { return s.scenes.find(a)->order < s.scenes.find(b)->order; });
    return out;
}

Result<Id> sceneArg(const model::Session& s, const std::string& text, const std::string& path) {
    auto id = existing<model::Scene>(s, text, path);
    if (id) return *id;
    Error e = std::move(id).error();
    if (s.scenes.empty()) e.hint = "there are no scenes; add one with scene.add";
    return e;
}

Result<Id> clipArg(const model::Session& s, const std::string& text, const std::string& path) {
    auto id = existing<model::Clip>(s, text, path);
    if (id) return *id;
    Error e = std::move(id).error();
    if (s.clips.empty()) e.hint = "there are no clips; add one with clip.add";
    return e;
}

}  // namespace supple::engine
