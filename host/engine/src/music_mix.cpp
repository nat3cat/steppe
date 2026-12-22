// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// In-mix auditions use the ordinary offline graph on a private edit. The
// graph has its own plug-in pool, observes track FX, sends, solos and master
// processing and never publishes a project version or saves pending media.
#include "music_mix.h"

#include <algorithm>
#include <cmath>

namespace supple::engine::music_code {

Status prepareMix(EngineApp& app, Request& work) {
    if (work.lane && work.lane->blocked && work.lane->blocked->code != "music.cover")
        return *work.lane->blocked;

    if (work.previous) {
        const auto states = takeStates(app, work.snapshot, *work.previous);
        if (!states) return states.error();
        if (!states->empty()) {
            const auto& chain = work.snapshot.takes.find(*work.previous)->chain;
            model::EditTxn local(work.snapshot, work.snapshot.version);
            for (const auto& state : *states) {
                local.putBlob(state.hash, state.blob);
                local.modify<model::FxInstance>(chain[state.index],
                                                [&](auto& fx) { fx.state = state.hash; });
            }
            work.snapshot = local.preview();
        }
    }
    const auto& s = work.snapshot;
    auto& mix = *(work.mix = std::make_shared<Mix>());
    mix.position = work.position;
    mix.length = work.recipe.length;
    if (work.lane && work.lane->item) mix.length = s.autoItems.find(*work.lane->item)->length;
    if (work.item) {
        const auto& item = *s.items.find(*work.item);
        mix.position = model::itemSpan(s, item).startBeat;
        mix.length = model::itemLengthBeats(s, item);
    }
    auto& settings = mix.settings;
    settings.startSeconds = s.timeMap->secondsAt(mix.position);
    settings.endSeconds = s.timeMap->secondsAt(mix.position + mix.length);
    settings.projectDir = work.projectDir;
    settings.modules = app.modules();
    settings.threads = 1;
    SUPPLE_TRY(checkRenderRange(s, settings));
    // Reserve no more output than a regular score preview, including any
    // slowdown from the project's master playrate.
    double speed = s.project->playrate.rate;
    if (const auto rate = model::activePlayrateEnvelope(s)) {
        speed = model::kMaxPlayrate;
        for (const auto& p : model::effectivePoints(s, *rate)) speed = std::min(speed, p.value);
    }
    if ((settings.endSeconds - settings.startSeconds) * s.project->sampleRate / speed > 12000000.)
        return Error("music.length", "the mix preview exceeds 12000000 frames", "/length",
                     "listen to a shorter passage");
    auto plugins = app.plugins().catalogue();
    if (!plugins) return plugins.error();
    mix.catalogue.assign(plugins->begin(), plugins->end());
    mix.identity = app.options().identity;
    mix.overrides = app.plugins().overrides();
    return {};
}

Result<audio::AudioData> mixPreview(const Request& work, const music::Program& program,
                                    json::Value& report, const std::function<bool()>& cancelled) {
    const auto& mix = *work.mix;
    model::EditTxn preview(work.snapshot, work.snapshot.version);
    music::PoolHold hold;  // outlives the samples in the cache
    MediaCache cache;
    std::optional<Id> supplied;
    if (work.lane) {
        auto curve = drawCurve(work, program.score());
        if (!curve) return curve.error();
        putCurve(preview, *curve);
    } else {
        auto performance = stageTake(work, program, cancelled);
        if (!performance) return performance.error();
        hold = performance->hold;
        auto& edit = performance->edit;
        if (work.newTrack) {
            // The same root channel as track.add with only a name. No
            // inputs are monitored by the offline renderer.
            model::Track channel;
            channel.name = edit.name;
            channel.parent = model::kMaster;
            edit.track = preview.create(std::move(channel));
            preview.modify<model::Track>(
                model::kMaster, [&](auto& master) { master.children.push_back(edit.track); });
        }
        auto item = putTake(preview.preview(), preview, edit);
        if (!item) return item.error();
        if (edit.audio) {
            supplied = preview.get<model::Item>(*item)->activeTake;
            SUPPLE_TRY(cache.supply(edit.audio->hash, std::move(performance->samples)));
        }
    }
    auto session = preview.commit();
    if (!session) return session.error();
    if (cancelled && cancelled())
        return Error("job.cancelled", "music preview cancelled", {}, "retry when ready");
    auto settings = mix.settings;
    settings.media = &cache;
    if (work.deviceRate > 0 && (work.snapshot.project->playrate.rate != 1. ||
                                model::activePlayrateEnvelope(work.snapshot))) {
        work.mix->clock = std::make_shared<Mix::Clock>();
        settings.songClock = work.mix->clock.get();
        settings.blockClockOnly = true;
    }
    auto result = renderSnapshot(*session, settings, mix.catalogue, mix.identity, mix.overrides);
    if (!result) return result.error();
    // Other unavailable files can be silent with a warning. Don't audition
    // a mix as a successful substitution when our own source failed.
    if (supplied && cache.sources()) {
        const auto& takes = cache.sources()->takes;
        if (const auto i = takes.find(*supplied); i != takes.end() && i->second.error)
            return *i->second.error;
    }
    for (const auto& channel : result->audio.channels)
        for (const auto value : channel)
            if (!std::isfinite(value))
                return Error("music.signal", "non-finite output in the mix", {},
                             "check the track effects and source levels");
    report["mix"] = true;
    report["position"] = mix.position;
    report["length"] = mix.length;
    report["frames"] = static_cast<std::int64_t>(result->audio.frames());
    report["seconds"] = result->audio.seconds();
    if (!result->warnings.empty()) {
        report["warnings"] = json::Value::array();
        for (auto& warning : result->warnings) report["warnings"].push_back(std::move(warning));
    }
    return std::move(result->audio);
}

}  // namespace supple::engine::music_code
