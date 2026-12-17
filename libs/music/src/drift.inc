// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// One sample of drift, as statements shared like state_variable.inc: a
// smoothstep from one random level to the next, `speed` times a second.
// State: from, to, u. Output: value. bipolar() draws the next level; the
// two sides draw from different generators (see music-code.md).
const double value = from + (to - from) * (u * u * (3.0 - 2.0 * u));
u += clamp(speed / rate, 0.0, 1.0);
if (u >= 1.0) { u -= 1.0; from = to; const double next = bipolar(); to = next; }
