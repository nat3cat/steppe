// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Survey readout;
Entry entry;
ReadHead firstHead, secondHead;
Array<float, kLens> captureA, captureB, captureK;
int last = -1, zoom = 2, drag = 0;
bool held = false, againstKey = false, ms = false, request = true, touched = false,
     keyPresent = false;
bool inside = false, typed = false;
double dragTime = 0.0, mx = 0.0, my = 0.0, downX = 0.0, downY = 0.0, seenSkew = 0.0, seenA = 0.0,
       seenB = 0.0;

void editor(Editor& e) {
    e.size(960, 584);
    e.keyInput();
}
double rate() const { return rateHz.get() > 0.0 ? rateHz.get() : sampleRate(); }
double samplesToTime(double s) const { return ms ? 1000.0 * s / rate() : s; }
double timeToSamples(double t) const { return ms ? .001 * rate() * t : t; }
int span() const { return roundToInt(4096.0 * exp2(-zoom)); }
int focusField() const { return againstKey ? 4 : 3; }
double correction() const { return againstKey ? offset.value() : skew.value(); }
const Param& control(int f) const {
    if (f == 1) return trimA;
    if (f == 2) return trimB;
    if (f == 3) return skew;
    if (f == 4) return offset;
    if (f == 5) return balance;
    if (f == 6) return width;
    if (f == 7) return corner;
    return gain;
}
bool enabled(int f) const { return (f != 4 || precision.on()) && (f != 7 || low.on()); }
bool over(double x, double y, double w, double h) const {
    return inside && mx >= x && mx < x + w && my >= y && my < y + h;
}
double delayed(const ReadHead& path, const Array<float, kLens>& channel, int i) const {
    const int at = i - path.start;
    if (at < 0) return 0.0;
    if (path.count == 1) return channel[at];
    double x = 0.0;
    for (int j = 0; j < path.count && j <= at; ++j) x += path.tap[j] * channel[at - j];
    return x;
}
void samplePair() {
    // Use the same snapshot for the pictured waveforms, measurement
    // and click. Holding the picture never holds an audio buffer.
    if (!held && (last != clock.get() || keyed.get() != keyPresent)) {
        last = clock.get();
        const int start = kLens - available.get();
        for (int i = 0; i < kLens; ++i) {
            const int srcAt = (last + i) & 8191;
            captureA[i] = i < start ? 0.0f : first[srcAt];
            captureB[i] = i < start ? 0.0f : second[srcAt];
            captureK[i] = i < start ? 0.0f : guide[srcAt];
        }
        keyPresent = keyed.get();
        request = true;
    }
    const double a = dbToGain(trimA.value()) * (flipA.on() ? -1.0 : 1.0);
    const double b = decode.on() ? 0.0 : dbToGain(trimB.value()) * (flipB.on() ? -1.0 : 1.0);
    if (againstKey && (seenA != a || seenB != b || seenSkew != skew.value())) request = true;
    if (!request) return;
    seenA = a;
    seenB = b;
    seenSkew = skew.value();
    if (againstKey) {
        firstHead.place(max(0.0, -seenSkew));
        secondHead.place(max(0.0, seenSkew));
    }
    for (int i = 0; i < kLens; ++i) {
        if (againstKey) {
            readout.a[i] = captureK[i];
            const double u = a * delayed(firstHead, captureA, i);
            const double v = b * delayed(secondHead, captureB, i);
            readout.b[i] = b == 0.0 ? u : .5 * (u + v);
        } else {
            readout.a[i] = captureA[i];
            readout.b[i] = captureB[i];
        }
    }
    readout.compare();
    request = false;
}
bool possible() const {
    return readout.clear && (againstKey ? keyPresent && precision.on() : stereoIn.get());
}
void match() {
    samplePair();
    if (!possible()) return;
    if (againstKey) {
        offset.edit(readout.proposed);
        if (readout.inverse) {
            flipA.edit(flipA.on() ? 0.0 : 1.0);
            flipB.edit(flipB.on() ? 0.0 : 1.0);
        }
    } else {
        skew.edit(readout.proposed);
        flipB.edit(flipA.on() != readout.inverse ? 1.0 : 0.0);
    }
}
void freeze() {
    if (!held) samplePair();
    held = !held;
}
void finish() {
    const int f = entry.field;
    if (f > 0 && entry.length > 0 && enabled(f)) {
        double value = entry.value();
        if (f == 3 || f == 4) value = timeToSamples(value);
        if (f == 5 || f == 6) value *= .01;
        control(f).edit(value);
    }
    entry.start(0);
}
void adjust(int f, double by, bool fine) {
    if (!enabled(f)) return;
    const auto& p = control(f);
    if (f == 7)
        p.editNormalized(p.normalized() + by * (fine ? .001 : .0125));
    else {
        const double unit = (f == 3 || f == 4)   ? (fine ? .01 : 1.0)
                            : (f == 5 || f == 6) ? (fine ? .001 : .01)
                                                 : (fine ? .05 : .5);
        p.edit(p.value() + by * unit);
    }
}
void button(const Param& p) { p.edit(p.on() ? 0.0 : 1.0); }
void selectReference(bool key) {
    request = key != againstKey || request;
    againstKey = key;
    samplePair();
}
void keyPress(const Pointer& p) {
    if (p.key("Escape")) {
        if (entry.field)
            entry.start(0);
        else
            listen.reset();
    } else if (p.key("Tab")) {
        int f = entry.field;
        finish();
        if (!f) f = p.shift() ? 1 : 8;
        for (int i = 0; i < 8; ++i) {
            f = 1 + wrap(f - 1 + (p.shift() ? -1 : 1), 8);
            if (enabled(f)) break;
        }
        entry.start(f);
    } else if (entry.field) {
        const int n = entry.field;
        if (p.key("Enter"))
            finish();
        else if (p.key("Up") || p.key("Down")) {
            finish();
            adjust(n, p.key("Up") ? 1 : -1, p.shift());
            entry.start(n);
        } else
            entry.type(p, n != 6 && n != 7, n == 7);
    } else if (p.key("p"))
        freeze();
    else if (p.key("a"))
        match();
    else if (p.key("Left") || p.key("Right"))
        adjust(focusField(), p.key("Right") ? 1 : -1, p.shift());
    else if (p.key("m"))
        listen.edit(listen.index() == 1 ? 0 : 1);
    else if (p.key("s"))
        listen.edit(listen.index() == 2 ? 0 : 2);
    else if (p.key("z"))
        zoom = wrap(zoom + (p.shift() ? -1 : 1), 6);
    else if (p.key("t") && enabled(focusField()))
        entry.start(focusField());
    else if (p.key("g") || p.digit() >= 0 || p.key("-")) {
        entry.start(8);
        entry.type(p, true, false);
    }
}
int atControl(double x, double y) const {
    if (x >= 671 && x < 878 && y >= 98 && y < 182) return y < 140 ? 1 : 2;
    if (x >= 649 && x < 934 && y >= 266 && y < 354) return y < 310 ? 3 : 4;
    if (x >= 22 && x < 341 && y >= 506 && y < 544) return x < 181 ? 5 : 6;
    if (x >= 357 && x < 515 && y >= 418 && y < 544) return 7;
    if (x >= 529 && x < 679 && y >= 382 && y < 544) return 8;
    return 0;
}
bool onPlot() const { return over(26, 122, 580, 185); }
void press(const Pointer& p) {
    finish();
    downX = mx;
    downY = my;
    drag = 0;
    touched = false;
    typed = false;
    if (p.over(275, 17, 567, 37)) {
        const int i = clamp(floorToInt((mx - 275) / 94.5), 0, 5);
        listen.edit(i == listen.index() ? 0 : i);
    } else if (p.over(855, 17, 85, 37))
        button(mute);
    else if (p.over(35, 82, 92, 32))
        selectReference(false);
    else if (p.over(127, 82, 96, 32))
        selectReference(true);
    else if (p.over(447, 82, 75, 32))
        zoom = wrap(zoom + 1, 6);
    else if (p.over(523, 82, 76, 32))
        freeze();
    else if (p.over(473, 314, 126, 36))
        match();
    else if (p.over(879, 98, 53, 41))
        button(flipA);
    else if (p.over(879, 140, 53, 41))
        button(flipB);
    else if (p.over(643, 190, 140, 32))
        button(decode);
    else if (p.over(787, 190, 146, 32))
        button(swap);
    else if (p.over(642, 229, 128, 34))
        button(precision);
    else if (p.over(792, 229, 142, 34))
        ms = !ms;
    else if (p.over(360, 380, 147, 36))
        button(low);
    else if (p.over(28, 406, 301, 94)) {
        if (p.doubleClick() || p.ctrl()) {
            width.reset();
            balance.reset();
        } else
            drag = 9;
    } else if (onPlot()) {
        if (p.doubleClick())
            freeze();
        else if (enabled(focusField())) {
            dragTime = correction();
            drag = 10;
        }
    } else {
        const int f = atControl(mx, my);
        if (!f || !enabled(f)) return;
        const auto& q = control(f);
        if (p.doubleClick() || p.ctrl())
            q.reset();
        else if ((f == 3 || f == 4) && mx >= 867)
            adjust(f, mx >= 900 ? 1 : -1, p.shift());
        else {
            typed = f <= 2 ? mx >= 790 : f <= 6 || my > 506;
            drag = f;
        }
    }
}
void pointer(const Pointer& p) {
    const auto action = p.action();
    if (action == PointerAction::Blur) {
        entry.start(0);
        inside = false;
        drag = 0;
        return;
    }
    if (action == PointerAction::Key) {
        keyPress(p);
        return;
    }
    mx = p.x();
    my = p.y();
    inside = action != PointerAction::Leave;
    if (action == PointerAction::Press) press(p);
    if (action == PointerAction::Wheel && !entry.field) {
        const int f = atControl(mx, my);
        if (f)
            adjust(f, p.wheel(), p.shift());
        else if (onPlot())
            zoom = clamp(zoom + (p.wheel() > 0 ? 1 : -1), 0, 5);
        else if (p.over(28, 406, 301, 94))
            adjust(p.alt() ? 5 : 6, p.wheel(), p.shift());
    }
    if (action == PointerAction::Drag && drag) {
        touched = touched || hypot(mx - downX, my - downY) > 2.0;
        if (typed && !touched) return;
        const double factor = p.shift() ? .1 : 1.0;
        if (drag == 9) {
            if (!p.ctrl()) balance.edit(balance.value() + p.dx() * factor / 120.0);
            if (!p.alt()) width.edit(width.value() - p.dy() * factor / 64.0);
        } else if (drag == 10) {
            const double shift = p.dx() * span() / 560.0 * factor;
            dragTime = clamp(dragTime + (downY < 215 ? -shift : shift), -2048.0, 2048.0);
            control(focusField()).edit(p.ctrl() ? roundToInt(dragTime) : dragTime);
        } else {
            const auto& q = control(drag);
            const double dx = (p.dx() - p.dy()) * factor;
            if (drag == 3 || drag == 4)
                q.edit(q.value() + dx * (p.shift() ? .1 : p.alt() ? 8.0 : 1.0));
            else
                q.editNormalized(q.normalized() + dx * (drag < 3 ? .008 : .005));
        }
    }
    if (action == PointerAction::Release) {
        if (drag > 0 && typed && !touched) entry.start(drag);
        drag = 0;
    }
}
