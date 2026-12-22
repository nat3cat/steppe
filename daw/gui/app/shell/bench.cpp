// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "shell/bench.h"

#include <SDL3/SDL_video.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "supple/gui/process.h"

namespace supple::gui {
namespace {

constexpr double kWarmUpMs = 60000;

double percentile(std::vector<double> v, double p) {
    if (v.empty()) return 0;
    std::ranges::sort(v);
    return v[static_cast<std::size_t>(p * static_cast<double>(v.size() - 1) + 0.5)];
}

}  // namespace

BenchRun::BenchRun(const Options& options, FrameLoop& loop, views::ArrangeView& arrange)
    : options_(options),
      loop_(loop),
      arrange_(arrange),
      warm_(options.frames == 0),
      warmBy_(wallMs() + kWarmUpMs) {
    loop_.everyPass = options.frames > 0;
    if (options.script) loop_.beforeFrame = [this] { moveView(); };
    if (options.bench || options.frames > 0) loop_.onFrame = [this](double ms) { drew(ms); };
}

void BenchRun::moveView() {
    if (!warm_) return;
    views::Viewport v = arrange_.viewport();
    const double k = moves_++;
    v.pixelsPerSecond = 40.0 * std::pow(2.0, 3.0 * std::sin(k / 40.0));
    v.startSeconds = 2.0 + 20.0 * (1 + std::sin(k / 70.0));
    v.scrollY = static_cast<float>((1 + std::sin(k / 25.0)) / 2) *
                std::max(0.0f, arrange_.trackLayout().contentHeight() - arrange_.lanesRect().h);
    arrange_.setViewport(v);
}

void BenchRun::drew(double ms) {
    if (coldStartMs_ < 0) coldStartMs_ = millisecondsSinceProcessStart();
    if (!warm_) {
        warm_ = arrange_.lanes().stats().pending == 0;
        if (!warm_ && wallMs() > warmBy_) {
            std::fprintf(stderr, "peaks did not become ready within 60 s\n");
            loop_.stop(1);
        }
        return;
    }
    frameCpuMs_.push_back(ms);
    if (++frames_ >= options_.frames && options_.frames > 0) loop_.stop();
}

std::string BenchRun::report(const peaks::PeakService& peaks, const Window& window,
                             double idleCpu) const {
    const auto& lanes = arrange_.lanes().stats();
    const auto& made = peaks.stats();
    const auto& tasks = loop_.tasks();
    const double most = frameCpuMs_.empty() ? 0.0 : std::ranges::max(frameCpuMs_);
    char text[1024];
    std::snprintf(
        text, sizeof text,
        "{\"schema\": \"supple.gui-bench/1.1\", \"driver\": \"%s\", \"cold_start_ms\": %.1f, "
        "\"frames\": %d, \"frame_cpu_ms\": {\"p50\": %.3f, \"p95\": %.3f, \"max\": %.3f}, "
        "\"ui_tasks_over_2ms\": %d, \"longest_ui_task_ms\": %.2f, \"idle_cpu_percent\": %.2f, "
        "\"tracks\": %d, \"last_frame\": {\"rows\": %zu, \"items\": %zu, \"columns\": %zu, "
        "\"notes\": %zu}, \"peaks\": {\"built\": %d, \"loaded\": %d}, \"gl\": \"%s\"}",
        SDL_GetCurrentVideoDriver(), coldStartMs_, frames_, percentile(frameCpuMs_, 0.5),
        percentile(frameCpuMs_, 0.95), most, tasks.late, tasks.longestMs, idleCpu,
        options_.generate, lanes.rows, lanes.items, lanes.columns, lanes.notes, made.built,
        made.loaded, window.renderer().c_str());
    return text;
}

}  // namespace supple::gui
