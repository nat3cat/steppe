// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void lockNote(int k, bool oscillator) {
    fixed.edit(clamp(k, 12, 108));
    if (!oscillator) course.edit(1);
}
void toggleLock() {
    if (course.index() == 1)
        course.edit(0);
    else
        lockNote(screen.valid() ? screen.target : fixed.index(), false);
}
void table() {
    temper = !temper;
    if (focus >= kFirstTrim) focus = 0;
}
void copyScale() {
    configure(grid);
    const bool erase = tuning.index() == 4;
    tuning.edit(4);
    for (int j = 0; j < 12; ++j)
        setting(kFirstTrim + j).edit(erase ? 0. : grid.adjust(j) - grid.adjust(69));
}
void finish() {
    const int id = entry.field;
    if (entry.length && active(id)) setting(id).edit(entry.value());
    entry.start(0);
}
void choose(int id, int i) {
    setting(id).edit(i);
    if (id == 5 && i == 4) temper = true;
}
double stepFor(int id) const { return id == 7 || id == 4 ? .1 : id == 3 ? 5. : id == 8 ? .5 : 1.; }
void adjust(int id, int direction, bool fine) {
    if (!active(id) || id == 12) return;
    const Param& v = setting(id);
    if (menuCount(id) > 0)
        choose(id, clamp(v.index() + direction, 0, menuCount(id) - 1));
    else if (id == 11)
        v.edit(v.index() + direction * (fine ? 12 : 1));
    else
        v.edit(v.value() + stepFor(id) * direction * (fine ? .1 : 1.));
}
bool numeric(int id) const { return active(id) && !menuCount(id) && id != 12; }
void forget() {
    menu = 0;
    grab = 0;
    focus = 0;
    entry.start(0);
}
void shortcut(const Pointer& p) {
    if (p.key("Escape") || p.key("h")) {
        guide = p.key("h") && !guide;
        forget();
        return;
    }
    if (guide) return;
    if (menu) {
        if (p.key("Up") || p.key("Down"))
            adjust(menu, p.key("Up") ? -1 : 1, false);
        else if (p.key("Enter") || p.key("Tab"))
            menu = 0;
        return;
    }
    if (p.key("Tab")) {
        finish();
        for (int j = 0; j < kLastTrim; ++j) {
            focus = wrap(focus + (p.shift() ? (focus > 0 ? -2 : -1) : 0), kLastTrim) + 1;
            if (numeric(focus)) break;
        }
        return;
    }
    if (p.key("Up") || p.key("Down")) {
        finish();
        adjust(active(focus) ? focus : 8, p.key("Up") ? 1 : -1, p.shift());
        return;
    }
    if (numeric(focus) &&
        (entry.field || p.digit() >= 0 || p.key("-") || p.key(".") || p.key(","))) {
        if (!entry.field) entry.start(focus);
        if (p.key("Enter"))
            finish();
        else
            entry.type(p, focus != 11, false);
        return;
    }
    if (p.key("Left") || p.key("Right")) {
        const int start = course.index() != 1 && screen.valid() ? screen.target : fixed.index();
        lockNote(start + (p.key("Left") ? -1 : 1) * (p.shift() ? 12 : 1), false);
    }
    if (p.key("t")) table();
    if (p.key("z")) narrow = !narrow;
    if (p.key("p")) paused = !paused;
    if (p.key("m")) monitor.edit(monitor.index() == 1 ? 0 : 1);
    if (p.key("c")) course.edit(0);
    if (p.key("Enter")) toggleLock();
    if (p.key("Delete") && active(focus)) setting(focus).reset();
}
void press(const Pointer& p) {
    finish();
    const int item = menuHit(), m = menu;
    forget();
    if (m) {
        if (item >= 0) choose(m, item);
        return;
    }
    if (over(946., 10., 44., 48.) || guide) {
        guide = !guide;
        return;
    }
    downX = x;
    downY = y;
    moved = false;
    if (over(88., 521., 98., 27.))
        course.edit(0);
    else if (over(775., 521., 214., 27.))
        table();
    else if (over(19., 69., 681., 197.))
        toggleLock();
    else if (temper && over(829., 272., 139., 26.))
        copyScale();
    else if (!temper && over(801., 272., 68., 26.))
        narrow = !narrow;
    else if (!temper && over(881., 272., 79., 26.))
        paused = !paused;
    else if (!temper && over(563., 303., 400., 121.))
        paused = !paused;
    else if (over(601., 12., 330., 44.))
        monitor.edit(floorToInt((x - 601.) / 82.5));
    else if (course.index() >= 2 && over(202., 521., 69. * strings(course.index()), 27.))
        lockNote(stringNote(course.index(), floorToInt((x - 202.) / 69.)), p.shift());
    else if (atKey(x, y)) {
        lockNote(atKey(x, y), p.shift());
        grab = p.shift() ? 26 : 25;
    } else if (active(pointed)) {
        focus = pointed;
        if (p.doubleClick()) {
            setting(focus).reset();
            return;
        }
        if (menuCount(focus) > 0)
            menu = focus;
        else {
            grab = focus;
            startValue = setting(focus).value();
        }
    }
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
    x = act == PointerAction::Leave ? -1. : p.x();
    y = p.y();
    pointed = fieldAt();
    if (act == PointerAction::Press) press(p);
    if (act == PointerAction::Wheel && !guide && !menu) {
        finish();
        if (over(18., 68., 683., 195.) || (!temper && over(563., 300., 400., 124.)))
            narrow = p.wheel() > 0.;
        else
            adjust(pointed, p.wheel() > 0. ? 1 : -1, p.shift());
    }
    if (act == PointerAction::Drag && grab) {
        if (grab > kLastTrim) {
            if (atKey(x, y)) lockNote(atKey(x, y), grab == 26);
        } else if (numeric(grab)) {
            const double delta = x - downX + downY - y;
            if (abs(delta) > 2.) moved = true;
            if (moved) {
                const double unit = grab >= kFirstTrim ? .5
                                    : grab == 11       ? .125
                                                       : stepFor(grab) * .25;
                const double q = startValue + delta * unit * (p.shift() ? .1 : 1.);
                setting(grab).edit(grab == 11 ? roundToInt(q) : q);
            }
        }
    }
    if (act == PointerAction::Release) {
        if (numeric(grab) && !moved) entry.start(grab);
        grab = 0;
    }
}
