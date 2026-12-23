// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void tune() {
    const AudioFile& sound = fileAt(current);
    const Zone& z = zones[current];
    const int n = sound.frames();
    tuner.find(sound, z.first(n), z.past(n), sampleRate());
    if (tuner.strength == 0.0) {
        feedback = 1;
        return;
    }
    const int key = clamp(roundToInt(tuner.pitch), 0, 127);
    z.root.edit(key);
    z.pitch.edit(key - tuner.pitch);
    feedback = 2;
}
void match() {
    const AudioFile& sound = fileAt(current);
    const Zone& z = zones[current];
    const double n = sound.frames();
    const int frames = sound.frames();
    if (z.past(frames) - z.first(frames) < 8) {
        feedback = 4;
        return;
    }
    int a = z.a(frames), b = z.b(frames);
    if (b - a < 8) {
        a = z.first(frames);
        b = z.past(frames);
    }
    b = joinLoop(sound, a, b, z.past(frames), sampleRate());
    z.loopIn.edit(a / n);
    z.loopOut.edit(b / n);
    z.mode.edit(2);
    z.splice.edit(0);
    feedback = 3;
}
int nearEdge(int point, bool exact) const {
    const AudioFile& sound = fileAt(current);
    if (exact || !snap.on()) return point;
    return crossing(sound, point,
                    min(roundToInt(sampleRate() * .003), roundToInt(sound.frames() * .005)));
}
void slide(int id, double pos, bool exact) {
    const Zone& z = zones[current];
    const int n = fileAt(current).frames();
    if (n < 1) return;
    const double total = n;
    const int pt = nearEdge(roundToInt(clamp(pos, 0.0, total)), exact);
    if (id == 20) z.begin.edit(clamp(pt, 0, z.past(n) - 1) / total);
    if (id == 21) z.end.edit(clamp(pt, z.first(n) + 1, n) / total);
    if (z.past(n) - z.first(n) < 2) return;
    if (id == 22) z.loopIn.edit(clamp(pt, z.first(n), z.b(n) - 2) / total);
    if (id == 23) z.loopOut.edit(clamp(pt, z.a(n) + 2, z.past(n)) / total);
}
void mark(const Pointer& p) {
    const Zone& z = zones[current];
    const double n = fileAt(current).frames();
    const double dx = p.x() - startX;
    if (target == 51) {
        slide(edge, original + dx * n / sampleW * (p.shift() ? .1 : 1.0), p.shift());
        return;
    }
    if (abs(dx) < 1.5 || n < 2.0) return;
    const int lo = target == 52 ? z.first(roundToInt(n)) : 0;
    const int hi = target == 52 ? z.past(roundToInt(n)) : roundToInt(n);
    if (hi - lo < 2) return;
    const int a = nearEdge(
        roundToInt(n * clamp((min(startX, p.x()) - sampleX) / sampleW, 0.0, 1.0)), p.shift());
    const int b = nearEdge(
        roundToInt(n * clamp((max(startX, p.x()) - sampleX) / sampleW, 0.0, 1.0)), p.shift());
    const int from = clamp(a, lo, hi - 2), to = clamp(b, from + 2, hi);
    if (target == 52) {
        z.loopIn.edit(from / n);
        z.loopOut.edit(to / n);
        z.mode.edit(2);
    } else {
        z.begin.edit(from / n);
        z.end.edit(to / n);
    }
    edge = (target == 52 ? 22 : 20) + (dx >= 0 ? 1 : 0);
}
