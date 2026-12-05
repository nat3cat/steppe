// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Copying a take with its FX, envelopes and modulation routes (item and clip copies).
#include "app_internal.h"
#include "audition_loader.h"
#include "clip_launcher.h"
#include "file_platform.h"
#include "launch_commit.h"
#include "media_files.h"
#include "module_library.h"
#include "rack_runtime.h"
#include "runtime_protection.h"
#include "session_lock.h"
#include "source_preparation.h"
#include "supple/engine/app.h"
#include "supple/model/comp.h"
#include "supple/model/freeze.h"
#include "supple/model/groups.h"
#include "supple/model/numeric.h"
#include "suspects.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <numbers>
#include <set>
#include <string_view>
#include <thread>
#include <tuple>

#include "supple/audio/audio_file.h"
#include "supple/audio/wav_stream.h"
#include "supple/base/closest.h"
#include "supple/base/files.h"
#include "supple/base/sha256.h"
#include "supple/clap/semantic_params.h"
#include "supple/diagnostics/reports.h"
#include "supple/dsp/oversampler.h"
#include "supple/engine/jack.h"
#include "supple/model/env_shape.h"
#include "supple/model/project_file.h"
#include "supple/model/schemas.h"
#include "supple/product.h"

#include "../../dsp-commands/script_library.h"
#include "meters.h"
#include "recording.h"

namespace supple::engine {

namespace fs = std::filesystem;
using model::Id;

void unpoolCopiedSource(model::Take& take, const model::Session& s, model::EditTxn& txn) {
    if (!take.source || take.source->kind != model::Kind::Midi) return;
    const model::MidiSource* source = s.midi.find(*take.source);
    if (source && !source->pooled) take.source = txn.create(*source);
}

Result<model::Id> copyTake(const model::Session& source, model::EditTxn& txn, model::Id original,
                           model::Take copy, double shift) {
    std::map<model::Id, model::Id> ids;
    copy.chain.clear();
    copy.warpPeers.clear();
    const auto* old = source.takes.find(original);
    if (!old)
        return Error(
            "item.take", "the copied take is missing", "/take",
            "use a current take id from take.list; recopy the item after undoing its deletion");
    for (model::Id id : old->chain) {
        const auto* fx = source.fx.find(id);
        if (!fx)
            return Error("item.fx", "the copied take FX is missing", "/take",
                         "recopy the item from a version that still contains its take FX, or undo "
                         "their removal");
        // The source may be a retained clipboard version whose opaque state
        // does not exist in the destination after undo or a branch switch.
        if (fx->state)
            if (const auto blob = source.blobs.find(*fx->state); blob != source.blobs.end())
                txn.putBlob(blob->first, blob->second);
        const auto fresh = txn.create(*fx);
        ids[id] = fresh;
        copy.chain.push_back(fresh);
    }
    const auto fresh = txn.create(std::move(copy));
    ids[original] = fresh;
    for (const auto& e : source.envelopes) {
        const auto to = ids.find(e.value->target.object);
        if (to == ids.end()) continue;
        model::Envelope env = *e.value;
        env.target.object = to->second;
        const bool relative = to->first == original;
        if (relative && shift != 0 && !env.points.empty()) {
            const auto& points = e.value->points;
            auto boundary = points.front();
            for (std::size_t i = 0; i + 1 < points.size(); ++i)
                if (points[i].pos <= shift && shift < points[i + 1].pos) {
                    boundary = points[i];
                    const double t = (shift - points[i].pos) / (points[i + 1].pos - points[i].pos);
                    boundary.value += (points[i + 1].value - points[i].value) *
                                      model::shapeCurve(boundary.shape, boundary.tension, t);
                }
            if (shift >= points.back().pos) boundary = points.back();
            boundary.pos = 0;
            env.points = {boundary};
            for (const auto& point : points)
                if (point.pos > shift) {
                    auto right = point;
                    right.pos -= shift;
                    env.points.push_back(right);
                }
            auto left = points;
            boundary.pos = shift;
            std::erase_if(left, [&](const auto& point) { return point.pos >= shift; });
            left.push_back(boundary);
            txn.modify<model::Envelope>(e.id, [&](auto& lane) { lane.points = left; });
        }
        const auto lane = txn.create(std::move(env));
        for (const auto& ai : source.autoItems)
            if (ai.value->envelope == e.id) {
                auto item = *ai.value;
                item.envelope = lane;
                if (relative) item.position -= shift;
                txn.create(std::move(item));
            }
    }
    // A copy keeps its routes (ADR-0096 M5). Whether the destination can
    // keep them is known only once the command has placed the copy
    // (settleCopiedRoutes).
    copyRoutesInto(source, txn, ids);
    return fresh;
}

void copyRoutesInto(const model::Session& source, model::EditTxn& txn,
                    const std::map<model::Id, model::Id>& fx) {
    for (const auto& e : source.modulations) {
        const auto to = fx.find(e.value->target.object);
        if (to == fx.end() || to->first.kind != model::Kind::Fx) continue;
        model::Modulation route = *e.value;
        route.target.object = to->second;
        txn.copiedRoute(txn.create(std::move(route)), e.id);
    }
}

std::vector<RouteNotCopied> settleCopiedRoutes(model::EditTxn& txn, bool trimToLimit,
                                               std::vector<model::Id>* kept) {
    std::vector<RouteNotCopied> out;
    const auto copied = txn.takeCopiedRoutes();
    if (copied.empty()) return out;
    const auto drop = [&](model::Id made, model::Id original, model::RouteWarningReason reason,
                          const std::string& why, const std::string& remedy) {
        const model::Modulation* m = txn.get<model::Modulation>(made);
        if (!m) return;
        const model::Id copy = m->target.object;
        const std::string what = original.str() + " (" + m->source.module.str() + "." +
                                 m->source.input + " to " + m->target.param + ")";
        txn.remove<model::Modulation>(made);
        out.push_back({original, copy, reason,
                       what + " was not copied to " + copy.str() + ": " + why + "; " + remedy});
    };
    // Its source: a paste from a retained version may name a Mod Out the
    // destination no longer has.
    std::vector<std::pair<model::Id, model::Id>> sourced;
    for (const auto& [made, original] : copied) {
        const model::Modulation* m = txn.get<model::Modulation>(made);
        if (!m) continue;  // the command removed it again
        const model::RackModule* module = txn.get<model::RackModule>(m->source.module);
        if (!module || module->type != model::kModOutModule)
            drop(made, original, model::RouteWarningReason::Source,
                 "its source " + m->source.module.str() + " is not here",
                 "route again with modulation.add once a Mod Out exists");
        else
            sourced.emplace_back(made, original);
    }
    // Cycles: the copy may sit on a track the source rack hears.
    std::vector<model::Id> ordered;
    for (const auto& [made, original] : sourced) ordered.push_back(made);
    const auto closing = model::modulationsClosingCycles(txn.preview(), ordered);
    std::vector<std::pair<model::Id, model::Id>> placed;
    for (const auto& [made, original] : sourced)
        if (std::find(closing.begin(), closing.end(), made) != closing.end())
            drop(made, original, model::RouteWarningReason::Cycle,
                 "it would close a cycle, the copy's track feeding "
                 "the source's rack",
                 "modulate from a rack that the copy's track does not feed");
        else
            placed.emplace_back(made, original);
    // A recording is never refused for the limit: the last copies go.
    if (trimToLimit) {
        std::size_t count = txn.preview().modulations.size();
        while (!placed.empty() && count > model::kMaxModulations) {
            drop(placed.back().first, placed.back().second, model::RouteWarningReason::Limit,
                 "the project holds at most " + std::to_string(model::kMaxModulations) + " routes",
                 "remove routes, then add it again with modulation.add");
            placed.pop_back();
            --count;
        }
    }
    if (kept)
        for (const auto& [made, original] : placed) kept->push_back(original);
    return out;
}

}  // namespace supple::engine
