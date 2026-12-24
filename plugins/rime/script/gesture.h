// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

// The plate is both an X/Y controller and a key. Only the two
// narrow rulers change a single coordinate. Holding Alt auditions
// the current settings without disturbing the contact.
PianoKeys piano;
int hover = -1, dragging = -1, held = -1, aimed = -1, chosen = 60;
bool spare = false;
double crossX = 0.0, crossY = 0.0;

void editor(Editor& e) {
    e.size(960, 626);
    e.keyInput();
}

void lay() {
    piano.lay(36, 61, 193.0, 941.0, 0.613);
    piano.top = 555.0;
    piano.bottom = 611.0;
    piano.blackLength = 34.8;
}

const Param& control(int id) {
    if (id == 0) return speed;
    if (id == 1) return ribbon;
    if (id == 2) return stroke;
    if (id == 3) return motion;
    if (id == 4) return colour;
    if (id == 5) return grain;
    if (id == kFlex) return flex;
    if (id == kRing) return ring;
    if (id == kCatch) return damping;
    if (id == kSpace) return space;
    if (id == kTuning) return tuning;
    if (id == kWidth) return width;
    if (id == kOutput) return volume;
    if (id == kPoint) return point;
    if (id == kPressure) return pressure;
    if (id == kReturn) return alternate;
    if (id < kSurface) return pitch;
    if (id < kTool) return surface;
    return tool;
}

bool active(int id) { return !((id < 3 || id == kReturn) && tool.index() == 3); }
double row(int id) {
    if (id < kFlex) return 119.0 + 34.0 * id;
    if (id == kTuning) return 472.0;
    if (id == kWidth) return 506.0;
    if (id == kOutput) return 34.0;
    return 505.0;
}
double slider(int id) { return id == kPoint ? 270.0 : 727.0; }
double spanOf(int id) { return id == kPoint ? 294.0 : 146.0; }
double dial(int id) { return 690.5 + 73.0 * (id - kFlex); }
double tag(int id) {
    return id < kTool ? 105.0 + 46.0 * (id - kSurface) : 332.0 + 47.0 * (id - kTool);
}

int find(const Pointer& p) {
    if (p.over(187, 550, 760, 66)) return kPiano;
    if (p.over(16, 556, 155, 53)) return kListen;
    if (p.over(824, 73, 122, 31)) return kReturn;
    for (int i = 0; i < 3; ++i)
        if (p.over(192 + 86 * i, 16, 86, 36)) return kPitch + i;
    for (int id = kSurface; id < kPlate; ++id)
        if (p.over(14, tag(id), 159, 43)) return id;
    for (int id = 0; id < kPressure; ++id) {
        if (id >= kFlex && id <= kSpace) {
            if (p.over(dial(id) - 35, 337, 70, 106)) return id;
        } else if (p.over(id == kPoint ? 207 : 653, row(id) - 16, id == kPoint ? 418 : 293, 32))
            return id;
    }
    if (p.over(200, 111, 23, 377) || p.over(203, 78, 127, 28)) return kPressure;
    if (p.over(225, 111, 398, 377)) return kPlate;
    return -1;
}

void finish() {
    if (held >= 0) playNote(held, 0.0, false);
    held = -1;
}

void strike(int key, double vel) {
    if (key == held) return;
    finish();
    if (key < 0) return;
    held = key;
    chosen = key;
    playNote(held, vel, true);
}

void keyboard(const Pointer& p) {
    if (p.key("Escape")) {
        finish();
        dragging = -1;
        return;
    }
    if (p.ctrl() || p.alt()) return;
    if (p.digit() >= 1 && p.digit() <= 4) {
        if (p.shift())
            surface.edit(p.digit() - 1);
        else
            tool.edit(p.digit() - 1);
    }
    const double by = p.shift() ? 0.002 : 0.02;
    if (p.key("Left")) point.editNormalized(point.normalized() - by);
    if (p.key("Right")) point.editNormalized(point.normalized() + by);
    if (p.key("Up")) pressure.editNormalized(pressure.normalized() + by);
    if (p.key("Down")) pressure.editNormalized(pressure.normalized() - by);
    if (p.key("r") && active(kReturn)) alternate.edit(alternate.on() ? 0.0 : 1.0);
    if (p.key("Home")) {
        pressure.reset();
        point.reset();
    }
}

// Compress the square towards the four corners of the plate.
// Each coordinate still reaches both extremes, including both at
// once. The inverse comes from subtracting the squared equations.
double stampX(double u, double v) { return 416.0 + 174.0 * u * sqrt(1.0 - 0.5 * v * v); }
double stampY(double u, double v) { return 299.0 - 174.0 * v * sqrt(1.0 - 0.5 * u * u); }

double contactAt(double x, double y, bool horizontal) {
    const double a = x - 416.0, b = 299.0 - y;
    const double norm = max(174.0, sqrt(a * a + b * b));
    const double u = (horizontal ? a : b) / norm;
    const double v = (horizontal ? b : a) / norm;
    const double m = 2.0 + u * u - v * v;
    const double n = 2.0 * sqrt(2.0) * u;
    return clamp(0.5 + 0.25 * (sqrt(max(0.0, m + n)) - sqrt(max(0.0, m - n))), 0.0, 1.0);
}

void pointer(const Pointer& p) {
    const PointerAction action = p.action();
    if (action == PointerAction::Key) {
        keyboard(p);
        return;
    }
    if (action == PointerAction::Blur || action == PointerAction::Release) {
        finish();
        dragging = -1;
        if (action == PointerAction::Blur) {
            hover = -1;
            aimed = -1;
            return;
        }
    }
    if (action == PointerAction::Leave) {
        hover = -1;
        aimed = -1;
        return;
    }

    lay();
    aimed = piano.at(p.x(), p.y());
    hover = find(p);
    const double placeX = contactAt(p.x(), p.y(), true);
    const double placeY = contactAt(p.x(), p.y(), false);
    crossX = stampX(2.0 * placeX - 1.0, 2.0 * placeY - 1.0);
    crossY = stampY(2.0 * placeX - 1.0, 2.0 * placeY - 1.0);
    if (action == PointerAction::Wheel && hover >= 0) {
        const double delta = p.wheel() * (p.shift() ? 0.0025 : 0.025);
        if (hover == kPlate) {
            if (p.alt())
                point.editNormalized(point.normalized() + delta);
            else
                pressure.editNormalized(pressure.normalized() + delta);
        } else if (hover > kPlate)
            chosen = clamp(chosen + (p.wheel() > 0 ? 1 : -1), 36, 96);
        else if (active(hover)) {
            const Param& a = control(hover);
            if (hover < kReturn)
                a.editNormalized(a.normalized() + delta);
            else
                a.edit(a.index() + (p.wheel() > 0 ? 1 : -1));
        }
        return;
    }
    if (action == PointerAction::Press) {
        finish();
        dragging = -1;
        if (hover < 0 || !active(hover)) return;
        if (hover == kReturn)
            alternate.edit(alternate.on() ? 0.0 : 1.0);
        else if (hover >= kPitch && hover < kSurface)
            pitch.edit(hover - kPitch);
        else if (hover >= kSurface && hover < kTool)
            surface.edit(hover - kSurface);
        else if (hover >= kTool && hover < kPlate)
            tool.edit(hover - kTool);
        else if (hover >= kPlate) {
            dragging = hover;
            spare = p.alt();
            if (hover == kPlate && !spare) {
                point.editNormalized(placeX);
                pressure.editNormalized(placeY);
            }
            if (hover != kPiano) strike(chosen, 0.876);
        } else {
            const Param& a = control(hover);
            if (p.doubleClick()) {
                a.reset();
                return;
            }
            dragging = hover;
            if (!p.shift() && hover == kPressure && p.y() >= 111)
                a.editNormalized((480.0 - p.y()) / 362.0);
            if (!p.shift() && hover != kPressure && (hover < kFlex || hover > kSpace)) {
                const double where = p.x() - slider(hover);
                if (where >= -4.0 && where < spanOf(hover) + 4.0 &&
                    abs(where - spanOf(hover) * a.normalized()) > 6.0)
                    a.editNormalized(where / spanOf(hover));
            }
        }
    }
    if (dragging == kPiano && (action == PointerAction::Press || action == PointerAction::Drag)) {
        if (aimed < 0)
            finish();
        else
            strike(36 + aimed, piano.velocity(aimed, p.y()));
    }
    if (action != PointerAction::Drag) return;
    const double fine = p.shift() ? 0.1 : 1.0;
    if (dragging == kPlate && !spare) {
        const double prevX = p.x() - p.dx(), prevY = p.y() - p.dy();
        point.editNormalized(point.normalized() + fine * (placeX - contactAt(prevX, prevY, true)));
        pressure.editNormalized(pressure.normalized() +
                                fine * (placeY - contactAt(prevX, prevY, false)));
    } else if (dragging >= 0 && dragging < kReturn) {
        const Param& a = control(dragging);
        const double amount = dragging == kPressure ? -p.dy() / 362.0
                                                    : (dragging >= kFlex && dragging <= kSpace
                                                           ? (p.dx() - p.dy()) / 149.0
                                                           : (p.dx() - p.dy()) / spanOf(dragging));
        a.editNormalized(a.normalized() + amount * fine);
    }
}
