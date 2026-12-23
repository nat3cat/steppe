// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Entry entry;
double x = 0.0, y = 0.0, anchor = 1000.0, stamp = 0.0, px = 0.0, py = 0.0;
int grab = 0, resume = 0;
bool inside = false, snapped = false, locked = false, moved = false;

void editor(Editor& e) {
    e.size(1080, 660);
    e.keyInput();
}
bool over(double ax, double ay, double w, double h) const {
    return inside && x >= ax && x < ax + w && y >= ay && y < ay + h;
}
bool onChart() const {
    return over(68, 108, 691, 343) && (screen.index() != 1 || x >= 349 || y >= 385);
}
double leftX() const { return screen.index() == 1 && y < 385 ? 351.0 : 69.0; }
double atCursor() const {
    const double f = fAt(x, leftX(), 758.0);
    const double peak = snapped ? plane.fft.peak(f) : 0.0;
    return peak > 0.0 ? peak : f;
}
void track() {
    locked = true;
    if (screen.index() == 2)
        stamp = position.get() - roundToInt(secAt(x) * 10.0);
    else
        anchor = atCursor();
}
void pause() {
    if (run.index() == 2)
        run.edit(resume);
    else {
        resume = run.index();
        run.edit(2);
    }
}
void resetPass() {
    clear.edit(clear.on() ? 0 : 1);
    locked = false;
}
void select(int i) {
    screen.edit(i);
    locked = false;
}
void finish() {
    if (entry.length) aim.edit(-abs(entry.value()));
    entry.start(0);
}
void increment(int direction) {
    if (screen.index() == 0)
        span.edit(clamp(span.index() + direction, 0, 3));
    else if (screen.index() == 2) {
        scale.edit(clamp(scale.index() + direction, 0, 2));
        locked = false;
    } else
        average.edit(clamp(average.index() + direction, 0, 2));
}
void shortcut(const Pointer& p) {
    if (p.key("Escape")) {
        entry.start(0);
        locked = false;
    } else if (entry.field) {
        if (p.key("Enter") || p.key("Tab"))
            finish();
        else if (p.key("Up") || p.key("Down")) {
            finish();
            aim.edit(aim + (p.key("Up") ? 1.0 : -1.0) * (p.shift() ? .1 : 1.0));
            entry.start(1);
        } else
            entry.type(p, true, false);
    } else if (p.key("g") || p.key("Tab") || p.key("-")) {
        entry.start(1);
        entry.type(p, true, false);
    } else if (p.key("a"))
        pin();
    else if (p.key("p"))
        pause();
    else if (p.key("r"))
        resetPass();
    else if (p.key("m"))
        reference.edit(reference.on() ? 0 : 1);
    else if (p.digit() >= 1 && p.digit() <= 3)
        select(p.digit() - 1);
    else if (p.key("Up") || p.key("Down"))
        increment(p.key("Up") ? -1 : 1);
    else if (p.key("Left") || p.key("Right")) {
        if (!locked && onChart()) track();
        const double sign = p.key("Right") ? 1.0 : -1.0;
        if (screen.index() == 2) {
            const double now = position.get();
            if (!locked) stamp = now;
            stamp = clamp(stamp + sign * (p.shift() ? 1.0 : 10.0), now - (window() - 1), now);
        } else
            anchor = clamp(anchor * exp2(sign / (p.shift() ? 120.0 : 12.0)), 15.0, highHz());
        locked = true;
    }
}
void press(const Pointer& p) {
    finish();
    grab = 0;
    px = x;
    py = y;
    moved = false;
    if (over(232, 12, 339, 37))
        select(floorToInt((x - 232) / 113.0));
    else if (over(650, 12, 279, 37)) {
        const int i = floorToInt((x - 650) / 93.0);
        if (i == 2)
            pause();
        else
            run.edit(i);
    } else if (over(951, 12, 111, 37))
        resetPass();
    else if (over(586, 72, 84, 29))
        pin();
    else if (over(675, 72, 93, 29)) {
        if (screen.index() == 1)
            broad.edit(broad.on() ? 0 : 1);
        else
            reference.edit(reference.on() ? 0 : 1);
    } else if (onChart()) {
        if (p.doubleClick() || p.ctrl())
            locked = false;
        else {
            grab = 1;
            track();
        }
    } else if (over(812, 456, 236, 47)) {
        if (p.doubleClick() || p.ctrl())
            aim.reset();
        else
            grab = 2;
    } else if (over(81, 590, 168, 33))
        peakMode.edit(x < 165 ? 0 : 1);
    else if (screen.index() == 2 && over(348, 590, 255, 33)) {
        scale.edit(floor((x - 348) / 85.0));
        locked = false;
    } else if (screen.index() != 2 && over(348, 590, 222, 33))
        average.edit(floor((x - 348) / 74.0));
    else if (screen.index() == 0 && over(670, 590, 91, 33))
        span.edit((span.index() + 1) % 4);
    else if (screen.index() == 0 && over(838, 590, 127, 33))
        tilt.edit((tilt.index() + 1) % 5);
}
void pointer(const Pointer& p) {
    const auto act = p.action();
    if (act == PointerAction::Blur) {
        entry.start(0);
        grab = 0;
        inside = false;
        return;
    }
    if (act == PointerAction::Key) {
        shortcut(p);
        return;
    }
    x = p.x();
    y = p.y();
    snapped = p.shift();
    inside = act != PointerAction::Leave;
    if (act == PointerAction::Press) press(p);
    if (act == PointerAction::Wheel && !entry.field) {
        const int step = p.wheel() > 0 ? 1 : -1;
        if (over(812, 456, 236, 47))
            aim.edit(aim + step * (p.shift() ? .1 : 1.0));
        else if (onChart() || over(670, 590, 91, 33))
            increment(-step);
        else if (over(838, 590, 127, 33) && screen.index() == 0)
            tilt.edit(clamp(tilt.index() + step, 0, 4));
    }
    if (act == PointerAction::Drag) {
        if (hypot(x - px, y - py) > 2.0) moved = true;
        if (grab == 1) track();
        if (grab == 2 && moved) aim.edit(aim + (p.dx() - p.dy()) * (p.shift() ? .02 : .16));
    }
    if (act == PointerAction::Release) {
        if (grab == 2 && !moved) entry.start(1);
        grab = 0;
    }
}
