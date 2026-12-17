// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// One sample of the trapezoidal state-variable filter, as statements. The
// score renderer includes them with its own variables; the instrument
// generator renames each identifier for the node (see instrument.cpp) and
// writes the lines in this order. Inputs: input, frequency (Hz), q. State:
// m, s. Results: band, low. Every line is one emitted line.
const double g = tan(pi * clamp(frequency / rate, 1e-6, 0.495));
const double k = 1.0 / clamp(q, 0.1, 80.0);
const double band = (m + g * (input - s)) / (1.0 + g * (g + k));
const double low = s + g * band;
m = 2.0 * band - m;
s = 2.0 * low - s;
if (abs(m) < 1e-30) m = 0.0;
if (abs(s) < 1e-30) s = 0.0;
