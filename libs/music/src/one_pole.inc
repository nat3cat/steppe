// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// One sample of the one-pole low-pass, as statements shared like
// state_variable.inc. Inputs: input, frequency (Hz). State and low-pass
// output: m.
m += (1.0 - exp(-twoPi * clamp(frequency / rate, 0.0, 0.5))) * (input - m);
if (abs(m) < 1e-30) m = 0.0;
