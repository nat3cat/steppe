// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void shape(int id) {
    Array<double, 2> xy;
    for (int i = 0; i < points; ++i) {
        if (id == 39 || id == 31) {
            path[i].left.reset();
            path[i].right.reset();
        } else {
            if (id == 37) {
                xy[0] = curve.y[i];
                xy[1] = curve.x[i];
            } else if (id == 38) {
                xy[0] = curve.x[(points - i) % points];
                xy[1] = curve.y[(points - i) % points];
            } else
                shapePoint(id - 31, i, xy);
            path[i].left.edit(xy[0]);
            path[i].right.edit(xy[1]);
        }
    }
}
void joinDots() {
    if (!sketch.close()) return;
    const double total = sketch.length[sketch.n - 1];
    int j = 1;
    for (int i = 0; i < points; ++i) {
        const double length = i * total / points;
        while (j < sketch.n - 1 && sketch.length[j] < length) ++j;
        const double s =
            (length - sketch.length[j - 1]) / max(.000001, sketch.length[j] - sketch.length[j - 1]);
        path[i].left.edit(lerp(sketch.u[j - 1], sketch.u[j], s));
        path[i].right.edit(lerp(sketch.v[j - 1], sketch.v[j], s));
    }
}
int laneKnot(double x) const { return clamp(roundToInt((x - waveX) * points / waveW), 0, points); }
void paintLane(double x, double y, bool both) {
    const int j = laneKnot(x), c = held - 52, from = laneKnot(prevX);
    for (int k = min(j, from); k <= max(j, from); ++k) {
        const double pos = waveX + k * waveW / points;
        // Interpolate at the instant the stroke crosses this knot.
        // Later mouse events in the same cell must not move it again.
        const bool vertical =
            abs(x - prevX) < .01 || (k == laneKnot(pressX) && abs(x - pressX) < 5.);
        const double s = vertical ? 1. : (pos - prevX) / (x - prevX);
        if (s < 0. || (s > 1. && k != j)) continue;
        const double z = clamp((laneY(c) - lerp(prevY, y, min(1., s))) / swingY, -1., 1.);
        if (c == 0 || both) path[k % points].left.edit(z);
        if (c == 1 || both) path[k % points].right.edit(z);
    }
    selected = j % points;
    prevX = x;
    prevY = y;
}
void shiftStart(double x, bool snap) {
    const double a = clamp((x - waveX) / waveW, 0., 1.);
    start.edit(snap ? roundToInt(a * points) * 30. : a * 360.);
}
void applyValue() {
    const int id = value.field;
    if (numeric(id) && active(id) && value.length > 0)
        control(id).edit(value.value() * (percentage(id) ? .01 : 1.));
    value.start(0);
}
void stepValue(int id, double n, bool fine) {
    if (!active(id)) return;
    const Param& p = control(id);
    const double u = n * (fine ? .1 : 1.);
    if (id == 1 || id == 2 || id == 7 || id == 12 || id == 19 || id == 21)
        p.edit(p.value() + n);
    else if (percentage(id))
        p.edit(p.value() + u * .01);
    else if (id == 4 || id == 8 || id == 24)
        p.edit(p.value() + u * (fine ? 1. : 3.));
    else if (id == 14 || id == 15 || id == 10 || id == 11 || id == 18 || id == 20)
        p.edit(p.value() + u * .1);
    else if (id == 29)
        p.edit(p.value() + u * .5);
    else if (numeric(id))
        p.editNormalized(p.normalized() + .013 * u);
}
void forget() {
    menu = -1;
    held = 0;
    selected = -1;
    focus = 0;
    axis = -1;
    value.start(0);
}
void shortcut(const Pointer& p) {
    const int dx = p.key("Left") ? -1 : p.key("Right") ? 1 : 0;
    const int dy = p.key("Down") ? -1 : p.key("Up") ? 1 : 0;
    if (p.key("Escape")) {
        if (menu < 0 && value.field == 0) guide = false;
        forget();
        return;
    }
    if (menu >= 0) {
        menu = clamp(menu + dx - 3 * dy, 0, 14);
        if (p.key("Enter")) {
            grid.edit(menu);
            menu = -1;
        }
        return;
    }
    if (p.key("Tab")) {
        applyValue();
        if (selected >= 0)
            selected = (selected + (p.shift() ? points - 1 : 1)) % points;
        else {
            for (int i = 0; i <= 29; ++i) {
                focus = (focus + (p.shift() ? 29 : 1)) % 30;
                if (numeric(focus) && active(focus)) break;
            }
        }
        nearby = -1;
        return;
    }
    if (numeric(focus) &&
        (p.digit() >= 0 || p.key("-") || p.key(".") || p.key(",") || value.field > 0)) {
        if (value.field == 0) value.start(focus);
        if (p.key("Enter"))
            applyValue();
        else
            value.type(p, true, true);
        return;
    }
    if (p.key("h")) guide = !guide;
    if (guide) return;
    if (p.key("r")) shape(38);
    if (p.key("x")) shape(37);
    if (p.key("p")) grid.edit(grid.index() == 14 ? 0 : 14);
    if (p.key("i")) invert.edit(invert.on() ? 0. : 1.);
    if (p.key("Delete") || p.key("Backspace")) {
        if (selected >= 0) {
            path[selected].left.reset();
            path[selected].right.reset();
        } else if (numeric(focus))
            control(focus).reset();
    }
    if (dx == 0 && dy == 0) return;
    if (selected >= 0) {
        const double step = p.shift() ? .0025 : .025;
        path[selected].left.edit(path[selected].left.value() + dx * step);
        path[selected].right.edit(path[selected].right.value() + dy * step);
        nearby = -1;
    } else if (numeric(focus))
        stepValue(focus, dx + dy, p.shift());
    else
        selected = 0;
}
void setDrag(int id, double v, bool fine) {
    // For a through-zero null, a pixel either side of the centre
    // must still give the exact half blend and zero offset.
    const double home = id == 14 ? 7.75 / 21.75 : .5;
    if (!fine && (id == 14 || id == 23 || id == 24 || id == 28) && abs(v - home) < .012) {
        control(id).edit(id == 28 ? .5 : .0);
        return;
    }
    control(id).editNormalized(v);
}
void startControl(int id, const Pointer& p) {
    const BoxArea& b = face.box[id];
    if (!active(id)) return;
    if (id == 1 || id == 7 || id == 21)
        control(id).edit(b.index(p.x(), id == 1 ? 4 : 3));
    else if (id == 2)
        menu = grid.index();
    else if (id == 16 || id == 27 || id == 40)
        control(id).edit(control(id).on() ? 0. : 1.);
    else if (id == 30)
        guide = !guide;
    else if (id >= 31)
        shape(id);
    else if (numeric(id)) {
        focus = id;
        if (p.doubleClick()) {
            control(id).reset();
            return;
        }
        held = id;
        initialValue = control(id).normalized();
        if (id == 28 && !p.shift() && p.y() > b.y + 27) {
            initialValue = clamp((p.x() - b.x - 18.) / (b.w - 36.), 0., 1.);
            setDrag(28, initialValue, false);
        }
    }
}
void pointer(const Pointer& p) {
    face.place(mode.index());
    curve.build(path);
    if (p.action() == PointerAction::Key) {
        shortcut(p);
        return;
    }
    if (p.action() == PointerAction::Blur || p.action() == PointerAction::Leave) {
        pointerX = -1.;
        pointerY = -1.;
        hover = 0;
        nearby = -1;
        if (p.action() == PointerAction::Blur) forget();
        return;
    }
    const double x = p.x(), y = p.y();
    pointerX = x;
    pointerY = y;
    hover = face.hit(x, y);
    nearby = guide ? -1 : matchKnot(x, y);
    const bool lanes = p.over(waveX - 9., 79, waveW + 18, 124);
    if (lanes) nearby = laneKnot(x) % points;
    if (menu >= 0) {
        const bool over = p.over(495, 310, 327, 155);
        if (over) menu = clamp(floorToInt((x - 495) / 109) + 3 * floorToInt((y - 310) / 31), 0, 14);
        if (p.action() == PointerAction::Press) {
            if (over) grid.edit(menu);
            menu = -1;
        }
        return;
    }
    if (p.action() == PointerAction::Wheel) {
        applyValue();
        if (lanes)
            stepValue(4, p.wheel() * 2., p.shift());
        else if (hover > 0 && hover < 30)
            stepValue(hover, p.wheel(), p.shift());
        return;
    }
    if (p.action() == PointerAction::Press) {
        applyValue();
        focus = 0;
        held = 0;
        selected = -1;
        axis = -1;
        pressX = x;
        pressY = y;
        prevX = x;
        prevY = y;
        if (guide && p.over(20, 74, 446, 458)) {
            guide = false;
            return;
        }
        if (hover > 0) {
            startControl(hover, p);
            return;
        }
        if (p.over(waveX - 9., 203, waveW + 18., 22) || (lanes && p.alt())) {
            held = 54;
            if (p.alt()) grid.edit(14);
            shiftStart(x, p.shift());
        } else if (lanes) {
            selected = laneKnot(x) % points;
            held = y < 143 ? 52 : 53;
            if (p.doubleClick()) {
                if (held == 52)
                    path[selected].left.reset();
                else
                    path[selected].right.reset();
                held = 0;
            } else
                paintLane(x, y, p.ctrl());
        } else if (nearby >= 0 && !p.alt()) {
            selected = nearby;
            if (p.doubleClick()) {
                path[selected].left.reset();
                path[selected].right.reset();
            } else {
                held = 50;
                prevX = curve.x[selected];
                prevY = curve.y[selected];
            }
        } else if (p.over(cx - radius - 5, cy - radius - 5, 2 * radius + 10, 2 * radius + 10)) {
            if (p.doubleClick())
                shape(39);
            else {
                held = 51;
                sketch.n = 0;
                sketch.append(x, y);
            }
        }
    } else if (p.action() == PointerAction::Drag) {
        const double dx = x - pressX, dy = y - pressY;
        if (held == 50 && selected >= 0) {
            if (axis < 0 && dx * dx + dy * dy >= 4.) axis = abs(dx) > abs(dy) ? 0 : 1;
            const double distance = radius * (p.ctrl() ? 5. : 1.);
            path[selected].left.edit(prevX + (p.shift() && axis == 1 ? .0 : dx / distance));
            path[selected].right.edit(prevY - (p.shift() && axis == 0 ? .0 : dy / distance));
            nearby = selected;
        } else if (held == 51)
            sketch.append(x, y);
        else if (held == 52 || held == 53)
            paintLane(x, y, p.ctrl());
        else if (held == 54)
            shiftStart(x, p.shift());
        else if (numeric(held)) {
            const double size = held == 28 ? face.box[held].w - 36. : 193.;
            const double delta = (dx / size - dy / 193.) * (p.shift() ? .1 : 1.);
            setDrag(held, initialValue + delta, p.shift());
        }
    } else if (p.action() == PointerAction::Release) {
        if (held == 51) joinDots();
        held = 0;
    }
}
