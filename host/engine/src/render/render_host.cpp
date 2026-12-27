// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/render_host.h"

#include <algorithm>
#include <cmath>

#include "project/new_media.h"
#include "supple/engine/app.h"
#include "supple/model/numeric.h"

namespace supple::engine {

Result<RenderHost> RenderHost::of(EngineApp& app, bool plugins) {
    RenderHost host;
    if (plugins) {
        auto known = app.plugins().catalogue();
        if (!known) return std::move(known).error();
        host.catalogue.assign(known->begin(), known->end());
    }
    host.identity = app.options().identity;
    host.overrides = app.plugins().overrides();
    host.modules = app.modules();
    host.projectDir = app.projectDir();
    host.media = MediaCache::ofJob(app.media().sources());
    return host;
}

Result<OfflineResult> RenderHost::render(const model::Session& session,
                                         OfflineSettings settings) const {
    settings.modules = modules;
    settings.projectDir = projectDir;
    settings.media = media.get();
    auto rendered = renderSnapshot(session, std::move(settings), catalogue, identity, overrides);
    media->trimVariants();
    return rendered;
}

Result<OfflineResult> RenderHost::render(const model::Session& session, OfflineSettings settings,
                                         NewMedia& to, const std::string& name) const {
    OfflineResult out;
    SUPPLE_TRY(to.add(
        name,
        [&](FrameSink& sink) -> Status {
            settings.sink = &sink;
            auto rendered = render(session, settings);
            if (!rendered) return std::move(rendered).error();
            out = std::move(*rendered);
            return {};
        },
        [&] {
            return settings.stopToken.stop_requested() ||
                   (settings.cancelFlag && settings.cancelFlag->load(std::memory_order_relaxed));
        }));
    return out;
}

namespace {
std::optional<model::Id> warned(const std::string& warning) {
    return model::Id::parse(warning.substr(0, warning.find_first_of(": ")));
}
}  // namespace

std::optional<std::string> warningAbout(const std::vector<std::string>& warnings,
                                        const std::set<model::Id>& ids) {
    for (const std::string& warning : warnings) {
        const auto id = warned(warning);
        if (!id || ids.contains(*id)) return warning;
    }
    return std::nullopt;
}

std::optional<std::string> warningOfLack(const std::vector<std::string>& warnings) {
    for (const std::string& warning : warnings) {
        const auto id = warned(warning);
        if (!id || id->kind != model::Kind::Media) return warning;
    }
    return std::nullopt;
}

Status checkRenderRange(const model::Session& s, const OfflineSettings& settings,
                        std::optional<std::int64_t> sampleRate, std::int64_t atMost) {
    SUPPLE_TRY(model::checkedSeconds(s, settings.startSeconds, "/start_beat"));
    SUPPLE_TRY(model::checkedSeconds(s, settings.endSeconds, "/end_beat"));
    if (!std::isfinite(settings.tailSeconds) || settings.tailSeconds < 0 ||
        settings.tailSeconds > 600)
        return model::numericError("/tail_s");
    SUPPLE_TRY(model::checkedSeconds(s, settings.endSeconds + settings.tailSeconds, "/tail_s"));
    const auto* rateDefault = s.project->render.find("sample_rate");
    const double rate = sampleRate    ? static_cast<double>(*sampleRate)
                        : rateDefault ? rateDefault->asDouble()
                                      : s.project->sampleRate;
    if (!std::isfinite(rate) || rate < 8000 || rate > 384000)
        return model::numericError("/sample_rate");
    SUPPLE_TRY(model::checkedSeconds(s, settings.endSeconds + settings.tailSeconds, "/end_beat",
                                     std::max(rate, s.project->sampleRate)));
    double minimumRate = 1;
    if (settings.applyMasterPlayrate) {
        minimumRate = s.project->playrate.rate;
        if (const auto env = model::activePlayrateEnvelope(s)) {
            const auto points = model::effectivePoints(s, *env);
            minimumRate = model::kMaxPlayrate;
            for (const auto& point : points) minimumRate = std::min(minimumRate, point.value);
        }
    }
    const long double duration = (static_cast<long double>(settings.endSeconds) -
                                  static_cast<long double>(settings.startSeconds)) /
                                     static_cast<long double>(minimumRate) +
                                 static_cast<long double>(settings.tailSeconds);
    if (!(settings.endSeconds > settings.startSeconds) || !(duration > 0))
        return Error("render.empty", "the end must come after the start", "/end_beat",
                     "set end_beat later than start_beat");
    const long double frames =
        std::ceil(duration * static_cast<long double>(std::max(rate, s.project->sampleRate)));
    if (!std::isfinite(frames) || frames > static_cast<long double>(atMost))
        return Error("render.budget",
                     atMost == kHeldFrames ? "render exceeds the in-memory frame budget"
                                           : "render exceeds the longest file it can write",
                     "/end_beat",
                     "render a shorter range, increase master playrate or use a lower sample rate");
    return {};
}

Result<OfflineResult> renderSnapshot(const model::Session& session, OfflineSettings settings,
                                     const std::vector<host::PluginInfo>& catalogue,
                                     const host::HostIdentity& identity,
                                     const LoadOverrides& overrides) {
    SUPPLE_TRY(checkRenderRange(session, settings, {}, settings.sink ? kFileFrames : kHeldFrames));
    InstancePool pool(
        [&catalogue](const model::PluginRef& ref) {
            return host::requirePlugin(catalogue, ref.id, "plugin.unknown");
        },
        identity);
    pool.setOverrides(overrides);
    pool.setRenderMode(settings.renderMode);
    return renderOffline(session, pool, settings);
}

RenderTarget renderTarget(const EngineApp& app) {
    const auto& versions = app.versions();
    return {app.projectGeneration(), versions.branch(), versions.pin(app.head().version)};
}
Status checkRenderTarget(const EngineApp& app, const RenderTarget& target) {
    if (app.projectGeneration() != target.generation || app.versions().branch() != target.branch)
        return Error("render.stale_target", "the render target project or branch changed", {},
                     "files remain on disk; import them into the intended project manually");
    if (target.began && !app.versions().sameIds(target.began->version))
        return Error("render.stale_target",
                     "a merge gave the objects of the branch other ids meanwhile", {},
                     "run it again; files remain on disk");
    return {};
}

}  // namespace supple::engine
