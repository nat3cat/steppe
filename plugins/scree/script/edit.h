// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

Entry entry;
int grab = 0;
bool inside = false, moved = false, shifted = false, erasing = false;
double x = 0.0, y = 0.0, px = 0.0, py = 0.0;
void editor(Editor& e) {
    e.size(1060, 638);
    e.keyInput();
}
bool over(double a, double b, double w, double h) const {
    return inside && x >= a && y >= b && x < a + w && y < b + h;
}
double frequencyAt(double u) const { return 20.0 * exp2(clamp((u - 68.0) / 68.0, 0.0, 10.0)); }
double xAt(double f) const { return 68.0 + 17.0 * slopeAt(f); }
double columnX(int j) const { return 68 + 17 * j; }
int atX(double u) const { return clamp(roundToInt((u - 68) / 17.0), 0, 40); }
double weightAt(double v) const { return clamp((408.0 - v) / 72.0, 0.0, 1.0); }
int slot(int i) const {
    if (i == 3) return mode.index() == 1 ? 9 : mode.index() == 0 ? 3 : 0;
    if (i == 4) return mode.index() == 1 ? 10 : mode.index() == 2 ? 0 : 4;
    return i;
}
const Param& field(int i) const {
    if (i == 1) return depth;
    if (i == 2) return threshold;
    if (i == 3) return contrast;
    if (i == 4) return protect;
    if (i == 5) return spread;
    if (i == 6) return attack;
    if (i == 7) return release;
    if (i == 8) return amount;
    if (i == 9) return ratio;
    return edge;
}
bool percentField(int i) const { return i == 4 || i == 5 || i == 8; }
int under() const {
    if (over(800, 166, 232, 272)) return slot(1 + floorToInt((y - 166) / 68.0));
    if (over(18, 463, 1024, 73)) return 5 + floorToInt((x - 18) / 256.0);
    return 0;
}
void commit() {
    const int i = entry.field;
    if (i && entry.length) {
        const double n = entry.value();
        field(i).edit(percentField(i) ? n * .01 : i == 2 ? -abs(n) : i == 1 ? abs(n) : n);
    }
    entry.start(0);
}
void adjust(int i, double sign, bool fine) {
    const double n = sign * (fine ? .1 : 1.0);
    if (i == 6 || i == 7 || i == 10)
        field(i).editNormalized(field(i).normalized() + .015 * n);
    else
        field(i).edit(field(i).value() + (percentField(i) ? .01 : .5) * n);
}
void tab(bool reverse) {
    int old = reverse ? 0 : -1;
    if (entry.field)
        for (int j = 0; j < 8; ++j)
            if (slot(j + 1) == entry.field) old = j;
    commit();
    for (int j = 0; j < 8; ++j) {
        old = wrap(old + (reverse ? -1 : 1), 8);
        if (slot(old + 1)) {
            entry.start(slot(old + 1));
            return;
        }
    }
}
void choose(int which) {
    if (mode.index() != which) {
        frozen = false;
        recorded = false;
        mode.edit(which);
    }
}
void monitorTap(int i) { listen.edit(listen.index() == i ? 0 : i); }
void freeze() {
    copyPage();
    frozen = !frozen;
}
void shortcut(const Pointer& p) {
    if (p.key("Escape")) {
        if (!entry.field) {
            listen.edit(0);
            frozen = false;
        }
        entry.start(0);
    } else if (p.key("Tab"))
        tab(p.shift());
    else if (entry.field) {
        if (p.key("Enter"))
            commit();
        else if (p.key("Up") || p.key("Down")) {
            const int i = entry.field;
            commit();
            adjust(i, p.key("Up") ? 1.0 : -1.0, p.shift());
            entry.start(i);
        } else
            entry.type(p, entry.field == 2 || entry.field == 9,
                       entry.field == 10 || entry.field == 7);
    } else if (p.digit() >= 1 && p.digit() <= 4)
        choose(p.digit() - 1);
    else if (p.key("p"))
        freeze();
    else if (p.key("d"))
        monitorTap(1);
    else if (p.key("x"))
        monitorTap(2);
    else if (p.key("k"))
        monitorTap(3);
    else if (p.key("g"))
        entry.start(1);
    else if (p.key("t"))
        entry.start(2);
    else if (p.key("z"))
        undo();
    else if (p.key("r"))
        replace(0);
    else if (p.key("i"))
        replace(3);
    else if (p.key("l") && mode.index() == 3)
        capture(false);
}
int contourAction() const { return over(304, 416, 455, 30) ? floorToInt((x - 304) / 91.0) : -1; }
void press(const Pointer& p) {
    commit();
    grab = 0;
    px = x;
    py = y;
    moved = false;
    const int i = under();
    if (over(177, 12, 448, 40))
        choose(floorToInt((x - 177) / 112.0));
    else if (over(672, 12, 372, 40))
        monitorTap(floorToInt((x - 672) / 93.0));
    else if (over(669, 72, 92, 31))
        freeze();
    else if (i) {
        if (p.doubleClick() || p.ctrl())
            field(i).reset();
        else
            grab = i;
    } else if (over(800, 302, 232, 68) && mode.index() == 3)
        capture(x >= 950);
    else if (over(60, 107, 696, 190) && mode.index() == 1 && abs(x - xAt(edge)) < 13 && !p.alt()) {
        grab = 24;
        edge.edit(frequencyAt(x));
    } else if (over(60, 107, 696, 190) || over(60, 327, 696, 85)) {
        grab = (p.alt() || y < 300) ? 22 : 21;
        brush = atX(x);
        origin = brush;
        erasing = p.ctrl();
        if (grab == 22 && !p.alt()) grab = 23;
        if (grab != 23) saveStroke();
        if (grab == 22) isolate(origin);
        if (grab == 21) sweep(origin, erasing ? 0.0 : weightAt(y));
    } else if (contourAction() >= 0) {
        const int which = contourAction();
        if (which == 4)
            undo();
        else
            replace(which);
    } else if (over(104, 551, 355, 40))
        place.edit(floor((x - 104) / 71.0));
    else if (over(571, 551, 308, 40)) {
        frozen = false;
        size.edit(floor((x - 571) / 77.0));
    }
}
void pointer(const Pointer& p) {
    const auto act = p.action();
    if (act == PointerAction::Blur) {
        entry.start(0);
        inside = false;
        grab = 0;
        return;
    }
    if (act == PointerAction::Key) {
        shortcut(p);
        return;
    }
    x = p.x();
    y = p.y();
    shifted = p.shift();
    inside = act != PointerAction::Leave;
    if (act == PointerAction::Press) press(p);
    if (act == PointerAction::Wheel && !entry.field) {
        const double dir = p.wheel() > 0.0 ? 1.0 : -1.0;
        if (under())
            adjust(under(), dir, p.shift());
        else if (over(60, 327, 696, 85)) {
            saveStroke();
            const int i = atX(x);
            contour[i].weight.edit(previous[i] + dir * (p.shift() ? .01 : .05));
        } else if (over(60, 107, 696, 190))
            adjust(1, dir, p.shift());
    }
    if (act == PointerAction::Drag && grab) {
        if (hypot(x - px, y - py) > 2.0) moved = true;
        if (grab == 23 && moved) {
            saveStroke();
            grab = 22;
        }
        if (grab == 21)
            sweep(atX(x), erasing ? 0.0 : p.shift() ? ink : weightAt(y));
        else if (grab == 22)
            isolate(atX(x));
        else if (grab == 24)
            edge.edit(frequencyAt(x));
        else if (moved)
            field(grab).editNormalized(field(grab).normalized() +
                                       (p.dx() - p.dy()) * (p.shift() ? .00055 : .0055));
    }
    if (act == PointerAction::Release) {
        if (grab > 0 && grab < 20 && !moved) entry.start(grab);
        grab = 0;
    }
}
