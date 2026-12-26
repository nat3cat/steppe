// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "timeline/audio_at_tempo.h"

#include <algorithm>
#include <string>
#include <vector>

#include "supple/engine/app.h"
#include "supple/model/tempo_follow.h"

namespace supple::engine {
namespace {

// "it_1, it_2 and 5 more".
std::string named(const std::vector<model::Id>& ids) {
    constexpr std::size_t kNamed = 8;
    std::string out;
    for (std::size_t i = 0; i < std::min(ids.size(), kNamed); ++i)
        out += (i ? ", " : "") + ids[i].str();
    if (ids.size() > kNamed) out += " and " + std::to_string(ids.size() - kNamed) + " more";
    return out;
}

void followOrWarn(cmd::Context& ctx, model::EditTxn& t, const model::Session& before,
                  AudioAtTempo audio) {
    if (audio == AudioAtTempo::Keep) {
        if (const auto off = model::offTempo(t, before); !off.empty())
            ctx.warn(
                "tempo.audio",
                "audio plays at the speed it had, so it no longer lasts as long as " + named(off),
                "/audio",
                "give audio: \"stretch\", or set the items' timebase to beats_position or "
                "time (item.set) before the tempo");
        return;
    }
    const auto followed = model::followTempo(t, before);
    if (!followed.evenly.empty())
        ctx.warn("tempo.audio",
                 "the tempo changes inside " + named(followed.evenly) +
                     ", whose audio loops or does not keep its pitch: it is stretched evenly, so "
                     "that only its ends are in time",
                 "/audio", "split the items where the tempo changes (item.split)");
    if (!followed.beyond.empty())
        ctx.warn("tempo.audio",
                 "the audio of " + named(followed.beyond) +
                     " cannot be stretched that far and plays at the speed it had",
                 "/audio", "a take plays at 0.01 to 100 times its speed");
}

}  // namespace

schema::Schema<AudioAtTempo> audioAtTempoSchema() {
    return schema::enumeration<AudioAtTempo>(
        {{AudioAtTempo::Keep, "keep"}, {AudioAtTempo::Stretch, "stretch"}});
}

void followNewTempo(cmd::Context& ctx, const model::Session& before, AudioAtTempo audio) {
    model::EditTxn& t = ctx.service<EngineApp>().txn();
    followOrWarn(ctx, t, before, audio);
    if (const auto parted = model::partPeers(t); !parted.empty())
        ctx.warn("tempo.audio",
                 named(parted) +
                     " are no longer warped together: they have different timebases, "
                     "so the tempo moves only some",
                 "/audio", "set one timebase for all of them (item.set) before the tempo");
}

}  // namespace supple::engine
