// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// A gain worked out only when its decibels change. Included in a script's
// namespace.

// Gains often hold still for many frames. It reuses exact repeats only, so a
// glide still gets every gain it asks for.
struct GainCache {
    double at = 1e100, value = 1.0;
    double get(double db) {
        if (db != at) {
            at = db;
            value = dbToGain(db);
        }
        return value;
    }
};
