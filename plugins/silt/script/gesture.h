// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Entry entry;
Array<float, 2048> before, after;
int history = 0, last = 0, span = 0, grab = 0;
double x = 0.0, y = 0.0, startX = 0.0, startY = 0.0;
bool inside = false, typed = false, moved = false, paused = false;

void editor(Editor& e) {
    e.size(964, 638);
    e.keyInput();
}

const Param& control(int i) const {
    if (i == 1) return drive;
    if (i == 2) return knee;
    if (i == 3) return bias;
    if (i == 4) return drag;
    if (i == 5) return time;
    if (i == 6) return sag;
    if (i == 7) return emphasis;
    if (i == 8) return pivot;
    if (i == 9) return recover;
    if (i == 10) return trim;
    return mix;
}
bool percentField(int i) const { return i == 2 || i == 3 || i == 4 || i == 6 || i == 9 || i == 11; }
bool over(double a, double b, double w, double h) const {
    return inside && x >= a && x < a + w && y >= b && y < b + h;
}
bool wheelField(int i) const { return i == 1 || (i >= 4 && i <= 6); }
double centre(int i) const { return i == 1 ? 587 : 557 + 157 * (i - 4); }
double left(int i) const { return i <= 3 ? 701 : i == 11 ? 677 : i % 2 ? 496 : 731; }
double labelY(int i) const {
    if (i == 1) return 152;
    if (i == 2) return 104;
    if (i == 3) return 185;
    if (i <= 6) return 358;
    if (i <= 8) return 412;
    if (i <= 10) return 478;
    return 549;
}
double length(int i) const { return 941 - left(i) - (i == 7 || i == 9 ? 237.0 : 0.0); }
int under() const {
    if (over(485, 64, 202, 163)) return 1;
    if (over(486, 227, 471, 155)) return clamp(4 + floorToInt((x - 479) / 157), 4, 6);
    for (int i = 2; i <= 11; ++i)
        if (!wheelField(i) && over(left(i) - 5, labelY(i) - 21, length(i) + 10, 62)) return i;
    return 0;
}
bool onDisplay() const { return over(26, 112, 436, 302); }

void samplePlot() {
    last = pen.get();
    history = available.get();
    for (int i = 0; i < 2048; ++i) {
        before[i] = push[i];
        after[i] = pull[i];
    }
}
void holdPlot() {
    if (!paused) samplePlot();
    paused = !paused;
}
void commitEntry() {
    if (entry.field && entry.length)
        control(entry.field).edit(entry.value() * (percentField(entry.field) ? .01 : 1.0));
    entry.start(0);
}
void nudge(int f, double by, bool fine) {
    const auto& knob = control(f);
    const double n = by * (fine ? .1 : 1.0);
    if (f == 8 || f == 5)
        knob.editNormalized(knob.normalized() + n * .0125);
    else
        knob.edit(knob.value() + n * (percentField(f) ? .01 : .5));
}
void shortcut(const Pointer& p) {
    if (p.key("Escape")) {
        if (entry.field)
            entry.start(0);
        else
            listen.reset();
    } else if (p.key("Tab")) {
        const int f = entry.field;
        commitEntry();
        entry.start(f == 0 ? (p.shift() ? 11 : 1) : 1 + wrap(f - 1 + (p.shift() ? -1 : 1), 11));
    } else if (entry.field) {
        const int f = entry.field;
        if (p.key("Enter"))
            commitEntry();
        else if (p.key("Up") || p.key("Down")) {
            commitEntry();
            nudge(f, p.key("Up") ? 1 : -1, p.shift());
            entry.start(f);
        } else
            entry.type(p, f == 1 || f == 3 || f == 7 || f == 10, f == 8);
    } else if (p.key("p"))
        holdPlot();
    else if (p.key("d"))
        listen.edit(listen.index() == 2 ? 0 : 2);
    else if (p.key("e"))
        listen.edit(listen.index() == 1 ? 0 : 1);
    else if (p.key("b"))
        entry.start(3);
    else if (p.key("m"))
        entry.start(11);
    else if (p.key("t"))
        entry.start(10);
    else if (p.key("g") || p.digit() >= 0 || p.key("-") || p.key(".")) {
        entry.start(1);
        entry.type(p, true, false);
    }
}
void press(const Pointer& p) {
    commitEntry();
    grab = 0;
    typed = false;
    moved = false;
    startX = x;
    startY = y;
    if (over(368, 13, 261, 38))
        target.edit(floor((x - 368) / 87.0));
    else if (over(678, 13, 267, 38))
        listen.edit(floor((x - 678) / 89.0));
    else if (over(379, 76, 73, 30))
        holdPlot();
    else if (over(294, 76, 80, 30))
        span = p.doubleClick() ? 0 : (span + 1) % 5;
    else if (onDisplay()) {
        if (p.doubleClick()) {
            drive.reset();
            bias.reset();
        } else
            grab = 12;
    } else if (over(146, 543, 212, 39))
        quality.edit(floor((x - 146) / 53.0));
    else if (over(371, 543, 109, 39))
        dc.edit(dc.on() ? 0 : 1);
    else {
        grab = under();
        if (!grab) return;
        const auto& knob = control(grab);
        if (p.ctrl() || p.doubleClick()) {
            knob.reset();
            grab = 0;
            return;
        }
        typed =
            abs(y - labelY(grab)) < 16 &&
            (wheelField(grab) ? abs(x - centre(grab)) < 52 : x > left(grab) + length(grab) - 96);
        if (!typed && !wheelField(grab) && !p.shift() && y > labelY(grab) + 10) {
            knob.editNormalized((x - left(grab)) / length(grab));
        }
    }
}
void pointer(const Pointer& p) {
    const auto action = p.action();
    if (action == PointerAction::Blur) {
        inside = false;
        entry.start(0);
        grab = 0;
        return;
    }
    if (action == PointerAction::Key) {
        shortcut(p);
        return;
    }
    x = p.x();
    y = p.y();
    inside = action != PointerAction::Leave;
    if (action == PointerAction::Press) press(p);
    if (action == PointerAction::Wheel && !entry.field) {
        const int f = under();
        if (f)
            nudge(f, p.wheel(), p.shift());
        else if (onDisplay() || over(294, 76, 80, 30))
            span = clamp(span + (p.wheel() > 0 ? 1 : -1), 0, 4);
    }
    if (action == PointerAction::Drag && grab) {
        if (hypot(x - startX, y - startY) > 2.0) moved = true;
        const double fine = p.shift() ? .1 : 1.0;
        if (grab == 12) {
            if (!p.alt()) drive.edit(drive.value() + p.dx() * fine * .12);
            if (!p.ctrl()) bias.edit(bias.value() - p.dy() * fine * .007);
        } else if (moved || !typed) {
            const auto& knob = control(grab);
            const double range = wheelField(grab) ? 232.0 : length(grab);
            knob.editNormalized(knob.normalized() + fine * (p.dx() - p.dy()) / range);
        }
    }
    if (action == PointerAction::Release) {
        if (grab && typed && !moved) entry.start(grab);
        grab = 0;
    }
}
