// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

int hit(const Pointer& p) const {
    if (p.over(201, 34, 96, 26)) return 4;
    for (int i = 1; i <= 3; ++i)
        if (p.over(origin(i) - 12, 337, 232, 80)) return i;
    if (p.within(hinge(), jointY(), 12)) return 3;
    if (p.over(hinge() + 12, level(ceiling.value()) - 9, right - hinge(), 18)) return 2;
    if (p.over(left - 8, 82, lip - left + 15, foot - 72)) return 1;
    return 0;
}

void accept() {
    if (entry.field > 0 && entry.length > 0) control(entry.field).edit(entry.value());
    entry.start(0);
}
void change(int field, double steps, bool fine) {
    if (field == 4) {
        if (steps != 0.0) lookahead.edit(steps > 0.0 ? 1.0 : 0.0);
        return;
    }
    const auto& p = control(field);
    p.edit(p.value() + steps * (fine ? 0.01 : 0.1));
}
void key(const Pointer& p) {
    if (p.key("Escape")) {
        if (entry.field == 0) focused = 0;
        entry.start(0);
    } else if (p.key("Tab")) {
        accept();
        focused =
            focused == 0 ? (p.shift() ? 4 : 1) : 1 + wrap(focused - 1 + (p.shift() ? -1 : 1), 4);
    } else if (p.key("l") || (focused == 4 && (p.key("Enter") || p.key("Space")))) {
        accept();
        focused = 4;
        lookahead.edit(1 - lookahead.index());
    } else if (p.key("d") || p.key("c") || p.key("s")) {
        accept();
        focused = p.key("d") ? 1 : (p.key("c") ? 2 : 3);
    } else if (focused != 0) {
        if (p.key("Enter")) {
            if (entry.field == 0)
                entry.start(focused);
            else
                accept();
        } else if (p.key("Home") || p.key("Delete")) {
            entry.start(0);
            control(focused).reset();
        } else if (p.key("Up") || p.key("Down") || p.key("Right") || p.key("Left") ||
                   p.key("PageUp") || p.key("PageDown")) {
            accept();
            const double steps = p.key("PageUp")                 ? 10.0
                                 : p.key("PageDown")             ? -10.0
                                 : p.key("Up") || p.key("Right") ? 1.0
                                                                 : -1.0;
            change(focused, steps, p.shift());
        } else if (focused < 4 &&
                   (entry.field > 0 || p.digit() >= 0 || p.key("-") || p.key(".") || p.key(","))) {
            if (entry.field == 0) entry.start(focused);
            entry.type(p, focused != 3, false);
        }
    }
}

void press(const Pointer& p) {
    accept();
    focused = hovered;
    if (probe >= 0) {
        for (int i = 0; i < columns; ++i) {
            capturedIn[i] = inAt(i);
            capturedOut[i] = outAt(i);
        }
        inspecting = true;
        return;
    }
    if (focused == 0) return;
    if (focused == 4) {
        lookahead.edit(p.ctrl() || p.x() < 238.0 ? 0.0 : 1.0);
        return;
    }
    const auto& field = control(focused);
    if (p.doubleClick() || p.ctrl()) {
        field.reset();
        return;
    }
    held = focused;
    drawing = p.y() < 326.0;
    ruler = p.y() > 379.0 && !p.shift();
    if (ruler) field.editNormalized((p.x() - origin(held)) / 208.0);
}
void drag(const Pointer& p) {
    if (held == 0) return;
    const auto& field = control(held);
    const double fine = p.shift() ? 0.1 : 1.0;
    if (drawing) {
        const double horizontal = p.dx() * 42.0 / (lip - left);
        const double vertical = -p.dy() / 5.0;
        const double distance = held == 1   ? vertical - horizontal
                                : held == 2 ? vertical
                                            : -vertical - horizontal;
        field.edit(field.value() + fine * distance);
    } else if (ruler)
        field.editNormalized(field.normalized() + fine * p.dx() / 208.0);
    else
        field.edit(field.value() + fine * (p.dx() - p.dy()) * (held == 1 ? .1 : .05));
}

void pointer(const Pointer& p) {
    if (p.action() == PointerAction::Key) {
        key(p);
        return;
    }
    if (p.action() == PointerAction::Leave || p.action() == PointerAction::Blur) {
        hovered = 0;
        probe = -1;
        if (p.action() == PointerAction::Blur) {
            entry.start(0);
            focused = 0;
            held = 0;
            inspecting = false;
        }
        return;
    }
    hovered = hit(p);
    const bool overHistory = hovered == 0 && p.over(historyX, 85, right - historyX + 1, foot - 85);
    probe = inspecting || (held == 0 && overHistory)
                ? clamp(roundToInt((p.x() - historyX) / 2.0), 0, columns - 1)
                : -1;
    if (p.action() == PointerAction::Press)
        press(p);
    else if (p.action() == PointerAction::Drag)
        drag(p);
    else if (p.action() == PointerAction::Release) {
        held = 0;
        inspecting = false;
    } else if (p.action() == PointerAction::Wheel && hovered > 0) {
        accept();
        focused = hovered;
        change(hovered, p.wheel(), p.shift());
    }
}
