// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void forget() {
    focus = 0;
    grab = 0;
    axis = 0;
    moved = false;
    typed.start(0);
}
void finish() {
    const int id = typed.field;
    if (id >= 6 && id <= 29 && typed.length) control(id).edit(typed.value() / units(id));
    typed.start(0);
}
void nudge(int id, double step, bool fine) {
    if (id < 1 || id > 29) return;
    const Param& p = control(id);
    if (id < 6) {
        p.edit(p.index() + step);
        return;
    }
    const double tick = step * (fine ? .1 : 1.);
    if (logarithmic(id))
        p.edit(p.value() * exp2(tick / 36.));
    else if (pct(id))
        p.edit(p.value() + tick * .01);
    else if (id == 23 || id == 26)
        p.edit(p.value() + tick * .02);
    else if (id == 9 || id == 15)
        p.edit(p.value() + tick * .005);
    else if (id == 29)
        p.edit(p.value() + tick * .5);
    else
        p.edit(p.value() + tick * 2.);
}
void shortcut(const Pointer& p) {
    if (p.key("Escape") || p.key("h")) {
        guide = p.key("h") && !guide;
        forget();
        return;
    }
    if (guide) return;
    if (p.key("Tab")) {
        finish();
        if (focus < 6 || focus > 29)
            focus = p.shift() ? 29 : 6;
        else
            focus = 6 + wrap(focus - 6 + (p.shift() ? -1 : 1), 24);
        return;
    }
    if (focus >= 6 && focus <= 29) {
        if (p.key("Up") || p.key("Down") || p.key("Left") || p.key("Right")) {
            finish();
            nudge(focus, p.key("Up") || p.key("Right") ? 1. : -1., p.shift());
            return;
        }
        if (p.key("Delete")) {
            typed.start(0);
            control(focus).reset();
            return;
        }
        if (typed.field || p.digit() >= 0 || p.key(".") || p.key(",") || p.key("-")) {
            if (!typed.field) typed.start(focus);
            if (p.key("Enter"))
                finish();
            else
                typed.type(p, true, true);
            return;
        }
    }
    if (p.key("Space")) speed.edit(speed.index() == 2 ? 1 : 2);
    if (p.key("s")) speed.edit(1);
    if (p.key("f")) speed.edit(2);
    if (p.key("p")) speed.edit(0);
    if (p.key("r")) direction.edit((direction.index() + 1) % 4);
    if (p.key("b")) listen.edit(0);
    if (p.key("t")) listen.edit(listen.index() == 1 ? 0 : 1);
    if (p.key("d")) listen.edit(listen.index() == 2 ? 0 : 2);
}
void pose(const Pointer& p) {
    const bool mic = grab < 33;
    const int i = which;
    const double change = radial(x, y, i) - radial(downX, downY, i);
    const double a = bearing(x, y, i);
    const double first = bearing(downX, downY, i);
    const double diff = a - first;
    const double delta = diff - 360. * floor((diff + 180.) / 360.);
    if (axis == 0 && p.ctrl() && moved) axis = abs(change) > abs(delta) * 1.7 ? 1 : 2;
    if (!p.ctrl()) axis = 0;
    if (mic) {
        const double rad = p.shift() ? micSpan(start) + .1 * change : radial(x, y, i);
        const double angleNow =
            p.shift() ? start2 + .2 * delta * (downX < axle(i) ? -1. : 1.) : 2. * min(a, 360. - a);
        if (axis != 2 && !p.alt())
            distance.edit(.36 * pow(3. / .36, clamp((rad - 105.) / 37., 0., 1.)));
        if (axis != 1) angle.edit(angleNow);
    } else {
        const double addr = start2 + .1 * delta;
        const double radius = p.shift() ? sweepSize(start) + .1 * change : radial(x, y, i);
        if (axis != 2 && !p.alt()) control(9 + 6 * i).edit((radius - 33.) / 173.);
        if (axis != 1) control(10 + 6 * i).edit(p.shift() ? addr - 360. * floor(addr / 360.) : a);
    }
}
void press(const Pointer& p) {
    finish();
    forget();
    if (hover == 30 || guide) {
        guide = !guide;
        return;
    }
    if (!hover) return;
    downX = x;
    downY = y;
    if (hover < 6) {
        control(hover).edit(sectionAt(hover));
        return;
    }
    grab = hover;
    if (grab >= 31) {
        which = (grab - 31) % 2;
        const int field = grab < 33 ? 23 : 9 + 6 * which;
        if (p.doubleClick()) {
            control(field).reset();
            control(field + 1).reset();
            grab = 0;
            return;
        }
        start = control(field).value();
        start2 = control(field + 1).value();
        if (grab >= 33 && p.alt()) control(4 + which).edit(1);
        if (!p.ctrl()) pose(p);
        return;
    }
    focus = grab;
    if (p.doubleClick()) {
        control(focus).reset();
        grab = 0;
        return;
    }
    if (grab < 18) {
        const int shaft = grab < 12 ? 0 : 1;
        const int j = grab - 6 - shaft * 6;
        if (y >= stripY(j) + 21. && !p.shift()) {
            control(grab).editNormalized((x - stripX(shaft) - 9.) / 157.);
            moved = true;
        }
    }
    start = control(grab).normalized();
}
void moveControl(const Pointer& p) {
    if (!grab) return;
    if (hypot(x - downX, y - downY) > 2.) moved = true;
    if (!moved) return;
    if (grab >= 31) {
        pose(p);
        return;
    }
    const double d = grab < 18 ? (x - downX) / 157. : (x - downX + downY - y) / 160.;
    const double next = start + d * (p.shift() ? .1 : 1.);
    const bool snap = grab == 27 || grab == 29;
    const double target = grab == 27 ? .5 : 30. / 42.;
    control(grab).editNormalized(snap && !p.shift() && abs(next - target) < .013 ? target : next);
}
void pointer(const Pointer& p) {
    const PointerAction act = p.action();
    if (act == PointerAction::Blur) {
        forget();
        return;
    }
    if (act == PointerAction::Key) {
        shortcut(p);
        return;
    }
    x = act == PointerAction::Leave ? -100. : p.x();
    y = p.y();
    hover = hit();
    if (act == PointerAction::Press) press(p);
    if (act == PointerAction::Drag) moveControl(p);
    if (act == PointerAction::Release) {
        if (grab >= 6 && grab <= 29 && !moved) typed.start(grab);
        grab = 0;
    }
    if (act == PointerAction::Wheel && !guide) {
        finish();
        const int id = hover < 31   ? hover
                       : hover < 33 ? (p.alt() ? 24 : 23)
                                    : (p.alt() ? 10 : 9) + 6 * (hover - 33);
        nudge(id, p.wheel() > 0. ? 1. : -1., p.shift());
    }
}
