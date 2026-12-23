// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void closeEdit() {
    focus = 0;
    grab = 0;
    moved = false;
    typed.start(0);
    digitsFor = -1;
    holding = -1;
}
void beginBars(int bank, int from) {
    typed.start(0);
    focus = 0;
    digitsFor = bank;
    place = from;
    for (int i = 0; i < 9; ++i) newBars[i] = pull(bank, i).index();
}
void finishBars() {
    if (digitsFor < 0) return;
    for (int i = 0; i < 9; ++i) pull(digitsFor, i).edit(newBars[i]);
    digitsFor = -1;
}
void finish() {
    const int id = typed.field;
    if (id > 0 && typed.length) control(id).edit(typed.value() / units(id));
    typed.start(0);
    finishBars();
}
void changeBars(int from, bool swap) {
    for (int i = 0; i < 9; ++i) {
        const int a = pull(from, i).index(), b = pull(1 - from, i).index();
        if (swap) pull(from, i).edit(b);
        pull(1 - from, i).edit(a);
    }
}
void listen(int bank) {
    routing.edit(0);
    blendAB.edit(bank);
}
void nudge(int id, int step, bool fine) {
    if (id <= 0 || id > 54) return;
    const Param& m = control(id);
    if (id >= 22)
        m.edit(m.index() + step);
    else if (id == 4 || id == 6 || id == 7)
        m.edit(m.value() * exp2((fine ? .1 : 1.) * step / 32.));
    else {
        const double delta = id == 18 || id == 12 ? .5 : 1.;
        m.edit(m.value() + step * delta * (fine ? .1 : 1.) / units(id));
    }
}
void fieldKey(const Pointer& p) {
    if (p.key("Enter")) {
        finishBars();
        return;
    }
    if (p.key("Backspace") || p.key("Left")) place = max(0, place - 1);
    if (p.key("Right")) place = min(8, place + 1);
    if (p.key("Home")) place = 0;
    if (p.key("End")) place = 8;
    if (p.key("Up")) newBars[place] = min(8, newBars[place] + 1);
    if (p.key("Down")) newBars[place] = max(0, newBars[place] - 1);
    if (p.key("Delete")) newBars[place] = 0;
    if (p.digit() < 0 || p.digit() > 8) return;
    newBars[place] = p.digit();
    ++place;
    if (place == 9) finishBars();
}
void nextField(int step) {
    finish();
    const int n = page == 2 ? 9 : 12;
    int index = step > 0 ? -1 : n;
    for (int i = 0; i < n; ++i)
        if (focus == (page == 2 ? pullID(2, i) : knob(page, i))) index = i;
    const int j = wrap(index + step, n);
    focus = page == 2 ? pullID(2, j) : knob(page, j);
}
void shortcut(const Pointer& p) {
    if (p.key("Escape") || p.key("h")) {
        closeEdit();
        guide = !guide && p.key("h");
        return;
    }
    if (guide) return;
    if (digitsFor >= 0) {
        if (p.key("Tab")) {
            const int j = 1 - digitsFor;
            finishBars();
            beginBars(j, 0);
        } else
            fieldKey(p);
        return;
    }
    if (p.key("Tab")) {
        nextField(p.shift() ? -1 : 1);
        return;
    }
    if (focus >= 23 && focus <= 40) {
        if (p.digit() >= 0 && p.digit() <= 8) {
            control(focus).edit(p.digit());
            return;
        }
        if (p.key("Left") || p.key("Right")) {
            focus = 23 + wrap(focus - 23 + (p.key("Left") ? -1 : 1), 18);
            return;
        }
    }
    if (focus > 0) {
        if (p.key("Up") || p.key("Down") || p.key("Left") || p.key("Right")) {
            finish();
            const bool bar = focus >= 23 && focus <= 40;
            const bool more = bar ? p.key("Down") : p.key("Up") || p.key("Right");
            nudge(focus, more ? 1 : -1, p.shift());
            return;
        }
        if (p.key("Delete")) {
            typed.start(0);
            control(focus).reset();
            return;
        }
        if ((focus <= 22 || focus >= 41) &&
            (typed.field || p.digit() >= 0 || p.key(",") || p.key(".") || p.key("-"))) {
            if (!typed.field) typed.start(focus);
            if (p.key("Enter"))
                finish();
            else if (p.digit() >= 0 || p.key("-") || p.key(".") || p.key(",") ||
                     p.key("Backspace")) {
                typed.type(p, true, false);
                return;
            }
        }
    }
    if (p.key("a") || p.key("b")) {
        finish();
        const int bank = p.key("a") ? 0 : 1;
        if (p.shift())
            listen(bank);
        else
            beginBars(bank, 0);
        return;
    }
    if (p.key("Space")) rotor.edit(rotor.index() == 2 ? 1 : 2);
    if (p.key("p")) rotor.edit(0);
    if (p.key("v") || p.key("c")) {
        finish();
        const int m = p.key("v") ? 1 : 4;
        const int current = scanner.index();
        scanner.edit(current >= m && current < m + 2 ? current + 1 : current == m + 2 ? 0 : m);
    }
    if (p.key("w")) {
        finish();
        closeEdit();
        page = page == 2 ? 0 : 2;
    }
}
void play(int which) {
    if (holding == which) return;
    if (holding >= 0) playNote(lowKey + holding, 0., false);
    holding = which;
    if (which >= 0) playNote(lowKey + which, keyboard.velocity(which, y), true);
}
void setBar(int bank, int i, double height, bool both) {
    const int bar = clamp(roundToInt((height - barY(0.)) / 18.5), 0, 8);
    pull(bank, i).edit(bar);
    if (both) pull(1 - bank, i).edit(bar);
}
void sweepBars(const Pointer& p) {
    const int bank = bankOf(grab);
    const int old = (grab - 23) % 9;
    const double origin = rankX(bank, 0);
    const double target = y + start;
    if (p.shift()) {
        setBar(bank, old, target, p.alt());
        return;
    }
    const int first = clamp(roundToInt((lastX - origin) / 43.), 0, 8);
    const int last = clamp(roundToInt((x - origin) / 43.), 0, 8);
    for (int i = min(first, last); i <= max(first, last); ++i) {
        if (i == first && i != last) continue;
        const double t = i == last ? 1. : clamp((rankX(bank, i) - lastX) / (x - lastX), 0., 1.);
        setBar(bank, i, lerp(lastY + start, target, t), p.alt());
    }
    lastX = x;
    lastY = y;
    focus = pullID(bank, last);
}
void press(const Pointer& p) {
    if (hover == 55 || guide) {
        guide = !guide;
        closeEdit();
        return;
    }
    if (digitsFor >= 0 && hover == 62 + digitsFor) {
        place = clamp(roundToInt((x - rack(digitsFor) - 119.5) / 19.2), 0, 8);
        return;
    }
    finish();
    closeEdit();
    if (!hover) return;
    if (hover >= 68) {
        for (int i = 0; i < 9; ++i) pull(2, i).edit(wireSet(hover - 68, i));
        return;
    }
    if (hover >= 66) {
        for (int i = 0; i < 9; ++i) {
            if (p.shift())
                pull(hover - 66, i).reset();
            else
                pull(hover - 66, i).edit(0);
        }
        return;
    }
    if (hover >= 64) {
        changeBars(hover - 64, p.shift());
        return;
    }
    if (hover >= 62) {
        beginBars(hover - 62, 0);
        return;
    }
    if (hover >= 60) {
        listen(hover - 60);
        return;
    }
    if (hover == 59) {
        layKeys();
        const int k = keyboard.at(x, y);
        if (p.shift()) {
            if (k >= 0) {
                routing.edit(1);
                splitKey.edit(lowKey + k);
            }
            return;
        }
        grab = 59;
        play(k);
        return;
    }
    if (hover >= 56) {
        page = hover - 56;
        return;
    }
    if (hover >= 50) {
        control(hover).edit(segment(hover));
        return;
    }
    focus = hover;
    const Param& m = control(focus);
    if (p.doubleClick()) {
        m.reset();
        return;
    }
    downX = x;
    downY = y;
    grab = focus;
    start = m.normalized();
    if (grab >= 23 && grab <= 40) {
        const double gap = barY(m.index()) - y;
        if (y < 151.) {
            grab = 0;
            return;
        }
        start = abs(gap) < 14. ? gap : 0.;
        lastX = x;
        lastY = y;
        if (start == 0.) sweepBars(p);
        return;
    }
    if (grab == 21 || grab == 22) {
        if (y >= 28. && !p.shift()) {
            m.editNormalized((x - 489.) / 244.);
            moved = true;
            start = m.normalized();
        }
    }
}
void drag(const Pointer& p) {
    if (grab == 0) return;
    if (grab == 59) {
        play(keyboard.at(x, y));
        return;
    }
    if (abs(x - downX) + abs(y - downY) > 2.) moved = true;
    if (!moved) return;
    if (grab >= 23 && grab <= 40) {
        sweepBars(p);
        return;
    }
    const double delta =
        grab == 21 || grab == 22 ? (x - downX) / 244. : (x - downX + downY - y) / 160.;
    control(grab).editNormalized(start + delta * (p.shift() ? .1 : 1.));
}
void pointer(const Pointer& p) {
    const PointerAction act = p.action();
    if (act == PointerAction::Blur) {
        closeEdit();
        return;
    }
    if (act == PointerAction::Key) {
        shortcut(p);
        return;
    }
    x = act == PointerAction::Leave ? -10. : p.x();
    y = p.y();
    hover = hit();
    if (act == PointerAction::Press) press(p);
    if (act == PointerAction::Drag) drag(p);
    if (act == PointerAction::Release) {
        if (grab == 59)
            play(-1);
        else if (grab > 0 && !moved && (grab <= 22 || grab >= 41))
            typed.start(grab);
        grab = 0;
    }
    if (act == PointerAction::Wheel && !guide) {
        finish();
        const int by = p.wheel() > 0. ? 1 : -1;
        nudge(hover, by, p.shift());
        if (hover >= 23 && hover < 41 && p.alt())
            nudge(pullID(1 - bankOf(hover), (hover - 23) % 9), by, false);
    }
}
