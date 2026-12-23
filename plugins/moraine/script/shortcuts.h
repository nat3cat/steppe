// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

bool percentEntry(int id) const {
    return id == 9 || id == 24 || id == 32 || id == 34 || id == 37 || id == 40 || id == 44 ||
           id == 46;
}
bool slider(int id) const { return (id >= 32 && id <= 37) || id >= 43; }
bool numeric(int id) const {
    return id == 8 || id == 9 || (id >= 13 && id <= 17) || (id >= 21 && id <= 25) ||
           (id >= 32 && id != 42);
}
void accept() {
    if (entry.field == 0) return;
    const int id = entry.field;
    const double value = entry.value();
    if (lit(id) && !entry.empty()) {
        if (id == 8)
            divide(roundToInt(clamp(value, 1.0, 32.0)));
        else if (id >= 13 && id <= 16)
            moveEdge(id - 13, enteringFrames ? value : value * sampleRate(), true);
        else
            control(id).edit(percentEntry(id) ? value * .01 : value);
    }
    entry.start(0);
}
void adjust(int id, double amount, bool fineMove, bool normalized) {
    if (!lit(id)) return;
    const Param& p = control(id);
    if (id == 8)
        divide(clamp(roundToInt(p.value() + amount), 1, 32));
    else if (id == 21 || id == 25)
        p.edit(p.value() + amount);
    else if (id == 22 || id == 23)
        p.edit(p.value() + amount * (fineMove ? .1 : 1.0));
    else if (id >= 13 && id <= 16)
        moveEdge(id - 13,
                 edge(id - 13) + amount * (fineMove ? 1.0 : max(1.0, (zoom.b - zoom.a) * .001)),
                 true);
    else if (id == 47)
        p.edit(p.value() + amount * (fineMove ? .1 : .5));
    else if (normalized)
        p.editNormalized(p.normalized() + amount * (fineMove ? .002 : .02));
}
void setNorm(int id, double value) {
    if (id >= 13 && id <= 16)
        moveEdge(id - 13, value * source.frames(), true);
    else if (id == 8)
        divide(roundToInt(1 + 31 * value));
    else
        control(id).editNormalized(value);
}
void keyPress(const Pointer& p) {
    if (p.key("Escape")) {
        menu = 0;
        guide = false;
        entry.start(0);
        focus = 0;
        target = -1;
        return;
    }
    if (menu > 0) {
        if (p.key("Up") || p.key("Down"))
            row = clamp(row + (p.key("Up") ? -1 : 1), 0, menu == 29 ? 7 : 5);
        if (p.key("Enter")) {
            if (row >= 0) control(menu).edit(row);
            menu = 0;
        }
        return;
    }
    if (focus > 0 && numeric(focus) &&
        (p.digit() >= 0 || p.key("-") || p.key(".") || entry.field > 0)) {
        if (entry.field == 0) {
            enteringFrames = focus >= 13 && focus <= 16 && sampleView();
            entry.start(focus);
        }
        if (p.key("Enter"))
            accept();
        else
            entry.type(p, true, true);
        return;
    }
    if (p.key("h")) guide = !guide;
    if (guide) return;
    if (p.key("r")) backwards.edit(backwards.on() ? 0 : 1);
    if (p.key("m")) engine.edit((engine.index() + 1) % 3);
    if (!source.loaded()) return;
    if (p.key("f")) zoom.set(0, source.frames());
    if (p.key("z")) zoom.set(inFrame(), outFrame() - inFrame());
    if (p.key("a")) autoKey();
    if (p.key("l") && map.index() == 0) join();
    if (p.key("s")) findHits();
    if (p.key("g")) divide(parts.index());
    if (p.key("Delete") || p.key("Backspace")) {
        if (target > 4)
            removeCut(target - 4);
        else if (target >= 0 && target <= 3)
            control(13 + target).reset();
    }
    const int arrow = p.key("Left") ? -1 : p.key("Right") ? 1 : 0;
    const int vertical = p.key("Up") ? 1 : p.key("Down") ? -1 : 0;
    if (focus > 0 && numeric(focus) && (arrow != 0 || vertical != 0))
        adjust(focus, arrow + vertical, p.shift(), true);
    else {
        if (vertical != 0) zoom.scale(vertical * 2, mouse >= west && mouse <= east ? mouse : 552.0);
        if (arrow != 0) {
            if (target >= 0)
                moveEdge(target, edge(target) + arrow * (p.shift() ? 10 : 1), true);
            else
                zoom.set(zoom.a + arrow * (zoom.b - zoom.a) * .1, zoom.b - zoom.a);
        }
    }
    if (p.key("Tab")) {
        const int size = map.index() == 1 ? parts.index() + 1 : looping() ? 4 : 2;
        int id = target > 4 ? target - 3 : target;
        if (id < 0) id = p.shift() ? 0 : size - 1;
        id = wrap(id + (p.shift() ? -1 : 1), size);
        target = map.index() == 1 && id > 1 ? id + 3 : id;
        focus = 0;
        if (edge(target) < zoom.a || edge(target) > zoom.b)
            zoom.set(edge(target) - .5 * (zoom.b - zoom.a), zoom.b - zoom.a);
    }
}
void audition(int number, double amount) {
    if (number == sounding) return;
    if (sounding >= 0) playNote(sounding, 0.0, false);
    sounding = number >= 0 && number < 128 ? number : -1;
    if (sounding >= 0) playNote(sounding, clamp(amount, .08, 1.0), true);
}
void pianoPress(double x, double y, bool rootEdit) {
    if (map.index() == 1) {
        const int piece =
            clamp(floorToInt(parts.index() * (x - west) / spanX), 0, parts.index() - 1);
        selected = piece;
        audition(piece + root.index(), .32 + (y - 641) / 72.0);
        return;
    }
    const int k = ui.piano.at(x, y);
    if (k < 0) return;
    if (rootEdit)
        root.edit(k + 24);
    else
        audition(k + 24, ui.piano.velocity(k, y));
}
