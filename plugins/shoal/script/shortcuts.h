// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// A drag keeps offsets between linked zones. Typed values set a common target.
bool affected(int id, int i) const {
    if (id <= 8 || id == 16) return i == current;
    return linked[i] || i == current;
}
void put(int id, double v) {
    for (int i = 0; i < kZones; ++i)
        if (affected(id, i)) setting(id, i).edit(v);
}
void flip(int id) {
    const int k = setting(id, current).index();
    if (id == 11 || id == 12) {
        const int state = id == 11 ? 0 : 2;
        put(id, k == state ? 1 : state);
    } else
        put(id, k == 0 ? 1 : 0);
}
void adjust(int id, double steps, bool fine) {
    if (!enabled(id)) return;
    for (int i = 0; i < kZones; ++i) {
        if (!affected(id, i)) continue;
        const Param& p = setting(id, i);
        if (id == 3 || id == 10 || id == 13 || id == 18 || (id >= 34 && id != 38))
            p.edit(p.value() + steps);
        else if (id == 2 || id == 27)
            p.edit(p.value() + steps * (fine ? .01 : 1.0));
        else if (id == 8 || id == 25)
            p.edit(p.value() + steps * (fine ? .1 : .5));
        else if (id == 4)
            p.edit(p.value() + steps * (fine ? .1 : 1.0));
        else if (id >= 20 && id <= 23)
            p.edit(p.value() + steps * (fine ? 1.0 / max(1, fileAt(i).frames()) : .001));
        else if (id == 26 || id == 29 || id == 38)
            p.edit(p.value() + steps * (fine ? .01 : .05));
        else
            p.editNormalized(p.normalized() + steps * (fine ? .002 : .02));
    }
}
void accept() {
    const int id = value.field;
    if (id > 0 && enabled(id) && value.length > 0) {
        const bool pc = (id >= 20 && id <= 23) || id == 26 || id == 29 || id == 38;
        put(id, value.value() * (pc ? .01 : 1.0));
    }
    value.start(0);
}
void dismiss() {
    target = 0;
    menu = -1;
    focus = 0;
    edge = -1;
    lastPad = -1;
    value.start(0);
    audition(-1, 0.);
}
void shortcut(const Pointer& p) {
    if (p.key("Escape")) {
        if (menu < 0 && value.field == 0) guide = false;
        dismiss();
        return;
    }
    const int dx = p.key("Left") ? -1 : p.key("Right") ? 1 : 0;
    const int dy = p.key("Up") ? 1 : p.key("Down") ? -1 : 0;
    if (menu >= 0) {
        menu = clamp(menu + dx - 4 * dy, 0, 23);
        if (p.key("Enter")) {
            put(10, menu);
            menu = -1;
        }
        return;
    }
    if (p.key("Tab")) {
        accept();
        for (int i = 0; i < 44; ++i) {
            focus = (focus + (p.shift() ? 43 : 1)) % 44;
            if (numeric(focus) && enabled(focus)) break;
        }
        edge = -1;
        return;
    }
    if (numeric(focus) &&
        (p.digit() >= 0 || p.key("-") || p.key(".") || p.key(",") || value.field > 0)) {
        if (value.field == 0) value.start(focus);
        if (p.key("Enter"))
            accept();
        else
            value.type(p, true, true);
        return;
    }
    if (p.key("h")) guide = !guide;
    if (p.ctrl()) {
        if (p.key("a")) linked.fill(true);
        return;
    }
    if (p.key("r")) flip(15);
    if (p.key("m")) flip(11);
    if (p.key("s")) flip(12);
    if (p.key("f")) fitMap(false);
    if (p.key("a") && enabled(17)) tune();
    if (p.key("l") && enabled(19)) match();
    if (dx == 0 && dy == 0) return;
    if (numeric(focus))
        adjust(focus, dx + dy, p.shift());
    else if (edge >= 20 && dx != 0 && enabled(edge)) {
        const int n = fileAt(current).frames();
        slide(edge, boundary(edge, n) + dx * (p.shift() ? 10 : 1), true);
    } else {
        edge = -1;
        choose(clamp(current + dx + dy * 4, 0, kZones - 1), p.shift(), false);
    }
}
