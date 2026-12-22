// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Counted runs (--frames, --script) and what they measured (--bench,
// docs/benchmarks.md#gui).
#pragma once

#include <string>
#include <vector>

#include "shell/frame_loop.h"
#include "shell/options.h"
#include "supple/peaks/peaks.h"
#include "supple/views/arrange.h"

namespace supple::gui {

class BenchRun {
  public:
    // Drives `loop` when `options` count frames, and measures its frames.
    BenchRun(const Options& options, FrameLoop& loop, views::ArrangeView& arrange);
    // The report, one line of JSON (supple.gui-bench/1.1). `idleCpu`: percent;
    // -1 when it was not measured.
    std::string report(const peaks::PeakService& peaks, const Window& window, double idleCpu) const;

  private:
    void moveView();
    void drew(double ms);
    const Options& options_;
    FrameLoop& loop_;
    views::ArrangeView& arrange_;
    // Counting starts once every visible waveform is ready.
    bool warm_;
    double warmBy_;
    int moves_ = 0, frames_ = 0;
    double coldStartMs_ = -1;
    std::vector<double> frameCpuMs_;
};

}  // namespace supple::gui
