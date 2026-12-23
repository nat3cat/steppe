// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Members of Cirrus. The selection and viewport are local to the editor.

int focus = -1, dragBand = -1, field = 0, zoom = 1, anchor = 0;
Array<bool, kBands> selected;
bool reach = false, thresholdBar = false;
bool hovering = false, pin = false, help = false, menu = false;
bool dragged = false, clickEdit = false, box = false, fresh = false, toggling = false;
double mouseX = 0.0, mouseY = 0.0, startX = 0.0, startY = 0.0;
double bottomHz = 10.0, topHz = 24000.0, tilt = 3.0;
Entry entry;
Spectrum spectrum;

void editor(Editor& e) {
    e.size(kWidth, kHeight);
    e.keyInput();
}
double sr() const { return rate.get() > 0.0 ? rate.get() : 48000.0; }
double ceiling() const { return min(24000.0, 0.45 * sr()); }
double hiHz() const { return min(topHz, min(24000.0, sr() * 0.5)); }
double loHz() const { return min(bottomHz, hiHz() / 1.05); }
double span() const { return zoom == 0 ? 6.0 : zoom == 1 ? 12.0 : zoom == 2 ? 18.0 : 24.0; }
double xAt(double frequency) const {
    return kX + kW * log2(frequency / loHz()) / log2(hiHz() / loHz());
}
double yAt(double gain) const { return kY + kH * (0.5 - gain / (2.0 * span())); }
double freqAt(double x) const { return xToHz(x, loHz(), hiHz(), kX, kW); }
double gainAt(double y) const { return yToDb(y, -span(), span(), kY, kH); }
double pointX(int i) const { return xAt(min(ceiling(), bands[i].freq.value())); }
double pointY(int i) const {
    const auto& b = bands[i];
    return clamp(yAt(hasGain(b.shape.index()) ? b.gain.value() : 0.0), kY + 5, kY + kH - 5);
}

int current() const {
    if (focus >= 0 && bands[focus].enabled.on()) return focus;
    for (int i = 0; i < kBands; ++i)
        if (bands[i].enabled.on()) return i;
    return -1;
}
bool chosen(int i) const { return bands[i].enabled.on() && (selected[i] || i == current()); }
void selectOne(int i) {
    selected.fill(false);
    focus = i;
    if (i >= 0) selected[i] = true;
}
int nearest(double x, double y) const {
    int best = -1;
    double distance = 16.0;
    for (int i = 0; i < kBands; ++i) {
        if (!bands[i].enabled.on()) continue;
        const double d = hypot(x - pointX(i), y - pointY(i));
        if (d < distance || (d == distance && i == focus)) {
            distance = d;
            best = i;
        }
    }
    return best;
}
double endY(int i) const { return clamp(yAt(bands[i].gain + bands[i].range), kY, kY + kH); }
int rangeAt(double x, double y) const {
    for (int i = 0; i < kBands; ++i)
        if (bands[i].enabled.on() && hasGain(bands[i].shape.index()) && bands[i].dynamic.on() &&
            abs(x - pointX(i)) < 12.0 && abs(y - endY(i)) < 9.0)
            return i;
    return -1;
}
int freeSlot() const {
    for (int i = 0; i < kBands; ++i)
        if (!bands[i].enabled.on()) return i;
    return -1;
}
void resetBand(int i) {
    const auto& b = bands[i];
    b.bypass.reset();
    b.freq.reset();
    b.gain.reset();
    b.shape.reset();
    b.q.reset();
    b.channel.reset();
    b.slope.reset();
    b.dynamic.reset();
    b.range.reset();
    b.threshold.reset();
    b.attack.reset();
    b.release.reset();
    b.key.reset();
}
void create(int i, double hz, double db, int type) {
    if (i < 0) return;
    const auto& b = bands[i];
    resetBand(i);
    b.enabled.edit(1.0);
    b.freq.edit(min(hz, ceiling()));
    b.gain.edit(hasGain(type) ? db : 0.0);
    b.shape.edit(type);
    selectOne(i);
}
void duplicate() {
    const int i = current(), j = freeSlot();
    if (i < 0 || j < 0) return;
    const auto& a = bands[i];
    const auto& b = bands[j];
    const double ratio = a.freq * 1.19 < ceiling() ? 1.19 : 1.0 / 1.19;
    create(j, a.freq * ratio, a.gain, a.shape.index());
    b.q.edit(a.q);
    b.channel.edit(a.channel.index());
    b.slope.edit(a.slope.index());
    b.dynamic.edit(a.dynamic);
    b.range.edit(a.range);
    b.threshold.edit(a.threshold);
    b.attack.edit(a.attack);
    b.release.edit(a.release);
    b.key.edit(a.key.index());
}
void removeSelection() {
    // Take the selection before changing it. Removing the focused node
    // otherwise changes the fallback focus during the same loop.
    const int currentBand = current();
    for (int i = 0; i < kBands; ++i) {
        if ((selected[i] || currentBand == i) && bands[i].enabled.on()) {
            if (solo.index() == i + 1) solo.reset();
            bands[i].enabled.edit(0.0);
        }
    }
    selectOne(-1);
}
void nextBand(int direction) {
    const int here = current();
    if (here < 0) return;
    int best = here;
    double distance = 1e10;
    for (int i = 0; i < kBands; ++i) {
        if (i == here || !bands[i].enabled.on()) continue;
        double d = direction * (bands[i].freq - bands[here].freq);
        if (d < 0.0 || (d == 0.0 && direction * (i - here) < 0)) d += 48000.0;
        if (d < distance || (d == distance && direction * (i - best) < 0)) {
            best = i;
            distance = d;
        }
    }
    if (solo.index() == here + 1) solo.edit(best + 1);
    selectOne(best);
    if (pointX(best) < kX || pointX(best) > kX + kW) fullView();
}
void changeShape(int shape) {
    for (int i = 0; i < kBands; ++i)
        if (chosen(i)) bands[i].shape.edit(shape);
}
void bypassNodes() {
    const int i = current();
    if (i < 0) return;
    const double target = bands[i].bypass.on() ? 0.0 : 1.0;
    for (int j = 0; j < kBands; ++j)
        if (chosen(j)) bands[j].bypass.edit(target);
}
void auditionNode(int i) {
    if (i < 0) return;
    if (monitor.index() == 1) monitor.reset();
    solo.edit(solo.index() == i + 1 ? 0 : i + 1);
}
void dynamics() {
    const int i = current();
    if (i < 0) return;
    const double target = bands[i].dynamic.on() ? 0.0 : 1.0;
    for (int j = 0; j < kBands; ++j)
        if (chosen(j) && hasGain(bands[j].shape.index())) bands[j].dynamic.edit(target);
}

const Param& control(int i, int f) const {
    if (f == kAmount) return amount;
    if (f == kOutput) return output;
    if (f == kFrequency) return bands[i].freq;
    if (f == kGain) return bands[i].gain;
    if (f == kWidthQ) return bands[i].q;
    if (f == kRange) return bands[i].range;
    if (f == kThreshold) return bands[i].threshold;
    if (f == kAttack) return bands[i].attack;
    return bands[i].release;
}
bool available(int i, int f) const {
    if (f >= kAmount) return true;
    if (i < 0) return false;
    const auto& b = bands[i];
    if (f == kFrequency) return true;
    if (f == kWidthQ) return !isEdge(b.shape.index()) || b.slope.index() > 0;
    return hasGain(b.shape.index()) && (f == kGain || b.dynamic.on());
}
int hitField(const Pointer& p) const {
    for (int f = 1; f <= kOutput; ++f)
        if (p.over(fieldX(f), fieldY(f), fieldW(f), fieldH(f)) && available(current(), f)) return f;
    return 0;
}
double bounded(int i, int f) const {
    const double value = control(i, f).value();
    if (f == kFrequency) return min(ceiling(), value);
    if (f == kWidthQ) return min(qLimit(bands[i].shape.index()), value);
    return value;
}
void shiftField(int i, int f, double delta) {
    const auto& param = control(i, f);
    if (f == kFrequency || f == kWidthQ) {
        const double maximum = f == kFrequency ? ceiling() : qLimit(bands[i].shape.index());
        const double minimum = f == kFrequency ? 10.0 : 0.12;
        param.edit(min(maximum, bounded(i, f) * pow(maximum / minimum, delta)));
    } else
        param.editNormalized(param.normalized() + delta);
}
void adjust(int f, double delta) {
    if (f >= kAmount) {
        const auto& param = control(0, f);
        param.edit(param.value() + delta * (f == kAmount ? 0.01 : 1.0));
        return;
    }
    for (int i = 0; i < kBands; ++i) {
        if (!chosen(i) || !available(i, f)) continue;
        const auto& p = control(i, f);
        if (f == kFrequency)
            p.edit(min(ceiling(), bounded(i, f) * exp2(delta)));
        else if (f == kWidthQ)
            p.edit(min(qLimit(bands[i].shape.index()), bounded(i, f) * exp2(delta)));
        else if (f == kAttack || f == kRelease)
            p.edit(p * exp2(delta));
        else
            p.edit(p + delta);
    }
}
void finishEntry() {
    const int f = entry.field;
    const int i = current();
    if (f && entry.length && available(i, f)) {
        double value = entry.value();
        if (f == kAmount) value *= 0.01;
        if (f == kFrequency) value = min(ceiling(), value);
        if (f == kWidthQ) value = min(qLimit(bands[i].shape.index()), value);
        control(max(0, i), f).edit(value);
    }
    entry.start(0);
}
void fullView() {
    topHz = 24000.0;
    bottomHz = 10.0;
}
void zoomAround(double x, double steps) {
    const double pos = clamp((x - kX) / kW, 0.0, 1.0);
    const double limit = log2(min(24000.0, sr() * 0.5) / 10.0);
    const double old = log2(hiHz() / loHz());
    const double width = clamp(old * exp2(-steps * 0.22), 0.75, limit);
    double lo = log2(loHz() / 10.0) + pos * (old - width);
    lo = clamp(lo, 0.0, limit - width);
    bottomHz = 10.0 * exp2(lo);
    topHz = 10.0 * exp2(lo + width);
}
double peakAtPointer() const {
    if (!hovering || source.index() == 3 || mouseX < kX || mouseX > kX + kW || mouseY < kY ||
        mouseY > kY + kH)
        return 0.0;
    const double found = spectrum.peak(freqAt(mouseX));
    return found >= loHz() && found <= min(hiHz(), ceiling()) ? found : 0.0;
}

void keyboard(const Pointer& p) {
    if (p.key("Escape")) {
        if (entry.field)
            entry.start(0);
        else if (menu || help) {
            menu = false;
            help = false;
        } else {
            solo.reset();
            monitor.reset();
            selectOne(current());
        }
        return;
    }
    if (entry.field) {
        if (p.key("Tab")) {
            int f = entry.field;
            finishEntry();
            for (int i = 0; i < kOutput; ++i) {
                f = wrap(f - 1 + (p.shift() ? -1 : 1), kOutput) + 1;
                if (available(current(), f)) break;
            }
            entry.start(f);
        } else if (p.key("Enter"))
            finishEntry();
        else
            entry.type(p,
                       entry.field == kGain || entry.field == kOutput || entry.field == kRange ||
                           entry.field == kThreshold,
                       entry.field == kFrequency);
        return;
    }
    if (p.key("h") || p.key("/")) help = !help;
    if (help) return;
    menu = false;
    if (p.key("Home")) fullView();
    if (p.key("p")) pin = !pin;
    if (p.key("a") && !p.ctrl()) {
        const double f = peakAtPointer();
        if (f > 0.0) {
            const int slot = freeSlot();
            if (p.shift() && current() >= 0)
                bands[current()].freq.edit(f);
            else if (slot >= 0) {
                create(slot, f, 0.0, kBell);
                bands[slot].q.edit(4.0);
            }
        }
        return;
    }
    if (p.key("n") || (current() < 0 && p.key("Enter")))
        create(freeSlot(), hovering && mouseX >= kX && mouseX <= kX + kW ? freqAt(mouseX) : 1000.0,
               0.0, kBell);
    const int i = current();
    if (i < 0) return;
    if (p.key("Delete") || p.key("Backspace"))
        removeSelection();
    else if (p.ctrl() && p.key("a")) {
        for (int j = 0; j < kBands; ++j) selected[j] = bands[j].enabled.on();
    } else if (p.ctrl() && p.key("d"))
        duplicate();
    else if (p.key("b"))
        bypassNodes();
    else if (p.key("s"))
        auditionNode(i);
    else if (p.key("d"))
        dynamics();
    else if (p.key("Tab"))
        nextBand(p.shift() ? -1 : 1);
    else if (p.key("f") || p.key("Enter"))
        entry.start(kFrequency);
    else if (p.key("g") && available(i, kGain))
        entry.start(kGain);
    else if (p.key("q") && available(i, kWidthQ))
        entry.start(kWidthQ);
    else if (p.key("Left") || p.key("Right"))
        adjust(kFrequency, (p.key("Right") ? 1.0 : -1.0) / (p.shift() ? 1200.0 : 12.0));
    else if (p.key("Up") || p.key("Down")) {
        const double dir = p.key("Up") ? 1.0 : -1.0;
        if (p.alt() || !hasGain(bands[i].shape.index()))
            adjust(kWidthQ, dir * (p.shift() ? 0.02 : 0.125));
        else
            adjust(kGain, dir * (p.shift() ? 0.1 : 0.5));
    } else if (p.digit() >= 0) {
        entry.start(kFrequency);
        entry.type(p, false, true);
    }
}
