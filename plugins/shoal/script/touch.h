// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio

void labels(Canvas& g) const {
    const Array<const char*, 24> titles = {"Slot",   "Kick", "Rim",   "Snare", "Clap",  "Tom",
                                           "Wood",   "Hat",  "Open",  "Tip",   "Bell",  "Beads",
                                           "Shaker", "Drop", "Air",   "Metal", "Crash", "Pan",
                                           "Keys",   "Bass", "Chord", "Wash",  "Voice", "FX"};
    card(g, 638, 117, 400, 192, 6, ink);
    card(g, 633, 112, 400, 192, 6, face);
    rim(g, 633, 112, 400, 192, 6, paper, 1);
    for (int i = 0; i < 24; ++i) {
        const double x = 637 + 98 * (i % 4);
        const double y = 118 + 30 * idiv(i, 4);
        const bool active = zones[current].role.index() == i;
        if (i == menu || active)
            card(g, x + 1, y + 1, 96, 28, 3, i == menu ? colour(current) : 0x464540);
        caption(g, titles[i], x + 49, y + 15, 12.5, i == menu ? ink : paper, TextAlign::Center);
    }
}
void pressField(const Pointer& p, int id) {
    if (!enabled(id)) return;
    if (numeric(id)) {
        focus = id;
        if (!p.doubleClick()) target = id;
        for (int i = 0; i < kZones; ++i) {
            if (!affected(id, i)) continue;
            const Param& q = setting(id, i);
            if (p.doubleClick()) q.reset();
            values[i] = q.normalized();
        }
    } else if (id == 1 || id == 7 || id == 11 || id == 12 || (id >= 14 && id <= 16))
        flip(id);
    else if (id == 9)
        guide = !guide;
    else if (id == 10)
        menu = zones[current].role.index();
    else if (id == 17)
        tune();
    else if (id == 18)
        put(id, clamp(floorToInt(4 * (p.x() - desk.box[id].x) / desk.box[id].w), 0, 3));
    else if (id == 19)
        match();
    else if (id >= 44 && id <= 47)
        arrange(id);
    else if (id == 48)
        fitMap(false);
    else if (id == 49)
        view.show(0, 128);
    else if (id == 50) {
        if (amount() == kZones)
            choose(current, false, false);
        else
            linked.fill(true);
    }
}
double keyVelocity() const { return clamp(.25 + (my - fieldY - fieldH) / 50.0, .01, 1.0); }
void pressArea(const Pointer& p) {
    const int at = desk.padAt(mx, my);
    if (at >= 0) {
        choose(at, p.shift(), p.ctrl());
        if (my > padY(at) + 21 && !p.shift() && !p.ctrl()) {
            target = 56;
            strike(at, my);
        }
        return;
    }
    if (p.over(sampleX - 5, sampleY, sampleW + 10, sampleH) && fileAt(current).loaded()) {
        edge = edgeAt(mx, my);
        if (edge >= 20 && !p.alt()) {
            target = 51;
            original = boundary(edge, fileAt(current).frames());
            if (p.doubleClick()) {
                setting(edge, current).reset();
                target = 0;
            }
        } else
            target = p.alt() ? 52 : 53;
    } else if (p.over(fieldX, fieldY, fieldW, fieldH))
        rangeStart(p);
    else if (p.over(fieldX, fieldY + fieldH, fieldW, foot - fieldY - fieldH)) {
        if (p.shift())
            zones[current].root.edit(view.key(mx));
        else {
            target = 57;
            audition(view.key(mx), keyVelocity());
        }
    }
}
void drag(const Pointer& p) {
    const Cell& fader = desk.box[8];
    if (target == 8 && startY >= fader.y + fader.h - 7) {
        // Grab relative to the setting, so starting a drag at the far
        // end of the travel can never cause a gain jump.
        const double length = fader.w - 2 * kFaderInset;
        const double position = values[current] + (mx - startX) * (p.shift() ? .1 : 1.) / length;
        output.editNormalized(!p.shift() && abs(position - kUnity) * length <= 1.5 ? kUnity
                                                                                   : position);
    } else if (numeric(target)) {
        const double delta = ((mx - startX) - (my - startY)) * (p.shift() ? .0005 : .005);
        for (int i = 0; i < kZones; ++i)
            if (affected(target, i)) setting(target, i).editNormalized(values[i] + delta);
    } else if (target >= 51 && target <= 53)
        mark(p);
    else if (target == 54)
        view.show(original - (mx - startX) * view.span / fieldW, view.span);
    else if (target == 55)
        rangeMove(p);
    else if (target == 56) {
        const int at = desk.padAt(mx, my);
        if (at >= 0 && at != lastPad) {
            choose(at, false, false);
            strike(at, my);
        }
    } else if (target == 57)
        audition(view.key(mx), keyVelocity());
}
void pointer(const Pointer& p) {
    desk.place();
    if (!fitted) {
        fitMap(true);
        fitted = true;
    }
    if (p.action() == PointerAction::Key) {
        feedback = 0;
        shortcut(p);
        return;
    }
    if (p.action() == PointerAction::Blur || p.action() == PointerAction::Leave) {
        mx = -1;
        my = -1;
        hover = 0;
        if (p.action() == PointerAction::Blur) dismiss();
        return;
    }
    mx = p.x();
    my = p.y();
    hover = desk.hit(mx, my);
    if (p.action() == PointerAction::Release) {
        target = 0;
        audition(-1, 0.);
        lastPad = -1;
        return;
    }
    if (menu >= 0) {
        const bool over = p.over(637, 118, 392, 180);
        if (over)
            menu = clamp(floorToInt((mx - 637) / 98) + 4 * floorToInt((my - 118) / 30), 0, 23);
        if (p.action() == PointerAction::Press) {
            if (over) put(10, menu);
            menu = -1;
        }
        return;
    }
    if (p.action() == PointerAction::Wheel) {
        feedback = 0;
        accept();
        if (!guide && p.over(fieldX, fieldY, fieldW, foot - fieldY)) {
            if (p.shift())
                view.show(view.lo - .08 * p.wheel() * view.span, view.span);
            else
                view.scale(mx, p.wheel());
        } else if (numeric(hover) || hover == 10 || hover == 18)
            adjust(hover, p.wheel(), p.shift());
    } else if (p.action() == PointerAction::Press) {
        accept();
        startX = mx;
        startY = my;
        feedback = 0;
        target = 0;
        focus = 0;
        edge = -1;
        if (guide && my >= 513)
            guide = false;
        else if (hover > 0)
            pressField(p, hover);
        else
            pressArea(p);
    } else if (p.action() == PointerAction::Drag)
        drag(p);
}
