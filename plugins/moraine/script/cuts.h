// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void moveEdge(int id, double where, bool fineMove) {
    if (!source.loaded()) return;
    int point = roundToInt(clamp(where, 0.0, 1.0 * source.frames()));
    if (snap.on() && !fineMove && id != 4) {
        const int radius =
            min(roundToInt((zoom.b - zoom.a) * .0065), roundToInt(sampleRate() * .003));
        point = crossing(source, point, radius);
    }
    const double size = source.frames();
    if (id == 0) begin.edit(clamp(point, 0, outFrame() - 1) / size);
    if (id == 1) end.edit(clamp(point, inFrame() + 1, source.frames()) / size);
    if (id == 2 && outFrame() - inFrame() >= 2)
        loopIn.edit(clamp(point, inFrame(), max(inFrame(), roundToInt(edge(3)) - 2)) / size);
    if (id == 3 && outFrame() - inFrame() >= 2)
        loopOut.edit(clamp(point, min(outFrame(), roundToInt(edge(2)) + 2), outFrame()) / size);
    if (id == 4) scan.edit((point - inFrame()) * 1.0 / max(1, outFrame() - inFrame() - 1));
    if (id > 4 && id < 4 + parts.index()) {
        const int i = id - 4;
        const int a = boundary(i - 1), b = boundary(i + 1);
        if (b - a > 1)
            cuts[i - 1].edit((clamp(point, a + 1, b - 1) - inFrame()) * 1.0 /
                             max(1, outFrame() - inFrame()));
    }
}
void rememberCuts() {
    for (int i = 1; i < parts.index(); ++i) scratch[i] = cut(i);
}
void writeCuts(int n) {
    parts.edit(n);
    for (int i = 1; i <= 31; ++i) cuts[i - 1].edit(i < n ? scratch[i] : 0.0);
    selected = clamp(selected, 0, n - 1);
    target = -1;
}
void divide(int n) {
    map.edit(1);
    scratch.fill(0.0);
    writeCuts(clamp(n, 1, 32));
}
void removeCut(int i) {
    const int n = parts.index();
    if (i <= 0 || i >= n) return;
    rememberCuts();
    for (int j = i; j < n - 1; ++j) scratch[j] = scratch[j + 1];
    writeCuts(n - 1);
}
void insertCut(int point, bool exact) {
    const int n = parts.index();
    if (n >= 32 || point <= inFrame() || point >= outFrame()) return;
    rememberCuts();
    int i = 1;
    while (i < n && boundary(i) < point) ++i;
    if (point == boundary(i)) return;
    for (int j = n; j > i; --j) scratch[j] = scratch[j - 1];
    scratch[i] = (point - inFrame()) * 1.0 / (outFrame() - inFrame());
    writeCuts(n + 1);
    target = i + 4;
    moveEdge(target, point, exact);
    selected = i;
}
void findHits() {
    const int low = inFrame(), high = outFrame();
    const double threshold = max(.08, .72 - .82 * sensitivity);
    const int gap = roundToInt(sampleRate() * .009);
    Array<double, 32> level;
    int n = 1;
    for (int i = 0; i < source.onsets(); ++i) {
        const int value = source.onsetFrame(i);
        const double strength = source.onsetStrength(i);
        if (value <= low + gap || value >= high - gap || strength < threshold) continue;
        if (n == 32) {
            int weakest = 1;
            for (int j = 2; j < n; ++j)
                if (level[j] < level[weakest]) weakest = j;
            if (level[weakest] >= strength) continue;
            for (int j = weakest; j < n - 1; ++j) {
                level[j] = level[j + 1];
                scratch[j] = scratch[j + 1];
            }
            --n;
        }
        scratch[n] = (value - low) * 1.0 / (high - low);
        level[n] = strength;
        ++n;
    }
    if (n <= 1) {
        feedback = 2;
        return;
    }
    map.edit(1);
    writeCuts(n);
}
void join() {
    if (outFrame() - inFrame() < 8) {
        feedback = 3;
        return;
    }
    int a = roundToInt(edge(2)), b = roundToInt(edge(3));
    if (b - a < 8) {
        a = inFrame() + idiv(outFrame() - inFrame(), 3);
        b = outFrame();
    }
    b = joinLoop(source, a, b, outFrame(), sampleRate());
    loopIn.edit(a * 1.0 / source.frames());
    loopOut.edit(b * 1.0 / source.frames());
    once.edit(0);
    loop.edit(1);
    splice.edit(0.0);
    feedback = 4;
}
void autoKey() {
    tuner.find(source, inFrame(), outFrame(), sampleRate());
    if (tuner.strength == 0.0) {
        feedback = 1;
        return;
    }
    const int noteNumber = clamp(roundToInt(tuner.pitch), 0, 127);
    root.edit(noteNumber);
    fine.edit(100 * (noteNumber - tuner.pitch));
    feedback = 5;
}

int nearestFlag(double x, double y) const {
    if (!source.loaded()) return -1;
    int best = -1;
    double nearX = 8.0;
    for (int i = 0; i <= 3 + parts.index(); ++i) {
        if ((i == 2 || i == 3) && (!looping() || map.index() == 1)) continue;
        if (i == 4 && (!holding() || map.index() == 1)) continue;
        if (i > 4 && map.index() == 0) break;
        const double distance = abs(zoom.x(edge(i)) - x);
        if (i == 4 && distance < 10 && abs(y - 180) < 13) return i;
        if (i < 2 && y <= 105 && distance < 26) return i;
        if (i >= 2 && i <= 3 && y >= 254 && distance < 26) return i;
        if (distance < nearX || (distance == nearX && y > 180)) {
            nearX = distance;
            best = i;
        }
    }
    return best;
}
int pieceAt(int at) const {
    if (at < inFrame() || at >= outFrame()) return -1;
    for (int i = 1; i < parts.index(); ++i)
        if (at < boundary(i)) return i - 1;
    return parts.index() - 1;
}
