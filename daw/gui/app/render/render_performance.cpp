// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/render_performance.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <tuple>
#include <utility>

#include "arrange/typed_values.h"
#include "render/render_words.h"
#include "supple/json/get.h"
#include "transport/transport_bar.h"

namespace supple::gui {
namespace {

constexpr const char* kStart = "render.perf.start";
constexpr const char* kOrder = "End is not after Start.";

// Whether a capture wrapped its loop: it began before the loop's end and ran
// past it (the engine's rule for the result's range, render.md). One
// begun past the loop's end never wraps.
bool wrapsLoop(double start, double frames, bool loopOn, double loopEnd) {
    return loopOn && start < loopEnd && start + frames > loopEnd;
}

bool wrapsLoop(const engine::CaptureView& v) {
    const auto& c = v.capture;
    return wrapsLoop(static_cast<double>(c.startSample), static_cast<double>(c.frames),
                     c.loop.active(), static_cast<double>(c.loop.end));
}

// A capture's span in beats as a render plays it: one that wrapped its loop
// covers the song up to the loop's end, which it plays as wraps.
std::pair<double, double> span(const engine::CaptureView& v, const time::TimeMap& tm) {
    double last = v.endBeat;
    if (v.sampleRate > 0 && wrapsLoop(v)) {
        const time::TimeMap& heard = v.capture.heardIn ? *v.capture.heardIn->timeMap : tm;
        last = std::min(last, heard.beatAt(static_cast<double>(v.capture.loop.end) / v.sampleRate));
    }
    return {v.startBeat, last};
}

}  // namespace

void RenderPerformance::choose(Plays plays) {
    plays_ = plays;
    forgetAnswer();
    typed_.clear();
    problems_.clear();
}

void RenderPerformance::open() {
    start_.reset();
    end_.reset();
    offered_ = unavailable().empty();
    capture_ = captureNow();
    choose(captured() && !offered_ ? Plays::Arrangement : plays_);
    if (plays_ == Plays::Launcher) settle();
}

void RenderPerformance::forgetAnswer() {
    range_.reset();
    run_.reset();
    asHeard_.clear();
}

std::string RenderPerformance::unavailable() const {
    const auto capture = app_.captures().current();
    if (!capture || capture->capture.frames <= 0) return "No capture";
    const auto played = app_.versions().pin(capture->capture.version);
    const double project = (played ? *played : app_.head()).project->sampleRate;
    if (project > 0 && capture->sampleRate > 0 && std::abs(capture->sampleRate - project) > 0.5) {
        char line[200];
        std::snprintf(line, sizeof line,
                      "Captured at %g\u00a0Hz; the project runs at %g\u00a0Hz. Commit it in the "
                      "launcher, then render the arrangement.",
                      capture->sampleRate, project);
        return line;
    }
    return {};
}

bool RenderPerformance::follow() {
    const bool offered = unavailable().empty();
    auto capture = captureNow();
    if (offered == offered_ && capture == capture_) return false;
    offered_ = offered;
    capture_ = std::move(capture);
    if (captured() && !capture_) plays_ = Plays::Arrangement;
    forgetAnswer();
    return true;
}

std::optional<RenderPerformance::Capture> RenderPerformance::captureNow() const {
    const auto view = app_.captures().current();
    if (!view || view->capture.frames <= 0) return std::nullopt;
    Capture c;
    c.start = view->capture.startSample;
    c.version = view->capture.version;
    c.kept = view->kept;
    c.running = view->capture.on && !view->kept;
    c.launches = view->capture.launches.size();
    if (!c.running) {
        c.frames = view->capture.frames;
        c.facts = view->capture.facts;
    }
    return c;
}

std::optional<std::uint64_t> RenderPerformance::playedOn() const {
    return captured() && capture_ ? std::optional(capture_->version) : std::nullopt;
}

bool RenderPerformance::clipsHeld() const {
    return std::ranges::any_of(app_.launchState(), [](const engine::TrackLaunch& t) {
        return t.plays != engine::TrackLaunch::Plays::Arrangement;
    });
}

void RenderPerformance::type(const std::string& id, const std::string& text) {
    typed_[id] = text;
    problems_.erase(id);
    const auto beat = parseBars(text, *shown_.session().timeMap);
    if (!beat) {
        problems_[id] = (id == kStart ? "Start: " : "End: ") + beat.error().message;
        return;
    }
    (id == kStart ? start_ : end_) = *beat;
}

std::string RenderPerformance::shown(const std::string& id, std::string value) const {
    const auto it = typed_.find(id);
    return it == typed_.end() ? std::move(value) : it->second;
}

std::optional<std::string> RenderPerformance::problem() const {
    if (plays_ != Plays::Launcher) return std::nullopt;
    if (!problems_.empty()) return problems_.begin()->second;
    if (start_ && end_ && *end_ <= *start_) return kOrder;
    return std::nullopt;
}

void RenderPerformance::retime() {
    for (const auto& [id, text] : std::exchange(typed_, {}))
        if (problems_.contains(id)) type(id, text);
}

void RenderPerformance::settle() {
    typed_.clear();
    problems_.clear();
    if (!start_ || !end_ || *end_ <= *start_) defaultRange();
}

void RenderPerformance::defaultRange() {
    const time::TimeMap& tm = *shown_.session().timeMap;
    const auto transport = app_.transport().state();
    const int firstBar = tm.barBeat(transport ? std::max(0.0, transport->beat) : 0.0).bar;
    const double start = tm.beatOfBar(firstBar);
    // The longest clip playing, in beats: a MIDI clip's length is in beats, an
    // audio clip's in seconds of played time.
    double longest = 0;
    for (const auto& t : app_.launchState()) {
        using Playing = engine::TrackLaunch::Plays;
        if (t.plays != Playing::Clip && t.plays != Playing::Held) continue;
        const model::Clip* clip = app_.head().clips.find(t.clip);
        if (!clip || clip->length <= 0) continue;
        longest = std::max(longest, clip->kind == model::ClipKind::Midi
                                        ? clip->length
                                        : tm.beatAt(tm.secondsAt(start) + clip->length) - start);
    }
    int lastBar = firstBar + (longest > 0 ? 1 : 4);
    while (tm.beatOfBar(lastBar) < start + longest - 1e-9) ++lastBar;
    start_ = start;
    end_ = tm.beatOfBar(lastBar);
}

json::Value RenderPerformance::argument() const {
    if (captured()) return "captured";
    return json::Value::object({{"from", "launcher"},
                                {"start_beat", start_.value_or(0.0)},
                                {"end_beat", end_.value_or(start_.value_or(0.0) + 4.0)}});
}

void RenderPerformance::answered(const json::Value& reply) {
    if (const json::Value* range = reply.find("range"); range && range->isObject())
        range_ = std::pair{json::number(*range, "start_beat"), json::number(*range, "end_beat")};
    if (const json::Value* p = reply.find("performance"); p && p->isObject()) {
        const double rate = json::number(*p, "sample_rate"), frames = json::number(*p, "frames");
        const json::Value* loop = p->find("loop");
        const bool looping = loop && loop->isObject();
        if (rate > 0)
            run_ = Run{frames / rate, wrapsLoop(json::number(*p, "start"), frames, looping,
                                                looping ? json::number(*loop, "end") : 0)};
    }
    const auto said = heard(reply);
    asHeard_ = said ? said->line : std::string();
}

std::optional<RenderPerformance::Heard> RenderPerformance::heard(const json::Value& reply) const {
    if (!captured()) return std::nullopt;
    const json::Value* all = reply.find("as_heard");
    if (!all || !all->isBool()) return std::nullopt;
    if (all->asBool()) return Heard{true, "As heard"};
    const auto capture = app_.captures().current();
    std::string why;
    for (const json::Value& reason : json::items(reply, "not_heard_because")) {
        if (!reason.isString()) continue;
        const std::string words =
            notHeardWords(reason.asString(), capture ? capture->endedBy : engine::CaptureEnd::None);
        if (!words.empty()) why += (why.empty() ? "" : ", ") + words;
    }
    return Heard{false, why.empty() ? "Not as heard" : "Not as heard: " + why};
}

std::string RenderPerformance::rangeLine() const {
    const time::TimeMap& tm = *shown_.session().timeMap;
    const auto capture = app_.captures().current();
    // The dry run's once it has answered; the capture's own until then.
    double first = 0, last = 0;
    if (range_)
        std::tie(first, last) = *range_;
    else if (capture)
        std::tie(first, last) = span(*capture, tm);
    Run run{tm.secondsAt(last) - tm.secondsAt(first), false};
    if (run_)
        run = *run_;
    else if (!range_ && capture && capture->sampleRate > 0)
        run = {capture->seconds, wrapsLoop(*capture)};
    return "Bars " + barsText(first, tm) + " \u2013 " + barsText(last, tm) +
           (run.looped ? ", looped" : "") + " \u00b7 " + timeText(std::max(0.0, run.seconds)) +
           (growing() ? " so far" : "");
}

std::string RenderPerformance::version() const {
    const auto capture = app_.captures().current();
    return capture ? "As played (v" + std::to_string(capture->capture.version) + ")" : "As played";
}

std::string RenderPerformance::queueName() const {
    const time::TimeMap& tm = *shown_.session().timeMap;
    double first = start(), last = end_.value_or(first);
    std::string what = "launcher";
    if (captured()) {
        what = "last capture as played";
        if (const auto capture = app_.captures().current()) {
            std::tie(first, last) = span(*capture, tm);
            what += " (v" + std::to_string(capture->capture.version) + ")";
        }
    }
    return what + ", bars " + std::to_string(tm.barBeat(first).bar) + "\u2013" +
           std::to_string(tm.barBeat(std::max(first, last - 1e-6)).bar);
}

}  // namespace supple::gui
