// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

int inFrame() const {
    return clamp(roundToInt(begin * source.frames()), 0, max(0, source.frames() - 1));
}
int outFrame() const {
    return min(source.frames(), max(inFrame() + 1, roundToInt(end * source.frames())));
}
double cut(int i) const {
    if (i <= 0) return 0.0;
    if (i >= parts.index()) return 1.0;
    const double mark = cuts[i - 1];
    return mark > 0.0 ? mark : (i * 1.0) / parts.index();
}
int boundary(int i) const {
    const int a = inFrame(), length = outFrame() - a;
    double u = cut(i);
    // Automation can move otherwise ordered neighbours through one
    // another. Collapse the crossed slices instead of playing them back.
    for (int k = 1; k < i; ++k) u = max(u, cut(k));
    return a + roundToInt(u * length);
}
