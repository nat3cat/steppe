// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

bool showBench = false, pinnedView = false;
int tab = -1, splitStart = -1;
double heldPoint = 0., heldPressure = 0.;

bool workbench() const { return pinnedView ? showBench : preparation.index() != 0; }

void showWorkshop(bool enabled) {
    showBench = enabled;
    pinnedView = true;
    tab = -1;
    hover = -1;
}

double splitX(int note) const {
    const int i = clamp(note - 21, 0, 87);
    return .5 * (mini.left[i] + mini.right[i]);
}

int splitKey(double x) const {
    double best = 1000.;
    int result = 21;
    for (int i = 21; i <= 108; ++i) {
        const double dx = abs(splitX(i) - x);
        if (dx < best) {
            best = dx;
            result = i;
        }
    }
    return result;
}

int edgeKey(double x) const {
    const double a = splitX(roundToInt(lowKey.value()));
    const double b = splitX(roundToInt(highKey.value()));
    if (a == b) return x < a ? 35 : 36;
    return abs(x - a) <= abs(x - b) ? 35 : 36;
}

void setKeys(int note) {
    lowKey.edit(min(note, splitStart));
    highKey.edit(max(note, splitStart));
}

double fraction(int i) const {
    const Array<double, 9> ratios = {.125, .2, .25, 1. / 3., .5, 2. / 3., .75, .8, .875};
    return ratios[i];
}

double stringX(double amount) const { return 254. + 480. * amount; }

double catchPoint(double pos, bool fine) const {
    if (!fine)
        for (int i = 0; i < 9; ++i)
            if (abs(pos - fraction(i)) < .012) return fraction(i);
    return pos;
}

int workshopHit(const Pointer& p) const {
    if (p.over(229, 102, 530, 44)) return 40 + clamp(toInt((p.x() - 229) / 106.), 0, 4);
    if (preparation.index() == 0) return -1;
    if (p.over(230, 151, 528, 127)) return 33;
    if (p.over(228, 280, 532, 45)) return 34;
    if (p.over(230, 328, 528, 80)) return edgeKey(p.x());
    return -1;
}

void adjust(int id, double direction, bool fine) {
    const Param& control = parameter(id);
    const double step = direction * (fine ? .1 : 1.);
    if (id == 17 || id == 32)
        control.edit(control.index() + direction);
    else if (id == 35 || id == 36)
        control.edit(control.value() + direction);
    else if (id == 15)
        control.editNormalized(direction > 0. ? 1. : 0.);
    else if (id == 12)
        control.edit(control.value() + .5 * step);
    else if (id == 33 || id == 34)
        control.edit(control.value() + .01 * step);
    else
        control.editNormalized(control.normalized() + .01 * step);
}

void workshopKeys(const Pointer& p) {
    if (grabbed >= 0) return;
    hover = -1;
    overKey = -1;
    if (p.key("w") && !p.ctrl() && !p.alt()) {
        showWorkshop(!workbench());
        return;
    }
    if (p.key("Escape")) {
        showWorkshop(false);
        return;
    }
    const bool open = workbench();
    if (open && p.digit() >= 1 && p.digit() <= 5) {
        showWorkshop(true);
        preparation.edit(p.digit() - 1);
        return;
    }
    if (p.key("Tab")) {
        const int spanCount = open ? (preparation.index() == 0 ? 1 : 5) : 18;
        const int first = open ? 32 : 0;
        if (tab < first || tab >= first + spanCount)
            tab = first + (p.shift() ? spanCount - 1 : 0);
        else
            tab = first + wrap(tab - first + (p.shift() ? -1 : 1), spanCount);
        return;
    }
    if (!open && tab > 17) tab = -1;
    if (open && preparation.index() == 0 && tab > 32) tab = 32;
    if (tab >= 0 && p.key("Home")) {
        parameter(tab).reset();
        return;
    }
    const bool left = p.key("Left"), right = p.key("Right");
    const bool up = p.key("Up"), downKey = p.key("Down");
    if (!left && !right && !up && !downKey) return;
    const int id =
        tab >= 0 ? tab : (open ? (preparation.index() == 0 ? 32 : (up || downKey ? 34 : 33)) : 17);
    if (id == 32) {
        showBench = true;
        pinnedView = true;
    }
    adjust(id, up || right ? 1. : -1., p.shift());
    if (id == 32 && tab < 0 && preparation.index() == 0) tab = 32;
}

void benchPress(const Pointer& p) {
    if (grabbed >= 40) {
        const int type = grabbed - 40;
        showWorkshop(true);
        preparation.edit(type);
        grabbed = -1;
    } else if (grabbed == 38 || grabbed == 39) {
        showWorkshop(grabbed == 39);
        grabbed = -1;
    } else if (grabbed == 37) {
        splitStart = 21 + overKey;
        setKeys(splitStart);
    } else if (p.doubleClick()) {
        if (grabbed >= 35) {
            lowKey.reset();
            highKey.reset();
        } else {
            parameter(grabbed).reset();
        }
        grabbed = -1;
    } else if (grabbed == 33) {
        if (!p.ctrl() && (p.y() > 240 || abs(p.x() - stringX(prepPoint.value())) > 21.))
            prepPoint.edit(catchPoint((p.x() - 254.) / 480., p.shift()));
        heldPoint = prepPoint.value();
        heldPressure = prepDepth.value();
    } else if (grabbed == 34) {
        if (abs(p.x() - (326. + 346. * prepDepth.value())) > 10.)
            prepDepth.edit((p.x() - 326.) / 346.);
    } else {
        parameter(grabbed).edit(splitKey(p.x()));
    }
}

void benchDrag(const Pointer& p) {
    if (grabbed == 37) {
        if (overKey >= 0) setKeys(overKey + 21);
    } else if (grabbed == 33) {
        heldPoint += p.dx() / 480.;
        heldPressure -= p.dy() * (p.shift() ? .001 : .008);
        if (!p.ctrl()) prepPoint.edit(catchPoint(heldPoint, p.shift()));
        if (!p.alt()) prepDepth.edit(heldPressure);
    } else if (grabbed == 34) {
        prepDepth.edit(prepDepth.value() + (p.dx() - p.dy()) * (p.shift() ? .1 : 1.) / 346.);
    } else if (grabbed == 35 || grabbed == 36) {
        parameter(grabbed).edit(splitKey(p.x()));
    }
}
