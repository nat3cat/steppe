// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

bool clockOpen = false, editGraph = false, straight = false;
int clockRow = 0, origin = 0;
double oldHold = 0.0;

void clockList(Canvas& g) const {
    const Array<const char*, 7> options = {"Free",      "Half",           "Quarter",      "Eighth",
                                           "Sixteenth", "Eighth triplet", "Dotted eighth"};
    g.fillStyle(night);
    g.fillRoundRect(710, 17, 151, 199, 5);
    g.setStroke(rule, 1);
    g.stroke();
    for (int k = 0; k < 7; ++k) {
        const double y = 22 + 27 * k;
        if (k == clockRow) {
            g.fillStyle(rule);
            g.fillRoundRect(713, y, 145, 27, 4);
        }
        caption(g, options[k], 720, y + 13.5, 12, k == clockRow ? paper : shade, TextAlign::Left);
        if (sync.index() == k) {
            g.fillStyle(gold);
            g.fillCircle(846, y + 13.5, 3.25);
        }
    }
}

void remember() {
    for (int i = 0; i < kRays; ++i) saved[i] = rays[i];
    canUndo = true;
}
void pattern(int index) {
    if (index == 5) {
        if (!canUndo) return;
        for (int j = 0; j < kRays; ++j) {
            const double a = rays[j];
            rays[j].edit(saved[j]);
            saved[j] = a;
        }
        return;
    }
    remember();
    const Array<double, 24> bell = {1.,  .1, 0., 0.,  .84, .23, .06, 0., .12, .5,  0., 0.,
                                    .22, .1, 0., .41, 0.,  .2,  0.,  0., .09, .26, 0., .21};
    for (int i = 0; i < kRays; ++i) {
        const double amplitude = pow(1.0 / (i + 1), 2.0 / 3.0);
        const double z = index == 0   ? (i == 0 ? 1.0 : 0.0)
                         : index == 1 ? (i % 2 == 0 ? amplitude : 0.0)
                         : index == 2 ? amplitude
                         : index == 3 ? bell[i]
                                      : 0.0;
        rays[i].edit(z);
    }
}

void mark(int from, int to, double a, double b) {
    for (int i = min(from, to); i <= max(from, to); ++i) {
        const double f = from == to ? 1.0 : (i - from) * 1.0 / (to - from);
        rays[i].edit(lerp(a, b, f));
    }
}
int bandAt(double x) const { return clamp(floorToInt((x - firstBar) / bar), 0, kRays - 1); }
void drawBars(const Pointer& p, bool first) {
    const int to = bandAt(p.x());
    const double z = erase ? 0.0 : clamp((baseY - p.y()) / (baseY - barTop), 0.0, 1.0);
    if (first) {
        remember();
        straight = p.shift();
        origin = straight && selected >= 0 ? selected : to;
        prior = straight && selected >= 0 ? saved[selected] : z;
        brush = origin;
    }
    if (straight) {
        for (int k = min(origin, brush); k <= max(origin, brush); ++k)
            if (k < min(origin, to) || k > max(origin, to)) rays[k].edit(saved[k]);
        mark(origin, to, prior, z);
    } else {
        mark(brush, to, prior, z);
        prior = z;
    }
    brush = to;
    selected = to;
}

void strike(int n, double y) {
    if (n == playing) return;
    if (n >= 0) playNote(n + 24, surface.keyboard.velocity(n, y), true);
    if (playing >= 0) playNote(playing + 24, 0.0, false);
    playing = n;
}

int curveAt(int which, double x, double y) const {
    const int i = 21 + which * 4;
    const double a = control(i).normalized(), d = control(i + 1).normalized();
    const double s = control(i + 2), r = control(i + 3).normalized();
    for (int j = 1; j < 5; ++j) {
        const double u = envX(which, j, a, d, r);
        const double v = envY(j, s);
        if (abs(u - x) < 8 && abs(v - y) < 8) return i + j - 1;
    }
    const int first = 43 + which * 3;
    if (x < envX(which, 1, a, d, r)) return first;
    if (x < envX(which, 2, a, d, r)) return first + 1;
    if (x < envX(which, 3, a, d, r)) return i + 2;
    return first + 2;
}

void locate(const Pointer& p) {
    const double x = p.x(), y = p.y();
    slot = -1;
    option = -1;
    handle = 0;
    hover = surface.field(x, y);
    if (clockOpen) {
        if (p.over(713, 22, 145, 189)) {
            clockRow = clamp(floorToInt((y - 22) / 27.0), 0, 6);
            hover = 150 + clockRow;
        } else
            hover = 0;
        return;
    }
    if (hover >= 38 && hover <= 41) option = surface.box[hover].option(x);
    if (hover != 0) return;
    if (p.over(firstBar, 82, bar * kRays, 151)) {
        hover = 100;
        slot = bandAt(x);
    } else if (p.over(702, 46, 396, 163))
        hover = 101;
    else if (p.over(firstBar - 4, 235, bar * kRays + 8, 19))
        hover = 102;
    else if (surface.keyboard.at(x, y) >= 0)
        hover = 103;
    else if (p.over(17, 426, 284, 77) || p.over(319, 426, 284, 77)) {
        handle = curveAt(x >= 319 ? 1 : 0, x, y);
        hover = handle;
    } else {
        for (int k = 0; k < 6; ++k)
            if (p.over(toolX(k), 14, 70, 29)) hover = 110 + k;
    }
}

void commitField() {
    const int id = entry.field;
    if (id > 0 && !entry.empty()) {
        const double value = entry.value();
        control(id).edit(percentField(id) ? value * .01 : value);
    }
    entry.start(0);
}

void nudge(int id, double delta, bool fineStep) {
    if (id < 1 || id > 48 || !live(id)) return;
    const Param& p = control(id);
    const double f = fineStep ? .1 : 1.0;
    if (id == 20 || id == 30 || (id >= 38 && id <= 42))
        p.edit(p.value() + sign(delta));
    else if (id == 15 || id == 16 || id == 8 || id == 33)
        p.edit(p.value() + delta * f);
    else if (id == 13 || id == 14 || id == 37)
        p.edit(p.value() + delta * f * .5);
    else if (id == 6)
        p.edit(p.value() + delta * f * .125);
    else
        p.editNormalized(p.normalized() + delta * f * .01);
}
void keyInput(const Pointer& p) {
    if (p.key("Escape")) {
        entry.start(0);
        focus = 0;
        selected = -1;
        clockOpen = false;
        return;
    }
    if (clockOpen) {
        if (p.key("Down") || p.key("Up")) clockRow = wrap(clockRow + (p.key("Down") ? 1 : -1), 7);
        if (p.key("Enter")) {
            sync.edit(clockRow);
            clockOpen = false;
        }
        return;
    }
    if (p.key("Tab")) {
        commitField();
        selected = -1;
        if (focus < 1 || focus > 37) focus = p.shift() ? 1 : 37;
        for (int n = 0; n < 37; ++n) {
            focus = wrap(focus - 1 + (p.shift() ? -1 : 1), 37) + 1;
            if (live(focus)) break;
        }
        entry.start(focus);
        return;
    }
    if (entry.field != 0) {
        if (p.key("Enter"))
            commitField();
        else
            entry.type(p, true, true);
        return;
    }
    if (p.key("u")) {
        pattern(5);
        return;
    }
    if (selected >= 0) {
        if (p.key("Left")) selected = wrap(selected - 1, kRays);
        if (p.key("Right")) selected = wrap(selected + 1, kRays);
        if (p.key("Up") || p.key("Down") || p.key("Delete")) {
            remember();
            const double amount = p.shift() ? .01 : .05;
            rays[selected].edit(p.key("Delete") ? 0.0
                                                : rays[selected] + amount * (p.key("Up") ? 1 : -1));
        }
        return;
    }
    if (focus > 0) {
        if (p.key("Enter") && focus <= 37)
            entry.start(focus);
        else if (p.key("Up") || p.key("Right"))
            nudge(focus, 1, p.shift());
        else if (p.key("Down") || p.key("Left"))
            nudge(focus, -1, p.shift());
        else if (p.key("Backspace"))
            control(focus).reset();
        else if (focus <= 37 && (p.digit() >= 0 || p.key("-") || p.key("."))) {
            entry.start(focus);
            entry.type(p, true, true);
        }
    }
}

void moveGraph(const Pointer& p) {
    const int id = drag;
    const double f = p.shift() ? .15 : 1.0;
    if (id >= 43) {
        const double direction = (id - 43) % 3 == 0 ? -1.0 : 1.0;
        position = clamp(position + direction * f * p.dy() / 95.0, 0.0, 1.0);
        control(id).editNormalized(position);
        return;
    }
    const int part = (id - 21) % 4;
    if (part != 2) {
        const double length = part == 0 ? 55.0 : part == 1 ? 62.0 : 76.0;
        position = clamp(position + p.dx() * f / length, 0.0, 1.0);
        control(id).editNormalized(position);
    }
    if (part == 1 || part == 2) {
        oldHold = clamp(oldHold - p.dy() * f / 59.0, 0.0, 1.0);
        control(id + 2 - part).editNormalized(oldHold);
    }
}
void moveSun(const Pointer& p) {
    if (p.shift()) {
        turn.editNormalized(turn.normalized() + .15 * p.dx() / (east - west));
        travel.editNormalized(travel.normalized() - .15 * p.dy() / (south - north));
    } else {
        if (!p.alt()) turn.editNormalized((p.x() - west) / (east - west));
        if (!p.ctrl()) travel.editNormalized((south - p.y()) / (south - north));
    }
}

void pointer(const Pointer& p) {
    surface.layout();
    const auto action = p.action();
    if (action == PointerAction::Key) {
        keyInput(p);
        return;
    }
    if (action == PointerAction::Blur || action == PointerAction::Leave) {
        hover = 0;
        handle = 0;
        slot = -1;
        if (action == PointerAction::Blur) {
            entry.start(0);
            clockOpen = false;
            drag = 0;
            playing = -1;
        }
        return;
    }
    locate(p);
    if (action == PointerAction::Wheel) {
        if (clockOpen)
            clockRow = wrap(clockRow + (p.wheel() > 0.0 ? -1 : 1), 7);
        else if (hover == 100 && slot >= 0) {
            remember();
            rays[slot].edit(rays[slot] + p.wheel() * (p.shift() ? .01 : .05));
        } else if (hover == 101) {
            nudge(p.ctrl() ? 18 : 17, p.wheel(), p.shift());
        } else if (hover == 102)
            nudge(20, p.wheel(), false);
        else
            nudge(hover, p.wheel(), p.shift());
        return;
    }
    if (action == PointerAction::Press) {
        commitField();
        drag = 0;
        focus = 0;
        if (clockOpen) {
            if (hover >= 150) sync.edit(clockRow);
            clockOpen = false;
            return;
        }
        if (hover >= 110 && hover < 116) {
            pattern(hover - 110);
            selected = -1;
            return;
        }
        if (hover != 100) selected = -1;
        if (hover == 100) {
            erase = p.alt();
            if (p.doubleClick()) {
                remember();
                rays[slot].reset();
                selected = slot;
                return;
            }
            drag = 100;
            drawBars(p, true);
            return;
        }
        if (hover == 101) {
            if (p.doubleClick()) {
                turn.reset();
                travel.reset();
                return;
            }
            drag = 101;
            moveSun(p);
            return;
        }
        if (hover == 102) {
            drag = 102;
            reach.edit(round((p.x() - firstBar) / bar));
            return;
        }
        if (hover == 103) {
            drag = 103;
            strike(surface.keyboard.at(p.x(), p.y()), p.y());
            return;
        }
        if (hover == 0 || !live(hover)) return;
        focus = hover;
        const Param& target = control(focus);
        if (p.doubleClick()) {
            target.reset();
            return;
        }
        if (focus == 42) {
            clockRow = sync.index();
            clockOpen = true;
            return;
        }
        if (option >= 0) {
            target.edit(option);
            return;
        }
        editGraph = handle > 0;
        drag = focus;
        position = target.normalized();
        moved = false;
        if (editGraph) {
            oldHold = focus <= 24 ? sustain.value() : hold.value();
        } else if (drag >= 34 && drag <= 37 && abs(p.y() - 589) < 13 && !p.shift()) {
            const Field& f = surface.box[drag];
            position = clamp((p.x() - f.x - 6) / (f.w - 12), 0.0, 1.0);
            target.editNormalized(position);
            moved = true;
        }
    } else if (action == PointerAction::Drag) {
        if (drag == 100)
            drawBars(p, false);
        else if (drag == 101)
            moveSun(p);
        else if (drag == 102)
            reach.edit(round((p.x() - firstBar) / bar));
        else if (drag == 103)
            strike(surface.keyboard.at(p.x(), p.y()), p.y());
        else if (drag > 0) {
            if (editGraph)
                moveGraph(p);
            else {
                const double delta =
                    drag >= 34 && drag <= 37 ? p.dx() / 86.0 : (p.dx() - p.dy()) / 154.0;
                position = clamp(position + (p.shift() ? .13 : 1.0) * delta, 0.0, 1.0);
                control(drag).editNormalized(position);
            }
            moved = true;
        }
    } else if (action == PointerAction::Release) {
        if (playing >= 0) strike(-1, p.y());
        if (!moved && !editGraph && drag >= 1 && drag <= 37) entry.start(drag);
        drag = 0;
    }
}
