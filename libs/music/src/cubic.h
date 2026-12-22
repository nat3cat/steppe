// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Reading samples between frames, one way for a score's signals and for its
// buffers, so data and playback agree bit for bit.
#pragma once
#include <supple/dsp/kernels.h>
#include <cstddef>

namespace supple::music::detail {

// Four-point Catmull-Rom at a frame position, with zeros outside
// [0, size). The position is checked before it is converted to an integer,
// so any finite or infinite one is safe.
template <typename Samples>
double cubic(const Samples& samples, double position) {
    if (!(position >= 0 && position < static_cast<double>(samples.size()))) return 0.;
    const auto i = static_cast<std::size_t>(position);
    const double t = position - static_cast<double>(i);
    const double a = i == 0 ? 0. : static_cast<double>(samples[i - 1]);
    const double b = static_cast<double>(samples[i]);
    const double c = i + 1 >= samples.size() ? 0. : static_cast<double>(samples[i + 1]);
    const double d = i + 2 >= samples.size() ? 0. : static_cast<double>(samples[i + 2]);
    return dsp::kernel::catmullRom(a, b, c, d, t);
}

}  // namespace supple::music::detail
