// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void choose(int at, bool extend, bool toggle) {
    if (at < 0 || at >= kZones) return;
    if (!extend) anchor = at;
    const int low = min(anchor, at), high = max(anchor, at);
    if (extend) {
        if (!toggle) linked.fill(false);
        for (int i = low; i <= high; ++i) linked[i] = true;
    } else if (toggle) {
        if (linked[at] && amount() > 1) {
            linked[at] = false;
            if (at == current)
                for (int j = 0; j < kZones; ++j)
                    if (linked[j]) {
                        current = j;
                        anchor = j;
                        break;
                    }
            return;
        }
        linked[current] = true;
    } else
        linked.fill(false);
    current = at;
    linked[at] = true;
}
void fitMap(bool opening) {
    int low = 127, high = 0, live = -1;
    for (int i = 0; i < kZones; ++i) {
        const Zone& z = zones[i];
        if (z.monitor.index() == 0) continue;
        if (live < 0) live = i;
        low = min(low, z.keyLow());
        high = max(high, z.keyHigh());
    }
    if (live < 0) {
        view.show(0, 128);
        return;
    }
    if (opening && zones[current].monitor.index() == 0) choose(live, false, false);
    if (opening && high - low > 59) {
        view.show(24.0, 60);
        return;
    }
    const double count = min(128.0, max(12.0, high - low + 5.0));
    view.show(floor((low + high + 1 - count) * .5), count);
}
bool arranged(int i, int count) const { return count == 1 || linked[i]; }
void arrange(int id) {
    const int count = amount(), n = count == 1 ? kZones : count;
    Array<int, kZones> members;
    int used = 0;
    for (int i = 0; i < kZones; ++i)
        if (arranged(i, count)) members[used++] = i;
    const Zone& ref = zones[current];
    const int key = ref.root.index(), low = ref.keyLow(), high = ref.keyHigh();
    const int soft = ref.softest(), loud = ref.hardest();
    const int base = min(128 - n, zones[members[0]].root.index());
    int cycle = 1;
    for (int j = 1; j <= 8; ++j) {
        bool free = true;
        for (int i = 0; i < kZones; ++i)
            if (!arranged(i, count) && zones[i].take.index() == j) free = false;
        if (free) {
            cycle = j;
            break;
        }
    }
    for (int j = 0; j < n; ++j) {
        const Zone& z = zones[members[j]];
        if (id == 45) {
            // The two halves of a gap must meet on consecutive MIDI keys.
            const int centre = z.root.index();
            int a = 0, b = 127;
            for (int k = 0; k < n; ++k) {
                const int root = zones[members[k]].root.index();
                const int mid = idiv(centre + root, 2);
                if (root < centre) a = max(a, mid + 1);
                if (root > centre) b = min(b, mid);
            }
            z.low.edit(a);
            z.high.edit(b);
            z.track.edit(1.0);
            z.feather.edit(0);
            continue;
        }
        z.root.edit(id == 44 ? base + j : key);
        z.low.edit(id == 44 ? base + j : low);
        z.high.edit(id == 44 ? base + j : high);
        z.feather.edit(0);
        z.take.edit(id == 47 ? cycle : 0);
        if (id == 46) {
            z.soft.edit(1 + idiv(127 * j, n));
            z.loud.edit(idiv(127 * (j + 1), n));
            z.blend.edit(min(6, idiv(24, n)));
        } else {
            z.soft.edit(id == 47 ? soft : 1);
            z.loud.edit(id == 47 ? loud : 127);
            z.blend.edit(0);
        }
    }
    fitMap(false);
}
void audition(int key, double velocity) {
    if (key == soundKey) return;
    if (soundKey >= 0) playNote(soundKey, 0.0, false);
    soundKey = key;
    if (key >= 0) playNote(key, clamp(velocity, 1.0 / 127.0, 1.0), true);
}
void strike(int i, double y) {
    const Zone& z = zones[i];
    const double u = clamp((y - padY(i) - 20) / 46.0, 0.0, 1.0);
    const double low = z.softest();
    const double vel = lerp(max(low, min(21., z.hardest() * 1.0)), z.hardest(), u);
    if (lastPad != i) audition(-1, 0.);
    audition(clamp(z.root.index(), z.keyLow(), z.keyHigh()), vel / 127.0);
    lastPad = i;
}
void rangeStart(const Pointer& p) {
    const double x = p.x(), y = p.y();
    if (p.ctrl()) {
        original = view.lo;
        target = 54;
        return;
    }
    const int i = zoneAt(x, y);
    if (i >= 0 && !p.alt()) choose(i, p.shift(), false);
    if (i < 0 && !p.alt()) return;
    const Zone& z = zones[current];
    target = 55;
    fromKey = view.key(x);
    fromVel = view.vel(y);
    oldLo = z.keyLow();
    oldHi = z.keyHigh();
    oldSoft = z.softest();
    oldLoud = z.hardest();
    oldRoot = z.root.index();
    Cell b;
    lane(current, b);
    if (p.alt())
        rangeMode = 5;
    else if (x - b.x < min(7.0, b.w * .27))
        rangeMode = 1;
    else if (b.x + b.w - x < min(7.0, b.w * .27))
        rangeMode = 2;
    else if (y - b.y < min(7.0, b.h * .28))
        rangeMode = 3;
    else if (b.y + b.h - y < min(7.0, b.h * .28))
        rangeMode = 4;
    else
        rangeMode = 0;
}
void rangeMove(const Pointer& p) {
    const Zone& z = zones[current];
    const int key = view.key(p.x()), v = view.vel(p.y());
    if (rangeMode == 1)
        z.low.edit(min(key, oldHi));
    else if (rangeMode == 2)
        z.high.edit(max(oldLo, key));
    else if (rangeMode == 3)
        z.loud.edit(max(oldSoft, v));
    else if (rangeMode == 4)
        z.soft.edit(min(oldLoud, v));
    else if (rangeMode == 5) {
        z.low.edit(min(fromKey, key));
        z.high.edit(max(fromKey, key));
        z.soft.edit(min(fromVel, v));
        z.loud.edit(max(fromVel, v));
        z.root.edit(clamp(oldRoot, min(fromKey, key), max(fromKey, key)));
    } else {
        const int dk = clamp(key - fromKey, -oldLo, 127 - oldHi);
        const int dv = clamp(v - fromVel, 1 - oldSoft, 127 - oldLoud);
        z.low.edit(oldLo + dk);
        z.high.edit(oldHi + dk);
        z.soft.edit(oldSoft + dv);
        z.loud.edit(oldLoud + dv);
        if (!p.shift()) z.root.edit(clamp(oldRoot + dk, 0, 127));
    }
}
