// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void commitValue() {
    const int id = number.field;
    if (numeric(id) && active(id) && number.length > 0)
        control(id).edit(number.value() * (depth(id) || pct(id) ? .01 : 1.));
    number.start(0);
}
void nudge(int id, double step, bool fine) {
    if (id <= 0 || id > 29 || !active(id)) return;
    const Param& p = control(id);
    const double delta = step * (fine ? .1 : 1.);
    if (options(id) > 0 || toggleId(id))
        p.edit(p.value() + step);
    else if (id == 3 || id == 7)
        p.editNormalized(p.normalized() + .012 * delta);
    else {
        const double unit = pct(id) ? .01 : depth(id) ? .005 : angle(id) ? 1. : .5;
        p.edit(p.value() + delta * unit);
    }
}
void selectMic(int i) {
    focus = 0;
    grab = 0;
    chosen = i;
}
void invertParam(const Param& p) { p.edit(p.on() ? 0. : 1.); }
void cue(int j) {
    listen.edit(listen.index() == j ? 0 : j);
    if (j == 1 || j == 2) selectMic(j - 1);
}
void forget() {
    selectMic(-1);
    lock = -1;
    number.start(0);
}
void shortcut(const Pointer& p) {
    if (p.key("Escape")) {
        guide = false;
        forget();
        return;
    }
    if (p.key("h")) {
        guide = !guide;
        forget();
        return;
    }
    if (guide) return;
    if (p.key("Tab")) {
        commitValue();
        if (chosen >= 0)
            selectMic(1 - chosen);
        else {
            for (int j = 0; j < 30; ++j) {
                focus = (focus + (p.shift() ? 29 : 1)) % 30;
                if (numeric(focus) && active(focus)) break;
            }
        }
        return;
    }
    if (numeric(focus) &&
        (number.field || p.digit() >= 0 || p.key(".") || p.key(",") || p.key("-"))) {
        if (number.field == 0) number.start(focus);
        if (p.key("Enter"))
            commitValue();
        else
            number.type(p, true, true);
        return;
    }
    if (p.key("a")) cue(1);
    if (p.key("b")) cue(2);
    if (p.key("d")) cue(4);
    if (p.key("p")) latch();
    if (p.key("i")) invertParam(invert);
    if (p.key("l")) invertParam(align);
    const int dx = p.key("Right") ? 1 : p.key("Left") ? -1 : 0;
    const int dy = p.key("Up") ? 1 : p.key("Down") ? -1 : 0;
    if (dx == 0 && dy == 0) return;
    if (chosen >= 0) {
        const int id = micId(chosen);
        if (p.alt())
            nudge(id + 3, dx + dy, p.shift());
        else {
            if (dx != 0) nudge(id + 2, dx, p.shift());
            if (dy != 0) nudge(id + 1, -dy * axisFor(chosen), p.shift());
        }
    } else if (focus > 0)
        nudge(focus, dx + dy, p.shift());
}
void moveCapsule(int mic, double x, double y, bool fixX, bool fixY) {
    const int id = micId(mic);
    if (!fixX) control(id + 2).edit(.012 * pow(.8 / .012, clamp((x - faceX) / scaleX, 0., 1.)));
    if (!fixY) control(id + 1).edit(axisFor(mic) * (y - axisY) / scaleY);
}
void faderValue(int id, double norm, bool fine) {
    const bool centre = id == 25 || id == 26 || id == 4 || angle(id);
    control(id).editNormalized(centre && !fine && abs(norm - .5) < .022 ? .5 : norm);
}
void beginControl(const Pointer& p) {
    commitValue();
    forget();
    const int id = hover;
    const double x = p.x(), y = p.y();
    originX = x;
    originY = y;
    if (id == 33) {
        guide = !guide;
        return;
    }
    if (guide) {
        guide = false;
        return;
    }
    if (id == 30 || id == 32) {
        latch();
        return;
    }
    if (id == 34 || id == 35) {
        cue(id - 33);
        return;
    }
    if (id == 31 || id >= 37) {
        if (id == 31 && x < faceX - 20.) return;
        const int mic = id == 31 ? (y < axisY ? 0 : 1) : (id - 37) % 2;
        selectMic(mic);
        const int k = micId(mic);
        if (p.doubleClick()) {
            if (id < 39) {
                control(k + 1).reset();
                control(k + 2).reset();
            }
            control(k + 3).reset();
            return;
        }
        grab = id >= 39 || p.alt() ? mic + 39 : mic + 37;
        if (id == 31 && !p.alt()) moveCapsule(mic, x, y, false, false);
        startDepth = atX(mic);
        startRadius = atY(mic);
        startTilt = control(k + 3).value();
        if (p.alt()) lock = 2;
        return;
    }
    if (id <= 0 || id > 29 || !active(id)) return;
    const Param& u = control(id);
    if (toggleId(id)) {
        invertParam(u);
        return;
    }
    if (options(id) > 0) {
        const Region& rect = face.box[id];
        const int index =
            clamp(floorToInt(options(id) * (x - rect.x) / rect.w), 0, options(id) - 1);
        u.edit(index);
        if (id == 15 || id == 19) selectMic(id == 15 ? 0 : 1);
        if (id == 27 && (index == 1 || index == 2)) selectMic(index - 1);
        return;
    }
    focus = id;
    if (p.doubleClick()) {
        u.reset();
        return;
    }
    grab = id;
    origin = u.normalized();
    if ((id == 25 || id == 26) && !p.shift() && x >= railX(id) - 6 &&
        x <= railX(id) + railW(id) + 6) {
        origin = clamp((x - railX(id)) / railW(id), 0., 1.);
        faderValue(id, origin, false);
    }
}

void dragControl(const Pointer& p) {
    const double scale = p.shift() ? .15 : 1.;
    const double dx = (p.x() - originX) * scale, dy = (p.y() - originY) * scale;
    if (grab >= 37 && chosen >= 0) {
        const int i = chosen;
        if (grab >= 39) {
            const double side = axisFor(i);
            const double a =
                side * atan2(p.y() - startRadius, max(.001, p.x() - startDepth)) * 180. / pi;
            const double t = lock == 2 ? startTilt + side * dy * .6 : lerp(startTilt, a, scale);
            control(micId(i) + 3).edit(!p.shift() && abs(t) < 2. ? 0. : t);
        } else {
            if (p.ctrl() && lock < 0 && abs(dx) + abs(dy) > 1.) lock = abs(dx) > abs(dy) ? 0 : 1;
            moveCapsule(i, startDepth + dx, startRadius + dy, lock == 1, lock == 0);
        }
    } else if (numeric(grab) && active(grab)) {
        const double change = (grab == 25 || grab == 26) ? dx / railW(grab) : (dx - dy) / 170.;
        faderValue(grab, origin + change, p.shift());
    }
}

void pointer(const Pointer& p) {
    face.place();
    if (p.action() == PointerAction::Key) {
        shortcut(p);
        return;
    }
    if (p.action() == PointerAction::Blur || p.action() == PointerAction::Leave) {
        hover = 0;
        cursorX = -1.;
        cursorY = -1.;
        if (p.action() == PointerAction::Blur) forget();
        return;
    }
    cursorX = p.x();
    cursorY = p.y();
    hover = face.hit(cursorX, cursorY);
    if (hover == 31) {
        const int nearMic = closeTo(cursorX, cursorY);
        if (nearMic) hover = nearMic;
    }
    if (p.action() == PointerAction::Wheel && !guide) {
        commitValue();
        if (hover >= 37 || hover == 31) {
            const int mic = hover == 31 ? (cursorY < axisY ? 0 : 1) : (hover - 37) % 2;
            selectMic(mic);
            nudge(micId(mic) + 3, 2. * p.wheel(), p.shift());
        } else
            nudge(hover, p.wheel(), p.shift());
    }
    if (p.action() == PointerAction::Press) beginControl(p);
    if (p.action() == PointerAction::Drag) dragControl(p);
    if (p.action() == PointerAction::Release) grab = 0;
}
