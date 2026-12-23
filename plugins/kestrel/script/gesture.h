// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Entry entry;
Tape tape;
bool paused = false, inside = false, clickEdit = false, grabbed = false;
int zoom = 4, depth = 12, drag = 0;
double mx = 0.0, my = 0.0, pressX = 0.0, pressY = 0.0;

void editor(Editor& e) {
    e.size(974, 548);
    e.keyInput();
}

const Param& control(int index) const {
    if (index == 1) return drive;
    if (index == 2) return limitDb;
    if (index == 3) return knee;
    if (index == 4) return release;
    if (index == 5) return weight;
    if (index == 6) return impact;
    return recovery;
}
double centre(int index) const {
    return index == 1 ? 69.0 : index == 2 ? 905.0 : 79.0 + (index - 3) * 119.0;
}
double faderY(int index) const { return 347.0 - control(index).normalized() * 220.0; }
double printY(int index) const { return index < 3 ? 383.0 : 506.0; }
bool over(double x, double y, double w, double h) const {
    return inside && mx >= x && my >= y && mx < x + w && my < y + h;
}
int atControl(double x, double y) const {
    if (y >= 76 && y < 407) {
        if (x >= 15 && x < 124) return 1;
        if (x >= 850 && x < 959) return 2;
    }
    if (x >= 20 && x < 615 && y >= 427 && y < 529) return 3 + floorToInt((x - 20.0) / 119.0);
    return 0;
}

void capture() {
    tape.cursor = cursor.get();
    tape.count = available.get();
    for (int i = 0; i < 4096; ++i) {
        tape.positive[i] = y1[i];
        tape.negative[i] = y2[i];
        tape.inPos[i] = push1[i];
        tape.inNeg[i] = push2[i];
        tape.grLeft[i] = gr1[i];
        tape.grRight[i] = gr2[i];
    }
}
void freeze() {
    if (!paused) capture();
    paused = !paused;
}
void finish() {
    const int f = entry.field;
    if (f && entry.length > 0) {
        const double value = entry.value();
        control(f).edit(f == 2 ? -abs(value) : f >= 5 ? value * .01 : value);
    }
    entry.start(0);
}
void changeDepth() { depth = depth == 6 ? 12 : depth == 12 ? 24 : depth == 24 ? 48 : 6; }
void changeZoom(int direction) { zoom = direction > 0 ? max(1, idiv(zoom, 2)) : min(8, 2 * zoom); }
void adjust(int f, double steps, bool fine) {
    const double step = fine ? .1 : 1.0;
    if (f == 4)
        release.editNormalized(release.normalized() + steps * step * .016);
    else
        control(f).edit(control(f).value() + steps * step * (f >= 5 ? .01 : f == 3 ? .25 : .5));
}
void select(int i) { listen.edit(listen.index() == i ? 0 : i); }
void keyPress(const Pointer& p) {
    if (p.key("Escape")) {
        if (entry.field)
            entry.start(0);
        else
            listen.reset();
    } else if (p.key("Tab")) {
        const int here = entry.field;
        finish();
        entry.start(here ? wrap(here - 1 + (p.shift() ? -1 : 1), 7) + 1 : p.shift() ? 7 : 1);
    } else if (entry.field) {
        const int f = entry.field;
        if (p.key("Enter"))
            finish();
        else if (p.key("Up") || p.key("Down")) {
            finish();
            adjust(f, p.key("Up") ? 1 : -1, p.shift());
            entry.start(f);
        } else
            entry.type(p, f < 3, f == 4);
    } else if (p.key("p"))
        freeze();
    else if (p.key("e"))
        select(1);
    else if (p.key("d"))
        select(2);
    else if (p.key("b"))
        select(3);
    else if (p.key("c"))
        entry.start(2);
    else if (p.key("r"))
        entry.start(4);
    else if (p.key("g") || p.digit() >= 0 || p.key("-")) {
        entry.start(1);
        entry.type(p, true, false);
    }
}
void press(const Pointer& p) {
    finish();
    pressX = p.x();
    pressY = p.y();
    drag = 0;
    clickEdit = false;
    grabbed = false;
    if (p.over(284, 14, 415, 36))
        listen.edit(floor((p.x() - 284.0) / 103.75));
    else if (p.over(733, 14, 224, 36))
        detect.edit(p.x() < 845 ? 0 : 1);
    else if (p.over(635, 453, 318, 74))
        lead.edit(floor((p.x() - 635) / 106.0) + (p.y() < 490 ? 0 : 3));
    else if (p.over(754, 80, 75, 26))
        freeze();
    else if (p.over(681, 80, 70, 26))
        zoom = zoom == 8 ? 1 : zoom * 2;
    else if (p.over(148, 80, 122, 26))
        changeDepth();
    else if (p.over(170, 112, 651, 195)) {
        if (p.doubleClick())
            freeze();
        else
            drag = p.alt() ? 2 : 1;
    } else {
        drag = atControl(p.x(), p.y());
        if (!drag) return;
        const auto& knob = control(drag);
        if (p.doubleClick() || p.ctrl()) {
            knob.reset();
            drag = 0;
        } else {
            clickEdit = abs(printY(drag) - p.y()) < 17;
            if (!clickEdit && drag < 3 && !p.shift() && p.y() >= 119 && p.y() <= 355 &&
                abs(faderY(drag) - p.y()) > 14.0)
                knob.editNormalized((347.0 - p.y()) / 220.0);
        }
    }
}
void pointer(const Pointer& p) {
    const auto action = p.action();
    if (action == PointerAction::Blur) {
        inside = false;
        entry.start(0);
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
    if (action == PointerAction::Wheel && !entry.field) {
        const int f = atControl(mx, my);
        if (f)
            adjust(f, p.wheel(), p.shift());
        else if (p.over(148, 80, 122, 26))
            changeDepth();
        else if (p.over(139, 77, 696, 244))
            changeZoom(p.wheel() > 0 ? 1 : -1);
    }
    if (action == PointerAction::Press) press(p);
    if (action == PointerAction::Drag && drag) {
        if (hypot(mx - pressX, my - pressY) > 2.0) grabbed = true;
        if (grabbed || !clickEdit) {
            const double speed = p.shift() ? .1 : 1.0;
            const auto& knob = control(drag);
            if (drag <= 2)
                knob.edit(knob.value() - p.dy() * speed * (drag == 2 ? 36.0 : 60.0) / 220.0);
            else
                knob.editNormalized(knob.normalized() + speed * (p.dx() - p.dy()) * .005);
        }
    }
    if (action == PointerAction::Release) {
        if (drag && clickEdit && !grabbed) entry.start(drag);
        drag = 0;
    }
}
