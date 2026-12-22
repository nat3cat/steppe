// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "render/render_metadata.h"

#include <supple/product.h>

#include <algorithm>
#include <climits>
#include <cmath>

#include "supple/engine/app.h"
#include "supple/time/timeline.h"

namespace supple::engine {
namespace {
// Markers as points and regions as spans, in the file's frames.
std::vector<audio::CuePoint> cuesIn(const RenderTask& task, int sampleRate, double fileSeconds,
                                    double startSeconds) {
    const model::Session& s = task.session;
    std::vector<audio::CuePoint> cues;
    const double rate = static_cast<double>(sampleRate);
    const double playrate = task.playrate();
    const double endSeconds = startSeconds + fileSeconds * playrate;
    auto frameAt = [&](double seconds) {
        return static_cast<std::uint64_t>(
            std::llround(std::max(0.0, seconds - startSeconds) / playrate * rate));
    };
    auto seconds = [&](double pos, model::Timebase timebase) {
        return timebase == model::Timebase::Time ? pos : s.timeMap->secondsAt(pos);
    };
    for (const auto& marker : s.markers) {
        const double at = seconds(marker.value->pos, marker.value->timebase);
        if (at >= startSeconds && at < endSeconds)
            cues.push_back({frameAt(at), 0, marker.value->name});
    }
    for (const auto& region : s.regions) {
        const double from = seconds(region.value->start, region.value->timebase);
        const double to = seconds(region.value->end, region.value->timebase);
        if (to <= startSeconds || from >= endSeconds) continue;
        const auto first = frameAt(std::max(from, startSeconds));
        const auto last = frameAt(std::min(to, endSeconds));
        cues.push_back({first, last > first ? last - first : 1, region.value->name});
    }
    std::stable_sort(cues.begin(), cues.end(),
                     [](const auto& a, const auto& b) { return a.frame < b.frame; });
    return cues;
}

Result<audio::Bext> broadcastHeader(const RenderTask& task, const rs::Metadata& settings,
                                    const RenderEncoding& encoding, const audio::AudioData& data,
                                    double startSeconds) {
    audio::Bext bext;
    bext.description = task.tags.title;
    bext.originator = std::string(product::kName);
    bext.originatorReference = task.label.substr(0, 32);
    if (settings.date && settings.date->size() == 10) bext.date = *settings.date;
    bext.timeReference =
        static_cast<std::uint64_t>(std::llround(std::max(0.0, startSeconds) * encoding.sampleRate));
    auto measured = measureRender(data);
    if (!measured) return std::move(measured).error();
    bext.loudness = measured->integrated;
    bext.loudnessRange = measured->lra;
    bext.maxTruePeak = measured->truePeak;
    bext.maxMomentary = measured->maxMomentary;
    bext.maxShortTerm = measured->maxShortTerm;
    bext.codingHistory = "A=PCM,F=" + std::to_string(encoding.sampleRate) +
                         ",W=" + std::to_string(encoding.bitDepth) +
                         ",M=" + (data.channelCount() == 1 ? "mono" : "stereo") +
                         ",T=" + std::string(product::kName) + "\r\n";
    return bext;
}
}  // namespace

double round4(double value) { return std::round(value * 1e4) / 1e4; }

Result<audio::FileMetadata> renderFileMetadata(const RenderPlan& p, const RenderTask& task,
                                               const RenderEncoding& encoding,
                                               const audio::AudioData& data, double startSeconds) {
    audio::FileMetadata m;
    m.tags = task.tags;
    m.tags.software = std::string(product::kName);
    m.tags.picture = p.cover;
    m.tags.pictureMime = p.coverMime;
    if (!p.settings.metadata) return m;
    const auto& settings = *p.settings.metadata;
    const bool wav = encoding.format == rs::Format::Wav;
    if (settings.markers.value_or(false) && (wav || encoding.format == rs::Format::Aiff))
        m.cues = cuesIn(task, encoding.sampleRate, data.seconds(), startSeconds);
    if (settings.bwf.value_or(false) && wav) {
        auto bext = broadcastHeader(task, settings, encoding, data, startSeconds);
        if (!bext) return std::move(bext).error();
        m.bext = std::move(*bext);
    }
    return m;
}

constexpr int kMaxBarEntries = 1000;
void addTimeMap(json::Value& entry, const model::Session& s, double startSeconds,
                double fileSeconds, double offset, bool rated) {
    const auto& map = *s.timeMap;
    const double playrate = rated ? s.project->playrate.rate : 1.0;
    const double endSeconds = startSeconds + fileSeconds * playrate;
    auto fileTime = [&](double seconds) {
        return round4(offset + (seconds - startSeconds) / playrate);
    };
    json::Value bars = json::Value::array();
    const double firstBeat = map.beatAt(startSeconds);
    int bar = map.barBeat(firstBeat).bar;
    if (map.beatOfBar(bar) < firstBeat - 1e-9 && bar < INT_MAX) ++bar;
    time::MeterChange shown{0, 0, 0};
    bool truncated = false;
    for (int n = 0;; ++n) {
        const double seconds = map.secondsAt(map.beatOfBar(bar));
        if (!(seconds <= endSeconds + 1e-9)) break;
        if (n == kMaxBarEntries) {
            truncated = true;
            break;
        }
        auto line = json::Value::object({{"bar", bar}, {"time_s", fileTime(seconds)}});
        const auto meter = map.meterAt(bar);
        if (meter.numerator != shown.numerator || meter.denominator != shown.denominator) {
            line["meter"] =
                std::to_string(meter.numerator) + "/" + std::to_string(meter.denominator);
            shown = meter;
        }
        bars.push_back(std::move(line));
        if (bar == INT_MAX) break;
        ++bar;
    }
    std::vector<std::pair<double, json::Value>> found;
    for (const auto& marker : s.markers) {
        const auto& m = *marker.value;
        const bool time = m.timebase == model::Timebase::Time;
        const double seconds = time ? m.pos : map.secondsAt(m.pos);
        if (seconds < startSeconds - 1e-9 || seconds > endSeconds + 1e-9) continue;
        const auto place = map.barBeat(time ? map.beatAt(m.pos) : m.pos);
        auto line = json::Value::object({{"id", marker.id.str()},
                                         {"name", m.name},
                                         {"bar", place.bar},
                                         {"beat", round4(place.beat + place.fraction)},
                                         {"time_s", fileTime(seconds)}});
        found.emplace_back(seconds, std::move(line));
    }
    std::stable_sort(found.begin(), found.end(),
                     [](const auto& x, const auto& y) { return x.first < y.first; });
    json::Value markers = json::Value::array();
    for (auto& [at, line] : found) markers.push_back(std::move(line));
    entry["bars"] = std::move(bars);
    if (truncated) entry["bars_truncated"] = true;
    entry["markers"] = std::move(markers);
    if (rated && model::activePlayrateEnvelope(s)) entry["bars_approximate"] = true;
}

}  // namespace supple::engine
