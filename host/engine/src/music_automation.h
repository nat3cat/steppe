// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include "music_publish.h"

namespace supple::engine::music_code {

struct CurveCommit {
    model::AutomationItem drawing;
    std::optional<Id> existing;
    std::string baseHash;
    bool cover = false;
};

Id putCurve(model::EditTxn& txn, const CurveCommit& edit);
std::string recipeHash(const model::MusicRecipe& recipe);
Result<Id> generatedCurve(const model::Session& s, const std::string& item);
Result<json::Value> readCurve(const model::Session& s, const std::string& item);
Status detachCurve(EngineApp& host, const std::string& item);
Status bindLane(Request& work, Id env, std::optional<Id> existing, bool writing, bool cover);
std::optional<music::Automation> laneContext(const Request& work);
void describeCurve(json::Value& result, const Request& work, const music::Score& score,
                   std::optional<double> at, bool outline);
Result<CurveCommit> drawCurve(const Request& work, const music::Score& score);
Result<json::Value> publishCurve(EngineApp& host, cmd::Dispatcher& dispatcher,
                                 const cmd::Origin& origin, const Request& work,
                                 const CurveCommit& edit);
void registerCurveCommit(cmd::Registry& registry);
}  // namespace supple::engine::music_code
