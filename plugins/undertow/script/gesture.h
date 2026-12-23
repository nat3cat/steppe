// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Entry entry;
Passage passage;
bool hover = false, frozen = false, travel = false, pending = false;
int span = 2, drag = 0, graph = 0, depth = 12;
double cutY(double db) const { return kCurveY + 63.0 * min(db, depth * 1.0) / depth; }
void cycleDepth(bool backwards) {
    if (backwards)
        depth = depth == 3 ? 36 : depth == 36 ? 12 : depth == 12 ? 6 : 3;
    else
        depth = depth == 36 ? 3 : depth == 12 ? 36 : depth == 6 ? 12 : 6;
}
double mouseX = 0.0, mouseY = 0.0;
double originX = 0.0, originY = 0.0, aim = 0.0;

void editor(Editor& e) {
    e.size(1016, 646);
    e.keyInput();
}
bool over(double x, double y, double w, double h) const {
    return hover && mouseX >= x && mouseX < x + w && mouseY >= y && mouseY < y + h;
}
double rateForDrawing() const { return sampleHz.get() > 0.0 ? sampleHz.get() : 48000.0; }
bool available(int f) const { return f != kLink || mode.index() < 2; }
const Param& knob(int f) const {
    if (f == kThreshold) return threshold;
    if (f == kRatio) return slope;
    if (f == kKnee) return knee;
    if (f == kRange) return range;
    if (f == kAttack) return attack;
    if (f == kHold) return hold;
    if (f == kRelease) return release;
    if (f == kMemory) return memory;
    if (f == kMix) return mix;
    if (f == kOutput) return output;
    if (f == kHP) return lowCut;
    if (f == kLP) return highCut;
    if (f == kTone) return tilt;
    if (f == kRms) return average;
    return link;
}

int printAt(double x, double y) const {
    for (int f = 1; f <= kLink; ++f) {
        const double width = f >= kHP && f <= kLP ? 55.0 : 44.0;
        if (abs(x - printX(f)) <= width && abs(y - printY(f)) <= 14.0 && available(f)) return f;
    }
    return 0;
}
int dialAt(double x, double y) const {
    for (int f = 1; f <= kLink; ++f) {
        if ((f >= kHP && f <= kLP) || !available(f)) continue;
        if (abs(x - arcX(f)) < 44.0 && y >= arcY(f) - 60.0 && y <= arcY(f) + 38.0) return f;
    }
    return printAt(x, y);
}
int cornerAt(double x) const {
    if (abs(filterX(lowCut) - x) < 14.0 && abs(filterX(lowCut) - x) <= abs(filterX(highCut) - x))
        return kHP;
    if (abs(filterX(highCut) - x) < 14.0) return kLP;
    if (abs(filterX(1500) - x) < 20.0) return kTone;
    return x < filterX(1500) ? kHP : kLP;
}

void finish() {
    if (entry.field && entry.length > 0 && available(entry.field))
        knob(entry.field).edit(entry.value() * (isPercent(entry.field) ? .01 : 1.0));
    entry.start(0);
}
void snapshot() { passage.read(incoming, detector, reductionDb, head.get(), length.get()); }
void pauseGraph() {
    if (!frozen) snapshot();
    frozen = !frozen;
}
void cycle(int direction) { span = direction > 0 ? min(4, span * 2) : max(1, idiv(span, 2)); }
void type(const Pointer& p) {
    if (p.key("Escape")) {
        if (entry.field)
            entry.start(0);
        else
            monitor.reset();
        return;
    }
    if (p.key("Tab")) {
        const int dir = p.shift() ? -1 : 1;
        int f = entry.field ? entry.field : p.shift() ? 1 : kLink;
        finish();
        for (int i = 0; i < kLink; ++i) {
            f = wrap(f - 1 + dir, kLink) + 1;
            if (available(f)) break;
        }
        entry.start(f);
        return;
    }
    if (entry.field) {
        const int f = entry.field;
        if (p.key("Enter"))
            finish();
        else if (p.key("Up") || p.key("Down")) {
            finish();
            const auto& param = knob(f);
            param.editNormalized(param.normalized() +
                                 (p.key("Up") ? 1.0 : -1.0) * (p.shift() ? .001 : .01));
            entry.start(f);
        } else
            entry.type(p, f == kTone || f == kOutput || f == kThreshold, f == kHP || f == kLP);
    } else if (p.key("p"))
        pauseGraph();
    else if (p.key("b"))
        monitor.edit(monitor.index() == 3 ? 0 : 3);
    else if (p.key("k"))
        monitor.edit(monitor.index() == 1 ? 0 : 1);
    else if (p.key("d"))
        monitor.edit(monitor.index() == 2 ? 0 : 2);
    else if (p.key("m"))
        match.edit(match.on() ? 0 : 1);
    else if (p.key("t") || p.digit() >= 0 || p.key("-")) {
        entry.start(kThreshold);
        entry.type(p, true, false);
    }
}
void wheel(const Pointer& p) {
    if (entry.field) return;
    if (p.over(487, 60, 66, 28)) {
        cycleDepth(p.wheel() > 0.0);
        return;
    }
    int f = dialAt(p.x(), p.y());
    if (p.over(kCurveX - 10, kCurveY - 6, kSize + 21, kSize + 13)) f = p.ctrl() ? kRange : kKnee;
    if (p.over(kKeyX - 7, kKeyY - 2, kKeyW + 14, kKeyH + 7)) f = cornerAt(p.x());
    if (p.over(kTimeX, 90, kTimeW, 211)) {
        if (!p.ctrl()) {
            cycle(p.wheel() > 0.0 ? -1 : 1);
            return;
        }
        f = kThreshold;
    }
    if (!f) return;
    const double steps = p.wheel() * (p.shift() ? .1 : 1.0);
    const auto& param = knob(f);
    if (isPercent(f))
        param.edit(param + steps * .01);
    else if (f == kHP || f == kLP)
        param.edit(param * exp2(steps / 12.0));
    else if (f == kAttack || f == kHold || f == kRelease || f == kRatio)
        param.editNormalized(param.normalized() + steps * .015);
    else
        param.edit(param + .5 * steps);
}
void moveDrag(const Pointer& p) {
    const double scale = p.shift() ? .1 : 1.0;
    if (graph == 1) {
        const double dx = p.x() - originX, up = originY - p.y();
        threshold.edit(aim + (abs(dx) > abs(up) ? dx : up) * scale / 3.0);
    } else if (graph == 2) {
        const double start = (6.0 - threshold) / aim;
        const double newRise = start - (p.y() - originY) * scale / 3.0;
        if (threshold < 6.0) slope.edit((6.0 - threshold) / max(.001, newRise));
    } else if (graph == 3) {
        threshold.edit(aim - (p.y() - originY) * scale * 66.0 / kTimeH);
    } else if (graph == 4) {
        range.edit(aim + (p.y() - originY) * scale * depth / 63.0);
    } else if (graph == 5) {
        if (drag == kTone)
            tilt.edit(aim - (p.y() - originY) * scale * .4);
        else
            knob(drag).edit(
                xToHz(filterX(aim) + (p.x() - originX) * scale, 20., 22000., kKeyX, kKeyW));
    } else if (drag) {
        const auto& param = knob(drag);
        param.editNormalized(param.normalized() + scale * (p.dx() - p.dy()) * .005);
    }
}

void press(const Pointer& p) {
    finish();
    originX = p.x();
    originY = p.y();
    travel = false;
    pending = false;
    drag = 0;
    graph = 0;
    if (p.over(253, 11, 361, 33))
        mode.edit(floor((p.x() - 253.0) / 90.25));
    else if (p.over(644, 11, 352, 33))
        monitor.edit(floor((p.x() - 644.0) / 88.0));
    else if (p.over(487, 60, 66, 28))
        cycleDepth(p.shift());
    else if (p.over(706, 60, 77, 28))
        span = span == 4 ? 1 : span * 2;
    else if (p.over(788, 60, 70, 28))
        pauseGraph();
    else if (p.over(119, 482, 252, 30))
        key.edit(p.x() < 245 ? 0 : 1);
    else if (p.over(611, 513, 383, 34))
        lookahead.edit(floor((p.x() - 611.0) / 76.6));
    else if (p.over(611, 557, 179, 42))
        match.edit(match.on() ? 0 : 1);
    else {
        if (p.over(kCurveX - 10, kCurveY - 7, kSize + 21, kSize + 15)) {
            if (p.x() > slopeX(threshold) + 12.0 || p.alt()) {
                graph = 2;
                drag = kRatio;
            } else {
                graph = 1;
                drag = kThreshold;
            }
        } else if (p.over(kTimeX, kTimeY - 5, kTimeW, kTimeH + 10)) {
            graph = 3;
            drag = kThreshold;
        } else if (p.over(kTimeX, kCurveY - 5, kTimeW, 72)) {
            graph = 4;
            drag = kRange;
        } else if (p.over(kKeyX - 7, kKeyY - 2, kKeyW + 14, kKeyH + 7)) {
            graph = 5;
            drag = cornerAt(p.x());
        } else {
            drag = dialAt(p.x(), p.y());
            pending = printAt(p.x(), p.y()) > 0;
        }
        if (!drag) return;
        if (p.doubleClick() || p.ctrl()) {
            knob(drag).reset();
            drag = 0;
            graph = 0;
            pending = false;
        } else {
            aim = knob(drag);
            if (graph == 3 && abs(p.y() - levelY(aim)) > 7.0) {
                threshold.edit(6.0 - 66.0 * (p.y() - kTimeY) / kTimeH);
                aim = threshold;
            } else if (graph == 4 && (aim > depth || abs(p.y() - cutY(aim)) > 6.0)) {
                range.edit((p.y() - kCurveY) * depth / 63.0);
                aim = range;
            }
        }
    }
}
void pointer(const Pointer& p) {
    const auto action = p.action();
    if (action == PointerAction::Blur) {
        entry.start(0);
        hover = false;
        return;
    }
    if (action == PointerAction::Key) {
        type(p);
        return;
    }
    hover = action != PointerAction::Leave;
    mouseX = p.x();
    mouseY = p.y();
    if (action == PointerAction::Wheel) wheel(p);
    if (action == PointerAction::Press) press(p);
    if (action == PointerAction::Drag && drag) {
        if (hypot(p.x() - originX, p.y() - originY) > 2.0) travel = true;
        if (travel || !pending) moveDrag(p);
    }
    if (action == PointerAction::Release) {
        if (pending && !travel && drag) entry.start(drag);
        pending = false;
        drag = 0;
        graph = 0;
    }
}
